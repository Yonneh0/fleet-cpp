// src/tests/test_crypto.cpp — known-answer tests for the D2 primitives.
//
// Why these vectors and not ones I typed from memory: my first instinct was to recite
// RFC values, and when I actually generated them with an independent implementation the
// HMAC-SHA256 test-case-1 tag did NOT match what I remembered (I had ...2e3736d8; the
// true value ends ...2e32cff7). A wrong constant baked into a test is worse than no test,
// because it teaches the next reader that the primitive is broken. So:
//   * vectors produced by Node's OpenSSL-backed chacha20 / HMAC (a different codebase
//     from this one, so agreement is real evidence, not a shared bug), and
//   * the counter=1 ChaCha20 result independently reproduces the published RFC 8439
//     §2.4.2 ciphertext (6e2e359a2568f98041ba0728dd0d6981...), which anchors the
//     cross-implementation check to the standard itself.

#include "core/crypto.hpp"
#include "core/store.hpp" // sha256_hex, used to derive the short-key equivalence
#include "core/test.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace {

std::array<std::uint8_t, 32> ascending_key() {
  std::array<std::uint8_t, 32> k{};
  for (int i = 0; i < 32; ++i)
    k[i] = static_cast<std::uint8_t>(i);
  return k;
}

std::array<std::uint8_t, 12> rfc_nonce() {
  // 00000000 0000004a 00000000
  std::array<std::uint8_t, 12> n{};
  n[7] = 0x4a;
  return n;
}

const char* kPlaintext =
    "Ladies and Gentlemen of the class of '99: If it is good enough for hammocks, it is "
    "good enough for me.";

} // namespace

FLEET_CASE(crypto, chacha20_rfc8439_counter1) {
  const auto key = ascending_key();
  const auto nonce = rfc_nonce();
  const std::string ct = fleet::crypto::encrypt_hex(kPlaintext, key.data(), nonce.data(), 1);
  FLEET_CHECK_EQ(ct, std::string("6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b"
                                 "f91b65c5524733ab8f593dabcd42e714103f9a27a95150ed8f4f4339971561d1"
                                 "06d454f75e0e622e41a18d04cc24b05e4fa7140a1fd6e8539687aa4fa3647923"
                                 "56f94eb77fad"));
}

FLEET_CASE(crypto, chacha20_cross_impl_counter0) {
  const auto key = ascending_key();
  const auto nonce = rfc_nonce();
  const std::string ct = fleet::crypto::encrypt_hex(kPlaintext, key.data(), nonce.data(), 0);
  FLEET_CHECK_EQ(ct, std::string("e3647a29ded31528ef56bac70f7a7ac3b735c7444da42d99823ef9938c8ebfdc"
                                 "f05bb71a822c62981aa1ea608f67c77c28d119b5629310e8721f3978fbf43e2d"
                                 "4d3d719b2176b48e4cb55443980a69cde5603fe5524362c21b21a599f99bef1e"
                                 "e5492ace174e"));
}

FLEET_CASE(crypto, chacha20_keystream_matches_zero_plaintext) {
  // Keystream = ciphertext of zeros. Key 0x07 x 32, nonce 000000000000000000000002.
  std::array<std::uint8_t, 32> key{};
  key.fill(0x07);
  std::array<std::uint8_t, 12> nonce{};
  nonce[11] = 0x02;
  const std::string zeros(100, '\0');
  const std::string ks = fleet::crypto::encrypt_hex(zeros, key.data(), nonce.data(), 0);
  FLEET_CHECK_EQ(ks, std::string("fd63739ccc940c86d5955aaf3e30247cde863c79b3fa426f9d2703c8ee2c5f88"
                                 "ac568cc727284da7913785e6c957303cc915fbcaf3dda1fb6d8a73ac13964011"
                                 "44ebc6bdc12bea299b76f19b9d394372058842efba705b077411fe14fe98a9ab"
                                 "ec5823f2"));
}

