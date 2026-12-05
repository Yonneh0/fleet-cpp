#pragma once
// src/core/crypto.hpp — D2 pipeline primitives (§5 D2: every byte encrypted before it
// leaves the source host's RAM, ciphertext on the wire AND at rest on the landing host,
// plaintext only ever in RAM before ingest, destroyed after durable commit).
//
// Design notes, because the choice is a security decision and not an implementation
// detail:
//   * ChaCha20 as a pure keystream XOR (RFC 8439). Chosen over AES-GCM because it needs
//     no hardware acceleration to be fast, has no nonce-reuse catastrophic-failure mode
//     comparable to GCM's (GCM nonce reuse leaks the auth key), and its keystream is
//     trivially streamable, which matters for appending transcript chunks.
//   * HMAC-SHA256 for authentication, built on the store's OWN sha256_hex so the two
//     paths cannot drift. Encrypt-then-MAC: the tag covers the ciphertext, never the
//     plaintext, so a verifier never decrypts to check integrity.
//   * NOT authenticated encryption in one call on purpose: D2 wants "decrypt only in
//     RAM, then destroy", and an explicit verify-then-decrypt order is auditable in a way
//     a single AEAD call is not. The nonce/counter contract is the caller's to keep:
//     reusing (key, nonce, counter range) under one key is a total loss of confidentiality.
//
// Verified against RFC 8439 §2.4.2 and RFC 4231 §2 (test cases 1 and 2) via a
// cross-implementation check: the vectors were produced with Node's OpenSSL-backed
// chacha20/HMAC and the counter=1 result reproduces the published RFC ciphertext byte for
// byte. See src/tests/test_crypto.cpp.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace fleet::crypto {

inline constexpr std::size_t kKeyLen = 32;    // 256-bit
inline constexpr std::size_t kNonceLen = 12;  // 96-bit, RFC 8439 form

// XOR `len` bytes of `in` with the ChaCha20 keystream for (key, nonce, counter..).
// out may alias in. The counter advances by one per 64-byte block, so a stream split at
// any block boundary continues correctly (tested - that property is what catches
// byte-order mistakes in the counter/nonce layout).
void chacha20_xor(const std::uint8_t* key, const std::uint8_t* nonce, std::uint32_t counter,
                  const std::uint8_t* in, std::uint8_t* out, std::size_t len);

// Lowercase-hex HMAC-SHA256. Keys longer than the 64-byte SHA-256 block are hashed first
// per RFC 2104.
std::string hmac_sha256_hex(std::string_view key, std::string_view msg);

// Convenience for the D2 file shape: hex-encoded ciphertext of `plain` under
// (key, nonce, counter). Provided so callers cannot get the argument order wrong.
std::string encrypt_hex(const std::string& plain, const std::uint8_t* key,
                        const std::uint8_t* nonce, std::uint32_t counter);

}  // namespace fleet::crypto
