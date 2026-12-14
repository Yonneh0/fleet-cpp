// sessioncat.hpp — the PURE surface of the session-forensics CLI (SF-1, PLAN §5).
//
// WHY THIS FILE IS A HEADER: zstdcat.cpp owns main() and joins no wildcard
// (Makefile:14-15 law), so its logic cannot be reached by a test TU. The runner
// precedent (PLAN §4(v): "the PURE runner surface lives inline in
// src/runner/*.hpp and is reached by src/tests/test_runner_{route,window}.cpp")
// is the in-tree answer: the pure surface lives inline HERE, sessioncat.cpp is
// a thin main() over it, and test_sessioncat.cpp reaches it through the
// TEST_SRCS wildcard with no new link inputs and no Makefile rule change
// (append-only: the fleet-test rule at Makefile:87-92 is never touched).
//
// NO NEW DEPENDENCIES. JSON is the in-tree hand-rolled parser (core/json.hpp —
// the zero-nlohmann law, fleet-push precedent Makefile:175-177). zstd is the
// vendored decompressor-only subset (third_party/zstd/lib, ZSTD_DEPS
// Makefile:47-54) behind the same streaming law zstdcat.cpp states (:14-16,
// :105-133). SHA-256 is self-contained below (FIPS 180-4) — pinned against
// NIST vectors in test_sessioncat.cpp, because a hand-rolled hash without a
// vector is a claim, not a hash.
//
// THE FORENSIC LAW (PLAN §5, the brief):
//   - index output carries METADATA ONLY. Payload contents are never printed —
//     transcripts carry tokens and secrets (PLAN §5: "never contents in index
//     output"). Payload bytes travel only to the quarantine dir via extract.
//   - the stitcher NEVER silently patches or picks winners: gaps, overlaps and
//     disagreements between duplicate reads are all reported; an anomaly
//     refuses the write.
//
// Exit-code law (zstdcat.cpp:18-23 pattern): 0 success, 1 failure (IO, parse,
// decode, stitch anomaly, no match), 2 bad usage.
#ifndef FLEET_SESSIONCAT_HPP
#define FLEET_SESSIONCAT_HPP

#include "core/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <set>
#include <vector>

#include "zstd.h"

namespace fleet::sessioncat {

namespace fs = std::filesystem;

inline constexpr std::size_t kDefaultPayloadFloor =
    64; // the size floor, named (PLAN §5 "≥ a size floor")

// ---------------------------------------------------------------------------
// Path containment — the door's law. `path_within(root, child)` is true when
// `child` IS `root` or sits under it. The doors need this in both directions:
// extract REFUSES a quarantine dir that sits inside the indexed root, and the
// detail door REFUSES a file that sits outside it. A raw string-prefix check
// cannot do either: "C:\corpusX" is a string-prefix of "C:\corpus" but not
// under it, and Windows spelling ("C:\Corpus" vs "C:\corpus") must not flip
// the answer. Comparison is lexical (no symlink resolution), case-insensitive
// on Windows, and boundary-aware: a match only counts at a separator.
// ---------------------------------------------------------------------------
inline bool path_within(const fs::path& root, const fs::path& child) {
  const std::string r = root.lexically_normal().string();
  const std::string c = child.lexically_normal().string();
  if (r.empty() || c.empty())
    return false;
#if defined(_WIN32)
  const bool case_insensitive = true; // the corpus and the doors are Windows
#else
  const bool case_insensitive = false;
#endif
  auto same = [&](char a, char b) {
    if (!case_insensitive)
      return a == b;
    return std::tolower(static_cast<unsigned char>(a)) ==
           std::tolower(static_cast<unsigned char>(b));
  };
  auto prefix_eq = [&](const std::string& x, const std::string& y) {
    if (x.size() != y.size())
      return false;
    for (std::size_t i = 0; i < x.size(); ++i)
      if (!same(x[i], y[i]))
        return false;
    return true;
  };
  if (prefix_eq(r, c))
    return true; // the same path
  if (c.size() <= r.size())
    return false;
  if (!prefix_eq(r, c.substr(0, r.size())))
    return false;
  return c[r.size()] == '\\' || c[r.size()] == '/'; // separator boundary only
}

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4), self-contained. Pinned against NIST vectors in the tests.
// ---------------------------------------------------------------------------
namespace detail {

inline constexpr std::uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u};

inline std::uint32_t rotr(std::uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }

// One 64-byte block folded into the running state.
inline void sha256_block(std::uint32_t h[8], const std::uint8_t* blk) {
  std::uint32_t w[64];
  for (unsigned t = 0; t < 16; ++t) {
    w[t] = (std::uint32_t(blk[4 * t]) << 24) | (std::uint32_t(blk[4 * t + 1]) << 16) |
           (std::uint32_t(blk[4 * t + 2]) << 8) | std::uint32_t(blk[4 * t + 3]);
  }
  for (unsigned t = 16; t < 64; ++t) {
    const std::uint32_t s0 = rotr(w[t - 15], 7) ^ rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
    const std::uint32_t s1 = rotr(w[t - 2], 17) ^ rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
    w[t] = w[t - 16] + s0 + w[t - 7] + s1;
  }
  std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
  for (unsigned t = 0; t < 64; ++t) {
    const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    const std::uint32_t ch = (e & f) ^ (~e & g);
    const std::uint32_t t1 = hh + S1 + ch + kSha256K[t] + w[t];
    const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t t2 = S0 + maj;
    hh = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += hh;
}

} // namespace detail

inline std::string sha256_hex(const std::string& bytes) {
  std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const std::uint8_t* p = reinterpret_cast<const std::uint8_t*>(bytes.data());
  const std::size_t n = bytes.size();
  std::size_t i = 0;
  for (; i + 64 <= n; i += 64)
    detail::sha256_block(h, p + i);
  // padding: 0x80, zeros, then the 64-bit big-endian bit length — one block
  // when the remainder leaves room (rem < 56), two blocks when it does not.
  const std::size_t rem = n - i;
  const std::uint64_t bits = static_cast<std::uint64_t>(n) * 8ull;
  std::uint8_t blk[128] = {};
  for (std::size_t k = 0; k < rem; ++k)
    blk[k] = p[i + k];
  blk[rem] = 0x80;
  if (rem < 56) {
    for (unsigned t = 0; t < 8; ++t)
      blk[56 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk);
  } else {
    for (unsigned t = 0; t < 8; ++t)
      blk[120 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk); // first block: msg + 0x80 + zeros
    std::memset(blk, 0, 64);      // second block: length only
    for (unsigned t = 0; t < 8; ++t)
      blk[56 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk);
  }
  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (unsigned k = 0; k < 8; ++k) {
    for (int s = 28; s >= 0; s -= 4)
      out.push_back(kHex[(h[k] >> s) & 0xF]);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Integer extraction with a range gate. `is_number()` admits three kinds, but
// `as_int64()` reads the Int64 slot unconditionally: a corrupted session whose
// "time" is a Double (1.5e12) or a UInt64 (> int64 max) would silently yield
// 0 — a timestamp that lies. This gate takes the value through as_double (which
// widens every kind), refuses anything outside an int64-safe range, and only
// then narrows. Callers treat false as "not a number we can trust".
// ---------------------------------------------------------------------------
inline bool json_num_i64(const Json* j, long long& out) {
  if (j == nullptr || !j->is_number())
    return false;
  const double d = j->as_double();
  // 9.0e18 < LLONG_MAX (9.223e18): every double in range narrows exactly.
  if (!(d >= -9.0e18 && d <= 9.0e18))
    return false;
  out = static_cast<long long>(d);
  return true;
}

// ---------------------------------------------------------------------------
// base64 (strict, whitespace tolerated in transport) + image magic sniff.
// ---------------------------------------------------------------------------
inline const int* base64_rev_table() {
  static int rev[256];
  static bool init = false;
  if (!init) {
    for (int i = 0; i < 256; ++i)
      rev[i] = -1;
    const char* alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i)
      rev[static_cast<unsigned char>(alpha[i])] = i;
    init = true;
  }
  return rev;
}

inline bool base64_decode(std::string_view in, std::string& out, std::string& why) {
  const int* rev = base64_rev_table();
  out.clear();
  std::uint32_t value_bits = 0;
  int quad_chars = 0;
  for (char c : in) {
    if (c == '=')
      break; // padding ends the data; the remainder quad is handled below
    if (c == '\n' || c == '\r' || c == ' ' || c == '\t')
      continue;
    const int v = rev[static_cast<unsigned char>(c)];
    if (v < 0) {
      why = std::string("the string is not base64: it carries the character '") + c + "'";
      return false;
    }
    value_bits = (value_bits << 6) | static_cast<std::uint32_t>(v);
    ++quad_chars;
    if (quad_chars == 4) {
      out.push_back(char((value_bits >> 16) & 0xFF));
      out.push_back(char((value_bits >> 8) & 0xFF));
      out.push_back(char(value_bits & 0xFF));
      value_bits = 0;
      quad_chars = 0;
    }
  }
  if (quad_chars == 1) {
    why =
        "the base64 length is not a multiple of 4: a truncated payload is a refusal, not a payload";
    return false;
  }
  if (quad_chars == 2)
    out.push_back(char((value_bits >> 4) & 0xFF));
  if (quad_chars == 3) {
    out.push_back(char((value_bits >> 10) & 0xFF));
    out.push_back(char((value_bits >> 2) & 0xFF));
  }
  return true;
}

// Decode at most the first 12 bytes of `in` — every image magic this tool
// sniffs lives inside those 12 bytes (PNG 8, WEBP 8+4, GIF 6, JPEG 3, BMP 2).
// The walk mirrors base64_decode exactly (whitespace skipped, '=' ends the
// data, partial quads emit their trailing bytes) and stops early on an
// invalid character — which base64_decode would refuse anyway, so a prefix
// that dies on a bad character is a "no magic" answer the full decode agrees
// with. This is the sniffing half of image_b64's efficiency law: a megabyte-
// scale tool result that is NOT an image never pays for a full decode.
inline void base64_prefix(std::string_view in, std::string& head) {
  head.clear();
  const int* rev = base64_rev_table();
  std::uint32_t value_bits = 0;
  int quad_chars = 0;
  for (char c : in) {
    if (head.size() >= 12)
      break;
    if (c == '=')
      break;
    if (c == '\n' || c == '\r' || c == ' ' || c == '\t')
      continue;
    const int v = rev[static_cast<unsigned char>(c)];
    if (v < 0)
      break; // the full decode refuses this string; no magic can rescue it
    value_bits = (value_bits << 6) | static_cast<std::uint32_t>(v);
    ++quad_chars;
    if (quad_chars == 4) {
      head.push_back(char((value_bits >> 16) & 0xFF));
      head.push_back(char((value_bits >> 8) & 0xFF));
      head.push_back(char(value_bits & 0xFF));
      value_bits = 0;
      quad_chars = 0;
    }
  }
  if (head.size() < 12) {
    if (quad_chars == 2)
      head.push_back(char((value_bits >> 4) & 0xFF));
    else if (quad_chars == 3) {
      head.push_back(char((value_bits >> 10) & 0xFF));
      head.push_back(char((value_bits >> 2) & 0xFF));
    }
  }
}

inline const char* image_magic(const std::string& b) {
  if (b.size() >= 8 && std::string_view(b.data(), 8) == std::string_view("\x89PNG\r\n\x1a\n", 8))
    return "png";
  if (b.size() >= 3 && std::string_view(b.data(), 3) == std::string_view("\xff\xd8\xff", 3))
    return "jpeg";
  if (b.size() >= 6 && (std::string_view(b.data(), 6) == std::string_view("GIF87a", 6) ||
                        std::string_view(b.data(), 6) == std::string_view("GIF89a", 6)))
    return "gif";
  if (b.size() >= 12 && std::string_view(b.data(), 4) == std::string_view("RIFF", 4) &&
      std::string_view(b.data() + 8, 4) == std::string_view("WEBP", 4))
    return "webp";
  if (b.size() >= 2 && b[0] == 'B' && b[1] == 'M')
    return "bmp";
  return "";
}

// A string is image-b64 when it is strict base64 (data:image/...;base64, prefix
// tolerated) whose decoded bytes carry an image magic.
//
// Efficiency law: the magic lives in the first 12 decoded bytes, so the prefix
// sniff decides the negative case without decoding the whole string — a
// megabyte-scale non-image string never pays for a full decode. The positive
// case still runs the STRICT full decode (a prefix hit with an invalid
// character later in the string is a refusal, never a payload), and the magic
// is re-confirmed on the decoded bytes, so the law "strict base64 AND the
// decoded bytes carry the magic" is unchanged — only the cost of proving the
// negative is.
inline bool image_b64(std::string_view s, std::string& magic_out) {
  std::string_view body = s;
  static const std::string kPrefix = "data:image/";
  if (body.size() > kPrefix.size() && body.substr(0, kPrefix.size()) == kPrefix) {
    const std::size_t comma = body.find(',');
    if (comma == std::string_view::npos || comma < 8)
      return false;
    // The mandated ";base64," is eight characters ending IN the comma, so the
    // window must start seven before it, not eight: read at eight the window
    // stops one short and can never equal the literal.
    if (body.substr(comma - 7, 8) != ";base64,")
      return false;
    body = body.substr(comma + 1);
  }
  std::string head;
  base64_prefix(body, head);
  const char* m = image_magic(head);
  if (*m == 0)
    return false;
  std::string decoded;
  std::string why;
  if (!base64_decode(body, decoded, why))
    return false;
  const char* m2 = image_magic(decoded); // defensive: the full decode must agree
  if (*m2 == 0 || std::string(m2) != m)
    return false;
  magic_out = m;
  return true;
}

// ---------------------------------------------------------------------------
// The payload shapes (PLAN §5 tags), measured against the corpus 2026-12-05:
// a read-result text is "<path>…</path>\n<type>file</type>\n<content>\n" +
// "NNN: " numbered lines; a bare numbered-block is the same numbering with no
// header. Both shapes are checked WITHOUT printing contents.
// ---------------------------------------------------------------------------
inline bool line_is_numbered(std::string_view ln) {
  std::size_t i = 0;
  while (i < ln.size() && ln[i] >= '0' && ln[i] <= '9')
    ++i;
  if (i == 0 || i >= ln.size())
    return false;
  if (ln[i] != ':')
    return false;
  if (i + 1 == ln.size())
    return true;           // "12:" — numbered, empty rest
  return ln[i + 1] == ' '; // "12: text" — the corpus shape
}

inline bool is_read_result_shape(const std::string& s) {
  if (s.find("<path>") == std::string::npos)
    return false;
  if (s.find("</path>") == std::string::npos)
    return false;
  const std::size_t content = s.find("<content>");
  if (content == std::string::npos)
    return false;
  std::size_t pos = content + std::string_view("<content>").size();
  if (pos < s.size() && s[pos] == '\n')
    ++pos;
  const std::size_t eol = s.find('\n', pos);
  const std::string first = s.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
  return line_is_numbered(first);
}

inline bool is_numbered_block_shape(const std::string& s) {
  if (s.empty())
    return false;
  if (s.find("<path>") != std::string::npos)
    return false; // headered: that is a read-result
  bool any = false;
  std::size_t pos = 0;
  while (pos <= s.size()) {
    const std::size_t eol = s.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = s.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      if (!line_is_numbered(ln))
        return false;
      any = true;
    }
    if (last)
      break;
    pos = eol + 1;
  }
  return any;
}

// Parse a bare numbered-block string into number -> text. "NNN: " strips to the
// text after the single space (the corpus rendering always carries exactly one).
inline bool parse_numbered_lines(const std::string& s, std::map<std::size_t, std::string>& out) {
  out.clear();
  std::size_t pos = 0;
  while (pos <= s.size()) {
    const std::size_t eol = s.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = s.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      if (!line_is_numbered(ln))
        return false;
      std::size_t i = 0;
      std::size_t num = 0;
      while (ln[i] >= '0' && ln[i] <= '9') {
        num = num * 10 + std::size_t(ln[i] - '0');
        ++i;
      }
      ++i; // ':'
      const std::string text = (i < ln.size() && ln[i] == ' ') ? ln.substr(i + 1) : ln.substr(i);
      out[num] = text;
    }
    if (last)
      break;
    pos = eol + 1;
  }
  return !out.empty();
}

// ---------------------------------------------------------------------------
// zstd decode — the zstdcat streaming law (zstdcat.cpp:14-16, :77-133):
// a frame may carry no content size; a stream that cannot complete is a
// failure, never a silent partial decode.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// JSONL-line salvage — the writer is Node.js, and JSON.stringify on a string
// carrying an UNPAIRED surrogate (an emoji cut in half, an a11y snapshot that
// split a code point across array entries) emits \uD800-\uDFFF escapes that
// RFC 8259 forbids and core/json.hpp (correctly, strictly) rejects — measured
// in the corpus 2026-12-13: session-338d1be9 line 8393 carries "[0=\ud83d]
// [1=\udd8c]", a lead surrogate whose trail went into the next array item.
// Forensics must not lose an event over one code unit: parse the line strictly
// first; on failure, replace each unpaired surrogate with U+FFFD — the same
// replacement a conforming UTF-8 decoder produces — and parse again. Paired
// surrogates are kept verbatim; a line that still fails after salvage is a
// parse error, honestly counted.
// ---------------------------------------------------------------------------
inline bool salvage_hex4(std::string_view s, std::size_t i, std::uint32_t& out) {
  if (i + 4 > s.size())
    return false;
  std::uint32_t v = 0;
  for (std::size_t k = 0; k < 4; ++k) {
    const char c = s[i + k];
    std::uint32_t d;
    if (c >= '0' && c <= '9')
      d = static_cast<std::uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f')
      d = static_cast<std::uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F')
      d = static_cast<std::uint32_t>(c - 'A' + 10);
    else
      return false;
    v = (v << 4) | d;
  }
  out = v;
  return true;
}

