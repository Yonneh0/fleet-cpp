#pragma once
// src/core/d2.hpp — the D2 envelope: what "encrypted before it leaves the source host"
// means in bytes. Built on core/crypto.hpp (stage 1).
//
// Layout produced by seal():  ciphertext = ChaCha20(stream_key, nonce, counter=0, plain)
//                             tag        = HMAC-SHA256(stream_key, nonce || ciphertext)
//
// Three decisions worth reading before using this:
//   1. The MAC covers **nonce || ciphertext**, not just the ciphertext. MAC'ing only the
//      body lets an attacker relocate a ciphertext to a different nonce of the same key,
//      which for a stream cipher means XOR-ing a known keystream difference into the
//      plaintext. Authenticating the nonce closes that.
//   2. Encrypt-then-MAC, and open() verifies the tag **before** it produces any plaintext.
//      This is the property D2's audit question depends on: there is no code path where we
//      decrypt unauthenticated bytes.
//   3. The stream key is derived per item (derive_stream_key) from the system key, per the
//      RQ-9(ii) working choice, so a leaked per-file key does not outlive the cert and one
//      file's exposure never opens another.
//
// `nonce` is a caller input, deliberately: production derives it per file (see the plan's
// per-file-nonce decision) rather than pulling from a global RNG, and the test suite needs
// determinism. Reusing (stream_key, nonce) is a total confidentiality loss - the stream is
// XOR, so two ciphertexts under one keystream cancel to the XOR of their plaintexts.
//
// open() returns bool rather than fleet::Result on purpose: this header has no dependency
// on the honesty/Result vocabulary yet, and I did not want to guess enum names. The
// fleet-push call site will adapt it, and the "why" string is there so nothing is silent.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace fleet::d2 {

inline constexpr std::size_t kKeyLen = 32;
inline constexpr std::size_t kNonceLen = 12;
inline constexpr const char* kKeyDerivePrefix = "fleet-d2-v1:";

struct Sealed {
  std::string nonce_hex;      // 12 bytes, hex
  std::string ciphertext_hex; // ChaCha20(plain)
  std::string tag_hex;        // HMAC-SHA256(stream_key, nonce || ciphertext)
};

// 32-byte stream key for one item, from the system key and an item id (path, event id, or
// whatever identifies the object). Deterministic, so the receiver can re-derive it without
// any key material travelling on the wire beyond the system key it already holds.
std::array<std::uint8_t, kKeyLen> derive_stream_key(const std::uint8_t* system_key,
                                                    std::string_view item_id);

// Encrypt-then-MAC. `plain` never appears in the result; the caller's buffer is untouched,
// so the caller keeps responsibility for wiping its own plaintext (that is the source-host
// half of D2 and cannot be done from here).
Sealed seal(std::string_view plain, const std::uint8_t* stream_key,
            const std::uint8_t* nonce);

// Verify-then-decrypt. On any failure `plain_out` is left EMPTY and `why` says which check
// failed, without ever including plaintext.
bool open(const Sealed& sealed, const std::uint8_t* stream_key, std::string& plain_out,
          std::string& why);

}  // namespace fleet::d2