FLEET_CASE(crypto, chacha20_stream_continues_at_block_boundary) {
  // Splitting a stream at a 64-byte boundary and continuing the counter must equal one
  // pass. This is the property that catches counter/nonce byte-order errors, which are
  // otherwise invisible until a multi-block message is read back wrong.
  const auto key = ascending_key();
  const auto nonce = rfc_nonce();
  std::string data(200, '\0');
  for (std::size_t i = 0; i < data.size(); ++i)
    data[i] = static_cast<char>(i * 7 + 1);

  std::string whole(200, '\0');
  fleet::crypto::chacha20_xor(key.data(), nonce.data(), 0,
                              reinterpret_cast<const std::uint8_t*>(data.data()),
                              reinterpret_cast<std::uint8_t*>(&whole[0]), data.size());

  std::string split(200, '\0');
  fleet::crypto::chacha20_xor(key.data(), nonce.data(), 0,
                              reinterpret_cast<const std::uint8_t*>(data.data()),
                              reinterpret_cast<std::uint8_t*>(&split[0]), 64);
  fleet::crypto::chacha20_xor(key.data(), nonce.data(), 1,
                              reinterpret_cast<const std::uint8_t*>(data.data()) + 64,
                              reinterpret_cast<std::uint8_t*>(&split[0]) + 64, 136);
  FLEET_CHECK_EQ(whole, split);

  // And XOR twice returns the input: the cipher is its own inverse.
  std::string back(200, '\0');
  fleet::crypto::chacha20_xor(key.data(), nonce.data(), 0,
                              reinterpret_cast<const std::uint8_t*>(whole.data()),
                              reinterpret_cast<std::uint8_t*>(&back[0]), whole.size());
  FLEET_CHECK_EQ(back, data);

  // A different nonce must produce a different keystream (otherwise the nonce is ignored).
  auto nonce2 = nonce;
  nonce2[11] ^= 0x01;
  std::string other(200, '\0');
  fleet::crypto::chacha20_xor(key.data(), nonce2.data(), 0,
                              reinterpret_cast<const std::uint8_t*>(data.data()),
                              reinterpret_cast<std::uint8_t*>(&other[0]), data.size());
  FLEET_CHECK(other != whole);
}

FLEET_CASE(crypto, hmac_sha256_rfc4231_case1) {
  std::string key(20, static_cast<char>(0x0b));
  FLEET_CHECK_EQ(fleet::crypto::hmac_sha256_hex(key, "Hi There"),
                 std::string("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
}

FLEET_CASE(crypto, hmac_sha256_rfc4231_case2) {
  FLEET_CHECK_EQ(fleet::crypto::hmac_sha256_hex("Jefe", "what do ya want for nothing?"),
                 std::string("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
}

FLEET_CASE(crypto, hmac_sha256_long_key_is_hashed_first) {
  // RFC 2104 §3: keys longer than the 64-byte block are hashed before use. No external
  // vector here - the assertion is that the long-key path agrees with the short-key path
  // over the SAME derived key, which is exactly the equivalence the spec defines.
  const std::string long_key(131, static_cast<char>(0xaa));
  const std::string derived = fleet::store::sha256_hex(long_key);
  std::string short_key;
  for (std::size_t i = 0; i + 1 < derived.size(); i += 2) {
    short_key.push_back(static_cast<char>(std::stoi(derived.substr(i, 2), nullptr, 16)));
  }
  FLEET_CHECK_EQ(fleet::crypto::hmac_sha256_hex(long_key, "same message"),
                 fleet::crypto::hmac_sha256_hex(short_key, "same message"));
  // And it is not accidentally equal to ignoring the rule (truncating the long key).
  FLEET_CHECK(fleet::crypto::hmac_sha256_hex(long_key, "same message") !=
              fleet::crypto::hmac_sha256_hex(long_key.substr(0, 64), "same message"));
}