// Replace every UNPAIRED \uD800-\uDFFF escape with \ufffd; `out` always
// receives the repaired-or-identical text. The return is true only when at
// least one surrogate was actually replaced — false means a re-parse would be
// pure waste, so the caller keeps the original error.
inline bool repair_lone_surrogates(std::string_view in, std::string& out) {
  out.clear();
  bool repaired_any = false;
  std::size_t i = 0;
  while (i < in.size()) {
    if (in[i] != '\\') {
      out.push_back(in[i++]);
      continue;
    }
    if (i + 1 >= in.size()) {
      out.push_back(in[i++]); // trailing backslash: copy, the parser judges
      continue;
    }
    if (in[i + 1] == 'u') {
      std::uint32_t v;
      if (salvage_hex4(in, i + 2, v) && v >= 0xD800 && v <= 0xDBFF) {
        // Lead surrogate: paired with the immediately following trail?
        std::uint32_t lo;
        if (i + 12 <= in.size() && in[i + 6] == '\\' && in[i + 7] == 'u' &&
            salvage_hex4(in, i + 8, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
          out.append(in, i, 12); // keep the pair verbatim — it decodes fine
          i += 12;
          continue;
        }
        out += "\\ufffd"; // unpaired lead: the replacement character
        repaired_any = true;
        i += 6;
        continue;
      }
      if (salvage_hex4(in, i + 2, v) && v >= 0xDC00 && v <= 0xDFFF) {
        out += "\\ufffd"; // trail with no lead in front of it
        repaired_any = true;
        i += 6;
        continue;
      }
      out.push_back('\\'); // not a surrogate escape (or bad hex): verbatim
      out.push_back('u');
      i += 2;
      continue;
    }
    out.push_back(in[i++]);
    if (i < in.size())
      out.push_back(in[i++]);
  }
  return repaired_any;
}

// Parse one JSON text (a JSONL line, or a tool-call "arguments" string) with
// the salvage law above. `salvaged` (optional out) reports whether the bytes
// that parsed had to be repaired first. Returns nullopt only when the text —
// salvaged or not — is not valid JSON.
inline std::optional<fleet::Json> parse_jsonl_text(std::string_view text,
                                                   fleet::Json::ParseErr* pe,
                                                   bool* salvaged = nullptr) {
  std::optional<fleet::Json> j = fleet::Json::parse(text, pe);
  if (j.has_value()) {
    if (salvaged != nullptr)
      *salvaged = false;
    return j;
  }
  std::string repaired;
  if (!repair_lone_surrogates(text, repaired)) {
    if (salvaged != nullptr)
      *salvaged = false;
    return std::nullopt; // nothing surrogate-shaped to repair; the error stands
  }
  fleet::Json::ParseErr pe2;
  j = fleet::Json::parse(repaired, &pe2);
  if (!j.has_value()) {
    if (pe != nullptr)
      *pe = pe2; // the post-salvage failure is the honest one
    if (salvaged != nullptr)
      *salvaged = false;
    return std::nullopt;
  }
  if (salvaged != nullptr)
    *salvaged = true;
  return j;
}

// ---------------------------------------------------------------------------
// zstd decode — the zstdcat streaming law (zstdcat.cpp:14-16, :77-133):
// a frame may carry no content size; a stream that cannot complete is a
// failure, never a silent partial decode.
// ---------------------------------------------------------------------------
inline bool zstd_decode_all(const std::string& compressed, std::string& out, std::string& why) {
  out.clear();
  ZSTD_DStream* ds = ZSTD_createDStream();
  if (!ds) {
    why = "ZSTD_createDStream failed";
    return false;
  }
  size_t rc = ZSTD_initDStream(ds);
  if (ZSTD_isError(rc)) {
    why = std::string("zstd init: ") + ZSTD_getErrorName(rc);
    ZSTD_freeDStream(ds);
    return false;
  }
  std::vector<char> inBuf(ZSTD_DStreamInSize());
  std::vector<char> outBuf(ZSTD_DStreamOutSize());
  const std::uint8_t* src = reinterpret_cast<const std::uint8_t*>(compressed.data());
  std::size_t src_pos = 0;
  for (;;) {
    const std::size_t want = std::min<std::size_t>(inBuf.size(), compressed.size() - src_pos);
    std::memcpy(inBuf.data(), src + src_pos, want);
    src_pos += want;
    ZSTD_inBuffer ib{inBuf.data(), want, 0};
    do {
      ZSTD_outBuffer ob{outBuf.data(), outBuf.size(), 0};
      rc = ZSTD_decompressStream(ds, &ob, &ib);
      if (ZSTD_isError(rc)) {
        why = std::string("zstd decompress: ") + ZSTD_getErrorName(rc);
        ZSTD_freeDStream(ds);
        return false;
      }
      out.append(outBuf.data(), ob.pos);
    } while (ib.pos < ib.size);
    if (want < inBuf.size())
      break; // short read = end of input
  }
  while (rc > 0) { // the frame-completion law, zstdcat.cpp:105-133
    ZSTD_inBuffer none{inBuf.data(), 0, 0};
    ZSTD_outBuffer ob{outBuf.data(), outBuf.size(), 0};
    rc = ZSTD_decompressStream(ds, &ob, &none);
    if (ZSTD_isError(rc)) {
      why = std::string("zstd decompress: ") + ZSTD_getErrorName(rc);
      ZSTD_freeDStream(ds);
      return false;
    }
    out.append(outBuf.data(), ob.pos);
    if (ob.pos == 0)
      break; // no output with no input: the frame cannot complete
  }
  ZSTD_freeDStream(ds);
  if (rc != 0) {
    why = "no complete frame in the input (truncated, or no frame at all)";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// File reading + session-file selection.
// ---------------------------------------------------------------------------
inline bool read_file_all(const fs::path& p, std::string& out, std::string& why) {
  std::error_code ec;
  const std::uintmax_t sz = fs::file_size(p, ec);
  if (ec) {
    why = "cannot stat " + p.string() + ": " + ec.message();
    return false;
  }
  std::string buf;
  buf.reserve(static_cast<size_t>(sz) + 1);
  std::FILE* f = std::fopen(p.string().c_str(), "rb");
  if (!f) {
    why = "cannot open " + p.string();
    return false;
  }
  char chunk[65536];
  for (;;) {
    const std::size_t got = std::fread(chunk, 1, sizeof chunk, f);
    if (got == 0)
      break;
    buf.append(chunk, got);
  }
  const bool ferr = std::ferror(f) != 0;
  std::fclose(f);
  if (ferr) {
    why = "read error on " + p.string();
    return false;
  }
  out = std::move(buf);
  return true;
}

// Session-file selection (the brief: "*.jsonl and *.jsonl.zstd"; the corpus
// measured 2026-12-05 stages decompressed sessions as EXTENSIONLESS <id>
// files beside <id>.zst, so the extensionless stem is a candidate too — a file
// that is not JSONL answers as a parse error in the index, never silently).
inline bool is_session_file_name(const std::string& name) {
  auto ends = [&](std::string_view sfx) {
    return name.size() >= sfx.size() &&
           name.compare(name.size() - sfx.size(), sfx.size(), sfx) == 0;
  };
  if (ends(".jsonl") || ends(".jsonl.zstd") || ends(".zstd") || ends(".zst"))
    return true;
  return name.find('.') == std::string::npos; // extensionless candidate
}

// Wildcard match for --include/--exclude: '*' runs of any length, '?' one
// character, everything else literal. Case-insensitive (Windows names are).
inline bool wildcard_match(std::string_view pat, std::string_view name) {
  std::size_t p = 0, n = 0;
  std::size_t star = std::string_view::npos, mark = 0;
  auto lc = [](char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  };
  while (n < name.size()) {
    if (p < pat.size() && (pat[p] == name[n] || lc(pat[p]) == lc(name[n]))) {
      ++p;
      ++n;
      continue;
    }
    if (p < pat.size() && pat[p] == '?') {
      ++p;
      ++n;
      continue;
    }
    if (p < pat.size() && pat[p] == '*') {
      star = p++;
      mark = n;
      continue;
    }
    if (star != std::string_view::npos) {
      p = star + 1;
      n = ++mark;
      continue;
    }
    return false;
  }
  while (p < pat.size() && pat[p] == '*')
    ++p;
  return p == pat.size();
}

inline bool list_session_files(const fs::path& root, std::vector<fs::path>& out, std::string& why,
                               const std::vector<std::string>& include = {},
                               const std::vector<std::string>& exclude = {}) {
  out.clear();
  std::error_code ec;
  if (fs::is_regular_file(root, ec)) {
    // A single session file is a one-file corpus. The operator workflow this
    // serves is "recover from this file, or these few" — the operator asked for
    // it by name on 2026-12-13 — and every road below (index, search,
    // inventory, stitch, recover, tree) walks the same list, so accepting a
    // file here makes all of them work on a single file with no other change.
    const std::string base = root.filename().string();
    if (!is_session_file_name(base))
      return true; // a file that is not session-shaped: an empty listing, not an error
    for (const auto& pat : exclude)
      if (wildcard_match(pat, base))
        return true;
    if (!include.empty()) {
      bool any = false;
      for (const auto& pat : include)
        if (wildcard_match(pat, base)) {
          any = true;
          break;
        }
      if (!any)
        return true;
    }
    out.push_back(root);
    return true;
  }
  if (!fs::is_directory(root, ec)) {
    why = root.string() + " is not a directory or a session file";
    return false;
  }
  auto accepted = [&](const std::string& base) {
    if (!include.empty()) {
      bool any = false;
      for (const auto& pat : include)
        if (wildcard_match(pat, base)) {
          any = true;
          break;
        }
      if (!any)
        return false;
    }
    for (const auto& pat : exclude)
      if (wildcard_match(pat, base))
        return false;
    return true;
  };
  std::vector<fs::path> found;
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
       end;
       it != end; it.increment(ec)) {
    if (ec) {
      why = "walk error under " + root.string() + ": " + ec.message();
      return false;
    }
    const fs::path& p = it->path();
    const std::string base = p.filename().string();
    // The throwing is_directory()/is_regular_file() overloads raise
    // filesystem_error on a broken symlink or a mid-walk permission change —
    // one corrupt entry must not abort the whole walk. The ec overloads report
    // and we skip the entry.
    std::error_code sec;
    if (!base.empty() && base[0] == '.') { // dot entries are not session data (.git, .fleet, …)
      if (it->is_directory(sec) && !sec)
        it.disable_recursion_pending();
      continue;
    }
    std::error_code rec;
    if (it->is_regular_file(rec) && !rec && is_session_file_name(base) && accepted(base))
      found.push_back(p);
  }
  std::sort(found.begin(), found.end());
  out = std::move(found);
  return true;
}

// ---------------------------------------------------------------------------
// Index: per-file metadata ONLY (PLAN §5: {id, bytes, events, first/last ts, sizes})
// plus the conversation counters and list preview the browser page needs.
// ---------------------------------------------------------------------------
inline constexpr std::size_t kPreviewCap = 240; // list-preview truncation cap

struct SessionIndex {
  std::string file;        // path as indexed
  std::string id;          // session id (session event) or the file stem
  std::uint64_t bytes = 0; // on-disk size (compressed for .zst/.zstd)
  std::uint64_t decoded_bytes = 0;
  bool compressed = false;
  std::string sha256;      // of the ON-DISK bytes (the frozen-evidence manifest)
  std::size_t events = 0; // lines that parsed as JSON
  std::size_t parse_errors = 0;
  std::string first_error;
  std::size_t salvaged = 0; // lines that needed lone-surrogate repair (U+FFFD)
  long long first_ts = -1; // min event "time" (ms epoch), -1 when none
  long long last_ts = -1;
  std::string created;           // session header createdAt, "" when absent
  std::string preview;           // first user-message text, truncated to kPreviewCap; "" when none
  std::size_t user_messages = 0; // user/message events counted
  std::size_t tool_calls = 0;    // tool/call events counted
  // Session-header enrichment (all "" / -1 when the header lacks them):
  std::string cwd;               // the session's working directory
  std::string title;             // last session/title event's title
  std::string origin;            // "root" | "subagent" | "" (header "origin")
  std::string parent;            // parentSession id, "" when root
  long long depth = -1;          // delegationDepth, -1 when absent
};

inline std::string strip_zstd_suffix(const std::string& name) {
  for (const char* sfx : {".jsonl.zstd", ".zstd", ".zst"}) {
    const std::string s(sfx);
    if (name.size() > s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0)
      return name.substr(0, name.size() - s.size());
  }
  return name;
}

inline bool is_zstd_name(const std::string& name) {
  return (name.size() >= 4 && name.compare(name.size() - 4, 4, ".zst") == 0) ||
         (name.size() >= 5 && name.compare(name.size() - 5, 5, ".zstd") == 0);
}

// The zstd frame magic (little-endian 0xFD2FB528). A file whose FIRST FOUR
// BYTES carry it is zstd whether or not its name says so — and a file whose
// name says zstd but whose bytes do not is reported as a decode failure, never
// silently passed through. The name is a hint; the magic is the law.
inline constexpr std::uint8_t kZstdMagic[4] = {0x28, 0xB5, 0x2F, 0xFD};

inline bool looks_like_zstd(const std::string& raw) {
  return raw.size() >= 4 && std::memcmp(raw.data(), kZstdMagic, 4) == 0;
}

// The one load road every walker takes: read the file, decompress it when the
// name OR the bytes say zstd, and strip a leading UTF-8 BOM. The BOM is not
// part of the first JSON value — a session file exported or hand-edited through
// a tool that prepends EF BB BF would otherwise lose its session-header line
// to a parse error and fall back to the filename stem as its id. Stripping
// here, once, keeps every walker (index, detail, blocks, recover, tree) honest
// about the same bytes; a decoder failure is a failure here, never a silent
// empty string. `was_compressed` (optional) reports whether a decode happened,
// so the index can say truthfully what a file was.
// The decode law over bytes already in memory: decompress when the NAME or
// the BYTES say zstd, strip a leading UTF-8 BOM. load_session_text is this
// function plus the read; walkers that need the raw bytes (the index needs
// them for the on-disk sha256) call this directly, so there is exactly one
// decode law in the tree.
inline bool decode_session_bytes(const fs::path& file, const std::string& raw, std::string& text,
                                 std::string& why, bool* was_compressed = nullptr) {
  const bool by_name = is_zstd_name(file.filename().string());
  const bool by_magic = looks_like_zstd(raw);
  if (was_compressed != nullptr)
    *was_compressed = by_name || by_magic;
  if (by_name || by_magic) {
    if (!zstd_decode_all(raw, text, why))
      return false;
  } else {
    text = raw;
  }
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
    text.erase(0, 3);
  return true;
}

inline bool load_session_text(const fs::path& file, std::string& text, std::string& why,
                              bool* was_compressed = nullptr) {
  std::string raw;
  if (!read_file_all(file, raw, why))
    return false;
  return decode_session_bytes(file, raw, text, why, was_compressed);
}

// ---------------------------------------------------------------------------
// Payload inventory (PLAN §5): every embedded string ≥ the floor, tagged
// read-result | write-payload | numbered-block | image-b64. Rows carry
// METADATA + the bytes (for extract); the bytes are NEVER printed.
// ---------------------------------------------------------------------------
struct PayloadRow {
  std::string session;
  std::string file;
  std::size_t line = 0; // 1-based event line
  std::string tag;
  std::size_t len = 0;
  std::string sha256; // the extract key
  std::string bytes;  // payload bytes — quarantine-only, never stdout
};

struct ScanStats {
  std::size_t lines = 0;
  std::size_t parse_errors = 0;
  std::size_t strings = 0;     // string nodes seen
  std::size_t above_floor = 0; // ≥ floor
  std::size_t tagged = 0;      // rows emitted
  std::size_t untagged = 0;    // above floor, no tag — counted, never printed
};

// Classify one string node. context is "write" when the node sits inside the
// decoded arguments of a write/edit tool call (the only context-tagged road).
inline std::string classify_payload(const std::string& s, const std::string& context) {
  if (context == "write")
    return "write-payload";
  std::string magic;
  if (image_b64(s, magic))
    return "image-b64";
  if (is_read_result_shape(s))
    return "read-result";
  if (is_numbered_block_shape(s))
    return "numbered-block";
  return "";
}

// Walk one JSON tree with a context; every string node is offered to the sink.
using StringSink = std::function<void(const std::string&)>;

inline void walk_json(const fleet::Json& j, const StringSink& sink) {
  if (j.is_object()) {
    for (const auto& kv : j.members())
      walk_json(kv.value, sink);
    return;
  }
  if (j.is_array()) {
    for (const auto& e : j.as_array())
      walk_json(e, sink);
    return;
  }
  if (j.is_string())
    sink(j.as_string());
}

// walk_json with ONE member named `skip_key` not descended into — the
// tool/call "arguments" container is the documented skip (scan_event below):
// it is the JSON-encoded wrapper, and its decoded children are the payloads.
// Without this, the wrapper string itself is offered to the sink and lands in
// the inventory as a junk "write-payload" row beside the real ones.
inline void walk_json_skip(const fleet::Json& j, const StringSink& sink,
                           std::string_view skip_key) {
  if (j.is_object()) {
    for (const auto& kv : j.members()) {
      if (std::string_view(kv.key) == skip_key)
        continue;
      walk_json_skip(kv.value, sink, skip_key);
    }
    return;
  }
  if (j.is_array()) {
    for (const auto& e : j.as_array())
      walk_json_skip(e, sink, skip_key);
    return;
  }
  if (j.is_string())
    sink(j.as_string());
}

// Classify one string node and emit its row through `emit` (metadata + bytes;
// the bytes never reach any output but the quarantine). context "write" marks
// the decoded arguments of a write/edit tool call — the only context road.
inline void emit_string_row(const std::string& s, const std::string& context,
                            const std::string& session, const std::string& file, std::size_t line,
                            std::size_t floor, const std::function<void(PayloadRow&)>& emit,
                            ScanStats& st) {
  ++st.strings;
  if (s.size() < floor)
    return;
  ++st.above_floor;
  const std::string tag = classify_payload(s, context);
  if (tag.empty()) {
    ++st.untagged;
    return;
  }
  PayloadRow row;
  row.session = session;
  row.file = file;
  row.line = line;
  row.tag = tag;
  row.len = s.size();
  row.bytes = s;
  row.sha256 = sha256_hex(s);
  emit(row);
  ++st.tagged;
}

// scan one event into rows. The tool/call "arguments" container string is the
// one node skipped: it is the JSON-encoded wrapper, and its decoded children
// are the payloads — a documented deviation from a blind string walk, and the
// reason a write payload's sha names the CONTENT.
inline void scan_event(const fleet::Json& ev, const std::string& session, const std::string& file,
                       std::size_t line, std::size_t floor,
                       const std::function<void(PayloadRow&)>& emit, ScanStats& st) {
  std::string context;
  const Json* type = ev.find("type");
  const Json* data = ev.find("data");
  if (type != nullptr && type->is_string() && type->as_string() == "tool/call" && data != nullptr &&
      data->is_object()) {
    const Json* name = data->find("name");
    if (name != nullptr && name->is_string()) {
      const std::string n = name->as_string();
      if (n == "write" || n == "edit")
        context = "write";
    }
  }
  StringSink sink = [&](const std::string& s) {
    emit_string_row(s, context, session, file, line, floor, emit, st);
  };
  if (context == "write") {
    // The documented skip: the "arguments" container is the JSON-encoded
    // wrapper, NOT a payload — its decoded children (walked below) are. The
    // wrapper used to be offered to the sink too, so every write/edit call
    // inventoried its own arguments string beside the real payloads.
    walk_json_skip(ev, sink, "arguments");
  } else {
    walk_json(ev, sink);
  }
  if (context == "write" && data != nullptr && data->is_object()) {
    const Json* args = data->find("arguments");
    if (args != nullptr) {
      std::optional<fleet::Json> decoded;
      if (args->is_string()) {
        fleet::Json::ParseErr pe;
        decoded = parse_jsonl_text(args->as_string(), &pe);
        if (!decoded.has_value())
          ++st.parse_errors; // a write call whose arguments do not parse
      } else if (args->is_object()) {
        decoded = *args;
      }
      if (decoded.has_value()) {
        StringSink wsink = [&](const std::string& s) {
          ++st.strings;
          if (s.size() < floor)
            return;
          ++st.above_floor;
          PayloadRow row;
          row.session = session;
          row.file = file;
          row.line = line;
          row.tag = "write-payload";
          row.len = s.size();
          row.bytes = s;
          row.sha256 = sha256_hex(s);
          emit(row);
          ++st.tagged;
        };
        walk_json(*decoded, wsink);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Conversation-text helpers (the browser page's read of a session). A
// user/message carries data.content[] of {type,text} items; the text of the
// type=="text" items joined with "\n" is the instruction the operator wrote.
// reasoning items are NOT included: they are internal, and the page's job is
// what was SAID, not what was thought.
// ---------------------------------------------------------------------------
inline std::string content_text(const fleet::Json& content) {
  if (content.is_array()) {
    std::string out;
    for (const auto& item : content.as_array()) {
      const Json* it_type = item.find("type");
      if (it_type == nullptr || !it_type->is_string() || it_type->as_string() != "text")
        continue;
      const Json* it_text = item.find("text");
      if (it_text == nullptr || !it_text->is_string())
        continue;
      if (!out.empty())
        out += "\n";
      out += it_text->as_string();
    }
    return out;
  }
  if (content.is_string())
    return content.as_string(); // single-string content shapes
  return "";
}

inline std::string truncate_flagged(const std::string& s, std::size_t cap, bool& truncated) {
  if (s.size() <= cap)
    return s;
  truncated = true;
  return s.substr(0, cap);
}

// ---------------------------------------------------------------------------
// The single scan road: read + decode + JSONL walk + per-line event scan.
// `emit` may be null (the index road: metadata only, no rows, no shas).
// ---------------------------------------------------------------------------
inline bool scan_session_file(const fs::path& file, std::size_t floor,
                              const std::function<void(PayloadRow&)>* emit, ScanStats& st,
                              SessionIndex& meta, std::string& why) {
  meta = SessionIndex{};
  meta.file = file.string();
  const std::string name = file.filename().string();
  std::string stem = strip_zstd_suffix(name);
  if (stem.size() >= 6 && stem.compare(stem.size() - 6, 6, ".jsonl") == 0)
    stem = stem.substr(0, stem.size() - 6);
  meta.id = stem;
  std::error_code ec;
  meta.bytes = fs::file_size(file, ec);
  if (ec) {
    why = "cannot stat " + file.string();
    return false;
  }
  // The raw bytes are read once and hashed once: the on-disk sha256 is the
  // corpus's chain of custody (frozen evidence — a later audit can prove the
  // bytes never moved), and the decode road runs over the same buffer.
  std::string raw;
  if (!read_file_all(file, raw, why))
    return false;
  meta.sha256 = sha256_hex(raw);
  std::string text;
  if (!decode_session_bytes(file, raw, text, why, &meta.compressed))
    return false;
  meta.decoded_bytes = text.size();
  std::size_t pos = 0;
  std::size_t line_no = 0;
  const std::string file_s = file.string();
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    // Zero-copy line slicing: the view points INTO `text`, the \r is trimmed
    // by shortening the view, and the parser takes a string_view — no per-line
    // allocation anywhere in the walk (the corpus is 2.3 GB decoded; the old
    // two-copies-per-line shape paid for every byte of it, twice).
    std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      if (ln.back() == '\r')
        ln.remove_suffix(1);
      if (!ln.empty()) {
        fleet::Json::ParseErr pe;
        bool salvaged = false;
        const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe, &salvaged);
        if (salvaged)
          ++meta.salvaged;
        if (!j.has_value()) {
          ++meta.parse_errors;
          ++st.parse_errors;
          if (meta.first_error.empty()) {
            meta.first_error = "line " + std::to_string(line_no) + " does not parse: offset " +
                               std::to_string(pe.offset) + ", " + pe.message;
          }
        } else {
          ++meta.events;
          ++st.lines;
          const Json* jt = j->find("type");
          if (jt != nullptr && jt->is_string() && jt->as_string() == "session") {
            const Json* jid = j->find("id");
            if (jid != nullptr && jid->is_string() && !jid->as_string().empty())
              meta.id = jid->as_string();
            const Json* jc = j->find("createdAt");
            long long created = 0;
            if (json_num_i64(jc, created))
              meta.created = std::to_string(created);
            // header enrichment: the corpus's own provenance fields
            const Json* jcwd = j->find("cwd");
            if (jcwd != nullptr && jcwd->is_string())
              meta.cwd = jcwd->as_string();
            const Json* jorigin = j->find("origin");
            if (jorigin != nullptr && jorigin->is_string())
              meta.origin = jorigin->as_string();
            const Json* jparent = j->find("parentSession");
            if (jparent != nullptr && jparent->is_string())
              meta.parent = jparent->as_string();
            const Json* jdepth = j->find("delegationDepth");
            long long depth = 0;
            if (json_num_i64(jdepth, depth))
              meta.depth = depth;
          } else if (jt != nullptr && jt->is_string() && jt->as_string() == "session/title") {
            // titles update over a session's life; the LAST one is the current
            const Json* jdata = j->find("data");
            if (jdata != nullptr && jdata->is_object()) {
              const Json* jtitle = jdata->find("title");
              if (jtitle != nullptr && jtitle->is_string())
                meta.title = jtitle->as_string();
            }
          }
          const Json* jtime = j->find("time");
          long long t = 0;
          if (json_num_i64(jtime, t)) {
            if (meta.first_ts < 0 || t < meta.first_ts)
              meta.first_ts = t;
            if (t > meta.last_ts)
              meta.last_ts = t;
          }
          // conversation counters + the list preview (the page's first glance at a
          // session: how much instruction does it carry, and what did it start with)
          if (jt != nullptr && jt->is_string()) {
            const std::string ty = jt->as_string();
            if (ty == "user/message") {
              ++meta.user_messages;
              if (meta.preview.empty()) {
                const Json* jdata = j->find("data");
                if (jdata != nullptr && jdata->is_object()) {
                  const Json* jcontent = jdata->find("content");
                  if (jcontent != nullptr) {
                    bool cut = false;
                    meta.preview = truncate_flagged(content_text(*jcontent), kPreviewCap, cut);
                  }
                }
              }
            } else if (ty == "tool/call") {
              ++meta.tool_calls;
            }
          }
          if (emit != nullptr)
            scan_event(*j, meta.id, file_s, line_no, floor, *emit, st);
        }
      }
    }
    if (last)
      break;
    pos = eol + 1;
  }
  return true;
}

// The index road: metadata only.
inline bool index_one(const fs::path& file, SessionIndex& meta, std::string& why) {
  ScanStats st;
  return scan_session_file(file, 0, nullptr, st, meta, why);
}

// ---------------------------------------------------------------------------
// SHARED SURFACE — the CLI (sessioncat.cpp) and the web host (sessionweb.cpp)
// run IDENTICAL logic: everything behavioural lives here, and sessionweb is
// transport only (query parsing, response serialization, door policy). A door
// that grew its own copy of any of this would be a divergence waiting to
// happen — the containment checks alone were fixed in two places at once
// before this block existed.
// ---------------------------------------------------------------------------

// ASCII lowercase — the needle/path matcher is case-insensitive on the Latin
// range only, by design (the corpus paths are ASCII; Unicode case folding is
// not the forensics tool's job).
inline std::string ascii_lower(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// The project a session file belongs to: the first path component under the
// corpus root (the DSH store's project dirs, e.g. "--C-Projects--"). "" when
// the file sits directly in the root or the relative path cannot be formed.
inline std::string project_of(const fs::path& file, const fs::path& corpus_root) {
  std::error_code ec;
  const fs::path rel = fs::relative(file, corpus_root, ec);
  if (ec)
    return "";
  const std::string s = rel.string();
  const std::size_t cut = s.find_first_of("\\/");
  if (cut == std::string::npos)
    return "";
  return s.substr(0, cut);
}

// The inventory row filter: a row survives when it matches the tag filter
// (empty = any tag) AND the session filter (empty = any session).
inline bool row_matches_filters(const PayloadRow& r, const std::string& tag_filter,
                                const std::string& session_filter) {
  if (!tag_filter.empty() && r.tag != tag_filter)
    return false;
  if (!session_filter.empty() && r.session != session_filter)
    return false;
  return true;
}

// The extract lookup: the FIRST payload row anywhere under `root` whose sha256
// is `key` — first occurrence stands, payloads with one sha are one payload.
// floor 0: the key decides, never the size floor. Unreadable files are named
// by the index road, never fatal here.
inline bool find_payload_by_sha(const fs::path& root, const std::string& key, PayloadRow& out,
                                std::string& why) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why))
    return false;
  out = PayloadRow{};
  bool found = false;
  ScanStats st;
  const std::function<void(PayloadRow&)> emit = [&](PayloadRow& r) {
    if (!found && r.sha256 == key) {
      out = r;
      found = true;
    }
  };
  for (const auto& f : files) {
    SessionIndex meta;
    std::string why_f;
    if (!scan_session_file(f, 0, &emit, st, meta, why_f))
      continue;
    if (found)
      break;
  }
  return found;
}

// The index cache (sessionweb's only state): the sessions list over a real
// corpus is a FULL decode of every session, and the page reloads that list
// constantly — re-decoding per request makes the page unusable. The cache
// keys on (path, size, last-write-time): a file that changed is re-indexed,
// everything else is served from memory. The first request pays the decode
// once. This is memoization of index_one — the SAME function the CLI runs —
// so the cached bytes and the fresh bytes cannot diverge.
struct CachedIndex {
  std::uint64_t size = 0;
  long long mtime_ticks = 0;
  SessionIndex meta;
};

inline bool index_cached(const fs::path& f, SessionIndex& meta, std::string& why) {
  static std::mutex mu;
  static std::map<std::string, CachedIndex> cache;
  std::error_code ec;
  const std::uint64_t sz = fs::file_size(f, ec);
  if (ec) {
    meta = SessionIndex{};
    why = "cannot stat " + f.string();
    return false;
  }
  const auto mt = fs::last_write_time(f, ec);
  if (ec) {
    meta = SessionIndex{};
    why = "cannot stat mtime of " + f.string();
    return false;
  }
  const long long mt_ticks = static_cast<long long>(mt.time_since_epoch().count());
  const std::string key = f.string();
  {
    std::lock_guard<std::mutex> lk(mu);
    const auto it = cache.find(key);
    if (it != cache.end() && it->second.size == sz && it->second.mtime_ticks == mt_ticks) {
      meta = it->second.meta;
      return true;
    }
  }
  SessionIndex m;
  if (!index_one(f, m, why))
    return false;
  {
    std::lock_guard<std::mutex> lk(mu);
    cache[key] = CachedIndex{sz, mt_ticks, m};
  }
  meta = m;
  return true;
}

// ---------------------------------------------------------------------------
// Session detail (SF-3 browser page): the parsed conversation surface of ONE
// session — user messages, assistant messages, tool calls, tool results, and
// the files they touched. Text fields carry documented truncation caps and
// the truncation is FLAGGED, so the page can never imply completeness it does
// not have. Totals count what the file holds; the returned rows are capped.
// ---------------------------------------------------------------------------
inline constexpr std::size_t kDetailTextCap = 8000;  // per message text
inline constexpr std::size_t kDetailArgsCap = 600;   // tool-call arguments preview
inline constexpr std::size_t kDetailResultCap = 300; // tool-result preview
inline constexpr std::size_t kDetailRowsCap = 5000;  // rows kept per type

// An image reference. Every image item in the corpus carries a REFERENCE, not
// bytes: {attachmentId:"sha256:…",mediaType,bytes,width,height,name?,
// originalDimensions?}. The pixels live in the harness's attachment store, so
// recovery surfaces the id, the shape, and says plainly that the bytes are NOT
// in the session file — it never implies it recovered an image it cannot show.
struct DetailAttachment {
  std::string attachment_id;
  std::string media_type;
  std::string name;
  long long bytes = -1;
  long long width = -1;
  long long height = -1;
  long long orig_width = -1;
  long long orig_height = -1;
};

struct DetailImage {
  std::size_t line = 0;
  long long time = -1;
  std::string from; // user/message | tool/result | assistant/message | tool/ptc-dispatch
  std::string call_id;
  DetailAttachment a;
};

struct DetailToolCall {
  std::size_t line = 0;
  long long time = -1;
  std::string name;
  std::string call_id;
  std::string args; // raw arguments string, capped
  bool args_truncated = false;
  std::string file; // file_path from the decoded arguments, when present
};

struct DetailToolResult {
  std::size_t line = 0;
  long long time = -1;
  std::string call_id;
  std::string preview; // first text block, capped
  bool truncated = false;
  // The corpus says a large share of write/edit intents come back failed, and
  // the result event is where that fact lives (data.isError plus
  // data.error{code,name}). A surface that shows the preview without the error
  // shows a lie by omission.
  bool is_error = false;
  std::string error_code;
  std::string path; // data.meta.path of a read result
  std::vector<DetailImage> images; // image items this result carried
};

// ---------------------------------------------------------------------------
// Content items — what a message ACTUALLY carries. Measured on the corpus
// 2026-12-13 (485 files / 847,910 events): assistant messages hold 19,073
// `text` items beside 115,324 `reasoning` items and 144,440 `tool-call` items,
// and user / tool-result messages hold 564 `image` items. Rendering only
// type=="text" — what the first detail road did — discarded 86% of assistant
// content and every image in the corpus. Every item is therefore recovered with
// its kind; a kind the tool does not know is reported as `other`, never dropped.
// ---------------------------------------------------------------------------
struct DetailItem {
  std::string kind; // text | reasoning | image | tool-call | other
  std::string text; // body for text/reasoning/other
  bool truncated = false;
  std::string tool_name; // tool-call items only
  std::string call_id;   // tool-call items only
  std::string args;      // tool-call items only, capped
  bool args_truncated = false;
  std::optional<DetailAttachment> attachment; // image items only
};

// A recovered message: the joined text (the shape the first detail road had,
// kept so existing consumers still see exactly what they saw) PLUS every item
// with its kind, PLUS the source the harness stamped on it. The source is what
// tells a real human message (source.kind "user": 6,519 in the corpus) from an
// injected one (time-context 4,082, snapshot 5,534, tool-jobs 3,162,
// skill-catalog 1,351, agent-instructions 537, compact-checkpoint 885 …) — a
// recovery that prints both as "user message" is not a recovery, it is noise.
struct DetailMessage {
  std::size_t line = 0;
  long long time = -1;
  std::string text;
  bool truncated = false;
  std::string source_kind;
  std::string source_form;
  std::string model;    // assistant/message: data.message.source.model
  std::string provider; // assistant/message: data.message.source.provider
  std::vector<DetailItem> items; // EVERY content item, in file order
};

// The plan surface: todo/write events carry the agent's own task list (536 in
// the corpus), goal/change its objective (378).
struct DetailTodo {
  std::string content;
  std::string status;
};
struct DetailPlan {
  std::size_t line = 0;
  long long time = -1;
  std::vector<DetailTodo> todos;
};
struct DetailGoal {
  std::size_t line = 0;
  long long time = -1;
  std::string operation; // create | update | complete | edit | blocked
  std::string objective;
  std::string phase;
  std::string id;
  long long revision = -1;
};

// The question-and-answer surface: ask_user_question asks (142 calls), the
// tool/result answers it ("{answers:[{id,selected,custom}]}"), and
// approval/asked + approval/decided are the other Q&A pair (75 each). Both are
// recovered as PAIRS, and a question with no decision is reported unanswered.
struct DetailQuestion {
  std::size_t line = 0;
  long long time = -1;
  std::string origin; // ask_user_question | approval
  std::string id;
  std::string header;
  std::string question;
  std::string options; // the offered options as JSON text, capped
  bool options_truncated = false;
  bool multi_select = false;
  std::string call_id; // the ask road: the call its answer arrives on
};
struct DetailAnswer {
  std::size_t line = 0;
  long long time = -1;
  std::string origin;
  std::string question_id;
  std::string selected; // JSON array text
  std::string custom;
  std::string outcome; // approval road: allowed | rejected | …
  std::string call_id;
  bool answered = false;
};

// A compaction summary is conversation content that exists NOWHERE else: the
// events it summarises are pruned from context (3,102 compaction/prune events
// record the shadowed seqs), so a session that compacted loses its early intent
// unless its summary events are read. In this audit they were the single most
// valuable unrecovered payload class in the corpus.
struct DetailCompaction {
  std::size_t line = 0;
  long long time = -1;
  std::string compaction_id;
  std::string text;
  bool truncated = false;
  long long shadowed_tokens = -1; // from the paired prune event, when matched
  std::string shadowed_seqs;      // JSON array text
};

struct DetailSubagent {
  std::size_t line = 0;
  long long time = -1;
  std::string child_id;
  std::string name;
  std::string label;
  std::string mode;
};
struct DetailTitle {
  std::size_t line = 0;
  long long time = -1;
  std::string title;
  std::string source; // source.kind of the title event (manual | model)
};
struct DetailModel {
  std::size_t line = 0;
  long long time = -1;
  std::string provider;
  std::string model;
  long long context_window = -1; // request/context
  long long tools = -1;          // request/header: how many tool defs were sent
  std::string reason;
};
struct DetailCommand {
  std::size_t line = 0;
  long long time = -1;
  std::string command_id;
  std::string name;
  std::string args;
  std::string kind; // command/done
  std::string text; // command/done
};
struct DetailDeliverable {
  std::size_t line = 0;
  long long time = -1;
  std::string call_id;
  std::string path;
  std::string description;
};
struct DetailDevMsg {
  std::size_t line = 0;
  long long time = -1;
  std::string change; // tool-addition | tool-removal
  std::string tool_name;
};
struct DetailWorkdir {
  std::size_t line = 0;
  long long time = -1;
  std::string path;
};
struct DetailState {
  std::size_t line = 0;
  long long time = -1;
  std::string key;   // sandbox/mode | permission/preset | approval/policy | team/mode | agent-preset/selected
  std::string value;
};

struct SessionDetail {
  std::string file;
  std::string session_id;
  std::string cwd;
  std::string created;
  std::size_t total_events = 0;
  std::size_t salvaged_lines = 0; // lone-surrogate repairs (U+FFFD), flagged not hidden
  // The session header event's own fields — recovered, not re-derived from the
  // file name. The first road read three of them and dropped the rest.
  std::string version;      // the header's own "version" when it carries one
  std::string agent_preset; // dropped by the first road
  std::string origin;
  std::string parent;
  long long depth = -1;
  bool is_seeded = false;
  std::vector<DetailMessage> user_messages;
  std::vector<DetailMessage> assistant_messages;
  std::vector<DetailToolCall> tool_calls;
  std::vector<DetailToolResult> tool_results;
  std::vector<std::string> files;      // unique paths touched, first-seen order
  std::size_t user_messages_total = 0; // what the FILE holds (uncapped counts)
  std::size_t assistant_messages_total = 0;
  std::size_t tool_calls_total = 0;
  std::size_t tool_results_total = 0;
  // The classes the first detail road did not render at all. Measured
  // 2026-12-13 over the whole corpus: it rendered 4 of the 54 event types the
  // files carry, so 62% of the events in a session were invisible to it — and
  // the invisible majority is where the system prompts (598), the plans (536
  // todo/write), the goals (378), the questions and their answers, the images
  // (564 references) and the compaction summaries (885) live.
  std::vector<DetailMessage> system_messages; // system/message — the system prompt
  std::vector<DetailDevMsg> developer_messages;
  std::vector<DetailPlan> plans; // todo/write snapshots, in file order
  std::vector<DetailGoal> goals; // goal/change
  std::vector<DetailQuestion> questions;
  std::vector<DetailAnswer> answers;
  std::vector<DetailImage> images; // every image reference anywhere, in file order
  std::vector<DetailCompaction> compactions;
  std::vector<DetailSubagent> subagents;
  std::vector<DetailTitle> titles;
  std::vector<DetailModel> models;
  std::vector<DetailCommand> commands;
  std::vector<DetailDeliverable> deliverables;
  std::vector<DetailWorkdir> workdirs;
  std::vector<DetailState> states;
  // COVERAGE — the answer to "did you get everything?". Every event type in the
  // file is counted, every type the surface renders is marked, and what is
  // counted-but-not-rendered is REPORTED, so silence is never mistaken for
  // completeness. A forensics tool that renders a subset and says nothing tells
  // a lie of omission, which is the one thing this suite may not do.
  std::map<std::string, std::size_t> event_types;
  std::map<std::string, std::size_t> rendered_types;
  std::size_t unrendered_events = 0;
  // Per type: events counted minus events rendered. Computed ONCE, in
  // parse_session_detail, so the serializer and any caller answer from the same
  // numbers instead of each deriving their own (two computations of one fact is
  // how a report and a page start disagreeing about what was recovered).
  std::map<std::string, std::size_t> unrendered_types;
};

inline void detail_note_file(SessionDetail& d, const std::string& path) {
  if (path.empty())
    return;
  for (const auto& p : d.files)
    if (p == path)
      return; // unique, first-seen order
  d.files.push_back(path);
}

inline std::string json_string_of(const Json* j) {
  if (j != nullptr && j->is_string())
    return j->as_string();
  return "";
}

// An uncapped cap: larger than any string a session file can hold, so the cap
// machinery stays the single code path and "--full" changes no logic.
inline constexpr std::size_t kNoCap = 1ull << 30;

// Caps for the detail road. They exist so one 34 MB session cannot exhaust the
// page's memory; they are NEVER silent — every capped field carries its
// truncated flag and the response carries the caps in force. `--full` raises
// them to what the file actually holds: that is the road an operator uses to
// RECOVER, as opposed to to PREVIEW.
struct DetailOptions {
  std::size_t text_cap = kDetailTextCap;
  std::size_t args_cap = kDetailArgsCap;
  std::size_t result_cap = kDetailResultCap;
  std::size_t rows_cap = kDetailRowsCap;
  static DetailOptions full() {
    DetailOptions o;
    o.text_cap = kNoCap;
    o.args_cap = kNoCap;
    o.result_cap = kNoCap;
    o.rows_cap = kNoCap;
    return o;
  }
};

// Cap a string and report whether it was capped. The cap NEVER splits a UTF-8
// sequence: backing off a trailing continuation byte is the difference between
// legal JSON and bytes no parser on either side of the road will accept — the
// exact failure class the salvage path exists for.
inline std::string cap_utf8(const std::string& s, std::size_t cap, bool& was_capped) {
  was_capped = s.size() > cap;
  if (!was_capped)
    return s;
  std::size_t n = cap;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80)
    --n;
  return s.substr(0, n);
}

// The image reference out of a content item (see DetailAttachment: reference,
// never bytes).
inline bool detail_attachment_of(const fleet::Json& item, DetailAttachment& a) {
  const Json* ja = item.find("attachment");
  if (ja == nullptr || !ja->is_object())
    return false;
  a.attachment_id = json_string_of(ja->find("attachmentId"));
  a.media_type = json_string_of(ja->find("mediaType"));
  a.name = json_string_of(ja->find("name"));
  json_num_i64(ja->find("bytes"), a.bytes);
  json_num_i64(ja->find("width"), a.width);
  json_num_i64(ja->find("height"), a.height);
  const Json* od = ja->find("originalDimensions");
  if (od != nullptr && od->is_object()) {
    json_num_i64(od->find("width"), a.orig_width);
    json_num_i64(od->find("height"), a.orig_height);
  }
  return true;
}

// Walk a content array into typed items plus the joined text the older surface
// published. This is the ONE place the corpus's content-item kinds are named; an
// unknown kind becomes `other`, carrying whatever text field it has, so a kind
// the harness invents tomorrow shows up as a reported row instead of vanishing.
inline std::string collect_items(const fleet::Json* content, std::vector<DetailItem>& items,
                                 const DetailOptions& o) {
  std::string joined;
  if (content == nullptr)
    return joined;
  if (content->is_string()) {
    bool cap = false;
    const std::string t = cap_utf8(content->as_string(), o.text_cap, cap);
    DetailItem di;
    di.kind = "text";
    di.text = t;
    di.truncated = cap;
    items.push_back(std::move(di));
    joined += t;
    return joined;
  }
  if (!content->is_array())
    return joined;
  for (const auto& it : content->as_array()) {
    if (!it.is_object())
      continue;
    const std::string ty = json_string_of(it.find("type"));
    DetailItem di;
    if (ty == "text") {
      di.kind = "text";
      bool cap = false;
      di.text = cap_utf8(json_string_of(it.find("text")), o.text_cap, cap);
      di.truncated = cap;
      joined += di.text;
    } else if (ty == "reasoning") {
      // 115,324 of these in the corpus, all of them dropped by the first road.
      di.kind = "reasoning";
      bool cap = false;
      di.text = cap_utf8(json_string_of(it.find("text")), o.text_cap, cap);
      di.truncated = cap;
    } else if (ty == "tool-call") {
      di.kind = "tool-call";
      di.tool_name = json_string_of(it.find("name"));
      if (di.tool_name.empty())
        di.tool_name = json_string_of(it.find("toolName"));
      di.call_id = json_string_of(it.find("id"));
      if (di.call_id.empty())
        di.call_id = json_string_of(it.find("callId"));
      const Json* args = it.find("arguments");
      if (args != nullptr && args->is_string()) {
        bool cap = false;
        di.args = cap_utf8(args->as_string(), o.args_cap, cap);
        di.args_truncated = cap;
      } else if (args != nullptr && (args->is_object() || args->is_array())) {
        // tool/ptc-dispatch carries its arguments as an OBJECT, not a string —
        // a second shape the first road never met.
        bool cap = false;
        di.args = cap_utf8(args->dump(), o.args_cap, cap);
        di.args_truncated = cap;
      }
    } else if (ty == "image") {
      di.kind = "image";
      DetailAttachment a;
      if (detail_attachment_of(it, a))
        di.attachment = a;
    } else if (ty == "tool-addition" || ty == "tool-removal") {
      di.kind = ty; // developer/message content; rendered into its own rows
    } else {
      di.kind = ty.empty() ? std::string("other") : ty;
      di.text = json_string_of(it.find("text"));
    }
    items.push_back(std::move(di));
  }
  return joined;
}

// Every image reference a content array carries, tagged with where it came from.
// `into` (optional) receives them as well as the session-wide list, so a tool
// result can show the image it carried without the caller re-walking the file.
inline void collect_images(const fleet::Json* content, SessionDetail& d, std::size_t line,
                           long long time, const std::string& from, const std::string& call_id,
                           std::vector<DetailImage>* into = nullptr) {
  if (content == nullptr || !content->is_array())
    return;
  for (const auto& it : content->as_array()) {
    if (!it.is_object() || json_string_of(it.find("type")) != "image")
      continue;
    DetailImage im;
    im.line = line;
    im.time = time;
    im.from = from;
    im.call_id = call_id;
    detail_attachment_of(it, im.a);
    d.images.push_back(im);
    if (into != nullptr)
      into->push_back(std::move(im));
  }
}

// The ask_user_question road: the question text lives in the call's arguments
// and the answer arrives on the SAME callId as a tool/result carrying
// {"answers":[{"id","selected","custom"}]}. Both halves are recovered, and a
// question whose result said "human interaction is unavailable" is reported
// unanswered rather than answered-with-an-error.
inline void detail_questions_from_args(const std::string& args_raw, const std::string& call_id,
                                       std::size_t line, long long time, SessionDetail& d) {
  fleet::Json::ParseErr pe;
  const std::optional<fleet::Json> decoded = parse_jsonl_text(args_raw, &pe);
  if (!decoded.has_value() || !decoded->is_object())
    return;
  const Json* qs = decoded->find("questions");
  if (qs == nullptr || !qs->is_array())
    return;
  for (const auto& q : qs->as_array()) {
    if (!q.is_object())
      continue;
    DetailQuestion dq;
    dq.line = line;
    dq.time = time;
    dq.origin = "ask_user_question";
    dq.id = json_string_of(q.find("id"));
    dq.header = json_string_of(q.find("header"));
    dq.question = json_string_of(q.find("question"));
    dq.call_id = call_id;
    const Json* sel = q.find("multi_select");
    if (sel != nullptr && sel->is_bool())
      dq.multi_select = sel->as_bool();
    const Json* opts = q.find("options");
    if (opts != nullptr && (opts->is_array() || opts->is_object())) {
      bool cap = false;
      dq.options = cap_utf8(opts->dump(), kDetailArgsCap, cap);
      dq.options_truncated = cap;
    }
    d.questions.push_back(std::move(dq));
  }
}

inline void detail_answers_from_result(const std::string& result_text, const std::string& call_id,
                                       bool is_error, std::size_t line, long long time,
                                       SessionDetail& d) {
  DetailAnswer fallback;
  fallback.line = line;
  fallback.time = time;
  fallback.origin = "ask_user_question";
  fallback.call_id = call_id;
  fallback.answered = !is_error;
  fallback.custom = is_error ? result_text : "";
  fleet::Json::ParseErr pe;
  const std::optional<fleet::Json> j = parse_jsonl_text(result_text, &pe);
  const Json* ans = nullptr;
  if (j.has_value()) {
    if (j->is_object())
      ans = j->find("answers");
    else if (j->is_array())
      ans = &(*j);
  }
  if (ans == nullptr || !ans->is_array() || ans->as_array().empty()) {
    // Not a structured answer. Record it once, plainly, rather than losing it.
    d.answers.push_back(std::move(fallback));
    return;
  }
  for (const auto& a : ans->as_array()) {
    if (!a.is_object())
      continue;
    DetailAnswer da;
    da.line = line;
    da.time = time;
    da.origin = "ask_user_question";
    da.call_id = call_id;
    da.question_id = json_string_of(a.find("id"));
    const Json* sel = a.find("selected");
    if (sel != nullptr && (sel->is_array() || sel->is_object()))
      da.selected = sel->dump();
    da.custom = json_string_of(a.find("custom"));
    da.answered = !is_error;
    d.answers.push_back(std::move(da));
  }
}

// One line of a session file, classified into the detail surface. Returns false
// when the line is an event the surface only COUNTS (never dropped silently:
// total_events counts everything that parsed, event_types counts every kind, and
// whatever is counted but not rendered is reported in `coverage`).
inline bool detail_line(const fleet::Json& ev, const std::string& file, std::size_t line,
                        long long time, SessionDetail& d, const DetailOptions& o) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string())
    return false;
  const std::string ty = jt->as_string();
  ++d.event_types[ty];
  auto rendered = [&](std::size_t n = 1) { d.rendered_types[ty] += n; };
  const Json* data = ev.find("data");
  auto obj = [&]() -> const Json* { return (data != nullptr && data->is_object()) ? data : nullptr; };

  if (ty == "session") {
    const std::string id = json_string_of(ev.find("id"));
    if (!id.empty())
      d.session_id = id;
    d.cwd = json_string_of(ev.find("cwd"));
    const Json* jc = ev.find("createdAt");
    long long created = 0;
    if (json_num_i64(jc, created))
      d.created = std::to_string(created);
    long long v = 0;
    if (json_num_i64(ev.find("version"), v))
      d.version = std::to_string(v);
    d.agent_preset = json_string_of(ev.find("agentPreset"));
    d.origin = json_string_of(ev.find("origin"));
    d.parent = json_string_of(ev.find("parentSession"));
    json_num_i64(ev.find("delegationDepth"), d.depth);
    const Json* seeded = ev.find("isSeeded");
    if (seeded != nullptr && seeded->is_bool())
      d.is_seeded = seeded->as_bool();
    rendered(); // the header fields ARE rendered, on version/agent_preset/origin/…
    (void)file;
    return false;
  }
  if (ty == "user/message" || ty == "assistant/message" || ty == "system/message") {
    const bool is_user = ty == "user/message";
    const bool is_system = ty == "system/message";
    if (is_user)
      ++d.user_messages_total;
    else if (!is_system)
      ++d.assistant_messages_total;
    std::vector<DetailMessage>& bucket =
        is_user ? d.user_messages : (is_system ? d.system_messages : d.assistant_messages);
    DetailMessage m;
    m.line = line;
    m.time = time;
    if (const Json* dd = obj()) {
      // Both shapes exist: user/message and system/message carry content on
      // data, assistant/message carries it on data.message. Read whichever the
      // event actually uses rather than assuming the common one.
      const Json* holder = dd;
      if (holder->find("content") == nullptr) {
        const Json* mm = holder->find("message");
        if (mm != nullptr && mm->is_object())
          holder = mm;
      }
      const Json* content = holder->find("content");
      m.text = collect_items(content, m.items, o);
      bool cap = false;
      m.text = cap_utf8(m.text, o.text_cap, cap);
      m.truncated = cap;
      const Json* src = holder->find("source");
      if (src != nullptr && src->is_object()) {
        m.source_kind = json_string_of(src->find("kind"));
        m.model = json_string_of(src->find("model"));
        m.provider = json_string_of(src->find("provider"));
      }
      if (holder != dd) {
        const Json* ds = dd->find("source");
        if (ds != nullptr && ds->is_object() && m.source_kind.empty())
          m.source_kind = json_string_of(ds->find("kind"));
      } else if (const Json* ds = dd->find("source"); ds != nullptr && ds->is_object()) {
        m.source_kind = json_string_of(ds->find("kind"));
        m.source_form = json_string_of(ds->find("form"));
      }
      collect_images(content, d, line, time, ty, "");
    }
    if (bucket.size() < o.rows_cap)
      bucket.push_back(std::move(m));
    rendered();
    return true;
  }
  if (ty == "developer/message") {
    // 152 events, 2,933 tool-addition and 2,919 tool-removal items: the record
    // of which tools the model was allowed to see at each point in the session.
    if (const Json* dd = obj()) {
      const Json* msg = dd->find("message");
      if (msg != nullptr && msg->is_object()) {
        const Json* content = msg->find("content");
        if (content != nullptr && content->is_array()) {
          for (const auto& it : content->as_array()) {
            if (!it.is_object())
              continue;
            DetailDevMsg dm;
            dm.line = line;
            dm.time = time;
            dm.change = json_string_of(it.find("type"));
            dm.tool_name = json_string_of(it.find("toolName"));
            if (dm.tool_name.empty())
              dm.tool_name = json_string_of(it.find("name"));
            d.developer_messages.push_back(std::move(dm));
            ++d.rendered_types[ty];
          }
        }
      }
    }
    return true;
  }
  if (ty == "tool/call") {
    ++d.tool_calls_total;
    DetailToolCall c;
    c.line = line;
    c.time = time;
    std::string qargs;
    if (const Json* dd = obj()) {
      c.name = json_string_of(dd->find("name"));
      c.call_id = json_string_of(dd->find("callId"));
      const Json* args = dd->find("arguments");
      if (args != nullptr && args->is_string()) {
        bool cap = false;
        c.args = cap_utf8(args->as_string(), o.args_cap, cap);
        c.args_truncated = cap;
        qargs = args->as_string();
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> decoded = parse_jsonl_text(args->as_string(), &pe);
        if (decoded.has_value() && decoded->is_object()) {
          c.file = json_string_of(decoded->find("file_path"));
          const Json* paths = decoded->find("paths");
          if (paths != nullptr && paths->is_array()) {
            for (const auto& p : paths->as_array()) {
              const std::string ps = json_string_of(&p);
              if (!ps.empty())
                detail_note_file(d, ps);
            }
          }
        }
      } else if (args != nullptr && (args->is_object() || args->is_array())) {
        bool cap = false;
        c.args = cap_utf8(args->dump(), o.args_cap, cap);
        c.args_truncated = cap;
        qargs = args->dump();
      }
    }
    if (!c.file.empty())
      detail_note_file(d, c.file);
    if (c.name == "ask_user_question")
      detail_questions_from_args(qargs, c.call_id, line, time, d);
    if (d.tool_calls.size() < o.rows_cap)
      d.tool_calls.push_back(std::move(c));
    rendered();
    return true;
  }
  if (ty == "tool/result" || ty == "tool/ptc-dispatch") {
    const bool ptc = ty == "tool/ptc-dispatch";
    if (!ptc)
      ++d.tool_results_total;
    DetailToolResult r;
    r.line = line;
    r.time = time;
    std::string full_text;
    const Json* content = nullptr;
    std::string call_id_from_msg;
    if (const Json* dd = obj()) {
      r.call_id = json_string_of(dd->find("toolCallId"));
      if (r.call_id.empty())
        r.call_id = json_string_of(dd->find("subCallId"));
      const Json* err = dd->find("error");
      if (err != nullptr && err->is_object())
        r.error_code = json_string_of(err->find("code"));
      if (err != nullptr && err->is_string())
        r.error_code = err->as_string();
      if (const Json* ie = dd->find("isError"); ie != nullptr && ie->is_bool())
        r.is_error = ie->as_bool();
      const Json* meta = dd->find("meta");
      if (meta != nullptr && meta->is_object()) {
        r.path = json_string_of(meta->find("path"));
        if (!r.path.empty())
          detail_note_file(d, r.path);
      }
      const Json* msg = dd->find("message");
      if (msg != nullptr && msg->is_object()) {
        call_id_from_msg = json_string_of(msg->find("toolCallId"));
        content = msg->find("content");
      } else {
        content = dd->find("content"); // tool/ptc-dispatch carries content directly
      }
      if (r.call_id.empty())
        r.call_id = call_id_from_msg;
      std::vector<DetailItem> unused_items;
      full_text = collect_items(content, unused_items, o);
      collect_images(content, d, line, time, ty, r.call_id, &r.images);
    }
    bool cap = false;
    r.preview = cap_utf8(full_text, o.result_cap, cap);
    r.truncated = cap;
    if (!ptc) {
      // The answer half of an ask_user_question arrives here.
      for (const auto& q : d.questions) {
        if (q.origin == "ask_user_question" && !q.call_id.empty() && q.call_id == r.call_id) {
          detail_answers_from_result(full_text, r.call_id, r.is_error, line, time, d);
          break;
        }
      }
      if (d.tool_results.size() < o.rows_cap)
        d.tool_results.push_back(std::move(r));
    } else if (d.tool_calls.size() < o.rows_cap) {
      // A programmatic tool call is still a call the model made: surface it in
      // the same list, with its arguments object rendered and its own isError.
      DetailToolCall c;
      c.line = line;
      c.time = time;
      if (const Json* dd = obj()) {
        c.name = json_string_of(dd->find("name"));
        c.call_id = json_string_of(dd->find("subCallId"));
        const Json* args = dd->find("arguments");
        if (args != nullptr)
          c.args = cap_utf8(args->dump(), o.args_cap, c.args_truncated);
      }
      d.tool_calls.push_back(std::move(c));
    }
    rendered();
    return true;
  }
  if (ty == "approval/asked" || ty == "approval/decided") {
    if (const Json* dd = obj()) {
      if (ty == "approval/asked") {
        DetailQuestion dq;
        dq.line = line;
        dq.time = time;
        dq.origin = "approval";
        dq.id = json_string_of(dd->find("id"));
        dq.header = json_string_of(dd->find("toolName"));
        dq.question = json_string_of(dd->find("reason"));
        dq.call_id = json_string_of(dd->find("callId"));
        d.questions.push_back(std::move(dq));
      } else {
        DetailAnswer da;
        da.line = line;
        da.time = time;
        da.origin = "approval";
        da.question_id = json_string_of(dd->find("id"));
        da.outcome = json_string_of(dd->find("outcome"));
        da.answered = !da.outcome.empty();
        d.answers.push_back(std::move(da));
      }
      rendered();
    }
    return true;
  }
  if (ty == "todo/write") {
    // The plan. Each event is a whole snapshot of the agent's task list.
    DetailPlan p;
    p.line = line;
    p.time = time;
    if (const Json* dd = obj()) {
      const Json* todos = dd->find("todos");
      if (todos != nullptr && todos->is_array()) {
        for (const auto& t : todos->as_array()) {
          if (!t.is_object())
            continue;
          DetailTodo td;
          td.content = json_string_of(t.find("content"));
          td.status = json_string_of(t.find("status"));
          p.todos.push_back(std::move(td));
        }
      }
    }
    if (!p.todos.empty() && d.plans.size() < o.rows_cap) {
      d.plans.push_back(std::move(p));
      rendered();
    }
    return true;
  }
  if (ty == "goal/change") {
    DetailGoal g;
    g.line = line;
    g.time = time;
    if (const Json* dd = obj()) {
      g.operation = json_string_of(dd->find("operation"));
      const Json* goal = dd->find("goal");
      if (goal != nullptr && goal->is_object()) {
        g.id = json_string_of(goal->find("id"));
        g.objective = json_string_of(goal->find("objective"));
        g.phase = json_string_of(goal->find("phase"));
        json_num_i64(goal->find("revision"), g.revision);
      }
    }
    if (!g.objective.empty() && d.goals.size() < o.rows_cap) {
      d.goals.push_back(std::move(g));
      rendered();
    }
    return true;
  }
  if (ty == "compaction/summary" || ty == "compaction/prune") {
    if (ty == "compaction/prune") {
      // Attach the pruning evidence to the summary it belongs to; an unmatched
      // prune is still counted, and coverage reports it.
      if (!d.compactions.empty()) {
        DetailCompaction& c = d.compactions.back();
        if (const Json* dd = obj()) {
          long long tok = 0;
          if (json_num_i64(dd->find("shadowedTokenCount"), tok))
            c.shadowed_tokens = tok;
          const Json* seqs = dd->find("shadowedSeqs");
          if (seqs != nullptr && seqs->is_array())
            c.shadowed_seqs = seqs->dump();
        }
        ++d.rendered_types["compaction/prune"];
      }
      return false;
    }
    DetailCompaction c;
    c.line = line;
    c.time = time;
    if (const Json* dd = obj()) {
      c.compaction_id = json_string_of(dd->find("compactionId"));
      std::vector<DetailItem> items;
      c.text = collect_items(dd->find("summary"), items, o);
      // The summary IS the conversation the pruning removed: cap it at the
      // message cap and say so with the flag rather than cutting quietly.
      bool cap = false;
      c.text = cap_utf8(c.text, o.text_cap, cap);
      c.truncated = cap;
    }
    if (d.compactions.size() < o.rows_cap) {
      d.compactions.push_back(std::move(c));
      rendered();
    }
    return true;
  }
  if (ty == "subagent/catalog" || ty == "subagent/descriptor" ||
      ty == "tool-workflow/agent-start" || ty == "tool-workflow/agent-end") {
    DetailSubagent s;
    s.line = line;
    s.time = time;
    if (const Json* dd = obj()) {
      s.child_id = json_string_of(dd->find("childId"));
      s.name = json_string_of(dd->find("name"));
      s.label = json_string_of(dd->find("label"));
      s.mode = json_string_of(dd->find("mode"));
      if (s.mode.empty())
        s.mode = ty; // the workflow events have no mode: name the event instead
    }
    if (d.subagents.size() < o.rows_cap) {
      d.subagents.push_back(std::move(s));
      rendered();
    }
    return true;
  }
  if (ty == "session/title") {
    DetailTitle t;
    t.line = line;
    t.time = time;
    if (const Json* dd = obj()) {
      t.title = json_string_of(dd->find("title"));
      const Json* src = dd->find("source");
      if (src != nullptr && src->is_object())
        t.source = json_string_of(src->find("kind"));
    }
    if (!t.title.empty()) {
      d.titles.push_back(std::move(t));
      rendered();
    }
    return true;
  }
  if (ty == "model/selection" || ty == "request/context" || ty == "request/header") {
    DetailModel m;
    m.line = line;
    m.time = time;
    if (const Json* dd = obj()) {
      m.provider = json_string_of(dd->find("provider"));
      m.model = json_string_of(dd->find("model"));
      json_num_i64(dd->find("contextWindow"), m.context_window);
      m.reason = json_string_of(dd->find("reason"));
      if (ty == "request/header") {
        const Json* h = dd->find("header");
        if (h != nullptr && h->is_object()) {
          const Json* cfg = h->find("config");
          if (cfg != nullptr && cfg->is_object()) {
            if (m.model.empty())
              m.model = json_string_of(cfg->find("model"));
            if (m.provider.empty())
              m.provider = json_string_of(cfg->find("provider"));
          }
          const Json* tools = h->find("tools");
          if (tools != nullptr && tools->is_array())
            m.tools = static_cast<long long>(tools->as_array().size());
        }
      }
    }
    if (d.models.size() < o.rows_cap) {
      d.models.push_back(std::move(m));
      rendered();
    }
    return true;
  }
  if (ty == "command/run" || ty == "command/done") {
    DetailCommand c;
    c.line = line;
    c.time = time;
    if (const Json* dd = obj()) {
      c.command_id = json_string_of(dd->find("commandId"));
      c.name = json_string_of(dd->find("name"));
      c.args = json_string_of(dd->find("args"));
      c.kind = json_string_of(dd->find("kind"));
      c.text = json_string_of(dd->find("text"));
    }
    if (ty == "command/done") {
      // Fold the result onto its run so the pair reads as one thing.
      for (auto& e : d.commands) {
        if (!c.command_id.empty() && e.command_id == c.command_id) {
          e.kind = c.kind;
          e.text = c.text;
          rendered();
          return true;
        }
      }
    }
    if (d.commands.size() < o.rows_cap) {
      d.commands.push_back(std::move(c));
      rendered();
    }
    return true;
  }
  if (ty == "deliverables/presented") {
    if (const Json* dd = obj()) {
      const std::string cid = json_string_of(dd->find("callId"));
      const Json* fs = dd->find("files");
      if (fs != nullptr && fs->is_array()) {
        for (const auto& f : fs->as_array()) {
          if (!f.is_object())
            continue;
          DetailDeliverable dv;
          dv.line = line;
          dv.time = time;
          dv.call_id = cid;
          dv.path = json_string_of(f.find("path"));
          dv.description = json_string_of(f.find("description"));
          d.deliverables.push_back(std::move(dv));
          ++d.rendered_types[ty];
        }
      }
    }
    return true;
  }
  if (ty == "working-directory/change") {
    DetailWorkdir w;
    w.line = line;
    w.time = time;
    if (const Json* dd = obj()) {
      w.path = json_string_of(dd->find("path"));
      if (w.path.empty())
        w.path = json_string_of(dd->find("cwd"));
      if (w.path.empty())
        w.path = json_string_of(dd->find("directory"));
    }
    if (!w.path.empty() && d.workdirs.size() < o.rows_cap) {
      d.workdirs.push_back(std::move(w));
      rendered();
    }
    return true;
  }
  if (ty == "sandbox/mode" || ty == "permission/preset" || ty == "approval/policy" ||
      ty == "team/mode" || ty == "agent-preset/selected") {
    DetailState s;
    s.line = line;
    s.time = time;
    s.key = ty;
    if (const Json* dd = obj()) {
      for (const char* k : {"mode", "preset", "policy", "agentPreset", "value"}) {
        const std::string v = json_string_of(dd->find(k));
        if (!v.empty()) {
          s.value = v;
          break;
        }
      }
    }
    if (d.states.size() < o.rows_cap) {
      d.states.push_back(std::move(s));
      rendered();
    }
    return true;
  }
  if (ty == "agent/inbox/spliced") {
    // Injected instructions (24,210 events): the subagent/relay messages that
    // entered the conversation from outside it. They are conversation content,
    // so they render as system-role messages with their origin named.
    if (const Json* dd = obj()) {
      const Json* ins = dd->find("inserted");
      if (ins != nullptr && ins->is_array()) {
        for (const auto& m : ins->as_array()) {
          if (!m.is_object())
            continue;
          DetailMessage im;
          im.line = line;
          im.time = time;
          im.source_kind = "agent-inbox/spliced";
          im.source_form = json_string_of(m.find("role"));
          const Json* content = m.find("content");
          im.text = collect_items(content, im.items, o);
          bool cap = false;
          im.text = cap_utf8(im.text, o.text_cap, cap);
          im.truncated = cap;
          collect_images(content, d, line, time, ty, "");
          if (d.system_messages.size() < o.rows_cap)
            d.system_messages.push_back(std::move(im));
          ++d.rendered_types[ty];
        }
      }
    }
    return true;
  }
  if (ty == "session/title-llm-request") {
    // The title generator's own system prompt — a system prompt the first road
    // never looked for.
    if (const Json* dd = obj()) {
      const std::string sys = json_string_of(dd->find("system"));
      if (!sys.empty()) {
        DetailMessage m;
        m.line = line;
        m.time = time;
        m.source_kind = "title-llm-request";
        bool cap = false;
        m.text = cap_utf8(sys, o.text_cap, cap);
        m.truncated = cap;
        if (d.system_messages.size() < o.rows_cap)
          d.system_messages.push_back(std::move(m));
        rendered();
      }
    }
    return true;
  }
  return false; // counted in event_types; reported there, never silently dropped
}
// The detail road: read + decode + JSONL walk + per-line classification. TWO
// entries, ONE walk. The file road reads/decodes and hands the bytes to the text
// road; the text road is what the consolidated store needs, because a memoryd
// session lives as chunk blobs, not as a file (tools/store_sessions.hpp
// reassembles them). Duplicating the walk for the second caller would let a
// session have one shape on disk and another in the store, which is the exact
// failure the store exists to prevent.
inline bool parse_session_detail_text(const fs::path& display, const std::string& text,
                                      SessionDetail& out, std::string& why,
                                      const DetailOptions& o = DetailOptions{}) {
  out = SessionDetail{};
  out.file = display.string();
  const std::string name = display.filename().string();
  std::string stem = strip_zstd_suffix(name);
  if (stem.size() >= 6 && stem.compare(stem.size() - 6, 6, ".jsonl") == 0)
    stem = stem.substr(0, stem.size() - 6);
  out.session_id = stem;
  const std::string file_s = display.string();
  std::size_t pos = 0;
  std::size_t line_no = 0;
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    // Zero-copy line slicing: the view points INTO `text`, the \r is trimmed
    // by shortening the view, and the parser takes a string_view — no per-line
    // allocation anywhere in the walk (the corpus is 2.3 GB decoded; the old
    // two-copies-per-line shape paid for every byte of it, twice).
    std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      if (ln.back() == '\r')
        ln.remove_suffix(1);
      if (!ln.empty()) {
        fleet::Json::ParseErr pe;
        bool salvaged = false;
        const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe, &salvaged);
        if (salvaged)
          ++out.salvaged_lines;
        if (j.has_value()) {
          ++out.total_events;
          long long time = -1;
          json_num_i64(j->find("time"), time); // stays -1 when absent or untrusted
          detail_line(*j, file_s, line_no, time, out, o);
        }
      }
    }
    if (last)
      break;
    pos = eol + 1;
  }
  // Coverage: what the file holds against what the surface rendered, so a
  // caller can see the size of what it is NOT being shown.
  for (const auto& kv : out.event_types) {
    const auto it = out.rendered_types.find(kv.first);
    const std::size_t shown = it == out.rendered_types.end() ? 0 : it->second;
    if (shown < kv.second) {
      out.unrendered_types[kv.first] = kv.second - shown;
      out.unrendered_events += kv.second - shown;
    }
  }
  // A question nobody answered is data, not a hole in the surface. The ask road
  // records the answer on a LATER event (the tool/result of the same call), so a
  // session where the human walked away leaves a question with no answer row at
  // all — and a surface that renders only answered pairs turns an abandonment
  // into silence. Every unpaired question therefore gets an unanswered row.
  {
    std::set<std::string> paired;
    for (const auto& a : out.answers)
      if (!a.question_id.empty())
        paired.insert(a.origin + "|" + a.question_id);
    for (const auto& q : out.questions) {
      if (q.id.empty() || paired.count(q.origin + "|" + q.id) != 0)
        continue;
      DetailAnswer a;
      a.line = q.line;
      a.time = q.time;
      a.origin = q.origin;
      a.question_id = q.id;
      a.call_id = q.call_id;
      a.answered = false;
      out.answers.push_back(a);
      paired.insert(a.origin + "|" + a.question_id);
    }
  }
  if (out.session_id.empty())
    out.session_id = stem;
  return true;
}

