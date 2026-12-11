// src/tests/test_d2.cpp — the envelope's security properties, not just its round trip.
//
// The round trip is the least interesting case. What matters is that the refusals refuse:
// tampered ciphertext, a ciphertext moved to a different nonce, the wrong key, malformed
// hex - and that in every refusal NO plaintext is produced, because D2's audit question is
// "did you ever decrypt unauthenticated bytes", and the answer has to be testable.

#include "core/d2.hpp"
#include "core/test.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace {

std::array<std::uint8_t, 32> sys_key() {
  std::array<std::uint8_t, 32> k{};
  for (int i = 0; i < 32; ++i) k[i] = static_cast<std::uint8_t>(0xa5 ^ i);
  return k;
}

std::array<std::uint8_t, 12> nonce_a() {
  std::array<std::uint8_t, 12> n{};
  for (int i = 0; i < 12; ++i) n[i] = static_cast<std::uint8_t>(i + 1);
  return n;
}

std::array<std::uint8_t, 12> nonce_b() {
  auto n = nonce_a();
  n[11] ^= 0x80;
  return n;
}

}  // namespace

FLEET_CASE(d2, seal_open_roundtrip) {
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "file:session.v4.jsonl.zstd");
  const std::string plain = "transcript line one\ntranscript line two\n";
  const fleet::d2::Sealed s = fleet::d2::seal(plain, sk.data(), nonce_a().data());
  FLEET_CHECK(s.ciphertext_hex.find("transcript") == std::string::npos);  // no leak at rest
  std::string out, why;
  FLEET_CHECK(fleet::d2::open(s, sk.data(), out, why));
  FLEET_CHECK(why.empty());
  FLEET_CHECK_EQ(out, plain);
}

FLEET_CASE(d2, tampered_ciphertext_is_refused_with_no_plaintext) {
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  const fleet::d2::Sealed s = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  fleet::d2::Sealed bad = s;
  bad.ciphertext_hex[0] = (bad.ciphertext_hex[0] == '0') ? '1' : '0';
  std::string out, why;
  FLEET_CHECK(!fleet::d2::open(bad, sk.data(), out, why));
  FLEET_CHECK(out.empty());  // the property: never decrypts to find out it was tampered
  FLEET_CHECK(!why.empty());
}

