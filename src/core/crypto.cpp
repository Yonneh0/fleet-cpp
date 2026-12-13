// src/core/crypto.cpp — see crypto.hpp for the contract and the security reasoning.

#include "core/crypto.hpp"

#include "core/store.hpp" // fleet::store::sha256_hex - HMAC rides the store's own SHA-256

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace fleet::crypto {
namespace {

inline std::uint32_t rot32(std::uint32_t v, int c) { return (v << c) | (v >> (32 - c)); }

inline std::uint32_t load32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void store32(std::uint8_t* p, std::uint32_t v) {
  for (int i = 0; i < 4; ++i)
    p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}

#define FLEET_CHACHA_QR(a, b, c, d)                                                                \
  do {                                                                                             \
    s[a] += s[b];                                                                                  \
    s[d] ^= s[a];                                                                                  \
    s[d] = rot32(s[d], 16);                                                                        \
    s[c] += s[d];                                                                                  \
    s[b] ^= s[c];                                                                                  \
    s[b] = rot32(s[b], 12);                                                                        \
    s[a] += s[b];                                                                                  \
    s[d] ^= s[a];                                                                                  \
    s[d] = rot32(s[d], 8);                                                                         \
    s[c] += s[d];                                                                                  \
    s[b] ^= s[c];                                                                                  \
    s[b] = rot32(s[b], 7);                                                                         \
  } while (0)

// One 64-byte keystream block for (key, counter, nonce), RFC 8439 §2.3.
void block(std::uint32_t out[16], const std::uint8_t* key, std::uint32_t counter,
           const std::uint8_t* nonce) {
  std::uint32_t s[16];
  s[0] = 0x61707865u; // "expa"
  s[1] = 0x3320646eu; // "nd 3"
  s[2] = 0x79622d32u; // "2-by"
  s[3] = 0x6b206574u; // "te k"
  for (int i = 0; i < 8; ++i)
    s[4 + i] = load32(key + 4 * i);
  s[12] = counter;
  for (int i = 0; i < 3; ++i)
    s[13 + i] = load32(nonce + 4 * i);

  const std::uint32_t init[16] = {s[0], s[1], s[2],  s[3],  s[4],  s[5],  s[6],  s[7],
                                  s[8], s[9], s[10], s[11], s[12], s[13], s[14], s[15]};
  for (int round = 0; round < 10; ++round) {
    FLEET_CHACHA_QR(0, 4, 8, 12);
    FLEET_CHACHA_QR(1, 5, 9, 13);
    FLEET_CHACHA_QR(2, 6, 10, 14);
    FLEET_CHACHA_QR(3, 7, 11, 15);
    FLEET_CHACHA_QR(0, 5, 10, 15);
    FLEET_CHACHA_QR(1, 6, 11, 12);
    FLEET_CHACHA_QR(2, 7, 8, 13);
    FLEET_CHACHA_QR(3, 4, 9, 14);
  }
  for (int i = 0; i < 16; ++i)
    out[i] = s[i] + init[i];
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

std::string unhex(const std::string& hex) {
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return 0;
  };
  std::string out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<char>((nib(hex[i]) << 4) | nib(hex[i + 1])));
  }
  return out;
}

} // namespace

void chacha20_xor(const std::uint8_t* key, const std::uint8_t* nonce, std::uint32_t counter,
                  const std::uint8_t* in, std::uint8_t* out, std::size_t len) {
  std::uint32_t ks[16];
  std::uint8_t ks_bytes[64];
  std::size_t off = 0;
  while (off < len) {
    block(ks, key, counter++, nonce);
    for (int i = 0; i < 16; ++i)
      store32(ks_bytes + 4 * i, ks[i]);
    const std::size_t take = (len - off < 64) ? (len - off) : 64;
    for (std::size_t i = 0; i < take; ++i)
      out[off + i] = static_cast<std::uint8_t>(in[off + i] ^ ks_bytes[i]);
    off += take;
  }
}

std::string hmac_sha256_hex(std::string_view key, std::string_view msg) {
  std::string k(key);
  if (k.size() > 64)
    k = unhex(fleet::store::sha256_hex(k)); // RFC 2104: hash long keys
  k.resize(64, '\0');
  std::string ipad(64, '\0');
  std::string opad(64, '\0');
  for (std::size_t i = 0; i < 64; ++i) {
    ipad[i] = static_cast<char>(static_cast<unsigned char>(k[i]) ^ 0x36);
    opad[i] = static_cast<char>(static_cast<unsigned char>(k[i]) ^ 0x5c);
  }
  std::string inner = ipad;
  inner.append(msg.data(), msg.size());
  std::string outer = opad;
  outer.append(unhex(fleet::store::sha256_hex(inner)));
  return fleet::store::sha256_hex(outer);
}

std::string encrypt_hex(const std::string& plain, const std::uint8_t* key,
                        const std::uint8_t* nonce, std::uint32_t counter) {
  std::string out(plain.size(), '\0');
  if (!plain.empty()) {
    chacha20_xor(key, nonce, counter, reinterpret_cast<const std::uint8_t*>(plain.data()),
                 reinterpret_cast<std::uint8_t*>(&out[0]), plain.size());
  }
  return hex_of(out);
}

} // namespace fleet::crypto