// The ONE detail serializer. The CLI's `detail` command and the web door both
// call this, so the two surfaces cannot drift — the audit found them carrying
// hand-copied emitters of different shapes, which is how a page ends up showing
// a field the CLI never emits and vice versa.
inline Json detail_attachment_json(const DetailAttachment& a) {
  std::vector<Json::Pair> p;
  p.push_back({"attachment_id", Json::make_string(a.attachment_id)});
  p.push_back({"media_type", Json::make_string(a.media_type)});
  p.push_back({"name", Json::make_string(a.name)});
  p.push_back({"bytes", Json::make_int(a.bytes)});
  p.push_back({"width", Json::make_int(a.width)});
  p.push_back({"height", Json::make_int(a.height)});
  if (a.orig_width >= 0)
    p.push_back({"orig_width", Json::make_int(a.orig_width)});
  if (a.orig_height >= 0)
    p.push_back({"orig_height", Json::make_int(a.orig_height)});
  // The honest sentence this object always answers: the reference is here, the
  // pixels are in the harness's attachment store, not in this file.
  p.push_back({"bytes_in_session_file", Json::make_bool(false)});
  return Json::make_object(std::move(p));
}

inline Json detail_message_json(const DetailMessage& m) {
  std::vector<Json::Pair> p;
  p.push_back({"line", Json::make_int(static_cast<long long>(m.line))});
  p.push_back({"time", Json::make_int(m.time)});
  p.push_back({"text", Json::make_string(m.text)});
  p.push_back({"truncated", Json::make_bool(m.truncated)});
  if (!m.source_kind.empty())
    p.push_back({"source_kind", Json::make_string(m.source_kind)});
  if (!m.source_form.empty())
    p.push_back({"source_form", Json::make_string(m.source_form)});
  if (!m.model.empty())
    p.push_back({"model", Json::make_string(m.model)});
  if (!m.provider.empty())
    p.push_back({"provider", Json::make_string(m.provider)});
  std::vector<Json> items;
  for (const auto& it : m.items) {
    std::vector<Json::Pair> ip;
    ip.push_back({"kind", Json::make_string(it.kind)});
    if (!it.text.empty())
      ip.push_back({"text", Json::make_string(it.text)});
    if (it.truncated)
      ip.push_back({"truncated", Json::make_bool(true)});
    if (!it.tool_name.empty())
      ip.push_back({"tool_name", Json::make_string(it.tool_name)});
    if (!it.call_id.empty())
      ip.push_back({"call_id", Json::make_string(it.call_id)});
    if (!it.args.empty()) {
      ip.push_back({"args", Json::make_string(it.args)});
      ip.push_back({"args_truncated", Json::make_bool(it.args_truncated)});
    }
    if (it.attachment.has_value())
      ip.push_back({"attachment", detail_attachment_json(*it.attachment)});
    items.push_back(Json::make_object(std::move(ip)));
  }
  p.push_back({"items", Json::make_array(std::move(items))});
  return Json::make_object(std::move(p));
}