FLEET_CASE(d2, ciphertext_moved_to_other_nonce_is_refused) {
  // This is why the MAC covers nonce || ciphertext. Same body, different nonce, tag from
  // the original: if the nonce were unauthenticated this would open.
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  const fleet::d2::Sealed a = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  const fleet::d2::Sealed b = fleet::d2::seal("payload", sk.data(), nonce_b().data());
  FLEET_CHECK(a.ciphertext_hex != b.ciphertext_hex);  // different nonce => different keystream
  fleet::d2::Sealed stolen = b;
  stolen.tag_hex = a.tag_hex;
  std::string out, why;
  FLEET_CHECK(!fleet::d2::open(stolen, sk.data(), out, why));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(d2, wrong_key_is_refused) {
  const auto key = sys_key();
  const auto right = fleet::d2::derive_stream_key(key.data(), "correct-id");
  const auto other = fleet::d2::derive_stream_key(key.data(), "other-id");
  const fleet::d2::Sealed s = fleet::d2::seal("payload", right.data(), nonce_a().data());
  std::string out, why;
  FLEET_CHECK(!fleet::d2::open(s, other.data(), out, why));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(d2, malformed_hex_is_refused_not_treated_as_zero) {
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  fleet::d2::Sealed s = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  std::string out, why;
  s.nonce_hex.pop_back();  // odd length
  FLEET_CHECK(!fleet::d2::open(s, sk.data(), out, why));
  FLEET_CHECK(out.empty());

  fleet::d2::Sealed s2 = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  s2.nonce_hex = "zz0000000000000000000000";  // not hex at all
  FLEET_CHECK(!fleet::d2::open(s2, sk.data(), out, why));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(d2, empty_payload_roundtrips) {
  // A zero-length transcript still needs an authenticated envelope; it must not be a
  // special case that skips the MAC.
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  const fleet::d2::Sealed s = fleet::d2::seal("", sk.data(), nonce_a().data());
  FLEET_CHECK(!s.tag_hex.empty());
  std::string out, why;
  FLEET_CHECK(fleet::d2::open(s, sk.data(), out, why));
  FLEET_CHECK(out.empty());
  // And a forged empty body without a valid tag is still refused.
  fleet::d2::Sealed forged = s;
  forged.tag_hex.assign(64, '0');
  FLEET_CHECK(!fleet::d2::open(forged, sk.data(), out, why));
}

// Two more refusals, because "strict hex decode" was the whole claim about this
// boundary and the only fixtures were an odd length and a non-hex letter:
//   * UPPERCASE hex. seal()/hex_of() write lowercase, so a decoder that folds
//     case accepts a form this module never writes - one more field the two ends
//     of the wire disagree about by construction, and the one disagreement that
//     answers "opened" instead of "refused".
//   * a truncated field that is still even and still valid hex. A fixed-length
//     field (nonce, tag) refuses on its LENGTH; a variable one (the body) refuses
//     because the tag was made for different bytes - either way no plaintext.
FLEET_CASE(d2, uppercase_hex_is_refused_not_folded) {
  auto upper = [](std::string h) {
    for (char& c : h) {
      if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
    }
    return h;
  };
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  std::string out, why;

  fleet::d2::Sealed body = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  body.ciphertext_hex = upper(body.ciphertext_hex);
  FLEET_CHECK(!fleet::d2::open(body, sk.data(), out, why));
  FLEET_CHECK(out.empty());
  FLEET_CHECK(!why.empty());

  fleet::d2::Sealed moved = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  moved.nonce_hex = upper(moved.nonce_hex);
  FLEET_CHECK(!fleet::d2::open(moved, sk.data(), out, why));
  FLEET_CHECK(out.empty());

  fleet::d2::Sealed tag = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  tag.tag_hex = upper(tag.tag_hex);
  FLEET_CHECK(!fleet::d2::open(tag, sk.data(), out, why));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(d2, truncated_hex_is_refused_by_length_not_by_the_tag) {
  const auto key = sys_key();
  const auto sk = fleet::d2::derive_stream_key(key.data(), "id");
  std::string out, why;

  fleet::d2::Sealed short_body = fleet::d2::seal("payload longer than one block",
                                                 sk.data(), nonce_a().data());
  short_body.ciphertext_hex.resize(short_body.ciphertext_hex.size() - 2);  // even, valid hex
  FLEET_CHECK(!fleet::d2::open(short_body, sk.data(), out, why));
  FLEET_CHECK(out.empty());
  FLEET_CHECK(!why.empty());

  fleet::d2::Sealed long_nonce = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  long_nonce.nonce_hex.insert(long_nonce.nonce_hex.begin(), 2, '0');  // 7 bytes
  FLEET_CHECK(!fleet::d2::open(long_nonce, sk.data(), out, why));
  FLEET_CHECK(out.empty());
  FLEET_CHECK(why.find("nonce") != std::string::npos);

  fleet::d2::Sealed short_tag = fleet::d2::seal("payload", sk.data(), nonce_a().data());
  short_tag.tag_hex.resize(63);  // odd
  FLEET_CHECK(!fleet::d2::open(short_tag, sk.data(), out, why));
  FLEET_CHECK(out.empty());
  FLEET_CHECK(why.find("tag") != std::string::npos);
}

FLEET_CASE(d2, derive_stream_key_is_deterministic_and_item_distinct) {
  const auto key = sys_key();
  const auto a1 = fleet::d2::derive_stream_key(key.data(), "same-id");
  const auto a2 = fleet::d2::derive_stream_key(key.data(), "same-id");
  const auto b = fleet::d2::derive_stream_key(key.data(), "other-id");
  FLEET_CHECK(a1 == a2);
  FLEET_CHECK(a1 != b);
  // A different system key must give a different stream key for the same item.
  auto key2 = key;
  key2[0] ^= 0x01;
  FLEET_CHECK(fleet::d2::derive_stream_key(key2.data(), "same-id") != a1);
}
