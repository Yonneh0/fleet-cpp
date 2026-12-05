// src/core/d2.cpp — see d2.hpp for the layout and the reasoning behind it.

#include "core/d2.hpp"

#include "core/crypto.hpp"

#include <cstdint>
#include <string>

namespace fleet::d2 {
namespace {

// Lowercase only: this is the hex alphabet seal()/hex_of() actually emit.
int nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// Strict LOWERCASE hex, exactly `want` bytes when `want` is given. Odd length, any
// non-hex character, an uppercase A-F, or a length that is not `want` is a refusal
// rather than a silently-short buffer - a truncated nonce must not be accepted as
// "the nonce is zero", and "AB" must not open as 0xab: seal() writes lowercase, so a
// case-folded decode is one more field the two ends disagree about by construction.
bool unhex_strict(const std::string& hex, std::string& out, std::size_t want) {
  if (hex.size() != want * 2) return false;
  out.clear();
  out.reserve(want);
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const int hi = nibble(hex[i]);
    const int lo = nibble(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out.push_back(static_cast<char>((hi << 4) | lo));
  }
  return true;
}

std::string hex_of(const std::string& bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (const unsigned char c : bytes) {
    out.push_back(kHex[c >> 4]);
    out.push_back(kHex[c & 0x0f]);
  }
  return out;
}

// Length-independent, branch-free byte comparison. Not a claim of perfect constant time
// under every compiler; it is a deliberate refusal to leak "the first k bytes matched".
bool same(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  }
  return diff == 0;
}

}  // namespace

std::array<std::uint8_t, kKeyLen> derive_stream_key(const std::uint8_t* system_key,
                                                   std::string_view item_id) {
  const std::string hex = fleet::crypto::hmac_sha256_hex(
      std::string_view(reinterpret_cast<const char*>(system_key), kKeyLen),
      std::string(kKeyDerivePrefix) + std::string(item_id));
  std::array<std::uint8_t, kKeyLen> out{};
  std::string raw;
  // The digest above is fleet::crypto::hmac_sha256_hex (declared core/crypto.hpp:42-44,
  // "Lowercase-hex HMAC-SHA256"), not core/store's sha256_hex — the comment names the
  // function this line actually calls. Its output is 64 lowercase hex characters, so
  // unhex_strict(hex, raw, kKeyLen) cannot fail for a well-formed key: if it EVER did,
  // this returns 32 zero bytes with no signal and no error path — a bug-if-it-happens,
  // never an input to handle. Callers must not read an all-zero key as "the key is zero".
  if (unhex_strict(hex, raw, kKeyLen)) {
    for (std::size_t i = 0; i < kKeyLen; ++i) out[i] = static_cast<std::uint8_t>(raw[i]);
  }
  return out;
}

Sealed seal(std::string_view plain, const std::uint8_t* stream_key, const std::uint8_t* nonce) {
  Sealed s;
  std::string cipher(plain.size(), '\0');
  if (!plain.empty()) {
    fleet::crypto::chacha20_xor(stream_key, nonce, 0,
                                reinterpret_cast<const std::uint8_t*>(plain.data()),
                                reinterpret_cast<std::uint8_t*>(&cipher[0]), plain.size());
  }
  std::string covered;
  covered.assign(reinterpret_cast<const char*>(nonce), kNonceLen);  // nonce is authenticated
  covered.append(cipher);
  s.nonce_hex = hex_of(std::string(reinterpret_cast<const char*>(nonce), kNonceLen));
  s.ciphertext_hex = hex_of(cipher);
  s.tag_hex = fleet::crypto::hmac_sha256_hex(
      std::string_view(reinterpret_cast<const char*>(stream_key), kKeyLen), covered);
  return s;
}

bool open(const Sealed& sealed, const std::uint8_t* stream_key, std::string& plain_out,
          std::string& why) {
  plain_out.clear();
  std::string nonce;
  if (!unhex_strict(sealed.nonce_hex, nonce, kNonceLen)) {
    why = "nonce_hex is not 12 bytes of lowercase hex";
    return false;
  }
  std::string cipher;
  if (!unhex_strict(sealed.ciphertext_hex, cipher, sealed.ciphertext_hex.size() / 2)) {
    why = "ciphertext_hex is not an even run of lowercase hex";
    return false;
  }
  std::string tag;
  if (!unhex_strict(sealed.tag_hex, tag, kKeyLen)) {
    why = "tag_hex is not 32 bytes of lowercase hex";
    return false;
  }
  std::string covered;
  covered.append(nonce);
  covered.append(cipher);
  const std::string expect = fleet::crypto::hmac_sha256_hex(
      std::string_view(reinterpret_cast<const char*>(stream_key), kKeyLen), covered);
  if (!same(expect, sealed.tag_hex)) {
    // No plaintext is produced on this path: the tag is checked before decryption.
    why = "tag mismatch: ciphertext, nonce, or key is not the one this tag was made for";
    return false;
  }
  plain_out.resize(cipher.size());
  if (!cipher.empty()) {
    fleet::crypto::chacha20_xor(stream_key,
                                reinterpret_cast<const std::uint8_t*>(nonce.data()), 0,
                                reinterpret_cast<const std::uint8_t*>(cipher.data()),
                                reinterpret_cast<std::uint8_t*>(&plain_out[0]), cipher.size());
  }
  why.clear();
  return true;
}

}  // namespace fleet::d2