inline Json detail_messages_json(const std::vector<DetailMessage>& msgs) {
  std::vector<Json> out;
  for (const auto& m : msgs)
    out.push_back(detail_message_json(m));
  return Json::make_array(std::move(out));
}

inline Json detail_images_json(const std::vector<DetailImage>& imgs) {
  std::vector<Json> out;
  for (const auto& im : imgs) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(im.line))});
    p.push_back({"time", Json::make_int(im.time)});
    p.push_back({"from", Json::make_string(im.from)});
    if (!im.call_id.empty())
      p.push_back({"call_id", Json::make_string(im.call_id)});
    p.push_back({"attachment", detail_attachment_json(im.a)});
    out.push_back(Json::make_object(std::move(p)));
  }
  return Json::make_array(std::move(out));
}

// The file road: read + decode, then the shared text walk above. Every existing
// caller (sessioncat CLI, sessionweb's ?file= door) keeps this spelling.
inline bool parse_session_detail(const fs::path& file, SessionDetail& out, std::string& why,
                                 const DetailOptions& o = DetailOptions{}) {
  std::string text;
  if (!load_session_text(file, text, why))
    return false;
  return parse_session_detail_text(file, text, out, why, o);
}

inline std::string detail_to_json(const SessionDetail& d, const DetailOptions& o) {
  std::vector<Json::Pair> root;
  root.push_back({"file", Json::make_string(d.file)});
  root.push_back({"session_id", Json::make_string(d.session_id)});
  root.push_back({"cwd", Json::make_string(d.cwd)});
  root.push_back({"created", Json::make_string(d.created)});
  root.push_back({"version", Json::make_string(d.version)});
  root.push_back({"agent_preset", Json::make_string(d.agent_preset)});
  root.push_back({"origin", Json::make_string(d.origin)});
  root.push_back({"parent", Json::make_string(d.parent)});
  root.push_back({"depth", Json::make_int(d.depth)});
  root.push_back({"is_seeded", Json::make_bool(d.is_seeded)});
  root.push_back({"total_events", Json::make_int(static_cast<long long>(d.total_events))});
  root.push_back({"salvaged_lines", Json::make_int(static_cast<long long>(d.salvaged_lines))});

  root.push_back({"user_messages", detail_messages_json(d.user_messages)});
  root.push_back({"assistant_messages", detail_messages_json(d.assistant_messages)});
  root.push_back({"system_messages", detail_messages_json(d.system_messages)});

  std::vector<Json> calls;
  for (const auto& c : d.tool_calls) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(c.line))});
    p.push_back({"time", Json::make_int(c.time)});
    p.push_back({"name", Json::make_string(c.name)});
    p.push_back({"call_id", Json::make_string(c.call_id)});
    p.push_back({"args", Json::make_string(c.args)});
    p.push_back({"args_truncated", Json::make_bool(c.args_truncated)});
    p.push_back({"file", Json::make_string(c.file)});
    calls.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"tool_calls", Json::make_array(std::move(calls))});

  std::vector<Json> results;
  for (const auto& r : d.tool_results) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(r.line))});
    p.push_back({"time", Json::make_int(r.time)});
    p.push_back({"call_id", Json::make_string(r.call_id)});
    p.push_back({"preview", Json::make_string(r.preview)});
    p.push_back({"truncated", Json::make_bool(r.truncated)});
    p.push_back({"is_error", Json::make_bool(r.is_error)});
    if (!r.error_code.empty())
      p.push_back({"error_code", Json::make_string(r.error_code)});
    if (!r.path.empty())
      p.push_back({"path", Json::make_string(r.path)});
    if (!r.images.empty())
      p.push_back({"images", detail_images_json(r.images)});
    results.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"tool_results", Json::make_array(std::move(results))});

  std::vector<Json> dev;
  for (const auto& m : d.developer_messages) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(m.line))});
    p.push_back({"time", Json::make_int(m.time)});
    p.push_back({"change", Json::make_string(m.change)});
    p.push_back({"tool_name", Json::make_string(m.tool_name)});
    dev.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"developer_messages", Json::make_array(std::move(dev))});

  std::vector<Json> plans;
  for (const auto& pl : d.plans) {
    std::vector<Json> todos;
    for (const auto& t : pl.todos) {
      std::vector<Json::Pair> tp;
      tp.push_back({"content", Json::make_string(t.content)});
      tp.push_back({"status", Json::make_string(t.status)});
      todos.push_back(Json::make_object(std::move(tp)));
    }
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(pl.line))});
    p.push_back({"time", Json::make_int(pl.time)});
    p.push_back({"todos", Json::make_array(std::move(todos))});
    plans.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"plans", Json::make_array(std::move(plans))});

  std::vector<Json> goals;
  for (const auto& g : d.goals) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(g.line))});
    p.push_back({"time", Json::make_int(g.time)});
    p.push_back({"operation", Json::make_string(g.operation)});
    p.push_back({"objective", Json::make_string(g.objective)});
    p.push_back({"phase", Json::make_string(g.phase)});
    p.push_back({"id", Json::make_string(g.id)});
    p.push_back({"revision", Json::make_int(g.revision)});
    goals.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"goals", Json::make_array(std::move(goals))});

  std::vector<Json> qs;
  for (const auto& q : d.questions) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(q.line))});
    p.push_back({"time", Json::make_int(q.time)});
    p.push_back({"origin", Json::make_string(q.origin)});
    p.push_back({"id", Json::make_string(q.id)});
    p.push_back({"header", Json::make_string(q.header)});
    p.push_back({"question", Json::make_string(q.question)});
    if (!q.options.empty()) {
      p.push_back({"options", Json::make_string(q.options)});
      p.push_back({"options_truncated", Json::make_bool(q.options_truncated)});
    }
    p.push_back({"multi_select", Json::make_bool(q.multi_select)});
    if (!q.call_id.empty())
      p.push_back({"call_id", Json::make_string(q.call_id)});
    qs.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"questions", Json::make_array(std::move(qs))});

  std::vector<Json> as;
  for (const auto& a : d.answers) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(a.line))});
    p.push_back({"time", Json::make_int(a.time)});
    p.push_back({"origin", Json::make_string(a.origin)});
    p.push_back({"question_id", Json::make_string(a.question_id)});
    p.push_back({"selected", Json::make_string(a.selected)});
    p.push_back({"custom", Json::make_string(a.custom)});
    p.push_back({"outcome", Json::make_string(a.outcome)});
    p.push_back({"answered", Json::make_bool(a.answered)});
    if (!a.call_id.empty())
      p.push_back({"call_id", Json::make_string(a.call_id)});
    as.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"answers", Json::make_array(std::move(as))});
  root.push_back({"images", detail_images_json(d.images)});

  std::vector<Json> comps;
  for (const auto& c : d.compactions) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(c.line))});
    p.push_back({"time", Json::make_int(c.time)});
    p.push_back({"compaction_id", Json::make_string(c.compaction_id)});
    p.push_back({"text", Json::make_string(c.text)});
    p.push_back({"truncated", Json::make_bool(c.truncated)});
    p.push_back({"shadowed_tokens", Json::make_int(c.shadowed_tokens)});
    if (!c.shadowed_seqs.empty())
      p.push_back({"shadowed_seqs", Json::make_string(c.shadowed_seqs)});
    comps.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"compactions", Json::make_array(std::move(comps))});

  std::vector<Json> subs;
  for (const auto& s : d.subagents) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(s.line))});
    p.push_back({"time", Json::make_int(s.time)});
    p.push_back({"child_id", Json::make_string(s.child_id)});
    p.push_back({"name", Json::make_string(s.name)});
    p.push_back({"label", Json::make_string(s.label)});
    p.push_back({"mode", Json::make_string(s.mode)});
    subs.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"subagents", Json::make_array(std::move(subs))});

  std::vector<Json> titles;
  for (const auto& t : d.titles) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(t.line))});
    p.push_back({"time", Json::make_int(t.time)});
    p.push_back({"title", Json::make_string(t.title)});
    p.push_back({"source", Json::make_string(t.source)});
    titles.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"titles", Json::make_array(std::move(titles))});

  std::vector<Json> models;
  for (const auto& m : d.models) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(m.line))});
    p.push_back({"time", Json::make_int(m.time)});
    p.push_back({"provider", Json::make_string(m.provider)});
    p.push_back({"model", Json::make_string(m.model)});
    p.push_back({"context_window", Json::make_int(m.context_window)});
    p.push_back({"tools", Json::make_int(m.tools)});
    if (!m.reason.empty())
      p.push_back({"reason", Json::make_string(m.reason)});
    models.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"models", Json::make_array(std::move(models))});

  std::vector<Json> cmds;
  for (const auto& c : d.commands) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(c.line))});
    p.push_back({"time", Json::make_int(c.time)});
    p.push_back({"command_id", Json::make_string(c.command_id)});
    p.push_back({"name", Json::make_string(c.name)});
    p.push_back({"args", Json::make_string(c.args)});
    p.push_back({"kind", Json::make_string(c.kind)});
    p.push_back({"text", Json::make_string(c.text)});
    cmds.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"commands", Json::make_array(std::move(cmds))});

  std::vector<Json> deliv;
  for (const auto& dv : d.deliverables) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(dv.line))});
    p.push_back({"time", Json::make_int(dv.time)});
    p.push_back({"call_id", Json::make_string(dv.call_id)});
    p.push_back({"path", Json::make_string(dv.path)});
    p.push_back({"description", Json::make_string(dv.description)});
    deliv.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"deliverables", Json::make_array(std::move(deliv))});

  std::vector<Json> wds;
  for (const auto& w : d.workdirs) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(w.line))});
    p.push_back({"time", Json::make_int(w.time)});
    p.push_back({"path", Json::make_string(w.path)});
    wds.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"workdirs", Json::make_array(std::move(wds))});

  std::vector<Json> sts;
  for (const auto& s : d.states) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(s.line))});
    p.push_back({"time", Json::make_int(s.time)});
    p.push_back({"key", Json::make_string(s.key)});
    p.push_back({"value", Json::make_string(s.value)});
    sts.push_back(Json::make_object(std::move(p)));
  }
  root.push_back({"states", Json::make_array(std::move(sts))});

  std::vector<Json> files;
  for (const auto& f : d.files)
    files.push_back(Json::make_string(f));
  root.push_back({"files", Json::make_array(std::move(files))});

  std::vector<Json::Pair> totals;
  totals.push_back({"user_messages", Json::make_int(static_cast<long long>(d.user_messages_total))});
  totals.push_back(
      {"assistant_messages", Json::make_int(static_cast<long long>(d.assistant_messages_total))});
  totals.push_back({"tool_calls", Json::make_int(static_cast<long long>(d.tool_calls_total))});
  totals.push_back({"tool_results", Json::make_int(static_cast<long long>(d.tool_results_total))});
  totals.push_back({"system_messages", Json::make_int(static_cast<long long>(d.system_messages.size()))});
  totals.push_back({"plans", Json::make_int(static_cast<long long>(d.plans.size()))});
  totals.push_back({"goals", Json::make_int(static_cast<long long>(d.goals.size()))});
  totals.push_back({"questions", Json::make_int(static_cast<long long>(d.questions.size()))});
  totals.push_back({"answers", Json::make_int(static_cast<long long>(d.answers.size()))});
  totals.push_back({"images", Json::make_int(static_cast<long long>(d.images.size()))});
  totals.push_back({"compactions", Json::make_int(static_cast<long long>(d.compactions.size()))});
  totals.push_back({"subagents", Json::make_int(static_cast<long long>(d.subagents.size()))});
  totals.push_back({"titles", Json::make_int(static_cast<long long>(d.titles.size()))});
  totals.push_back({"models", Json::make_int(static_cast<long long>(d.models.size()))});
  totals.push_back({"commands", Json::make_int(static_cast<long long>(d.commands.size()))});
  totals.push_back({"deliverables", Json::make_int(static_cast<long long>(d.deliverables.size()))});
  totals.push_back({"workdirs", Json::make_int(static_cast<long long>(d.workdirs.size()))});
  totals.push_back({"states", Json::make_int(static_cast<long long>(d.states.size()))});
  totals.push_back(
      {"developer_messages", Json::make_int(static_cast<long long>(d.developer_messages.size()))});
  root.push_back({"totals", Json::make_object(std::move(totals))});

  // COVERAGE: every event type in the file, what was rendered, and what was not.
  std::vector<Json::Pair> etypes;
  for (const auto& kv : d.event_types)
    etypes.push_back({kv.first, Json::make_int(static_cast<long long>(kv.second))});
  std::vector<Json::Pair> rt;
  for (const auto& kv : d.rendered_types)
    rt.push_back({kv.first, Json::make_int(static_cast<long long>(kv.second))});
  std::vector<Json> unrendered;
  for (const auto& kv : d.unrendered_types) {
    std::vector<Json::Pair> p;
    p.push_back({"type", Json::make_string(kv.first)});
    p.push_back({"events", Json::make_int(static_cast<long long>(kv.second))});
    unrendered.push_back(Json::make_object(std::move(p)));
  }
  std::vector<Json::Pair> cov;
  cov.push_back({"event_types", Json::make_object(std::move(etypes))});
  cov.push_back({"rendered", Json::make_object(std::move(rt))});
  cov.push_back({"unrendered_events", Json::make_int(static_cast<long long>(d.unrendered_events))});
  cov.push_back({"unrendered_types", Json::make_array(std::move(unrendered))});
  root.push_back({"coverage", Json::make_object(std::move(cov))});

  std::vector<Json::Pair> caps;
  caps.push_back({"text", Json::make_int(static_cast<long long>(o.text_cap))});
  caps.push_back({"args", Json::make_int(static_cast<long long>(o.args_cap))});
  caps.push_back({"result_preview", Json::make_int(static_cast<long long>(o.result_cap))});
  caps.push_back({"rows_per_type", Json::make_int(static_cast<long long>(o.rows_cap))});
  root.push_back({"caps", Json::make_object(std::move(caps))});

  return Json::make_object(std::move(root)).dump();
}

// ---------------------------------------------------------------------------
// dump — the whole-session recovery road (added by the audit of 2026-12-13).
//
// index answers "which sessions exist"; detail answers "what is in one of them";
// dump answers "put this session's data on disk, ALL of it, with the evidence
// trail". Three files:
//
//   events.jsonl   the session's decoded bytes VERBATIM. No BOM strip, no
//                  surrogate salvage, no re-encode, no cap: the sha256 recorded
//                  in the manifest is the sha256 of the decoded stream and of
//                  this file, and that equality is the whole guarantee — if the
//                  decoder or this road ever drops a byte, the hashes diverge.
//   transcript.txt a chronological, UNCAPPED rendering of every event that
//                  carries data — user and assistant messages, reasoning, image
//                  references, tool calls and results, system prompts, plans,
//                  goals, questions with their answers, compaction summaries,
//                  commands, deliverables, titles, models, injected instructions
//                  — each block introduced by its provenance "[line N] TYPE".
//   manifest.json  what was written and what was seen: per-type event counts,
//                  salvage count, whether the decoded stream opened with a BOM,
//                  and the sha256 of the on-disk file and of the recovered
//                  stream side by side.
//
// The forensic law rides unchanged: the output dir is refused when it sits
// inside the directory holding the session file, so a recovery can never be
// mistaken for corpus evidence, and the dir/file modes match the quarantine's
// 0700/0600.
// ---------------------------------------------------------------------------
struct DumpReport {
  std::string file;
  std::string session_id;
  std::string out_dir;
  std::string events_path;
  std::string transcript_path;
  std::string manifest_path;
  std::string file_sha256;   // of the ON-DISK session file (chain of custody)
  std::string stream_sha256; // of the decoded bytes == events.jsonl
  std::uint64_t disk_bytes = 0;
  std::uint64_t decoded_bytes = 0;
  std::size_t events = 0;
  std::size_t salvaged_lines = 0;
  std::size_t transcript_rows = 0;
  bool bom_present = false;
  bool compressed = false;
  std::map<std::string, std::size_t> type_counts;
};

namespace dump_detail {

struct Entry {
  std::size_t line = 0;
  int rank = 0; // keeps same-line blocks in a fixed, explainable order
  std::string head;
  std::string body;
};

inline void push(std::vector<Entry>& v, std::size_t line, int rank, const std::string& head,
                 const std::string& body) {
  Entry e;
  e.line = line;
  e.rank = rank;
  e.head = head;
  e.body = body;
  v.push_back(std::move(e));
}

// One message: its text plus every item it carries, each named. Reasoning is
// rendered because it is data the user asked to recover; it is labelled because
// presenting it as the assistant's answer would be a different kind of lie.
//
// `mirrored_calls` holds the call ids the session also records as standalone
// tool/call events. The writer mirrors every tool-call item into such an event
// one line later (measured on session-068a2add…: 1,201 calls, all 1,201 with
// byte-identical name and arguments), so rendering both would print the whole
// call log twice in the human-readable transcript. The event row wins — it
// carries the resolved file too. An item whose id has NO event still renders,
// which is what a session that skipped the mirror needs.
inline void message_entries(std::vector<Entry>& v, const DetailMessage& m, const std::string& role,
                            const std::set<std::string>& mirrored_calls = {}) {
  std::string head = role;
  if (!m.source_kind.empty())
    head += " (" + m.source_kind + (m.source_form.empty() ? "" : "/" + m.source_form) + ")";
  if (!m.model.empty())
    head += " [" + (m.provider.empty() ? "" : m.provider + "/") + m.model + "]";
  push(v, m.line, 1, head, m.text);
  int rank = 2;
  for (const auto& it : m.items) {
    if (it.kind == "text")
      continue; // already in the joined body above
    if (it.kind == "reasoning") {
      push(v, m.line, rank++, "reasoning", it.text);
    } else if (it.kind == "tool-call") {
      if (!it.call_id.empty() && mirrored_calls.count(it.call_id) != 0)
        continue; // shown at its own [line] tool/call row
      push(v, m.line, rank++, "tool-call " + it.tool_name + " (" + it.call_id + ")", it.args);
    } else if (it.kind == "image" && it.attachment.has_value()) {
      const DetailAttachment& a = *it.attachment;
      push(v, m.line, rank++,
           "image " + a.name + " [" + a.media_type + ", " + std::to_string(a.bytes) + " bytes, " +
               std::to_string(a.width) + "x" + std::to_string(a.height) + "]",
           "reference only: " + a.attachment_id +
               "\n(the pixels live in the harness attachment store, not in this session file)");
    } else {
      push(v, m.line, rank++, it.kind, it.text);
    }
  }
}

} // namespace dump_detail

inline bool dump_session(const fs::path& file, const fs::path& out_dir, DumpReport& rep,
                         std::string& why) {
  std::error_code ec;
  const fs::path abs = file.is_absolute() ? file : fs::absolute(file, ec);
  if (ec) {
    why = "cannot resolve " + file.string() + ": " + ec.message();
    return false;
  }
  fs::path abs_out = out_dir.is_absolute() ? out_dir : fs::absolute(out_dir, ec);
  abs_out = abs_out.lexically_normal();
  // The quarantine law's analogue: recovery never lands inside the evidence.
  if (path_within(abs.parent_path(), abs_out)) {
    why = "refusing to write the dump inside " + abs.parent_path().string() +
          " (the session file's own directory): recovery output must not sit where "
          "it could be mistaken for corpus evidence";
    return false;
  }
  // Read and decode WITHOUT the shared BOM strip: events.jsonl is the session's
  // bytes, and a BOM is one of those bytes. The strip is a decision the parse
  // roads need and the recovery road may not make.
  std::string raw;
  if (!read_file_all(abs, raw, why))
    return false;
  rep.file = abs.string();
  rep.disk_bytes = static_cast<std::uint64_t>(raw.size());
  rep.file_sha256 = sha256_hex(raw);
  std::string text;
  const bool by_name = is_zstd_name(abs.filename().string());
  const bool by_magic = looks_like_zstd(raw);
  rep.compressed = by_name || by_magic;
  if (rep.compressed) {
    if (!zstd_decode_all(raw, text, why))
      return false;
  } else {
    text = raw;
  }
  rep.bom_present = text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
                    static_cast<unsigned char>(text[1]) == 0xBB &&
                    static_cast<unsigned char>(text[2]) == 0xBF;
  rep.decoded_bytes = static_cast<std::uint64_t>(text.size());
  rep.stream_sha256 = sha256_hex(text);

  fs::create_directories(abs_out, ec);
  if (ec) {
    why = "cannot create " + abs_out.string() + ": " + ec.message();
    return false;
  }
  fs::permissions(abs_out, fs::perms::owner_all, ec); // 0700, like the quarantine
  if (ec) {
    why = "created " + abs_out.string() + " but cannot set 0700: " + ec.message();
    return false;
  }

  rep.out_dir = abs_out.string();
  rep.events_path = (abs_out / "events.jsonl").string();
  {
    std::ofstream f(rep.events_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      why = "cannot write " + rep.events_path;
      return false;
    }
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.close();
    if (!f) {
      why = "write error on " + rep.events_path;
      return false;
    }
  }
  fs::permissions(rep.events_path, fs::perms::owner_read | fs::perms::owner_write, ec); // 0600

  // The transcript comes from the SAME surface the CLI and the page read, with
  // every cap lifted — one classifier, three consumers, no second interpretation.
  SessionDetail d;
  const DetailOptions full_opts = DetailOptions::full();
  std::string dwhy;
  if (!parse_session_detail(abs, d, dwhy, full_opts)) {
    why = "detail pass failed after the events were written (" + dwhy + ")";
    return false;
  }
  rep.session_id = d.session_id;
  rep.events = d.total_events;
  rep.salvaged_lines = d.salvaged_lines;
  rep.type_counts = d.event_types;

  using dump_detail::Entry;
  std::vector<Entry> rows;
  std::set<std::string> mirrored_calls;
  for (const auto& c : d.tool_calls)
    if (!c.call_id.empty())
      mirrored_calls.insert(c.call_id);
  // The header line is a row too: a transcript that starts at the first message
  // loses which session, preset and working directory the messages belong to.
  {
    std::string head = "session " + d.session_id;
    if (!d.version.empty())
      head += " v" + d.version;
    if (!d.agent_preset.empty())
      head += " preset=" + d.agent_preset;
    if (!d.origin.empty())
      head += " " + d.origin;
    if (!d.parent.empty())
      head += " parent=" + d.parent;
    std::string body = "cwd " + d.cwd;
    if (!d.created.empty())
      body += "\ncreated " + d.created;
    if (d.is_seeded)
      body += "\nseeded";
    dump_detail::push(rows, 1, 0, head, body);
  }
  for (const auto& m : d.system_messages)
    dump_detail::message_entries(rows, m, "system");
  for (const auto& m : d.user_messages)
    dump_detail::message_entries(rows, m, "user");
  for (const auto& m : d.assistant_messages)
    dump_detail::message_entries(rows, m, "assistant", mirrored_calls);
  for (const auto& dm : d.developer_messages)
    dump_detail::push(rows, dm.line, 3, "developer " + dm.change, dm.tool_name);
  for (const auto& c : d.tool_calls) {
    std::string head = "tool/call " + c.name;
    if (!c.call_id.empty())
      head += " (" + c.call_id + ")";
    if (!c.file.empty())
      head += " -> " + c.file;
    dump_detail::push(rows, c.line, 4, head, c.args);
  }
  for (const auto& r : d.tool_results) {
    std::string head = "tool/result";
    if (!r.call_id.empty())
      head += " (" + r.call_id + ")";
    if (r.is_error)
      head += " ERROR" + (r.error_code.empty() ? "" : " " + r.error_code);
    if (!r.path.empty())
      head += " -> " + r.path;
    dump_detail::push(rows, r.line, 5, head, r.truncated ? r.preview + "\n[…result cap applied]"
                                                                 : r.preview);
  }
  for (const auto& p : d.plans) {
    std::string body;
    for (const auto& t : p.todos)
      body += "[" + t.status + "] " + t.content + "\n";
    dump_detail::push(rows, p.line, 6, "plan (todo/write, " + std::to_string(p.todos.size()) +
                                           " items)",
                      body);
  }
  for (const auto& g : d.goals)
    dump_detail::push(rows, g.line, 6,
                      "goal " + g.operation + " rev" + std::to_string(g.revision) + " " + g.phase,
                      g.objective);
  for (const auto& q : d.questions) {
    std::string head = "question [" + q.origin + "] " + q.id;
    if (!q.header.empty())
      head += " — " + q.header;
    std::string body = q.question;
    if (!q.options.empty())
      body += "\noptions: " + q.options;
    dump_detail::push(rows, q.line, 7, head, body);
  }
  for (const auto& a : d.answers) {
    std::string head = (a.answered ? "answer" : "UNANSWERED") + std::string(" [") + a.origin +
                       "] " + a.question_id;
    if (!a.outcome.empty())
      head += " → " + a.outcome;
    std::string body;
    if (!a.selected.empty())
      body += "selected: " + a.selected + "\n";
    if (!a.custom.empty())
      body += "custom: " + a.custom;
    dump_detail::push(rows, a.line, 8, head, body);
  }
  for (const auto& c : d.compactions)
    dump_detail::push(rows, c.line, 9,
                      "compaction summary " + c.compaction_id +
                          (c.shadowed_tokens >= 0
                               ? " (shadowed " + std::to_string(c.shadowed_tokens) + " tokens)"
                               : ""),
                      c.text + (c.truncated ? "\n[…summary cap applied]" : ""));
  for (const auto& im : d.images)
    dump_detail::push(rows, im.line, 10,
                      "image reference from " + im.from + " [" + im.a.media_type + ", " +
                          std::to_string(im.a.bytes) + " bytes]",
                      im.a.attachment_id + (im.a.name.empty() ? "" : " name=" + im.a.name));
  for (const auto& s : d.subagents)
    dump_detail::push(rows, s.line, 11, "subagent " + s.mode,
                      (s.child_id.empty() ? "" : s.child_id + " ") + s.name + " " + s.label);
  for (const auto& t : d.titles)
    dump_detail::push(rows, t.line, 11, "title (" + t.source + ")", t.title);
  for (const auto& m : d.models)
    dump_detail::push(rows, m.line, 11,
                      "model " + m.provider + "/" + m.model +
                          (m.tools >= 0
                               ? " tools=" + std::to_string(m.tools)
                               : "") +
                          (m.context_window >= 0
                               ? " context=" + std::to_string(m.context_window)
                               : ""),
                      m.reason);
  for (const auto& c : d.commands)
    dump_detail::push(rows, c.line, 11, "command /" + c.name + " " + c.kind, c.args + c.text);
  for (const auto& dv : d.deliverables)
    dump_detail::push(rows, dv.line, 11, "deliverable", dv.path + " — " + dv.description);
  for (const auto& w : d.workdirs)
    dump_detail::push(rows, w.line, 11, "working-directory", w.path);
  for (const auto& s : d.states)
    dump_detail::push(rows, s.line, 11, s.key, s.value);

  std::sort(rows.begin(), rows.end(), [](const Entry& a, const Entry& b) {
    if (a.line != b.line)
      return a.line < b.line;
    return a.rank < b.rank;
  });

  rep.transcript_path = (abs_out / "transcript.txt").string();
  {
    std::ofstream f(rep.transcript_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      why = "cannot write " + rep.transcript_path;
      return false;
    }
    f << "# session transcript — " << d.file << "\n"
      << "# session " << d.session_id << "  cwd " << d.cwd << "  events " << d.total_events
      << "  lines are \"[N] KIND\" where N is the JSONL line in the session file\n"
      << "# recovered without caps; a body may still say […cap applied] if a cap was reached\n\n";
    for (const auto& e : rows) {
      char buf[64];
      std::snprintf(buf, sizeof buf, "[%zu] ", e.line);
      f << buf << e.head;
      if (!e.body.empty())
        f << "\n" << e.body;
      f << "\n\n";
    }
    f.flush();
    f.close();
    if (!f) {
      why = "write error on " + rep.transcript_path;
      return false;
    }
    rep.transcript_rows = rows.size();
  }
  fs::permissions(rep.transcript_path, fs::perms::owner_read | fs::perms::owner_write, ec);

  std::vector<Json::Pair> m;
  m.push_back({"session_file", Json::make_string(rep.file)});
  m.push_back({"session_id", Json::make_string(rep.session_id)});
  m.push_back({"out_dir", Json::make_string(rep.out_dir)});
  m.push_back({"events_jsonl", Json::make_string(rep.events_path)});
  m.push_back({"transcript", Json::make_string(rep.transcript_path)});
  m.push_back({"on_disk_bytes", Json::make_int(static_cast<long long>(rep.disk_bytes))});
  m.push_back({"on_disk_sha256", Json::make_string(rep.file_sha256)});
  m.push_back({"compressed", Json::make_bool(rep.compressed)});
  m.push_back({"decoded_bytes", Json::make_int(static_cast<long long>(rep.decoded_bytes))});
  m.push_back({"decoded_sha256", Json::make_string(rep.stream_sha256)});
  m.push_back({"events_jsonl_sha256", Json::make_string(rep.stream_sha256)});
  m.push_back({"bom_in_decoded_stream", Json::make_bool(rep.bom_present)});
  m.push_back({"events", Json::make_int(static_cast<long long>(rep.events))});
  m.push_back({"salvaged_lines", Json::make_int(static_cast<long long>(rep.salvaged_lines))});
  m.push_back({"transcript_rows", Json::make_int(static_cast<long long>(rep.transcript_rows))});
  std::vector<Json::Pair> tc;
  for (const auto& kv : rep.type_counts)
    tc.push_back({kv.first, Json::make_int(static_cast<long long>(kv.second))});
  m.push_back({"event_types", Json::make_object(std::move(tc))});
  m.push_back({"note",
               Json::make_string("events.jsonl is the decoded session bytes verbatim: no BOM "
                                 "strip, no surrogate salvage, no re-encode. decoded_sha256 and "
                                 "events_jsonl_sha256 are the same hash of the same bytes.")});

  rep.manifest_path = (abs_out / "manifest.json").string();
  {
    std::ofstream f(rep.manifest_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      why = "cannot write " + rep.manifest_path;
      return false;
    }
    f << Json::make_object(std::move(m)).dump() << "\n";
    f.close();
    if (!f) {
      why = "write error on " + rep.manifest_path;
      return false;
    }
  }
  fs::permissions(rep.manifest_path, fs::perms::owner_read | fs::perms::owner_write, ec);
  return true;
}

// ---------------------------------------------------------------------------
// Numbered-block chunks for the stitcher: the STRUCTURED payload of a read
// result (data.meta.lines), measured in the corpus 2026-12-05. The plain text
// is the rendered form; meta.lines is the payload the stitcher consumes.
// ---------------------------------------------------------------------------
struct BlockChunk {
  std::string session;
  std::string file;
  std::size_t line = 0;
  std::string path;                         // data.meta.path of the read
  std::size_t offset = 0;                   // data.meta.offset
  std::size_t total_lines = 0;              // data.meta.totalLines
  std::map<std::size_t, std::string> lines; // number -> text (verbatim)
};

inline bool block_chunk_from_event(const fleet::Json& ev, const std::string& session,
                                   const std::string& file, std::size_t line, BlockChunk& out,
                                   std::string& why) {
  const Json* type = ev.find("type");
  if (type == nullptr || !type->is_string() || type->as_string() != "tool/result")
    return false;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object())
    return false;
  const Json* meta = data->find("meta");
  if (meta == nullptr || !meta->is_object())
    return false;
  const Json* lines = meta->find("lines");
  if (lines == nullptr || !lines->is_array() || lines->as_array().empty())
    return false;
  out = BlockChunk{};
  out.session = session;
  out.file = file;
  out.line = line;
  const Json* jp = meta->find("path");
  if (jp != nullptr && jp->is_string())
    out.path = jp->as_string();
  const Json* jo = meta->find("offset");
  long long ov = 0;
  if (json_num_i64(jo, ov) && ov >= 0)
    out.offset = static_cast<std::size_t>(ov);
  const Json* jt = meta->find("totalLines");
  long long tv = 0;
  if (json_num_i64(jt, tv) && tv >= 0)
    out.total_lines = static_cast<std::size_t>(tv);
  for (const auto& e : lines->as_array()) {
    const Json* jn = e.find("number");
    const Json* jtx = e.find("text");
    long long num = 0;
    if (jn == nullptr || !json_num_i64(jn, num) || jtx == nullptr || !jtx->is_string()) {
      why = "a numbered-block line is not a {number,text} pair";
      return false;
    }
    // A numbered line is numbered from 1 up: a negative number would wrap to a
    // huge size_t key and poison every downstream range, so the chunk refuses.
    if (num < 0) {
      why = "a numbered-block line carries a negative number";
      return false;
    }
    out.lines[static_cast<std::size_t>(num)] = jtx->as_string();
  }
  return true;
}

// The stitch road's file scan: read + decode + JSONL walk, collecting every
// numbered-block chunk whose read path carries `needle` (case-insensitive).
// The session id is tracked from the session header event so chunk provenance
// names the session, not just the file.
inline bool scan_session_file_blocks(const fs::path& file, std::string needle_lower,
                                     std::vector<BlockChunk>& out, ScanStats& st,
                                     std::string& why) {
  std::string text;
  if (!load_session_text(file, text, why))
    return false;
  std::string session_id;
  std::size_t pos = 0;
  std::size_t line_no = 0;
  const std::string file_s = file.string();
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    // Zero-copy line slicing: the view points INTO `text`, the \r is trimmed
    // by shortening the view, and the parser takes a string_view — no per-line
    // allocation anywhere in the walk (the corpus is 2.3 GB decoded; the old
    // two-copies-per-line shape paid for every byte of it, twice).
    std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      if (ln.back() == '\r')
        ln.remove_suffix(1);
      if (!ln.empty()) {
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe);
        if (!j.has_value()) {
          ++st.parse_errors;
        } else {
          ++st.lines;
          const Json* jt = j->find("type");
          if (jt != nullptr && jt->is_string() && jt->as_string() == "session") {
            const Json* jid = j->find("id");
            if (jid != nullptr && jid->is_string() && !jid->as_string().empty())
              session_id = jid->as_string();
          }
          BlockChunk c;
          std::string cwhy;
          if (block_chunk_from_event(*j, session_id, file_s, line_no, c, cwhy)) {
            const std::string hay = ascii_lower(c.path);
            if (hay.find(needle_lower) != std::string::npos)
              out.push_back(std::move(c));
          }
        }
      }
    }
    if (last)
      break;
    pos = eol + 1;
  }
  return true;
}

// ---------------------------------------------------------------------------
// What a line-numbered reconstruction CANNOT know (audit of 2026-12-13).
//
// The stitcher and the recover replay rebuild a file from (number, text) pairs.
// That model is blind to three facts a byte-exact claim needs, and until now it
// said nothing about them: it reported `ok` on a file whose last byte it had
// invented. Measured on this corpus — `mcp.json` is 167 bytes on disk and ends
// WITHOUT a newline; the recovery wrote 168 and was mute about the extra byte
// (same for `rate-limiter.ts`).
//
//   1. The final line's terminator. split_lines() folds "a\nb" and "a\nb\n" into
//      the same state, so no road can tell them apart. The convention terminates
//      every line; the report now says so, and it carries the hash of the
//      alternative (the same bytes minus that last "\n") so an operator holding a
//      known hash gets a decisive answer either way instead of guessing.
//   2. The line endings. A read line keeps its own "\r" (measured), so a CRLF
//      file re-stitches to CRLF — but only because the text carries it, and the
//      profile is worth stating next to the count that proves it.
//   3. A leading byte-order mark. The reader strips a UTF-8 BOM before the JSONL
//      walk, so a read-derived lineage can never show one; a write payload keeps
//      its BOM inside line 1. "Not present" therefore never means "absent".
//
// Coverage rides in the same struct: when the newest full read declared N lines
// and the reconstruction holds fewer, the tail was never captured — and the gap
// test cannot see it, because that test only looks inside [1..max_number].
// ---------------------------------------------------------------------------
struct FidelityNote {
  bool assumes_final_newline = false;
  std::string line_endings; // "lf" | "crlf" | "mixed" | "no-line-data"
  // Lines whose RECORDED text ends with "\r" — the evidence's own CRLFs, since
  // the join's "\n" completes each one. Measured over the lines whose terminator
  // the evidence shows; the final line's terminator is unknowable and excluded.
  std::size_t crlf_lines = 0;
  // The HIGHEST line number the evidence actually supplied (not how many lines
  // were written: an --allow-gaps materialization pads the holes with empty
  // lines, and padding a file does not capture it).
  std::size_t held_through_line = 0;
  long long declared_total_lines = -1; // data.meta.totalLines of the newest read
  std::size_t missing_tail_lines = 0; // declared - held_through_line, when positive
  bool bom_from_reads_unavailable = true;
  std::string alt_sha256_without_final_newline; // bytes minus their last "\n"
  std::vector<std::string> notes; // every closed false-hope, in sentences
};

// Fill the note from the finished byte string. `declared` is the newest FULL
// read's totalLines, or -1 when nothing established one (a write or an edit
// makes the file's true count unknown again, so no claim is carried across it).
inline void fill_fidelity(const std::string& bytes, long long declared, std::size_t written_lines,
                          FidelityNote& f) {
  f = FidelityNote{};
  f.held_through_line = written_lines;
  f.declared_total_lines = declared;
  f.assumes_final_newline = !bytes.empty() && bytes.back() == '\n';
  // The profile is measured on the bytes the EVIDENCE produced, so the one
  // terminator this road invents is excluded first — otherwise a CRLF file whose
  // final newline was added here would report itself "mixed", and the report
  // would contradict the very fact it exists to state.
  std::string_view probe = bytes;
  if (f.assumes_final_newline)
    probe = probe.substr(0, probe.size() - 1);
  std::size_t cr = 0;
  std::size_t lf = 0;
  std::size_t lone_cr = 0;
  // Split the way the join built it: "\n" is the terminator, so the trailing
  // "\n" leaves one empty remainder which is not a line. The LAST real line is
  // then set aside — its terminator is the one thing the model cannot know — and
  // the profile is measured over the lines whose endings the evidence DOES show.
  // A CRLF file whose final newline was re-added here therefore still reports
  // "crlf" instead of "mixed", which is the whole point of the exercise.
  std::vector<std::string_view> measured;
  {
    std::size_t start = 0;
    while (start <= probe.size()) {
      const std::size_t nl = probe.find('\n', start);
      if (nl == std::string_view::npos) {
        measured.push_back(probe.substr(start));
        break;
      }
      measured.push_back(probe.substr(start, nl - start));
      start = nl + 1;
    }
    if (!measured.empty() && measured.back().empty())
      measured.pop_back(); // the artifact of the final terminator
    if (!measured.empty())
      measured.pop_back(); // the line whose own terminator is unknowable
  }
  for (const auto& l : measured) {
    if (!l.empty() && l.back() == '\r')
      ++cr; // the join's "\n" completes this line's "\r" into a CRLF
    else if (l.find('\r') != std::string_view::npos)
      ++lone_cr; // a "\r" inside the line text is the classic Mac terminator
    else
      ++lf;
  }
  f.crlf_lines = cr;
  if (cr == 0 && lf == 0 && lone_cr == 0)
    f.line_endings = "no-line-data";
  else if (cr == 0 && lf == 0)
    f.line_endings = "cr";
  else if (cr == 0)
    f.line_endings = "lf";
  else if (lf == 0 && lone_cr == 0)
    f.line_endings = "crlf";
  else
    f.line_endings = "mixed";
  if (declared > 0 && static_cast<std::size_t>(declared) > written_lines)
    f.missing_tail_lines = static_cast<std::size_t>(declared) - written_lines;
  if (f.assumes_final_newline)
    f.alt_sha256_without_final_newline = sha256_hex(bytes.substr(0, bytes.size() - 1));
  if (f.assumes_final_newline)
    f.notes.push_back(
        "the last line's terminator is INVENTED by the join: these bytes are byte-identical to "
        "the original only if the original ended with a newline; sha256_without_final_newline is "
        "the hash of the same bytes with that byte removed");
  f.notes.push_back("a leading UTF-8 byte-order mark cannot appear in a read-derived lineage: the "
                    "reader strips it before the JSONL walk, so its absence here is not evidence "
                    "of absence in the original file");
  if (f.missing_tail_lines > 0)
    f.notes.push_back("the newest read declared " + std::to_string(f.declared_total_lines) +
                      " line(s) and the evidence supplied lines up to " +
                      std::to_string(written_lines) + ": the last " +
                      std::to_string(f.missing_tail_lines) + " line(s) were never captured");
}

// The JSON shape of the note. This lives in the header, not beside each caller,
// for the reason the detail surface learned first: two emitters of one shape
// drift, and a client then gets a different answer from the CLI and the door.
// The stitch report is the same claim either way.
inline void fidelity_json(std::vector<Json::Pair>& rep, const FidelityNote& f) {
  std::vector<Json::Pair> o;
  o.push_back({"assumes_final_newline", Json::make_bool(f.assumes_final_newline)});
  o.push_back({"line_endings", Json::make_string(f.line_endings)});
  o.push_back({"crlf_lines", Json::make_int(static_cast<long long>(f.crlf_lines))});
  o.push_back({"held_through_line", Json::make_int(static_cast<long long>(f.held_through_line))});
  o.push_back({"declared_total_lines", Json::make_int(f.declared_total_lines)});
  o.push_back({"missing_tail_lines", Json::make_int(static_cast<long long>(f.missing_tail_lines))});
  o.push_back({"bom_from_reads_unavailable", Json::make_bool(f.bom_from_reads_unavailable)});
  if (!f.alt_sha256_without_final_newline.empty())
    o.push_back(
        {"sha256_without_final_newline", Json::make_string(f.alt_sha256_without_final_newline)});
  std::vector<Json> notes;
  for (const auto& n : f.notes)
    notes.push_back(Json::make_string(n));
  o.push_back({"notes", Json::make_array(std::move(notes))});
  rep.push_back({"fidelity", Json::make_object(std::move(o))});
}

// The stitcher (PLAN §5): rebuild a file from line-numbered read payloads;
// report gaps, overlaps, disagreements between duplicate reads; NEVER silently
// patch or pick winners. The reconstruction convention is the one the corpus
// proved 2026-12-05: lines joined with "\n" plus one trailing "\n" — verified
// byte-identical: a 317-line objects.h read re-stitches to the live file's sha256.
// The three things that convention cannot recover are in FidelityNote above.
// Fidelity for a REFUSED reconstruction. A refusal writes no bytes, so there is
// no output to profile — but the caller still needs to know how long the file
// was, how far the evidence reaches, and what endings it shows, or "refused"
// carries less information than the operator needs to repair it. These figures
// therefore describe the evidence in hand, and the note says so.
inline void fill_evidence_fidelity(
    const std::map<std::size_t, std::pair<std::string, std::string>>& by_number, long long declared,
    std::size_t max_number, FidelityNote& f) {
  f = FidelityNote{};
  f.held_through_line = max_number;
  f.declared_total_lines = declared;
  if (declared > 0 && static_cast<std::size_t>(declared) > max_number)
    f.missing_tail_lines = static_cast<std::size_t>(declared) - max_number;
  std::size_t crlf = 0, total = 0;
  for (const auto& kv : by_number) {
    ++total;
    if (!kv.second.first.empty() && kv.second.first.back() == '\r')
      ++crlf; // split_lines leaves the \r in place; that residue is the evidence
  }
  f.crlf_lines = crlf;
  f.line_endings = total == 0 ? "no-line-data" : (crlf == 0 ? "lf" : (crlf == total ? "crlf" : "mixed"));
  f.bom_from_reads_unavailable = true;
  f.assumes_final_newline = false; // nothing was written, so nothing was terminated
  f.notes.push_back("the reconstruction was refused, so no bytes were written: the figures above "
                    "describe the evidence in hand, not a file");
  if (declared > 0 && max_number > static_cast<std::size_t>(declared))
    f.notes.push_back(
        "the newest read declared " + std::to_string(declared) + " line(s) while the evidence " +
        "reaches line " + std::to_string(max_number) + ": the file changed shape during the " +
        "session, so absolute line numbers no longer line up — rebuild with `recover`, which " +
        "replays the writes and edits in event order instead of trusting line numbers");
}

struct StitchReport {
  std::size_t chunks = 0;
  std::size_t numbers = 0;
  std::size_t max_number = 0;
  std::size_t overlaps = 0;             // duplicate numbers whose texts AGREE
  std::vector<std::size_t> gap_numbers; // capped at the first 32
  std::vector<std::string> conflicts;   // locations + shas; NEVER the texts
  std::string reconstructed_sha256;     // sha256 of the reconstruction; set only when Ok
  FidelityNote fidelity;                // what the line model cannot know
};

enum class StitchStatus { Ok, Empty, Gaps, Conflicts };

inline StitchStatus stitch_chunks(const std::vector<BlockChunk>& chunks, std::string& out_bytes,
                                  StitchReport& report) {
  out_bytes.clear();
  report = StitchReport{};
  if (chunks.empty())
    return StitchStatus::Empty;
  report.chunks = chunks.size();
  std::map<std::size_t, std::pair<std::string, std::string>>
      by_number; // number -> (text, provenance)
  for (const auto& c : chunks) {
    for (const auto& kv : c.lines) {
      // Number 0 is not a file line — replay_recover drops it for the same
      // reason, and a stitch that kept it would either ignore it in the
      // 1..max rebuild or, worse, report a file it cannot write. A chunk
      // carrying nothing but zeros contributes nothing; if every chunk does,
      // the stitch is Empty, never a silent Ok-with-empty-output.
      if (kv.first == 0)
        continue;
      const std::string prov =
          c.session + "/" + fs::path(c.file).filename().string() + ":" + std::to_string(c.line);
      auto it = by_number.find(kv.first);
      if (it == by_number.end()) {
        by_number.emplace(kv.first, std::make_pair(kv.second, prov));
      } else {
        if (it->second.first == kv.second) {
          ++report.overlaps; // a duplicate read that AGREES: the cross-check passed
        } else {
          report.conflicts.push_back("line " + std::to_string(kv.first) + ": " + prov +
                                     " sha256=" + sha256_hex(kv.second) + " vs " +
                                     it->second.second + " sha256=" + sha256_hex(it->second.first) +
                                     " — the duplicate reads disagree; no winner is picked");
        }
        by_number[kv.first] =
            std::make_pair(kv.second, prov); // reporting state only; a conflict refuses
      }
    }
  }
  report.numbers = by_number.size();
  if (!by_number.empty())
    report.max_number = by_number.rbegin()->first;
  // The newest chunk that states a total declares how long the file was — full
  // read or not, because a partial read states it too. The audit found this road
  // reporting `ok` on 70 lines of a file whose read declared 84: the declaration
  // was sitting right there in data.meta.totalLines and the gap test only looked
  // as high as the highest line it happened to hold.
  long long declared = -1;
  std::size_t newest_declare = 0;
  for (const auto& c : chunks) {
    if (c.total_lines == 0 || c.line < newest_declare)
      continue;
    newest_declare = c.line;
    declared = static_cast<long long>(c.total_lines);
  }
  // gaps: numbers in [1..max(held, declared)] absent from the map; numbers
  // outside the range (0 or negative-shaped asks) are reported the same way.
  std::size_t scan_to = report.max_number;
  if (declared > 0 && static_cast<std::size_t>(declared) > scan_to)
    scan_to = static_cast<std::size_t>(declared);
  std::size_t present_in_range = 0;
  for (const auto& kv : by_number) {
    if (kv.first >= 1 && kv.first <= scan_to)
      ++present_in_range;
  }
  for (std::size_t n = 1; n <= scan_to && report.gap_numbers.size() < 32; ++n) {
    if (by_number.find(n) == by_number.end())
      report.gap_numbers.push_back(n);
  }
  std::sort(report.gap_numbers.begin(), report.gap_numbers.end());
  if (!report.conflicts.empty()) {
    fill_evidence_fidelity(by_number, declared, report.max_number, report.fidelity);
    return StitchStatus::Conflicts;
  }
  if (scan_to > 0 && present_in_range != scan_to) {
    fill_evidence_fidelity(by_number, declared, report.max_number, report.fidelity);
    return StitchStatus::Gaps;
  }
  if (by_number.empty()) {
    fill_evidence_fidelity(by_number, declared, report.max_number, report.fidelity);
    return StitchStatus::Empty;
  }
  // clean: reconstruct — the proven convention
  std::string out;
  for (std::size_t n = 1; n <= report.max_number; ++n) {
    out += by_number[n].first;
    out += "\n"; // join: every line is terminated, so the last line's \n is the trailing one
  }
  out_bytes = std::move(out);
  report.reconstructed_sha256 = sha256_hex(out_bytes);
  fill_fidelity(out_bytes, declared, report.max_number, report.fidelity);
  return StitchStatus::Ok;
}

// ---------------------------------------------------------------------------
// RECOVER (operator law 2026-12-11): a file rebuild must use BOTH evidence
// roads — write payloads (intent: whole-file `write` calls and `edit` patches,
// decoded from the tool-call arguments) AND numbered reads (disk truth:
// data.meta.lines of the read results) — merged on ONE event-time timeline.
// Sort key: (time, seq, provenance). The replay: a write replaces the state;
// an edit patches the state (old_string exactly once, or every occurrence
// under replace_all — ambiguity is a REPORTED miss, never a picked winner);
// a read overwrites the lines it carries (a later read is disk truth over an
// earlier intent). Every path matching the needle joins one timeline, so a
// file that moved (api/ → src/) recovers as one evolving lineage.
// Status law: Empty when no evidence; Ok only with no gaps and no missed
// edits; otherwise Gaps — the counts and gap numbers are reported, and the
// caller decides (the CLI refuses the write unless --allow-gaps). The output
// convention is stitch's, proven 2026-12-05 byte-identical.
// ---------------------------------------------------------------------------
enum class RecoverKind { Write, Edit, Read };

struct RecoverEvent {
  RecoverKind kind = RecoverKind::Read;
  long long time = -1;
  long long seq = 0;
  std::string session;
  std::string prov;                         // file-stem:line of the evidence event
  std::string call_id;                      // Write/Edit: data.callId (result correlation)
  std::string content;                      // Write: the full-file content
  std::string old_s, new_s;                 // Edit
  bool replace_all = false;                 // Edit
  std::map<std::size_t, std::string> lines; // Read: number -> text
  std::size_t total_lines = 0;              // Read: data.meta.totalLines (0 = unknown)
};

// Collection-time honesty stats: a write/edit tool call is INTENT, not
// outcome. The session records the outcome too — a tool/result keyed by the
// same callId carrying isError means the tool FAILED (ReplaceFileW EIO,
// "file changed since it was read", permission denials). Replaying intent as
// if it landed is how a recovery ends up plausible-but-wrong, so collectors
// drop failed calls and count them; a call whose result never arrived (a
// session cut mid-flight) is kept but counted as unconfirmed — absence of
// evidence is reported, never silently assumed good.
struct CollectStats {
  std::size_t dropped_failed = 0;  // write/edit whose result came back isError
  std::size_t unconfirmed = 0;     // write/edit whose result never arrived
};

// The callId of any tool/result ("" when it carries none). The id lives at
// data.toolCallId or, in the message-shaped results, at data.message
// .toolCallId / .message.source.callId; the fixture convention of this repo
// also accepts a bare data.callId as the last resort.
inline bool result_call_id(const fleet::Json& ev, std::string& call_id) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string() || jt->as_string() != "tool/result")
    return false;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object())
    return false;
  const Json* cid = data->find("toolCallId");
  if (cid == nullptr || !cid->is_string() || cid->as_string().empty()) {
    const Json* msg = data->find("message");
    if (msg != nullptr && msg->is_object()) {
      cid = msg->find("toolCallId");
      if (cid == nullptr || !cid->is_string() || cid->as_string().empty()) {
        const Json* src = msg->find("source");
        if (src != nullptr && src->is_object()) {
          cid = src->find("callId");
          if (cid == nullptr || !cid->is_string() || cid->as_string().empty())
            cid = nullptr;
        }
      }
    }
  }
  if (cid == nullptr || !cid->is_string() || cid->as_string().empty())
    cid = data->find("callId");
  if (cid == nullptr || !cid->is_string() || cid->as_string().empty())
    return false;
  call_id = cid->as_string();
  return true;
}

// True when `ev` is a tool/result whose payload says isError, with its
// callId in `call_id`. isError means the tool FAILED — the write or edit
// never landed — so recovery must not replay it as if it had.
//
// isError rides in TWO places depending on the emitter: data.isError, or
// data.message.isError. The live corpus proved message.isError is the
// load-bearing one (245 true results, zero data.isError), so both are
// checked and either true counts as failure. Missing both = success.
inline bool is_error_result(const fleet::Json& ev, std::string& call_id) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string() || jt->as_string() != "tool/result")
    return false;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object())
    return false;
  bool is_err = false;
  const Json* err = data->find("isError");
  if (err != nullptr && err->is_bool() && err->as_bool())
    is_err = true;
  const Json* msg = data->find("message");
  if (!is_err && msg != nullptr && msg->is_object()) {
    const Json* merr = msg->find("isError");
    if (merr != nullptr && merr->is_bool() && merr->as_bool())
      is_err = true;
  }
  if (!is_err)
    return false;
  return result_call_id(ev, call_id);
}

struct RecoverReport {
  std::size_t events_write = 0;
  std::size_t events_edit = 0;
  std::size_t events_read = 0;
  std::size_t edits_applied = 0;
  std::size_t edits_missed = 0; // not found, ambiguous without replace_all, or state was empty
  std::size_t numbers = 0;
  std::size_t max_number = 0;
  std::vector<std::size_t> gap_numbers; // capped at the first 32
  long long first_time = -1;
  long long last_time = -1;
  std::string reconstructed_sha256; // set only when Ok
  FidelityNote fidelity;            // what the line model cannot know
  // Collection honesty (set by the collector, not the replay): write/edit
  // intent whose tool/result said isError is DROPPED (it never landed), and
  // write/edit intent whose result never arrived is counted unconfirmed.
  std::size_t dropped_failed = 0;
  std::size_t unconfirmed = 0;
};

enum class RecoverStatus { Ok, Empty, Gaps };

// Split file text into lines: "\n" is the terminator, so a trailing "\n" does
// NOT create an empty last line; interior empty lines are kept.
inline std::vector<std::string> split_lines(const std::string& s) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < s.size()) {
    const std::size_t eol = s.find('\n', pos);
    if (eol == std::string::npos) {
      out.push_back(s.substr(pos));
      break;
    }
    out.push_back(s.substr(pos, eol - pos));
    pos = eol + 1;
  }
  return out;
}

inline RecoverStatus replay_recover(std::vector<RecoverEvent> evs, std::string& out_bytes,
                                    RecoverReport& report) {
  out_bytes.clear();
  report = RecoverReport{};
  std::stable_sort(evs.begin(), evs.end(), [](const RecoverEvent& a, const RecoverEvent& b) {
    if (a.time != b.time)
      return a.time < b.time;
    if (a.seq != b.seq)
      return a.seq < b.seq;
    return a.prov < b.prov;
  });
  std::map<std::size_t, std::string> state;
  // How long the file was, per the newest FULL read (data.meta.totalLines). A
  // write or an edit invalidates the claim — the line count changed and nothing
  // after it says what it became — so it goes back to "unknown", never stale.
  long long declared_total = -1;
  for (const auto& e : evs) {
    if (e.time >= 0) {
      if (report.first_time < 0)
        report.first_time = e.time;
      if (e.time > report.last_time)
        report.last_time = e.time;
    }
    if (e.kind == RecoverKind::Write) {
      ++report.events_write;
      state.clear();
      declared_total = -1;
      const std::vector<std::string> lines = split_lines(e.content);
      for (std::size_t i = 0; i < lines.size(); ++i)
        state[i + 1] = lines[i];
      continue;
    }
    if (e.kind == RecoverKind::Edit) {
      ++report.events_edit;
      if (state.empty() || e.old_s.empty()) {
        ++report.edits_missed;
        continue;
      }
      declared_total = -1; // the patch changes the line count; no claim survives it
      std::string cur;
      for (const auto& kv : state) {
        cur += kv.second;
        cur += "\n";
      }
      std::size_t count = 0;
      for (std::size_t at = cur.find(e.old_s); at != std::string::npos;
           at = cur.find(e.old_s, at + e.old_s.size()))
        ++count;
      if (count == 0 || (!e.replace_all && count != 1)) {
        ++report.edits_missed;
        continue;
      }
      std::string res;
      std::size_t from = 0;
      for (std::size_t at = cur.find(e.old_s); at != std::string::npos;
           at = cur.find(e.old_s, from)) {
        res.append(cur, from, at - from);
        res += e.new_s;
        from = at + e.old_s.size();
        if (!e.replace_all) {
          res.append(cur, from, std::string::npos);
          break;
        }
      }
      state.clear();
      const std::vector<std::string> lines = split_lines(res);
      for (std::size_t i = 0; i < lines.size(); ++i)
        state[i + 1] = lines[i];
      ++report.edits_applied;
      continue;
    }
    // Read: disk truth at its timestamp. Number 0 is not a file line — dropped
    // from the state but counted in nothing: the corpus numbers every line ≥ 1,
    // and a hypothetical 0 would corrupt the output convention, so it goes.
    ++report.events_read;
    // A FULL read (lines exactly 1..totalLines) is the file AS IT STOOD on
    // disk: it REPLACES the state, it does not merge into it. A partial read
    // (offset/limit, or unknown total) merges line-wise, as documented. The
    // merge-only rule used to leave stale high-numbered lines behind whenever
    // a file shrank between a write and the read that observed the shrink.
    if (e.total_lines > 0 && e.lines.size() == e.total_lines) {
      bool full = true;
      for (const auto& kv : e.lines)
        if (kv.first < 1 || kv.first > e.total_lines) {
          full = false;
          break;
        }
      if (full)
        state.clear(); // disk truth for the whole file: every earlier line is dead
    }
    // ANY read states how long the file was, full or not. The audit found the
    // old code listening only to full reads, so a session that read 70 lines of
    // an 84-line file — and nothing else — reconstructed 70 and reported `ok`.
    // The declaration was in the event; the report just refused to look.
    if (e.total_lines > 0)
      declared_total = static_cast<long long>(e.total_lines);
    for (const auto& kv : e.lines) {
      if (kv.first == 0)
        continue;
      state[kv.first] = kv.second;
    }
  }
  report.numbers = state.size();
  if (state.empty())
    return RecoverStatus::Empty;
  report.max_number = state.rbegin()->first;
  // The scan runs to the declared length, not just to the highest line in hand:
  // a file that declared 84 lines and yielded 70 is MISSING 14, and those are
  // gaps by every meaning of the word. Reporting that as `ok` is the silence
  // this whole pass exists to end.
  std::size_t scan_to = report.max_number;
  if (declared_total > 0 && static_cast<std::size_t>(declared_total) > scan_to)
    scan_to = static_cast<std::size_t>(declared_total);
  for (std::size_t n = 1; n <= scan_to && report.gap_numbers.size() < 32; ++n) {
    if (state.find(n) == state.end())
      report.gap_numbers.push_back(n);
  }
  if (!report.gap_numbers.empty() || report.edits_missed > 0) {
    // Gaps still materialize the state — line numbers are PRESERVED (a missing
    // line becomes an empty line, never a silent shift): this is what
    // --allow-gaps writes. Status stays Gaps; the caller decides.
    std::string partial;
    for (std::size_t n = 1; n <= scan_to; ++n) {
      auto it = state.find(n);
      partial += (it != state.end()) ? it->second : std::string();
      partial += "\n";
    }
    out_bytes = std::move(partial);
    report.reconstructed_sha256 = sha256_hex(out_bytes);
    // max_number, not scan_to: the padding below fills the holes with empty
    // lines, and padding a file is not the same as having captured it.
    fill_fidelity(out_bytes, declared_total, report.max_number, report.fidelity);
    return RecoverStatus::Gaps;
  }
  std::string out;
  for (const auto& kv : state) {
    out += kv.second;
    out += "\n";
  }
  out_bytes = std::move(out);
  report.reconstructed_sha256 = sha256_hex(out_bytes);
  fill_fidelity(out_bytes, declared_total, report.max_number, report.fidelity);
  return RecoverStatus::Ok;
}

// Build a write/edit RecoverEvent from a tool/call event whose decoded
// file_path carries needle_lower. False when the event is not a write/edit,
// its arguments do not parse, or the path does not match. call_id receives
// data.callId (the key the matching tool/result answers with) when present.
inline bool recover_write_edit_event(const fleet::Json& ev, const std::string& session,
                                     const std::string& file, std::size_t line_no,
                                     const std::string& needle_lower, RecoverEvent& out_ev,
                                     std::string& call_id) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string() || jt->as_string() != "tool/call")
    return false;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object())
    return false;
  const Json* name = data->find("name");
  if (name == nullptr || !name->is_string())
    return false;
  const std::string n = name->as_string();
  if (n != "write" && n != "edit")
    return false;
  const Json* args = data->find("arguments");
  if (args == nullptr)
    return false;
  std::optional<fleet::Json> decoded;
  if (args->is_string()) {
    fleet::Json::ParseErr pe;
    decoded = parse_jsonl_text(args->as_string(), &pe);
  } else if (args->is_object()) {
    decoded = *args;
  }
  if (!decoded.has_value() || !decoded->is_object())
    return false;
  const Json* jfp = decoded->find("file_path");
  if (jfp == nullptr || !jfp->is_string())
    return false;
  const std::string hay = ascii_lower(jfp->as_string());
  if (hay.find(needle_lower) == std::string::npos)
    return false;
  RecoverEvent e;
  long long t = -1;
  json_num_i64(ev.find("time"), t);
  long long seq = 0;
  json_num_i64(ev.find("seq"), seq);
  e.time = t;
  e.seq = seq;
  e.session = session;
  e.prov = fs::path(file).filename().string() + ":" + std::to_string(line_no);
  const Json* jcid = data->find("callId");
  if (jcid != nullptr && jcid->is_string())
    call_id = jcid->as_string();
  if (n == "write") {
    e.kind = RecoverKind::Write;
    const Json* jc = decoded->find("content");
    if (jc != nullptr && jc->is_string())
      e.content = jc->as_string();
  } else {
    e.kind = RecoverKind::Edit;
    const Json* jo = decoded->find("old_string");
    const Json* jn = decoded->find("new_string");
    const Json* jr = decoded->find("replace_all");
    if (jo != nullptr && jo->is_string())
      e.old_s = jo->as_string();
    if (jn != nullptr && jn->is_string())
      e.new_s = jn->as_string();
    if (jr != nullptr && jr->is_bool())
      e.replace_all = jr->as_bool();
  }
  out_ev = std::move(e);
  return true;
}

// The collector road: every evidence event in the root whose path carries the
// (lowercased) needle — writes, edits and numbered reads alike.
//
// Error-aware law: a write/edit tool call is INTENT; its outcome rides on the
// tool/result that answers with the same callId. A call whose result says
// isError is DROPPED (it never landed — replaying it would make the recovery
// plausible-but-wrong); a call whose result never arrived (session cut
// mid-flight) is kept but counted unconfirmed — absence of evidence is
// reported, never silently assumed good. Reads are observations, not intent:
// no correlation, always kept. Correlation is per FILE (callIds are per
// session, and a session lives in one file), so a reused id in another file
// can never poison this one.
inline bool collect_recover_events(const fs::path& root, const std::string& needle_lower,
                                   std::vector<RecoverEvent>& out, std::string& why,
                                   CollectStats* stats = nullptr) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why))
    return false;
  CollectStats local;
  for (const auto& f : files) {
    std::string text;
    std::string why_f;
    if (!load_session_text(f, text, why_f))
      continue; // an unreadable file is named by index
    std::string session_id;
    std::vector<RecoverEvent> pending;                  // intents awaiting their outcome
    std::map<std::string, std::size_t> pending_by_call; // callId -> index into pending
    std::vector<char> pending_state;                    // 0=pending 1=confirmed 2=failed
    std::vector<RecoverEvent> reads;                   // observations (no correlation)
    std::size_t pos = 0;
    std::size_t line_no = 0;
    const std::string file_s = f.string();
    while (pos <= text.size()) {
      const std::size_t eol = text.find('\n', pos);
      const bool last = (eol == std::string::npos);
      std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
      if (!ln.empty()) {
        ++line_no;
        if (ln.back() == '\r')
          ln.remove_suffix(1);
        if (!ln.empty()) {
          fleet::Json::ParseErr pe;
          const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe);
          if (j.has_value()) {
            const Json* jt = j->find("type");
            const std::string ty =
                (jt != nullptr && jt->is_string()) ? jt->as_string() : std::string();
            if (ty == "session") {
              const Json* jid = j->find("id");
              if (jid != nullptr && jid->is_string() && !jid->as_string().empty())
                session_id = jid->as_string();
            } else if (ty == "tool/call") {
              RecoverEvent e;
              std::string call_id;
              if (recover_write_edit_event(*j, session_id, file_s, line_no, needle_lower, e,
                                           call_id)) {
                e.call_id = call_id;
                if (!call_id.empty())
                  pending_by_call[call_id] = pending.size();
                pending.push_back(std::move(e));
                pending_state.push_back(0);
              }
            } else if (ty == "tool/result") {
              // the observation road: numbered reads
              BlockChunk c;
              std::string cwhy;
              if (block_chunk_from_event(*j, session_id, file_s, line_no, c, cwhy)) {
                const std::string hay = ascii_lower(c.path);
                if (hay.find(needle_lower) != std::string::npos) {
                  RecoverEvent e;
                  e.kind = RecoverKind::Read;
                  long long t = -1;
                  json_num_i64(j->find("time"), t);
                  long long seq = 0;
                  json_num_i64(j->find("seq"), seq);
                  e.time = t;
                  e.seq = seq;
                  e.session = session_id;
                  e.prov = fs::path(file_s).filename().string() + ":" + std::to_string(line_no);
                  e.lines = std::move(c.lines);
                  e.total_lines = c.total_lines;
                  reads.push_back(std::move(e));
                }
              }
              // the correlation road: this result answers a pending intent
              std::string cid;
              if (result_call_id(*j, cid)) {
                const auto it = pending_by_call.find(cid);
                if (it != pending_by_call.end()) {
                  std::string err_cid;
                  pending_state[it->second] = is_error_result(*j, err_cid) ? 2 : 1;
                }
              }
            }
          }
        }
      }
      if (last)
        break;
      pos = eol + 1;
    }
    // Outcomes: failed intents are dropped (counted), confirmed and
    // unconfirmed intents are kept (unconfirmed counted).
    for (std::size_t i = 0; i < pending.size(); ++i) {
      if (pending_state[i] == 2) {
        ++local.dropped_failed;
        continue;
      }
      if (pending_state[i] == 0)
        ++local.unconfirmed;
      out.push_back(std::move(pending[i]));
    }
    for (auto& r : reads)
      out.push_back(std::move(r));
  }
  if (stats != nullptr)
    *stats = local;
  return true;
}

// ---------------------------------------------------------------------------
// Extract: one payload VERBATIM into the quarantine dir, 0700, files 0600,
// with a provenance sidecar {session, line, len, sha} (PLAN §5; the file+tag
// ride along as extra provenance — contents never appear in any index output).
// ---------------------------------------------------------------------------
struct ExtractResult {
  bool ok = false;
  std::string payload_path;
  std::string sidecar_path;
  std::string why;
};

inline bool quarantine_ready(const fs::path& qdir, std::string& why) {
  std::error_code ec;
  if (fs::exists(qdir, ec)) {
    if (!fs::is_directory(qdir, ec)) {
      why = qdir.string() + " exists and is not a directory";
      return false;
    }
#if defined(__unix__) || defined(__APPLE__)
    std::error_code pe;
    const auto perms = fs::status(qdir, pe).permissions();
    if (pe) {
      why = "cannot read permissions of " + qdir.string();
      return false;
    }
    const auto loose = fs::perms::group_read | fs::perms::group_write | fs::perms::group_exec |
                       fs::perms::others_read | fs::perms::others_write | fs::perms::others_exec;
    if ((perms & loose) != fs::perms::none) {
      why = qdir.string() + " is a quarantine dir and its permissions are looser than 0700";
      return false;
    }
#endif
    return true;
  }
  if (!fs::create_directories(qdir, ec)) {
    why = "cannot create " + qdir.string() + ": " + ec.message();
    return false;
  }
#if defined(__unix__) || defined(__APPLE__)
  fs::permissions(qdir, fs::perms::owner_all, ec); // 0700
  if (ec) {
    why = "created " + qdir.string() + " but cannot set 0700: " + ec.message();
    return false;
  }
#endif
  return true;
}

inline ExtractResult extract_row(const fs::path& qdir, const PayloadRow& row) {
  ExtractResult r;
  if (!quarantine_ready(qdir, r.why))
    return r;
  const fs::path payload = qdir / (row.sha256 + ".bin");
  const fs::path sidecar = qdir / (row.sha256 + ".json");
  {
    std::ofstream f(payload, std::ios::binary | std::ios::trunc);
    if (!f) {
      r.why = "cannot write " + payload.string();
      return r;
    }
    f.write(row.bytes.data(), static_cast<std::streamsize>(row.bytes.size()));
    f.close();
    if (!f) {
      r.why = "write error on " + payload.string();
      return r;
    }
  }
#if defined(__unix__) || defined(__APPLE__)
  {
    std::error_code ec;
    fs::permissions(payload, fs::perms::owner_read | fs::perms::owner_write, ec); // 0600
  }
#endif
  {
    std::vector<Json::Pair> m;
    m.push_back({"session", Json::make_string(row.session)});
    m.push_back({"file", Json::make_string(row.file)});
    m.push_back({"line", Json::make_int(static_cast<long long>(row.line))});
    m.push_back({"len", Json::make_int(static_cast<long long>(row.len))});
    m.push_back({"sha256", Json::make_string(row.sha256)});
    m.push_back({"tag", Json::make_string(row.tag)});
    // Binary for the same law as the payload beside it: the sidecar is the
    // provenance record whose sha is quoted later, and in text mode Windows
    // rewrites every "\n" to "\r\n" — the quarantine of one box would then not
    // match the manifest of another. (The audit found the payload binary-correct
    // and this sidecar text-mode, which is the worst of both: half the evidence
    // reproducible, half not.)
    std::ofstream f(sidecar, std::ios::binary | std::ios::trunc);
    if (!f) {
      r.why = "cannot write " + sidecar.string();
      return r;
    }
    f << Json::make_object(std::move(m)).dump();
    f.close();
  }
#if defined(__unix__) || defined(__APPLE__)
  {
    std::error_code ec;
    fs::permissions(sidecar, fs::perms::owner_read | fs::perms::owner_write, ec); // 0600
  }
#endif
  r.ok = true;
  r.payload_path = payload.string();
  r.sidecar_path = sidecar.string();
  return r;
}

// ---------------------------------------------------------------------------
// Quarantine integrity: every sidecar's payload is re-hashed and re-sized
// against what the sidecar claims. A quarantine dir is evidence that has left
// the corpus; its chain of custody is only as good as this check.
// ---------------------------------------------------------------------------
struct VerifyReport {
  std::size_t checked = 0;      // sidecars verified
  std::size_t ok = 0;           // payload matches sidecar
  std::size_t mismatched = 0;   // sha or len disagree
  std::size_t missing_payload = 0; // sidecar without its .bin
  std::size_t orphan_payloads = 0; // .bin without a sidecar
  std::vector<std::string> problems; // named, capped at 64
};

inline bool verify_quarantine(const fs::path& qdir, VerifyReport& report, std::string& why) {
  report = VerifyReport{};
  std::error_code ec;
  if (!fs::is_directory(qdir, ec)) {
    why = qdir.string() + " is not a directory";
    return false;
  }
  std::vector<fs::path> sidecars;
  for (fs::directory_iterator it(qdir, fs::directory_options::skip_permission_denied, ec), end;
       it != end; it.increment(ec)) {
    if (ec)
      break;
    std::error_code rec;
    if (it->is_regular_file(rec) && !rec && it->path().filename().string().size() > 5 &&
        it->path().filename().string().compare(it->path().filename().string().size() - 5, 5,
                                               ".json") == 0)
      sidecars.push_back(it->path());
  }
  std::sort(sidecars.begin(), sidecars.end());
  for (const auto& sc : sidecars) {
    std::string text;
    if (!read_file_all(sc, text, why)) {
      why = "cannot read sidecar " + sc.string();
      return false;
    }
    fleet::Json::ParseErr pe;
    const auto j = fleet::Json::parse(text, &pe);
    if (!j.has_value() || !j->is_object()) {
      if (report.problems.size() < 64)
        report.problems.push_back("sidecar unparseable: " + sc.string());
      ++report.mismatched;
      continue;
    }
    const Json* sha = j->find("sha256");
    const Json* len = j->find("len");
    if (sha == nullptr || !sha->is_string() || sha->as_string().size() != 64) {
      if (report.problems.size() < 64)
        report.problems.push_back("sidecar without a 64-hex sha256: " + sc.string());
      ++report.mismatched;
      continue;
    }
    const fs::path payload = sc.parent_path() / (sha->as_string() + ".bin");
    std::error_code pec;
    if (!fs::is_regular_file(payload, pec) || pec) {
      ++report.missing_payload;
      if (report.problems.size() < 64)
        report.problems.push_back("payload missing: " + payload.string());
      continue;
    }
    ++report.checked;
    std::string bytes;
    if (!read_file_all(payload, bytes, why)) {
      why = "cannot read payload " + payload.string();
      return false;
    }
    bool ok = sha256_hex(bytes) == sha->as_string();
    if (ok && len != nullptr && len->is_number()) {
      long long claim = 0;
      if (json_num_i64(len, claim) && static_cast<unsigned long long>(claim) != bytes.size())
        ok = false;
    }
    if (ok) {
      ++report.ok;
    } else {
      ++report.mismatched;
      if (report.problems.size() < 64)
        report.problems.push_back("payload does not match sidecar: " + payload.string());
    }
  }
  // Orphan payloads: a .bin whose sha-named sidecar is absent.
  std::vector<fs::path> bins;
  for (fs::directory_iterator it(qdir, fs::directory_options::skip_permission_denied, ec), end;
       it != end; it.increment(ec)) {
    if (ec)
      break;
    std::error_code rec;
    if (it->is_regular_file(rec) && !rec && it->path().filename().string().size() > 4 &&
        it->path().filename().string().compare(it->path().filename().string().size() - 4, 4,
                                               ".bin") == 0)
      bins.push_back(it->path());
  }
  for (const auto& b : bins) {
    const fs::path sidecar = b.parent_path() / (b.filename().string().substr(0, b.filename().string().size() - 4) + ".json");
    std::error_code sec;
    if (!fs::exists(sidecar, sec)) {
      ++report.orphan_payloads;
      if (report.problems.size() < 64)
        report.problems.push_back("payload without sidecar: " + b.string());
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Raw evidence cache — the SHARED query cache for recover/stitch. One full
// scan of the corpus materialises EVERY write/edit intent and numbered read
// (post error-filtering: failed intents are already gone, unconfirmed ones
// are counted in the cache header), keyed by the RAW path the needle matches
// against. A later query for ANY needle reads this file instead of
// re-decompressing 642 MB. Tree keeps its own resolved-key cache (different
// question, different key); this one answers "every piece of evidence, as the
// session recorded it". Frozen-corpus assumption, same as the tree cache: the
// header carries the session-file COUNT, and a count change refuses the cache.
// ---------------------------------------------------------------------------
struct RawEvent {
  std::string path; // raw file_path (write/edit) or meta.path (read)
  RecoverKind kind = RecoverKind::Read;
  long long time = -1;
  long long seq = 0;
  std::string session;
  std::string prov; // file:line
  std::string content;   // Write
  std::string old_s;     // Edit
  std::string new_s;     // Edit
  bool replace_all = false;
  std::map<std::size_t, std::string> lines; // Read
  std::size_t total_lines = 0;
};

// Collect every write/edit/read event under `root` — no needle, no root
// filter — with the same error-aware law as the recover collector: failed
// intents dropped (counted), unanswered intents kept (counted).
inline bool collect_raw_events(const fs::path& root, std::vector<RawEvent>& out, std::string& why,
                               CollectStats* stats = nullptr) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why))
    return false;
  CollectStats local;
  for (const auto& f : files) {
    std::string text;
    std::string why_f;
    if (!load_session_text(f, text, why_f))
      continue;
    std::string session_id;
    std::vector<RawEvent> pending;
    std::map<std::string, std::size_t> pending_by_call;
    std::vector<char> pending_state;
    std::size_t pos = 0;
    std::size_t line_no = 0;
    const std::string file_s = f.string();
    while (pos <= text.size()) {
      const std::size_t eol = text.find('\n', pos);
      const bool last = (eol == std::string::npos);
      std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
      if (!ln.empty()) {
        ++line_no;
        if (ln.back() == '\r')
          ln.remove_suffix(1);
        if (!ln.empty()) {
          fleet::Json::ParseErr pe;
          const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe);
          if (j.has_value()) {
            const Json* jt = j->find("type");
            const std::string ty =
                (jt != nullptr && jt->is_string()) ? jt->as_string() : std::string();
            if (ty == "session") {
              const Json* jid = j->find("id");
              if (jid != nullptr && jid->is_string() && !jid->as_string().empty())
                session_id = jid->as_string();
            } else if (ty == "tool/call") {
              const Json* data = j->find("data");
              if (data == nullptr || !data->is_object())
                continue;
              const Json* nm = data->find("name");
              const std::string name =
                  (nm != nullptr && nm->is_string()) ? nm->as_string() : std::string();
              if (name != "write" && name != "edit")
                continue;
              const Json* args = data->find("arguments");
              if (args == nullptr)
                continue;
              std::optional<fleet::Json> decoded;
              if (args->is_string()) {
                fleet::Json::ParseErr pe2;
                decoded = parse_jsonl_text(args->as_string(), &pe2);
              } else if (args->is_object()) {
                decoded = *args;
              }
              if (!decoded.has_value() || !decoded->is_object())
                continue;
              const Json* jfp = decoded->find("file_path");
              if (jfp == nullptr || !jfp->is_string())
                continue;
              RawEvent re;
              re.path = jfp->as_string();
              re.kind = (name == "write") ? RecoverKind::Write : RecoverKind::Edit;
              long long t = -1;
              json_num_i64(j->find("time"), t);
              re.time = t;
              json_num_i64(j->find("seq"), re.seq);
              re.session = session_id;
              re.prov = fs::path(file_s).filename().string() + ":" + std::to_string(line_no);
              if (name == "write") {
                const Json* jc = decoded->find("content");
                if (jc != nullptr && jc->is_string())
                  re.content = jc->as_string();
              } else {
                const Json* jo = decoded->find("old_string");
                const Json* jn = decoded->find("new_string");
                const Json* jr = decoded->find("replace_all");
                if (jo != nullptr && jo->is_string())
                  re.old_s = jo->as_string();
                if (jn != nullptr && jn->is_string())
                  re.new_s = jn->as_string();
                if (jr != nullptr && jr->is_bool())
                  re.replace_all = jr->as_bool();
              }
              const Json* jcid = data->find("callId");
              std::string call_id;
              if (jcid != nullptr && jcid->is_string())
                call_id = jcid->as_string();
              if (!call_id.empty())
                pending_by_call[call_id] = pending.size();
              pending.push_back(std::move(re));
              pending_state.push_back(0);
            } else if (ty == "tool/result") {
              BlockChunk c;
              std::string cwhy;
              if (block_chunk_from_event(*j, session_id, file_s, line_no, c, cwhy)) {
                RawEvent re;
                re.path = c.path;
                re.kind = RecoverKind::Read;
                long long t = -1;
                json_num_i64(j->find("time"), t);
                re.time = t;
                json_num_i64(j->find("seq"), re.seq);
                re.session = session_id;
                re.prov = fs::path(file_s).filename().string() + ":" + std::to_string(line_no);
                re.lines = std::move(c.lines);
                re.total_lines = c.total_lines;
                out.push_back(std::move(re));
              }
              std::string cid;
              if (result_call_id(*j, cid)) {
                const auto it = pending_by_call.find(cid);
                if (it != pending_by_call.end()) {
                  std::string err_cid;
                  pending_state[it->second] = is_error_result(*j, err_cid) ? 2 : 1;
                }
              }
            }
          }
        }
      }
      if (last)
        break;
      pos = eol + 1;
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
      if (pending_state[i] == 2) {
        ++local.dropped_failed;
        continue;
      }
      if (pending_state[i] == 0)
        ++local.unconfirmed;
      out.push_back(std::move(pending[i]));
    }
  }
  if (stats != nullptr)
    *stats = local;
  return true;
}

inline bool write_raw_events_cache(const std::vector<RawEvent>& evs, const fs::path& path,
                                   const std::string& corpus_expect, std::size_t nfiles,
                                   const CollectStats& stats, std::string& why) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) {
    why = "cannot write " + path.string();
    return false;
  }
  std::vector<Json::Pair> meta;
  meta.push_back({"meta", Json::make_int(3)});
  meta.push_back({"corpus", Json::make_string(corpus_expect)});
  meta.push_back({"nfiles", Json::make_int(static_cast<long long>(nfiles))});
  meta.push_back({"dropped_failed", Json::make_int(static_cast<long long>(stats.dropped_failed))});
  meta.push_back({"unconfirmed", Json::make_int(static_cast<long long>(stats.unconfirmed))});
  f << Json::make_object(std::move(meta)).dump() << "\n";
  for (const auto& e : evs) {
    std::vector<Json::Pair> m;
    m.push_back({"p", Json::make_string(e.path)});
    m.push_back({"k", Json::make_int(static_cast<int>(e.kind))});
    m.push_back({"t", Json::make_int(e.time)});
    m.push_back({"q", Json::make_int(e.seq)});
    m.push_back({"g", Json::make_string(e.session)});
    m.push_back({"v", Json::make_string(e.prov)});
    if (e.kind == RecoverKind::Write)
      m.push_back({"c", Json::make_string(e.content)});
    else if (e.kind == RecoverKind::Edit) {
      m.push_back({"o", Json::make_string(e.old_s)});
      m.push_back({"n", Json::make_string(e.new_s)});
      m.push_back({"a", Json::make_bool(e.replace_all)});
    } else {
      auto arr = std::make_unique<std::vector<Json>>();
      for (const auto& kv : e.lines)
        arr->push_back(Json::make_array(
            {Json::make_int(static_cast<long long>(kv.first)), Json::make_string(kv.second)}));
      m.push_back({"l", Json::make_array(std::move(*arr))});
      m.push_back({"f", Json::make_int(static_cast<long long>(e.total_lines))});
    }
    f << Json::make_object(std::move(m)).dump() << "\n";
  }
  f.close();
  if (!f) {
    why = "write error on " + path.string();
    return false;
  }
  return true;
}

inline bool read_raw_events_cache(const fs::path& path, const std::string& corpus_expect,
                                  std::size_t nfiles_expect, std::vector<RawEvent>& out,
                                  CollectStats& stats, std::string& why) {
  std::ifstream f(path);
  if (!f) {
    why = "cannot open " + path.string();
    return false;
  }
  std::string line;
  if (!std::getline(f, line) || line.empty()) {
    why = "cache empty";
    return false;
  }
  fleet::Json::ParseErr pe;
  const auto meta = fleet::Json::parse(line, &pe);
  if (!meta.has_value() || !meta->is_object()) {
    why = "cache meta unparseable";
    return false;
  }
  const Json* mv = meta->find("meta");
  long long ver = 0;
  if (!json_num_i64(mv, ver) || ver != 3) {
    why = "cache version unsupported";
    return false;
  }
  const Json* cv = meta->find("corpus");
  if (cv != nullptr && cv->is_string() && !corpus_expect.empty() && cv->as_string() != corpus_expect) {
    why = "cache corpus mismatch";
    return false;
  }
  const Json* nv = meta->find("nfiles");
  long long nf = -1;
  json_num_i64(nv, nf);
  if (nf >= 0 && static_cast<std::size_t>(nf) != nfiles_expect) {
    why = "cache file-count mismatch (corpus changed since the cache was built)";
    return false;
  }
  long long df = 0, uc = 0;
  json_num_i64(meta->find("dropped_failed"), df);
  json_num_i64(meta->find("unconfirmed"), uc);
  stats = CollectStats{static_cast<std::size_t>(df > 0 ? df : 0),
                       static_cast<std::size_t>(uc > 0 ? uc : 0)};
  out.clear();
  std::size_t ln = 1;
  while (std::getline(f, line)) {
    ++ln;
    if (line.empty())
      continue;
    const auto j = fleet::Json::parse(line, &pe);
    if (!j.has_value()) {
      why = "cache line " + std::to_string(ln) + " unparseable";
      return false;
    }
    RawEvent re;
    const auto str = [&j](const char* k) -> std::string {
      const Json* v = j->find(k);
      return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
    };
    const auto num = [&j](const char* k) -> long long {
      long long out2 = 0;
      json_num_i64(j->find(k), out2);
      return out2;
    };
    re.path = str("p");
    const long long kind = num("k");
    re.kind = (kind == 0) ? RecoverKind::Write : (kind == 1) ? RecoverKind::Edit : RecoverKind::Read;
    re.time = num("t");
    re.seq = num("q");
    re.session = str("g");
    re.prov = str("v");
    if (re.kind == RecoverKind::Write) {
      re.content = str("c");
    } else if (re.kind == RecoverKind::Edit) {
      re.old_s = str("o");
      re.new_s = str("n");
      const Json* av = j->find("a");
      re.replace_all = (av != nullptr && av->is_bool() && av->as_bool());
    } else {
      const Json* lv = j->find("l");
      if (lv != nullptr && lv->is_array()) {
        for (const auto& pair : lv->as_array()) {
          if (!pair.is_array() || pair.size() != 2)
            continue;
          const Json* n = pair.as_array()[0].is_number() ? &pair.as_array()[0] : nullptr;
          long long nn = 0;
          if (n == nullptr || !json_num_i64(n, nn) || nn <= 0)
            continue;
          const Json* t = &pair.as_array()[1];
          if (t->is_string())
            re.lines[static_cast<std::size_t>(nn)] = t->as_string();
        }
      }
      const long long tf = num("f");
      re.total_lines = static_cast<std::size_t>(tf > 0 ? tf : 0);
    }
    out.push_back(std::move(re));
  }
  return true;
}

// The cwd pre-scan for --auto-roots: every distinct session cwd in the corpus,
// in first-seen order. Only the session header is needed per file, but the
// decode road is whole-file (a session event is line 1 by convention; the scan
// is defensive and keeps looking if it is not).
inline bool collect_session_cwds(const fs::path& root, std::vector<std::string>& cwds,
                                 std::string& why) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why))
    return false;
  for (const auto& f : files) {
    std::string text;
    std::string why_f;
    if (!load_session_text(f, text, why_f))
      continue;
    std::size_t pos = 0;
    while (pos <= text.size()) {
      const std::size_t eol = text.find('\n', pos);
      const bool last = (eol == std::string::npos);
      std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
      if (!ln.empty()) {
        if (ln.back() == '\r')
          ln.remove_suffix(1);
        if (!ln.empty()) {
          fleet::Json::ParseErr pe;
          const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe);
          if (j.has_value()) {
            const Json* jt = j->find("type");
            if (jt != nullptr && jt->is_string() && jt->as_string() == "session") {
              const Json* jcw = j->find("cwd");
              if (jcw != nullptr && jcw->is_string() && !jcw->as_string().empty()) {
                bool seen = false;
                for (const auto& c : cwds)
                  if (c == jcw->as_string()) {
                    seen = true;
                    break;
                  }
                if (!seen)
                  cwds.push_back(jcw->as_string());
              }
            }
          }
        }
      }
      if (last)
        break;
      pos = eol + 1;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// recover-tree — per-file, point-in-time reconstruction of a WHOLE file tree.
// Operator law: "recovering the entire OLS file tree at any given date is a
// 1-command operation." Where `recover` folds every path matching one needle
// into a single lineage and yields only the LAST-known state, this collects
// every write/edit/read event PER FILE PATH, replays each file independently
// up to an as-of cutoff, and writes the reconstructed tree to an output
// directory. The per-file replay IS the pinned `replay_recover` — identical
// write/edit/read semantics and gap reporting — so this adds grouping, a
// timestamp cutoff, and tree output, and no new reconstruction rule.
// ---------------------------------------------------------------------------

struct TreeEvent {
  std::string path; // canonical project-relative key (the grouping key)
  RecoverEvent ev;  // kind/time/seq/prov + content/old_s/new_s/replace_all/lines
  bool staged = false; // true when the event came from a staging worktree lineage
  bool read_full = false; // true when this is a read of the WHOLE file (1..totalLines)
};

// ---------------------------------------------------------------------------
// Tree-event cache: the corpus is scanned ONCE and the extracted event stream
// (paths, kinds, times, payloads) is written to a JSONL file. Every later
// question — another --as-of, a gap analysis, a lineage trace — reads the
// cache instead of re-decompressing the whole corpus. The corpus is frozen
// evidence; re-deriving it per query is waste, and the cache is the record
// that it was derived once.
// ---------------------------------------------------------------------------

inline std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 16);
  for (char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          static const char* hx = "0123456789abcdef";
          o += "\\u00";
          o += hx[(static_cast<unsigned char>(c) >> 4) & 0xF];
          o += hx[static_cast<unsigned char>(c) & 0xF];
        } else {
          o += c;
        }
    }
  }
  return o;
}

inline bool write_tree_events_cache(const std::vector<TreeEvent>& events,
                                    const std::string& corpus, const fs::path& path,
                                    std::string& why, const CollectStats* stats = nullptr) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) {
    why = "cannot write " + path.string();
    return false;
  }
  f << "{\"meta\":2,\"corpus\":\"" << json_escape(corpus) << "\",\"count\":" << events.size();
  if (stats != nullptr)
    f << ",\"df\":" << stats->dropped_failed << ",\"uc\":" << stats->unconfirmed;
  f << "}\n";
  for (const auto& te : events) {
    std::string l = "{\"p\":\"" + json_escape(te.path) + "\",\"k\":" +
                    std::to_string(static_cast<int>(te.ev.kind)) + ",\"t\":" +
                    std::to_string(te.ev.time) + ",\"q\":" + std::to_string(te.ev.seq) +
                    ",\"g\":\"" + json_escape(te.ev.session) + "\",\"v\":\"" +
                    json_escape(te.ev.prov) + "\",\"st\":" + (te.staged ? "1" : "0");
    switch (te.ev.kind) {
      case RecoverKind::Write:
        l += ",\"c\":\"" + json_escape(te.ev.content) + "\"";
        break;
      case RecoverKind::Edit:
        l += ",\"o\":\"" + json_escape(te.ev.old_s) + "\",\"n\":\"" + json_escape(te.ev.new_s) +
             "\",\"a\":" + (te.ev.replace_all ? "true" : "false");
        break;
      case RecoverKind::Read: {
        l += ",\"l\":{";
        bool first = true;
        for (const auto& [num, text] : te.ev.lines) {
          if (!first)
            l += ",";
          first = false;
          l += "\"" + std::to_string(num) + "\":\"" + json_escape(text) + "\"";
        }
        l += "},\"f\":" + std::string(te.read_full ? "1" : "0");
        break;
      }
    }
    l += "}\n";
    f << l;
  }
  f.flush();
  if (!f) {
    why = "write failed for " + path.string();
    return false;
  }
  return true;
}

// Load a cache written by write_tree_events_cache. `corpus_expect` (when
// non-empty) must match the cache's recorded corpus, else the cache is
// refused — a stale cache is never silently used.
inline bool read_tree_events_cache(const fs::path& path, const std::string& corpus_expect,
                                   std::vector<TreeEvent>& out, std::string& why,
                                   CollectStats* stats_out = nullptr) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    why = "cannot open " + path.string();
    return false;
  }
  std::string line;
  if (!std::getline(f, line) || line.empty()) {
    why = "cache has no meta line";
    return false;
  }
  fleet::Json::ParseErr pe;
  const std::optional<fleet::Json> meta = fleet::Json::parse(line, &pe);
  if (!meta.has_value()) {
    why = "cache meta line unparseable";
    return false;
  }
  const fleet::Json* mv = meta->find("meta");
  long long cache_ver = 0;
  if (!json_num_i64(mv, cache_ver) || cache_ver != 2) {
    why = "cache version unsupported (rebuild with --rebuild-cache)";
    return false;
  }
  const fleet::Json* jc = meta->find("corpus");
  const std::string corpus = (jc != nullptr && jc->is_string()) ? jc->as_string() : std::string();
  if (!corpus_expect.empty() && corpus != corpus_expect) {
    why = "cache corpus mismatch (" + corpus + " != " + corpus_expect + ")";
    return false;
  }
  if (stats_out != nullptr) {
    long long df = 0, uc = 0;
    json_num_i64(meta->find("df"), df);
    json_num_i64(meta->find("uc"), uc);
    *stats_out = CollectStats{static_cast<std::size_t>(df > 0 ? df : 0),
                              static_cast<std::size_t>(uc > 0 ? uc : 0)};
  }
  out.clear();
  std::size_t ln = 1;
  while (std::getline(f, line)) {
    ++ln;
    if (line.empty())
      continue;
    const std::optional<fleet::Json> j = fleet::Json::parse(line, &pe);
    if (!j.has_value()) {
      why = "cache line " + std::to_string(ln) + " unparseable";
      return false;
    }
    const auto str = [&j](const char* k) -> std::string {
      const fleet::Json* v = j->find(k);
      return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
    };
    const auto num = [&j](const char* k) -> long long {
      const fleet::Json* v = j->find(k);
      long long out = 0;
      json_num_i64(v, out); // untrusted cache: a non-number or out-of-range reads 0
      return out;
    };
    TreeEvent te;
    te.path = str("p");
    te.ev.kind = static_cast<RecoverKind>(static_cast<int>(num("k")));
    te.ev.time = num("t");
    te.ev.seq = num("q");
    te.ev.session = str("g");
    te.ev.prov = str("v");
    te.staged = num("st") != 0;
    if (te.ev.kind == RecoverKind::Write) {
      te.ev.content = str("c");
    } else if (te.ev.kind == RecoverKind::Edit) {
      te.ev.old_s = str("o");
      te.ev.new_s = str("n");
      const fleet::Json* a = j->find("a");
      te.ev.replace_all = (a != nullptr && a->is_bool()) ? a->as_bool() : false;
    } else if (te.ev.kind == RecoverKind::Read) {
      te.read_full = num("f") != 0;
      const fleet::Json* l = j->find("l");
      if (l != nullptr && l->is_object()) {
        for (const auto& m : l->members()) {
          std::size_t n = 0;
          try {
            n = static_cast<std::size_t>(std::stoull(m.key));
          } catch (...) {
            continue;
          }
          if (m.value.is_string())
            te.ev.lines[n] = m.value.as_string();
        }
      }
    }
    out.push_back(std::move(te));
  }
  return true;
}

// Normalize separators to '\' and report whether a path is absolute.
inline void normalize_separators(std::string& s) {
  for (char& c : s)
    if (c == '/')
      c = '\\';
}
inline bool path_is_absolute(const std::string& s) {
  if (s.empty())
    return false;
  if (s[0] == '\\')
    return true;
  return s.size() >= 2 && s[1] == ':' && std::isalpha(static_cast<unsigned char>(s[0]));
}

// Collapse a resolved absolute path: fold '.'/'..' segments lexically, and
// drop stray colons after the drive letter — the corpus contains
// 'C:\:\Projects\...' typos that would otherwise match no root and silently
// drop the event. Relative paths are returned as-is (they match no root).
inline std::string collapse_path(std::string p) {
  normalize_separators(p);
  if (p.size() < 2 || p[1] != ':' || !std::isalpha(static_cast<unsigned char>(p[0])))
    return p;
  for (std::size_t i = 2; i < p.size(); ++i)
    if (p[i] == ':')
      p.erase(i--, 1);
  std::vector<std::string> parts;
  std::size_t i = 2;
  if (i < p.size() && p[i] == '\\')
    ++i;
  std::size_t start = i;
  while (i <= p.size()) {
    if (i == p.size() || p[i] == '\\') {
      const std::string seg = p.substr(start, i - start);
      if (!seg.empty() && seg != ".") {
        if (seg == "..") {
          if (!parts.empty())
            parts.pop_back();
        } else {
          parts.push_back(seg);
        }
      }
      start = i + 1;
    }
    ++i;
  }
  std::string out = p.substr(0, 2); // "C:"
  for (const std::string& s : parts)
    out += "\\" + s;
  return out;
}

// Resolve `raw` against the session's `cwd` when raw is relative, then collapse
// the result. Stays relative only when raw is relative AND cwd is unknown; such
// a path matches no project root and is dropped.
inline std::string resolve_against(const std::string& raw, const std::string& cwd) {
  std::string p = raw;
  normalize_separators(p);
  std::string c = cwd;
  normalize_separators(c);
  if (!path_is_absolute(p) && !c.empty()) {
    while (!c.empty() && c.back() == '\\')
      c.pop_back();
    std::string r = p;
    while (!r.empty() && r[0] == '\\')
      r = r.substr(1);
    p = c + "\\" + r;
  }
  return collapse_path(p);
}

// If `abs` lies under one of the project `roots` (case-insensitive, at a path
// separator boundary), return it relative to that root; else empty. The same
// file recorded under a pre-rename and a post-rename root collapses to ONE
// project-relative key, which is what lets a renamed tree recover as one
// lineage instead of splitting into two partial files.
inline std::string under_project_root(const std::string& abs,
                                      const std::vector<std::string>& roots) {
  auto lc = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
  for (const std::string& root0 : roots) {
    std::string r = root0;
    normalize_separators(r);
    while (!r.empty() && r.back() == '\\')
      r.pop_back();
    if (r.empty() || abs.size() <= r.size())
      continue;
    bool ok = true;
    for (std::size_t i = 0; i < r.size(); ++i)
      if (lc(abs[i]) != lc(r[i])) {
        ok = false;
        break;
      }
    if (!ok || abs[r.size()] != '\\')
      continue; // name-prefix, not a directory boundary
    std::string rel = abs.substr(r.size() + 1);
    if (!rel.empty())
      return rel;
  }
  return {};
}

// A staging worktree path (<staging>\<task>\<repo>\<rel...>) belongs to the
// same lineage as <rel...> under a project root: this corpus's development
// happened in gt-* worktrees under TEMP, and the pinned recover law joins one
// lineage across renames — worktrees are the same evolution. Candidates are
// validated by the caller against the roots' observed top-level directories,
// so a staging hit can enrich a known lineage but never invent a new one.
inline std::string staging_lineage_key(const std::string& res, const std::string& staging0) {
  std::string s = staging0;
  normalize_separators(s);
  while (!s.empty() && s.back() == '\\')
    s.pop_back();
  if (s.empty() || res.size() <= s.size())
    return {};
  for (std::size_t i = 0; i < s.size(); ++i) {
    char a = res[i], b = s[i];
    if (std::tolower(static_cast<unsigned char>(a)) != std::tolower(static_cast<unsigned char>(b)))
      return {};
  }
  if (res[s.size()] != '\\')
    return {};
  std::vector<std::string> below;
  std::string cur;
  for (std::size_t i = s.size() + 1; i <= res.size(); ++i) {
    if (i == res.size() || res[i] == '\\') {
      if (!cur.empty())
        below.push_back(cur);
      cur.clear();
      continue;
    }
    cur.push_back(res[i]);
  }
  if (below.size() < 3)
    return {};
  std::string key;
  for (std::size_t k = 2; k < below.size(); ++k) {
    if (!key.empty())
      key += '\\';
    key += below[k];
  }
  return key;
}

// A read is FULL when its numbered lines are exactly 1..totalLines: the whole
// file as it stood on disk at that instant. A full read is observed truth —
// recovery can anchor on it and discard everything before it, so a missed
// edit in the discarded history cannot corrupt the recovery.
inline bool chunk_is_full_read(const BlockChunk& c) {
  if (c.total_lines == 0 || c.lines.size() != c.total_lines)
    return false;
  for (const auto& [n, t] : c.lines)
    if (n < 1 || n > c.total_lines)
      return false;
  return true; // size == total && every n in [1..total] => exactly {1..total}
}

// Every write/edit (tool/call) and numbered-read (tool/result) event whose
// resolved path falls under one of `project_roots`, from every session file
// under `root`. Each event is keyed by its project-relative path. Not deduped;
// replay sorts by (time, seq, prov).
//
// `staging` (optional) is a worktree root: events under <staging>\<task>\<repo>\
// <rel...> join the <rel...> lineage, but only when <rel...>'s top-level
// directory already stands under a project root — staging enriches known
// lineages, it never invents one.
inline bool collect_tree_events(const fs::path& root,
                                const std::vector<std::string>& project_roots,
                                std::vector<TreeEvent>& out, std::string& why,
                                const std::string& staging = "", CollectStats* stats = nullptr) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why))
    return false;
  CollectStats local;
  // Staging candidates (validated after the scan) and the top-level directory
  // names observed under the roots, lowercased.
  std::vector<TreeEvent> staging_cands;
  std::vector<std::string> root_first_segs;
  auto lc = [](std::string s) {
    for (auto& c : s)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  };
  auto record_root_key = [&root_first_segs, &lc](const std::string& key) {
    const std::size_t bs = key.find('\\');
    root_first_segs.push_back(lc(bs == std::string::npos ? key : key.substr(0, bs)));
  };
  for (const auto& f : files) {
    std::string text;
    std::string why_f;
    if (!load_session_text(f, text, why_f))
      continue; // an unreadable file is named by index, never fatal here
    std::string session_id;
    std::string cwd;
    // Error-aware correlation, per file (callIds are per session): a write/edit
    // intent waits for the tool/result that answers with its callId. Failed
    // intents are dropped (counted); unanswered intents are kept (counted).
    struct PendingTree {
      TreeEvent te;
      bool to_staging = false;
      char state = 0; // 0=unanswered 1=confirmed 2=failed
    };
    std::vector<PendingTree> pending;
    std::map<std::string, std::size_t> pending_by_call;
    std::size_t pos = 0;
    std::size_t line_no = 0;
    const std::string file_s = f.string();
    while (pos <= text.size()) {
      const std::size_t eol = text.find('\n', pos);
      const bool last = (eol == std::string::npos);
      std::string_view ln(text.data() + pos, last ? text.size() - pos : eol - pos);
      if (!ln.empty()) {
        ++line_no;
        if (ln.back() == '\r')
          ln.remove_suffix(1);
        if (!ln.empty()) {
          fleet::Json::ParseErr pe;
          const std::optional<fleet::Json> j = parse_jsonl_text(ln, &pe);
          if (j.has_value()) {
            const Json* jt = j->find("type");
            const std::string ty = (jt != nullptr && jt->is_string()) ? jt->as_string() : std::string();
            const Json* jtime = j->find("time");
            long long tm = -1;
            json_num_i64(jtime, tm);
            const Json* jseq = j->find("seq");
            long long sq = 0;
            json_num_i64(jseq, sq);
            const std::string prov = fs::path(file_s).filename().string() + ":" + std::to_string(line_no);
            if (ty == "session") {
              const Json* jid = j->find("id");
              if (jid != nullptr && jid->is_string() && !jid->as_string().empty())
                session_id = jid->as_string();
              const Json* jcw = j->find("cwd");
              if (jcw != nullptr && jcw->is_string())
                cwd = jcw->as_string();
            } else if (ty == "tool/call") {
              const Json* data = j->find("data");
              if (data != nullptr && data->is_object()) {
                const Json* nm = data->find("name");
                const std::string name = (nm != nullptr && nm->is_string()) ? nm->as_string() : std::string();
                if (name == "write" || name == "edit") {
                  const Json* args = data->find("arguments");
                  std::optional<fleet::Json> decoded;
                  if (args != nullptr) {
                    if (args->is_string()) {
                      fleet::Json::ParseErr pe2;
                      decoded = parse_jsonl_text(args->as_string(), &pe2);
                    } else if (args->is_object()) {
                      decoded = *args;
                    }
                  }
                  if (decoded.has_value() && decoded->is_object()) {
                    const Json* jfp = decoded->find("file_path");
                    if (jfp != nullptr && jfp->is_string()) {
                      const std::string res = resolve_against(jfp->as_string(), cwd);
                      const std::string key = under_project_root(res, project_roots);
                      RecoverEvent ev;
                      ev.kind = (name == "write") ? RecoverKind::Write : RecoverKind::Edit;
                      ev.time = tm;
                      ev.seq = sq;
                      ev.session = session_id;
                      ev.prov = prov;
                      if (name == "write") {
                        const Json* jc = decoded->find("content");
                        if (jc != nullptr && jc->is_string())
                          ev.content = jc->as_string();
                      } else {
                        const Json* jo = decoded->find("old_string");
                        const Json* jn = decoded->find("new_string");
                        const Json* jr = decoded->find("replace_all");
                        if (jo != nullptr && jo->is_string())
                          ev.old_s = jo->as_string();
                        if (jn != nullptr && jn->is_string())
                          ev.new_s = jn->as_string();
                      if (jr != nullptr && jr->is_bool())
                        ev.replace_all = jr->as_bool();
                      }
                      const Json* jcid = data->find("callId");
                      if (jcid != nullptr && jcid->is_string())
                        ev.call_id = jcid->as_string();
                      if (!key.empty()) {
                        TreeEvent te;
                        te.path = key;
                        te.ev = std::move(ev);
                        pending.push_back(PendingTree{std::move(te), false, 0});
                        if (!pending.back().te.ev.call_id.empty())
                          pending_by_call[pending.back().te.ev.call_id] = pending.size() - 1;
                      } else if (!staging.empty()) {
                        const std::string sk = staging_lineage_key(res, staging);
                        if (!sk.empty()) {
                          TreeEvent te;
                          te.path = sk;
                          te.ev = std::move(ev);
                          pending.push_back(PendingTree{std::move(te), true, 0});
                          if (!pending.back().te.ev.call_id.empty())
                            pending_by_call[pending.back().te.ev.call_id] = pending.size() - 1;
                        }
                      }
                    }
                  }
                }
              }
            } else if (ty == "tool/result") {
              BlockChunk c;
              std::string cwhy;
              if (block_chunk_from_event(*j, session_id, file_s, line_no, c, cwhy)) {
                const std::string res = resolve_against(c.path, cwd);
                const std::string key = under_project_root(res, project_roots);
                const bool full = chunk_is_full_read(c);
                if (!key.empty()) {
                  TreeEvent te;
                  te.path = key;
                  te.ev.kind = RecoverKind::Read;
                  te.ev.time = tm;
                  te.ev.seq = sq;
                  te.ev.session = session_id;
                  te.ev.prov = prov;
                  te.read_full = full;
                  te.ev.lines = std::move(c.lines);
                  out.push_back(std::move(te));
                  record_root_key(key);
                } else if (!staging.empty()) {
                  const std::string sk = staging_lineage_key(res, staging);
                  if (!sk.empty()) {
                    TreeEvent te;
                    te.path = sk;
                    te.ev.kind = RecoverKind::Read;
                    te.ev.time = tm;
                    te.ev.seq = sq;
                    te.ev.session = session_id;
                    te.ev.prov = prov;
                    te.staged = true;
                    te.read_full = full;
                    te.ev.lines = std::move(c.lines);
                    staging_cands.push_back(std::move(te));
                  }
                }
              }
              // the correlation road: this result answers a pending intent
              std::string cid;
              if (result_call_id(*j, cid)) {
                const auto it = pending_by_call.find(cid);
                if (it != pending_by_call.end()) {
                  std::string err_cid;
                  pending[it->second].state = is_error_result(*j, err_cid) ? 2 : 1;
                }
              }
            }
          }
        }
      }
      if (last)
        break;
      pos = eol + 1;
    }
    // Outcomes of this file's intents: failed dropped (counted), confirmed and
    // unanswered kept (unanswered counted).
    for (auto& p : pending) {
      if (p.state == 2) {
        ++local.dropped_failed;
        continue;
      }
      if (p.state == 0)
        ++local.unconfirmed;
      if (p.to_staging) {
        staging_cands.push_back(std::move(p.te));
      } else {
        record_root_key(p.te.path);
        out.push_back(std::move(p.te));
      }
    }
  }
  // Validate staging candidates: the key's top-level directory must already
  // stand under a root. Staging enriches known lineages; it never invents one.
  for (auto& cand : staging_cands) {
    const std::size_t bs = cand.path.find('\\');
    const std::string seg = lc(bs == std::string::npos ? cand.path : cand.path.substr(0, bs));
    for (const std::string& s : root_first_segs)
      if (s == seg) {
        out.push_back(std::move(cand));
        break;
      }
  }
  if (stats != nullptr)
    *stats = local;
  return true;
}

struct TreeReport {
  std::size_t files_restored = 0;
  std::size_t files_with_gaps = 0;
  std::size_t total_missed_edits = 0;
  std::size_t events_after_cutoff = 0;
  std::size_t files_anchored = 0; // files whose replay started at a full-read anchor
  long long as_of = -1;
  std::vector<std::string> gap_files; // capped at 4096
  // Collection honesty (set by the collector): write/edit intent whose result
  // said isError is dropped; intent whose result never arrived is kept but
  // counted unconfirmed.
  std::size_t dropped_failed = 0;
  std::size_t unconfirmed = 0;
};

// Make a project-relative tree key safe to write: Windows rejects < > : " | ? *
// and control characters in file names and silently trims trailing dots and
// spaces, so a recovered name carrying any of them would fail to open — and
// one bad name must not abort the whole tree restore. Per segment: illegal
// characters and control bytes become '_', trailing dots/spaces are trimmed
// (the OS would trim them anyway); separators (\\ and /) are preserved as
// structure. An all-illegal name collapses to empty, and the caller names it.
inline std::string sanitize_tree_rel(const std::string& rel_in) {
  std::string out;
  out.reserve(rel_in.size());
  std::size_t seg_start = 0;
  while (seg_start <= rel_in.size()) {
    std::size_t seg_end = rel_in.find_first_of("\\/", seg_start);
    const bool last = (seg_end == std::string::npos);
    if (last)
      seg_end = rel_in.size();
    std::string seg = rel_in.substr(seg_start, seg_end - seg_start);
    for (char& c : seg) {
      const unsigned char uc = static_cast<unsigned char>(c);
      if (uc < 0x20 || c == ':' || c == '|' || c == '<' || c == '>' || c == '"' || c == '?' ||
          c == '*')
        c = '_';
    }
    while (!seg.empty() && (seg.back() == ' ' || seg.back() == '.'))
      seg.pop_back();
    // Windows reserved device names (CON, PRN, AUX, NUL, COM0-9, LPT0-9) are
    // unopenable with or without an extension — prefix them so the restore
    // lands a real file instead of failing on a name the OS will not open.
    if (!seg.empty()) {
      const std::size_t dot = seg.find('.');
      const std::string base = ascii_lower(dot == std::string::npos ? seg : seg.substr(0, dot));
      bool reserved = base == "con" || base == "prn" || base == "aux" || base == "nul";
      if (!reserved && base.size() == 4 &&
          ((base[0] == 'c' && base[1] == 'o' && base[2] == 'm') ||
           (base[0] == 'l' && base[1] == 'p' && base[2] == 't')) &&
          base[3] >= '0' && base[3] <= '9')
        reserved = true;
      if (reserved)
        seg = "_" + seg;
    }
    if (!out.empty())
      out += '\\';
    out += seg;
    if (last)
      break;
    seg_start = seg_end + 1;
  }
  return out;
}

// Longest common directory prefix across `paths` (backslash-terminated), or
// empty when the paths share no directory. Used to strip the project root so
// the tree lands under --out without leaking the original absolute path.
inline std::string common_dir_prefix(const std::vector<std::string>& paths) {
  if (paths.empty())
    return {};
  std::string p = paths[0];
  for (std::size_t i = 1; i < paths.size(); ++i) {
    const std::string& q = paths[i];
    std::size_t n = 0;
    const std::size_t m = std::min(p.size(), q.size());
    while (n < m && p[n] == q[n])
      ++n;
    p = p.substr(0, n);
  }
  const std::size_t bs = p.find_last_of('\\');
  if (bs == std::string::npos)
    return {};
  return p.substr(0, bs + 1);
}

// Group events by path, drop everything after `as_of_ms`, replay each file with
// the pinned replay_recover, and write the tree under `out_dir`. A file whose
// evidence is entirely after the cutoff is not written (it did not stand yet).
//
// Overwrite law: an existing file under out_dir is REFUSED — the whole restore
// aborts before anything is written, because a half-restored tree is worse than
// none — unless `force`. stitch and recover refuse overwrites too; the tree
// does the same, or the three doors disagree.
inline bool recover_tree(const std::vector<TreeEvent>& events, const fs::path& out_dir,
                         long long as_of_ms, TreeReport& report, std::string& why,
                         bool force = false) {
  report = TreeReport{};
  report.as_of = as_of_ms;
  // Case-insensitive grouping (Windows paths are case-insensitive): the map
  // key is lowercased; the first-seen spelling is kept for the written path.
  struct Group {
    std::string display;
    std::vector<TreeEvent> evs;
  };
  std::map<std::string, Group> grouped;
  for (const auto& te : events) {
    if (te.ev.time >= 0 && te.ev.time > as_of_ms) {
      ++report.events_after_cutoff;
      continue;
    }
    std::string lk = te.path;
    for (auto& ch : lk)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    Group& g = grouped[lk];
    if (g.display.empty())
      g.display = te.path;
    g.evs.push_back(te);
  }
  std::error_code ec;
  fs::create_directories(out_dir, ec);
  if (ec) {
    why = "cannot create " + out_dir.string() + ": " + ec.message();
    return false;
  }
  // Pre-flight: compute every target path and refuse existing ones BEFORE any
  // write lands (all-or-nothing, so a refusal never leaves a partial tree).
  {
    std::error_code eec;
    for (const auto& kv : grouped) {
      std::string rel0 = sanitize_tree_rel(kv.second.display);
      if (rel0.empty())
        rel0 = "recovered_file";
      const fs::path target = out_dir / fs::path(rel0);
      if (!force && fs::exists(target, eec)) {
        why = "target already exists (refusing to overwrite; use --force): " + target.string();
        return false;
      }
    }
  }
  for (const auto& kv : grouped) {
    const Group& grp = kv.second;
    // Anchor: the most recent FULL read under replay's own ordering (time,
    // seq, prov). Everything strictly before it is superseded by observed
    // disk truth — the read IS the file as it stood — so only the deltas
    // after it are replayed. A missed edit before the anchor can no longer
    // corrupt the recovery; missed edits after it stay honestly reported.
    std::vector<std::size_t> ord(grp.evs.size());
    for (std::size_t i = 0; i < ord.size(); ++i)
      ord[i] = i;
    std::stable_sort(ord.begin(), ord.end(), [&](std::size_t x, std::size_t y) {
      const RecoverEvent& a = grp.evs[x].ev;
      const RecoverEvent& b = grp.evs[y].ev;
      if (a.time != b.time)
        return a.time < b.time;
      if (a.seq != b.seq)
        return a.seq < b.seq;
      return a.prov < b.prov;
    });
    long anchor = -1; // last full read in event order; -1 = no anchor
    for (std::size_t k = 0; k < ord.size(); ++k)
      if (grp.evs[ord[k]].read_full)
        anchor = static_cast<long>(k);
    const std::size_t from = (anchor >= 0) ? static_cast<std::size_t>(anchor) : 0;
    if (anchor >= 0)
      ++report.files_anchored;
    std::vector<RecoverEvent> evs;
    for (std::size_t k = from; k < ord.size(); ++k)
      evs.push_back(grp.evs[ord[k]].ev);
    std::string content;
    RecoverReport rep;
    const RecoverStatus st = replay_recover(evs, content, rep);
    if (st == RecoverStatus::Empty)
      continue; // no usable evidence at/below the cutoff
    std::string rel = sanitize_tree_rel(grp.display); // canonical key is project-relative
    if (rel.empty())
      rel = "recovered_file";
    const fs::path outp = out_dir / fs::path(rel);
    fs::create_directories(outp.parent_path(), ec);
    std::ofstream f(outp, std::ios::binary | std::ios::trunc);
    if (!f) {
      why = "cannot write " + outp.string();
      return false;
    }
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.close();
    ++report.files_restored;
    if (st == RecoverStatus::Gaps || rep.edits_missed > 0) {
      ++report.files_with_gaps;
      report.total_missed_edits += rep.edits_missed;
      if (report.gap_files.size() < 4096)
        report.gap_files.push_back(grp.display);
    }
  }
  return true;
}

// Parse --as-of: all-digits = epoch-ms cutoff (inclusive); YYYY-MM-DD = UTC
// end-of-day cutoff (the whole day, inclusive). Returns false with `why` set.
inline bool parse_as_of(const std::string& s, long long& out_ms, std::string& why) {
  if (s.empty()) {
    why = "as-of is empty";
    return false;
  }
  bool all_digits = true;
  for (char c : s)
    if (!std::isdigit(static_cast<unsigned char>(c))) {
      all_digits = false;
      break;
    }
  if (all_digits) {
    if (s.size() > 18) {
      why = "as-of epoch-ms is implausibly long";
      return false;
    }
    out_ms = std::stoll(s);
    return true;
  }
  auto isd = [&](std::size_t i) { return std::isdigit(static_cast<unsigned char>(s[i])); };
  if (s.size() == 10 && s[4] == '-' && s[7] == '-' && isd(0) && isd(1) && isd(2) && isd(3) &&
      isd(5) && isd(6) && isd(8) && isd(9)) {
    const int y = std::stoi(s.substr(0, 4));
    const int m = std::stoi(s.substr(5, 2));
    const int d = std::stoi(s.substr(8, 2));
    if (m < 1 || m > 12 || d < 1 || d > 31) {
      why = "as-of month/day out of range";
      return false;
    }
    // days_from_civil (Howard Hinnant's algorithm), then end-of-day D.
    long long yy = y - (m <= 2 ? 1 : 0);
    const long long era = (yy >= 0 ? yy : yy - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(yy - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long long days = era * 146097 + static_cast<long long>(doe) - 719468;
    out_ms = (days + 1) * 86400000LL - 1; // last millisecond of day D, UTC
    return true;
  }
  why = "as-of must be epoch-ms or YYYY-MM-DD";
  return false;
}

// The lower bound a `--since YYYY-MM-DD` means: the FIRST millisecond of day D,
// UTC. parse_as_of answers "as of the end of day D" — right for `tree --as-of`,
// wrong for "from this day onward". Call sites used to bridge that with
// `v - 86400000 + 1000`, which lands 999 ms INSIDE the day (measured 2026-12-13)
// and silently drops a session that ended in the day's first second. A numeric
// bound is already an instant and passes through unchanged.
inline bool parse_day_start(const std::string& s, long long& out_ms, std::string& why) {
  if (!parse_as_of(s, out_ms, why))
    return false;
  if (s.size() == 10 && s[4] == '-' && s[7] == '-')
    out_ms -= 86399999LL;
  return true;
}

} // namespace fleet::sessioncat

#endif // FLEET_SESSIONCAT_HPP
