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
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "zstd.h"

namespace fleet::sessioncat {

namespace fs = std::filesystem;

inline constexpr std::size_t kDefaultPayloadFloor = 64;  // the size floor, named (PLAN §5 "≥ a size floor")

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
    hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
  }
  h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

}  // namespace detail

inline std::string sha256_hex(const std::string& bytes) {
  std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const std::uint8_t* p = reinterpret_cast<const std::uint8_t*>(bytes.data());
  const std::size_t n = bytes.size();
  std::size_t i = 0;
  for (; i + 64 <= n; i += 64) detail::sha256_block(h, p + i);
  // padding: 0x80, zeros, then the 64-bit big-endian bit length — one block
  // when the remainder leaves room (rem < 56), two blocks when it does not.
  const std::size_t rem = n - i;
  const std::uint64_t bits = static_cast<std::uint64_t>(n) * 8ull;
  std::uint8_t blk[128] = {};
  for (std::size_t k = 0; k < rem; ++k) blk[k] = p[i + k];
  blk[rem] = 0x80;
  if (rem < 56) {
    for (unsigned t = 0; t < 8; ++t) blk[56 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk);
  } else {
    for (unsigned t = 0; t < 8; ++t) blk[120 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk);        // first block: msg + 0x80 + zeros
    std::memset(blk, 0, 64);             // second block: length only
    for (unsigned t = 0; t < 8; ++t) blk[56 + t] = std::uint8_t(bits >> (8 * (7 - t)));
    detail::sha256_block(h, blk);
  }
  static const char* kHex = "0123456789abcdef";
  std::string out;
  out.reserve(64);
  for (unsigned k = 0; k < 8; ++k) {
    for (int s = 28; s >= 0; s -= 4) out.push_back(kHex[(h[k] >> s) & 0xF]);
  }
  return out;
}

// ---------------------------------------------------------------------------
// base64 (strict, whitespace tolerated in transport) + image magic sniff.
// ---------------------------------------------------------------------------
inline const int* base64_rev_table() {
  static int rev[256];
  static bool init = false;
  if (!init) {
    for (int i = 0; i < 256; ++i) rev[i] = -1;
    const char* alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i) rev[static_cast<unsigned char>(alpha[i])] = i;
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
    if (c == '=') break;  // padding ends the data; the remainder quad is handled below
    if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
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
    why = "the base64 length is not a multiple of 4: a truncated payload is a refusal, not a payload";
    return false;
  }
  if (quad_chars == 2) out.push_back(char((value_bits >> 4) & 0xFF));
  if (quad_chars == 3) {
    out.push_back(char((value_bits >> 10) & 0xFF));
    out.push_back(char((value_bits >> 2) & 0xFF));
  }
  return true;
}

inline const char* image_magic(const std::string& b) {
  if (b.size() >= 8 && std::string_view(b.data(), 8) == std::string_view("\x89PNG\r\n\x1a\n", 8)) return "png";
  if (b.size() >= 3 && std::string_view(b.data(), 3) == std::string_view("\xff\xd8\xff", 3)) return "jpeg";
  if (b.size() >= 6 && (std::string_view(b.data(), 6) == std::string_view("GIF87a", 6) ||
                        std::string_view(b.data(), 6) == std::string_view("GIF89a", 6)))
    return "gif";
  if (b.size() >= 12 && std::string_view(b.data(), 4) == std::string_view("RIFF", 4) &&
      std::string_view(b.data() + 8, 4) == std::string_view("WEBP", 4))
    return "webp";
  if (b.size() >= 2 && b[0] == 'B' && b[1] == 'M') return "bmp";
  return "";
}

// A string is image-b64 when it is strict base64 (data:image/...;base64, prefix
// tolerated) whose decoded bytes carry an image magic.
inline bool image_b64(std::string_view s, std::string& magic_out) {
  std::string_view body = s;
  static const std::string kPrefix = "data:image/";
  if (body.size() > kPrefix.size() && body.substr(0, kPrefix.size()) == kPrefix) {
    const std::size_t comma = body.find(',');
    if (comma == std::string_view::npos || comma < 8) return false;
    if (body.substr(comma - 8, 8) != ";base64,") return false;
    body = body.substr(comma + 1);
  }
  std::string decoded;
  std::string why;
  if (!base64_decode(body, decoded, why)) return false;
  const char* m = image_magic(decoded);
  if (*m == 0) return false;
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
  while (i < ln.size() && ln[i] >= '0' && ln[i] <= '9') ++i;
  if (i == 0 || i >= ln.size()) return false;
  if (ln[i] != ':') return false;
  if (i + 1 == ln.size()) return true;  // "12:" — numbered, empty rest
  return ln[i + 1] == ' ';              // "12: text" — the corpus shape
}

inline bool is_read_result_shape(const std::string& s) {
  if (s.find("<path>") == std::string::npos) return false;
  if (s.find("</path>") == std::string::npos) return false;
  const std::size_t content = s.find("<content>");
  if (content == std::string::npos) return false;
  std::size_t pos = content + std::string_view("<content>").size();
  if (pos < s.size() && s[pos] == '\n') ++pos;
  const std::size_t eol = s.find('\n', pos);
  const std::string first = s.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
  return line_is_numbered(first);
}

inline bool is_numbered_block_shape(const std::string& s) {
  if (s.empty()) return false;
  if (s.find("<path>") != std::string::npos) return false;  // headered: that is a read-result
  bool any = false;
  std::size_t pos = 0;
  while (pos <= s.size()) {
    const std::size_t eol = s.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = s.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      if (!line_is_numbered(ln)) return false;
      any = true;
    }
    if (last) break;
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
      if (!line_is_numbered(ln)) return false;
      std::size_t i = 0;
      std::size_t num = 0;
      while (ln[i] >= '0' && ln[i] <= '9') {
        num = num * 10 + std::size_t(ln[i] - '0');
        ++i;
      }
      ++i;  // ':'
      const std::string text = (i < ln.size() && ln[i] == ' ') ? ln.substr(i + 1) : ln.substr(i);
      out[num] = text;
    }
    if (last) break;
    pos = eol + 1;
  }
  return !out.empty();
}

// ---------------------------------------------------------------------------
// zstd decode — the zstdcat streaming law (zstdcat.cpp:14-16, :77-133):
// a frame may carry no content size; a stream that cannot complete is a
// failure, never a silent partial decode.
// ---------------------------------------------------------------------------
inline bool zstd_decode_all(const std::string& compressed, std::string& out, std::string& why) {
  out.clear();
  ZSTD_DStream* ds = ZSTD_createDStream();
  if (!ds) { why = "ZSTD_createDStream failed"; return false; }
  size_t rc = ZSTD_initDStream(ds);
  if (ZSTD_isError(rc)) { why = std::string("zstd init: ") + ZSTD_getErrorName(rc); ZSTD_freeDStream(ds); return false; }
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
      if (ZSTD_isError(rc)) { why = std::string("zstd decompress: ") + ZSTD_getErrorName(rc); ZSTD_freeDStream(ds); return false; }
      out.append(outBuf.data(), ob.pos);
    } while (ib.pos < ib.size);
    if (want < inBuf.size()) break;  // short read = end of input
  }
  while (rc > 0) {  // the frame-completion law, zstdcat.cpp:105-133
    ZSTD_inBuffer none{inBuf.data(), 0, 0};
    ZSTD_outBuffer ob{outBuf.data(), outBuf.size(), 0};
    rc = ZSTD_decompressStream(ds, &ob, &none);
    if (ZSTD_isError(rc)) { why = std::string("zstd decompress: ") + ZSTD_getErrorName(rc); ZSTD_freeDStream(ds); return false; }
    out.append(outBuf.data(), ob.pos);
    if (ob.pos == 0) break;  // no output with no input: the frame cannot complete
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
  if (ec) { why = "cannot stat " + p.string() + ": " + ec.message(); return false; }
  std::string buf;
  buf.reserve(static_cast<size_t>(sz) + 1);
  std::FILE* f = std::fopen(p.string().c_str(), "rb");
  if (!f) { why = "cannot open " + p.string(); return false; }
  char chunk[65536];
  for (;;) {
    const std::size_t got = std::fread(chunk, 1, sizeof chunk, f);
    if (got == 0) break;
    buf.append(chunk, got);
  }
  const bool ferr = std::ferror(f) != 0;
  std::fclose(f);
  if (ferr) { why = "read error on " + p.string(); return false; }
  out = std::move(buf);
  return true;
}

// Session-file selection (the brief: "*.jsonl and *.jsonl.zstd"; the corpus
// measured 2026-12-05 stages decompressed sessions as EXTENSIONLESS <id>
// files beside <id>.zst, so the extensionless stem is a candidate too — a file
// that is not JSONL answers as a parse error in the index, never silently).
inline bool is_session_file_name(const std::string& name) {
  auto ends = [&](std::string_view sfx) {
    return name.size() >= sfx.size() && name.compare(name.size() - sfx.size(), sfx.size(), sfx) == 0;
  };
  if (ends(".jsonl") || ends(".jsonl.zstd") || ends(".zstd") || ends(".zst")) return true;
  return name.find('.') == std::string::npos;  // extensionless candidate
}

inline bool list_session_files(const fs::path& root, std::vector<fs::path>& out, std::string& why) {
  out.clear();
  std::error_code ec;
  if (!fs::is_directory(root, ec)) { why = root.string() + " is not a directory"; return false; }
  std::vector<fs::path> found;
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
       it != end; it.increment(ec)) {
    if (ec) { why = "walk error under " + root.string() + ": " + ec.message(); return false; }
    const fs::path& p = it->path();
    const std::string base = p.filename().string();
    if (!base.empty() && base[0] == '.') {  // dot entries are not session data (.git, .fleet, …)
      if (it->is_directory()) it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file() && is_session_file_name(base)) found.push_back(p);
  }
  std::sort(found.begin(), found.end());
  out = std::move(found);
  return true;
}

// ---------------------------------------------------------------------------
// Index: per-file metadata ONLY (PLAN §5: {id, bytes, events, first/last ts, sizes})
// plus the conversation counters and list preview the browser page needs.
// ---------------------------------------------------------------------------
inline constexpr std::size_t kPreviewCap = 240;  // list-preview truncation cap

struct SessionIndex {
  std::string file;             // path as indexed
  std::string id;               // session id (session event) or the file stem
  std::uint64_t bytes = 0;      // on-disk size (compressed for .zst/.zstd)
  std::uint64_t decoded_bytes = 0;
  bool compressed = false;
  std::size_t events = 0;       // lines that parsed as JSON
  std::size_t parse_errors = 0;
  std::string first_error;
  long long first_ts = -1;      // min event "time" (ms epoch), -1 when none
  long long last_ts = -1;
  std::string created;          // session header createdAt, "" when absent
  std::string preview;          // first user-message text, truncated to kPreviewCap; "" when none
  std::size_t user_messages = 0;  // user/message events counted
  std::size_t tool_calls = 0;     // tool/call events counted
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

// ---------------------------------------------------------------------------
// Payload inventory (PLAN §5): every embedded string ≥ the floor, tagged
// read-result | write-payload | numbered-block | image-b64. Rows carry
// METADATA + the bytes (for extract); the bytes are NEVER printed.
// ---------------------------------------------------------------------------
struct PayloadRow {
  std::string session;
  std::string file;
  std::size_t line = 0;       // 1-based event line
  std::string tag;
  std::size_t len = 0;
  std::string sha256;         // the extract key
  std::string bytes;          // payload bytes — quarantine-only, never stdout
};

struct ScanStats {
  std::size_t lines = 0;
  std::size_t parse_errors = 0;
  std::size_t strings = 0;        // string nodes seen
  std::size_t above_floor = 0;    // ≥ floor
  std::size_t tagged = 0;         // rows emitted
  std::size_t untagged = 0;       // above floor, no tag — counted, never printed
};

// Classify one string node. context is "write" when the node sits inside the
// decoded arguments of a write/edit tool call (the only context-tagged road).
inline std::string classify_payload(const std::string& s, const std::string& context) {
  if (context == "write") return "write-payload";
  std::string magic;
  if (image_b64(s, magic)) return "image-b64";
  if (is_read_result_shape(s)) return "read-result";
  if (is_numbered_block_shape(s)) return "numbered-block";
  return "";
}

// Walk one JSON tree with a context; every string node is offered to the sink.
using StringSink = std::function<void(const std::string&)>;

inline void walk_json(const fleet::Json& j, const StringSink& sink) {
  if (j.is_object()) {
    for (const auto& kv : j.members()) walk_json(kv.value, sink);
    return;
  }
  if (j.is_array()) {
    for (const auto& e : j.as_array()) walk_json(e, sink);
    return;
  }
  if (j.is_string()) sink(j.as_string());
}

// Classify one string node and emit its row through `emit` (metadata + bytes;
// the bytes never reach any output but the quarantine). context "write" marks
// the decoded arguments of a write/edit tool call — the only context road.
inline void emit_string_row(const std::string& s, const std::string& context, const std::string& session,
                            const std::string& file, std::size_t line, std::size_t floor,
                            const std::function<void(PayloadRow&)>& emit, ScanStats& st) {
  ++st.strings;
  if (s.size() < floor) return;
  ++st.above_floor;
  const std::string tag = classify_payload(s, context);
  if (tag.empty()) { ++st.untagged; return; }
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
                       std::size_t line, std::size_t floor, const std::function<void(PayloadRow&)>& emit,
                       ScanStats& st) {
  std::string context;
  const Json* type = ev.find("type");
  const Json* data = ev.find("data");
  if (type != nullptr && type->is_string() && type->as_string() == "tool/call" &&
      data != nullptr && data->is_object()) {
    const Json* name = data->find("name");
    if (name != nullptr && name->is_string()) {
      const std::string n = name->as_string();
      if (n == "write" || n == "edit") context = "write";
    }
  }
  StringSink sink = [&](const std::string& s) { emit_string_row(s, context, session, file, line, floor, emit, st); };
  walk_json(ev, sink);
  if (context == "write" && data != nullptr && data->is_object()) {
    const Json* args = data->find("arguments");
    if (args != nullptr) {
      std::optional<fleet::Json> decoded;
      if (args->is_string()) {
        fleet::Json::ParseErr pe;
        decoded = fleet::Json::parse(args->as_string(), &pe);
        if (!decoded.has_value()) ++st.parse_errors;  // a write call whose arguments do not parse
      } else if (args->is_object()) {
        decoded = *args;
      }
      if (decoded.has_value()) {
        StringSink wsink = [&](const std::string& s) {
          ++st.strings;
          if (s.size() < floor) return;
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
      if (it_type == nullptr || !it_type->is_string() || it_type->as_string() != "text") continue;
      const Json* it_text = item.find("text");
      if (it_text == nullptr || !it_text->is_string()) continue;
      if (!out.empty()) out += "\n";
      out += it_text->as_string();
    }
    return out;
  }
  if (content.is_string()) return content.as_string();  // single-string content shapes
  return "";
}

inline std::string truncate_flagged(const std::string& s, std::size_t cap, bool& truncated) {
  if (s.size() <= cap) return s;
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
  meta.compressed = is_zstd_name(name);
  std::string stem = strip_zstd_suffix(name);
  if (stem.size() >= 6 && stem.compare(stem.size() - 6, 6, ".jsonl") == 0) stem = stem.substr(0, stem.size() - 6);
  meta.id = stem;
  std::error_code ec;
  meta.bytes = fs::file_size(file, ec);
  if (ec) { why = "cannot stat " + file.string(); return false; }
  std::string raw;
  if (!read_file_all(file, raw, why)) return false;
  std::string text = raw;
  if (meta.compressed) {
    std::string dec;
    if (!zstd_decode_all(raw, dec, why)) return false;
    text = std::move(dec);
    meta.decoded_bytes = text.size();
  } else {
    meta.decoded_bytes = text.size();
  }
  std::size_t pos = 0;
  std::size_t line_no = 0;
  const std::string file_s = file.string();
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = text.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      std::string line(ln);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) {
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> j = fleet::Json::parse(line, &pe);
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
            if (jid != nullptr && jid->is_string() && !jid->as_string().empty()) meta.id = jid->as_string();
            const Json* jc = j->find("createdAt");
            if (jc != nullptr && jc->is_number()) meta.created = std::to_string(jc->as_int64());
          }
          const Json* jtime = j->find("time");
          if (jtime != nullptr && jtime->is_number()) {
            const long long t = jtime->as_int64();
            if (meta.first_ts < 0 || t < meta.first_ts) meta.first_ts = t;
            if (t > meta.last_ts) meta.last_ts = t;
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
          if (emit != nullptr) scan_event(*j, meta.id, file_s, line_no, floor, *emit, st);
        }
      }
    }
    if (last) break;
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
// Session detail (SF-3 browser page): the parsed conversation surface of ONE
// session — user messages, assistant messages, tool calls, tool results, and
// the files they touched. Text fields carry documented truncation caps and
// the truncation is FLAGGED, so the page can never imply completeness it does
// not have. Totals count what the file holds; the returned rows are capped.
// ---------------------------------------------------------------------------
inline constexpr std::size_t kDetailTextCap   = 8000;  // per message text
inline constexpr std::size_t kDetailArgsCap   = 600;   // tool-call arguments preview
inline constexpr std::size_t kDetailResultCap = 300;   // tool-result preview
inline constexpr std::size_t kDetailRowsCap   = 5000;  // rows kept per type

struct DetailMessage {
  std::size_t line = 0;
  long long time = -1;
  std::string text;
  bool truncated = false;
};

struct DetailToolCall {
  std::size_t line = 0;
  long long time = -1;
  std::string name;
  std::string call_id;
  std::string args;               // raw arguments string, capped
  bool args_truncated = false;
  std::string file;               // file_path from the decoded arguments, when present
};

struct DetailToolResult {
  std::size_t line = 0;
  long long time = -1;
  std::string call_id;
  std::string preview;            // first text block, capped
  bool truncated = false;
};

struct SessionDetail {
  std::string file;
  std::string session_id;
  std::string cwd;
  std::string created;
  std::size_t total_events = 0;
  std::vector<DetailMessage> user_messages;
  std::vector<DetailMessage> assistant_messages;
  std::vector<DetailToolCall> tool_calls;
  std::vector<DetailToolResult> tool_results;
  std::vector<std::string> files;             // unique paths touched, first-seen order
  std::size_t user_messages_total = 0;        // what the FILE holds (uncapped counts)
  std::size_t assistant_messages_total = 0;
  std::size_t tool_calls_total = 0;
  std::size_t tool_results_total = 0;
};

inline void detail_note_file(SessionDetail& d, const std::string& path) {
  if (path.empty()) return;
  for (const auto& p : d.files) if (p == path) return;  // unique, first-seen order
  d.files.push_back(path);
}

inline std::string json_string_of(const Json* j) {
  if (j != nullptr && j->is_string()) return j->as_string();
  return "";
}

// One line of a session file, classified into the detail surface. Returns false
// when the line is not one of the four conversation types (counted as a plain
// event, never dropped silently: total_events counts everything that parsed).
inline bool detail_line(const fleet::Json& ev, const std::string& file, std::size_t line,
                        long long time, SessionDetail& d) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string()) return false;
  const std::string ty = jt->as_string();
  const Json* data = ev.find("data");
  if (ty == "session") {
    const std::string id = json_string_of(ev.find("id"));
    if (!id.empty()) d.session_id = id;
    d.cwd = json_string_of(ev.find("cwd"));
    const Json* jc = ev.find("createdAt");
    if (jc != nullptr && jc->is_number()) d.created = std::to_string(jc->as_int64());
    (void)file;
    return false;
  }
  if (ty == "user/message") {
    ++d.user_messages_total;
    if (d.user_messages.size() >= kDetailRowsCap) return false;
    DetailMessage m;
    m.line = line;
    m.time = time;
    if (data != nullptr && data->is_object()) {
      const Json* content = data->find("content");
      if (content != nullptr) m.text = content_text(*content);
    }
    m.truncated = m.text.size() > kDetailTextCap;
    if (m.truncated) m.text.resize(kDetailTextCap);
    d.user_messages.push_back(std::move(m));
    return true;
  }
  if (ty == "assistant/message") {
    ++d.assistant_messages_total;
    if (d.assistant_messages.size() >= kDetailRowsCap) return false;
    DetailMessage m;
    m.line = line;
    m.time = time;
    if (data != nullptr && data->is_object()) {
      const Json* msg = data->find("message");
      if (msg != nullptr && msg->is_object()) {
        const Json* content = msg->find("content");
        if (content != nullptr) m.text = content_text(*content);
      }
    }
    m.truncated = m.text.size() > kDetailTextCap;
    if (m.truncated) m.text.resize(kDetailTextCap);
    d.assistant_messages.push_back(std::move(m));
    return true;
  }
  if (ty == "tool/call") {
    ++d.tool_calls_total;
    if (d.tool_calls.size() >= kDetailRowsCap) return false;
    DetailToolCall c;
    c.line = line;
    c.time = time;
    if (data != nullptr && data->is_object()) {
      c.name = json_string_of(data->find("name"));
      c.call_id = json_string_of(data->find("callId"));
      const Json* args = data->find("arguments");
      if (args != nullptr && args->is_string()) {
        c.args_truncated = args->as_string().size() > kDetailArgsCap;
        c.args = args->as_string().substr(0, kDetailArgsCap);
        // file_path / paths out of the DECODED arguments — the honest "files
        // touched" source; a malformed arguments string simply names no file
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> decoded = fleet::Json::parse(args->as_string(), &pe);
        if (decoded.has_value() && decoded->is_object()) {
          c.file = json_string_of(decoded->find("file_path"));
          const Json* paths = decoded->find("paths");
          if (paths != nullptr && paths->is_array()) {
            for (const auto& p : paths->as_array()) {
              const std::string ps = json_string_of(&p);
              if (!ps.empty()) detail_note_file(d, ps);
            }
          }
        }
      }
    }
    if (!c.file.empty()) detail_note_file(d, c.file);
    d.tool_calls.push_back(std::move(c));
    return true;
  }
  if (ty == "tool/result") {
    ++d.tool_results_total;
    if (d.tool_results.size() >= kDetailRowsCap) return false;
    DetailToolResult r;
    r.line = line;
    r.time = time;
    if (data != nullptr && data->is_object()) {
      r.call_id = json_string_of(data->find("toolCallId"));
      if (r.call_id.empty()) {
        const Json* msg = data->find("message");
        if (msg != nullptr && msg->is_object()) r.call_id = json_string_of(msg->find("toolCallId"));
      }
      const Json* meta = data->find("meta");
      if (meta != nullptr && meta->is_object()) detail_note_file(d, json_string_of(meta->find("path")));
      const Json* msg = data->find("message");
      if (msg != nullptr && msg->is_object()) {
        const Json* content = msg->find("content");
        if (content != nullptr) {
          std::string full = content_text(*content);
          r.truncated = full.size() > kDetailResultCap;
          r.preview = full.substr(0, kDetailResultCap);
        }
      }
    }
    d.tool_results.push_back(std::move(r));
    return true;
  }
  return false;  // any other event type: counted in total_events, not rendered
}

// The detail road: read + decode + JSONL walk + per-line classification.
inline bool parse_session_detail(const fs::path& file, SessionDetail& out, std::string& why) {
  out = SessionDetail{};
  out.file = file.string();
  const std::string name = file.filename().string();
  std::string stem = strip_zstd_suffix(name);
  if (stem.size() >= 6 && stem.compare(stem.size() - 6, 6, ".jsonl") == 0) stem = stem.substr(0, stem.size() - 6);
  out.session_id = stem;
  std::error_code ec;
  const std::uint64_t sz = fs::file_size(file, ec);
  if (ec) { why = "cannot stat " + file.string(); return false; }
  (void)sz;
  std::string raw;
  if (!read_file_all(file, raw, why)) return false;
  std::string text = raw;
  if (is_zstd_name(name)) {
    std::string dec;
    if (!zstd_decode_all(raw, dec, why)) return false;
    text = std::move(dec);
  }
  const std::string file_s = file.string();
  std::size_t pos = 0;
  std::size_t line_no = 0;
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = text.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      std::string line(ln);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) {
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> j = fleet::Json::parse(line, &pe);
        if (j.has_value()) {
          ++out.total_events;
          long long time = -1;
          const Json* jtime = j->find("time");
          if (jtime != nullptr && jtime->is_number()) time = jtime->as_int64();
          detail_line(*j, file_s, line_no, time, out);
        }
      }
    }
    if (last) break;
    pos = eol + 1;
  }
  if (out.session_id.empty()) out.session_id = stem;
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
  std::string path;              // data.meta.path of the read
  std::size_t offset = 0;        // data.meta.offset
  std::size_t total_lines = 0;   // data.meta.totalLines
  std::map<std::size_t, std::string> lines;  // number -> text (verbatim)
};

inline bool block_chunk_from_event(const fleet::Json& ev, const std::string& session, const std::string& file,
                                   std::size_t line, BlockChunk& out, std::string& why) {
  const Json* type = ev.find("type");
  if (type == nullptr || !type->is_string() || type->as_string() != "tool/result") return false;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object()) return false;
  const Json* meta = data->find("meta");
  if (meta == nullptr || !meta->is_object()) return false;
  const Json* lines = meta->find("lines");
  if (lines == nullptr || !lines->is_array() || lines->as_array().empty()) return false;
  out = BlockChunk{};
  out.session = session;
  out.file = file;
  out.line = line;
  const Json* jp = meta->find("path");
  if (jp != nullptr && jp->is_string()) out.path = jp->as_string();
  const Json* jo = meta->find("offset");
  if (jo != nullptr && jo->is_number()) out.offset = static_cast<std::size_t>(jo->as_int64());
  const Json* jt = meta->find("totalLines");
  if (jt != nullptr && jt->is_number()) out.total_lines = static_cast<std::size_t>(jt->as_int64());
  for (const auto& e : lines->as_array()) {
    const Json* jn = e.find("number");
    const Json* jtx = e.find("text");
    if (jn == nullptr || !jn->is_number() || jtx == nullptr || !jtx->is_string()) {
      why = "a numbered-block line is not a {number,text} pair";
      return false;
    }
    out.lines[static_cast<std::size_t>(jn->as_int64())] = jtx->as_string();
  }
  return true;
}

// The stitch road's file scan: read + decode + JSONL walk, collecting every
// numbered-block chunk whose read path carries `needle` (case-insensitive).
// The session id is tracked from the session header event so chunk provenance
// names the session, not just the file.
inline bool scan_session_file_blocks(const fs::path& file, std::string needle_lower,
                                     std::vector<BlockChunk>& out, ScanStats& st, std::string& why) {
  SessionIndex meta;
  std::string text;
  if (!read_file_all(file, text, why)) return false;
  if (is_zstd_name(file.filename().string())) {
    std::string dec;
    if (!zstd_decode_all(text, dec, why)) return false;
    text = std::move(dec);
  }
  std::string session_id;
  std::size_t pos = 0;
  std::size_t line_no = 0;
  const std::string file_s = file.string();
  while (pos <= text.size()) {
    const std::size_t eol = text.find('\n', pos);
    const bool last = (eol == std::string::npos);
    const std::string ln = text.substr(pos, last ? std::string::npos : eol - pos);
    if (!ln.empty()) {
      ++line_no;
      std::string line(ln);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty()) {
        fleet::Json::ParseErr pe;
        const std::optional<fleet::Json> j = fleet::Json::parse(line, &pe);
        if (!j.has_value()) {
          ++st.parse_errors;
        } else {
          ++st.lines;
          const Json* jt = j->find("type");
          if (jt != nullptr && jt->is_string() && jt->as_string() == "session") {
            const Json* jid = j->find("id");
            if (jid != nullptr && jid->is_string() && !jid->as_string().empty()) session_id = jid->as_string();
          }
          BlockChunk c;
          std::string cwhy;
          if (block_chunk_from_event(*j, session_id, file_s, line_no, c, cwhy)) {
            std::string hay = c.path;
            std::transform(hay.begin(), hay.end(), hay.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            if (hay.find(needle_lower) != std::string::npos) out.push_back(std::move(c));
          }
        }
      }
    }
    if (last) break;
    pos = eol + 1;
  }
  return true;
}

// The stitcher (PLAN §5): rebuild a file from line-numbered read payloads;
// report gaps, overlaps, disagreements between duplicate reads; NEVER silently
// patch or pick winners. The reconstruction convention is the one the corpus
// proved 2026-12-05: lines joined with "\n" plus one trailing "\n" — verified
// byte-identical: a 317-line objects.h read re-stitches to the live file's sha256.
struct StitchReport {
  std::size_t chunks = 0;
  std::size_t numbers = 0;
  std::size_t max_number = 0;
  std::size_t overlaps = 0;        // duplicate numbers whose texts AGREE
  std::vector<std::size_t> gap_numbers;   // capped at the first 32
  std::vector<std::string> conflicts;     // locations + shas; NEVER the texts
  std::string reconstructed_sha256;       // sha256 of the reconstruction; set only when Ok
};

enum class StitchStatus { Ok, Empty, Gaps, Conflicts };

inline StitchStatus stitch_chunks(const std::vector<BlockChunk>& chunks, std::string& out_bytes,
                                  StitchReport& report) {
  out_bytes.clear();
  report = StitchReport{};
  if (chunks.empty()) return StitchStatus::Empty;
  report.chunks = chunks.size();
  std::map<std::size_t, std::pair<std::string, std::string>> by_number;  // number -> (text, provenance)
  for (const auto& c : chunks) {
    for (const auto& kv : c.lines) {
      const std::string prov = c.session + "/" + fs::path(c.file).filename().string() + ":" +
                               std::to_string(c.line);
      auto it = by_number.find(kv.first);
      if (it == by_number.end()) {
        by_number.emplace(kv.first, std::make_pair(kv.second, prov));
      } else {
        if (it->second.first == kv.second) {
          ++report.overlaps;  // a duplicate read that AGREES: the cross-check passed
        } else {
          report.conflicts.push_back(
              "line " + std::to_string(kv.first) + ": " + prov + " sha256=" + sha256_hex(kv.second) +
              " vs " + it->second.second + " sha256=" + sha256_hex(it->second.first) +
              " — the duplicate reads disagree; no winner is picked");
        }
        by_number[kv.first] = std::make_pair(kv.second, prov);  // reporting state only; a conflict refuses
      }
    }
  }
  report.numbers = by_number.size();
  if (!by_number.empty()) report.max_number = by_number.rbegin()->first;
  // gaps: numbers in [1..max] absent from the map; numbers outside the range
  // (0 or negative-shaped asks) are reported the same way, never silently.
  std::size_t present_in_range = 0;
  for (const auto& kv : by_number) {
    if (kv.first >= 1 && kv.first <= report.max_number) ++present_in_range;
  }
  for (std::size_t n = 1; n <= report.max_number && report.gap_numbers.size() < 32; ++n) {
    if (by_number.find(n) == by_number.end()) report.gap_numbers.push_back(n);
  }
  std::sort(report.gap_numbers.begin(), report.gap_numbers.end());
  if (!report.conflicts.empty()) return StitchStatus::Conflicts;
  if (report.max_number > 0 && present_in_range != report.max_number) return StitchStatus::Gaps;
  if (by_number.empty()) return StitchStatus::Empty;
  // clean: reconstruct — the proven convention
  std::string out;
  for (std::size_t n = 1; n <= report.max_number; ++n) {
    out += by_number[n].first;
    out += "\n";  // join: every line is terminated, so the last line's \n is the trailing one
  }
  out_bytes = std::move(out);
  report.reconstructed_sha256 = sha256_hex(out_bytes);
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
  std::string prov;  // file-stem:line of the evidence event
  std::string content;                    // Write: the full-file content
  std::string old_s, new_s;               // Edit
  bool replace_all = false;               // Edit
  std::map<std::size_t, std::string> lines;  // Read: number -> text
};

struct RecoverReport {
  std::size_t events_write = 0;
  std::size_t events_edit = 0;
  std::size_t events_read = 0;
  std::size_t edits_applied = 0;
  std::size_t edits_missed = 0;  // not found, ambiguous without replace_all, or state was empty
  std::size_t numbers = 0;
  std::size_t max_number = 0;
  std::vector<std::size_t> gap_numbers;  // capped at the first 32
  long long first_time = -1;
  long long last_time = -1;
  std::string reconstructed_sha256;      // set only when Ok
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
    if (a.time != b.time) return a.time < b.time;
    if (a.seq != b.seq) return a.seq < b.seq;
    return a.prov < b.prov;
  });
  std::map<std::size_t, std::string> state;
  for (const auto& e : evs) {
    if (e.time >= 0) {
      if (report.first_time < 0) report.first_time = e.time;
      if (e.time > report.last_time) report.last_time = e.time;
    }
    if (e.kind == RecoverKind::Write) {
      ++report.events_write;
      state.clear();
      const std::vector<std::string> lines = split_lines(e.content);
      for (std::size_t i = 0; i < lines.size(); ++i) state[i + 1] = lines[i];
      continue;
    }
    if (e.kind == RecoverKind::Edit) {
      ++report.events_edit;
      if (state.empty() || e.old_s.empty()) {
        ++report.edits_missed;
        continue;
      }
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
      for (std::size_t at = cur.find(e.old_s); at != std::string::npos; at = cur.find(e.old_s, from)) {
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
      for (std::size_t i = 0; i < lines.size(); ++i) state[i + 1] = lines[i];
      ++report.edits_applied;
      continue;
    }
    // Read: disk truth at its timestamp. Number 0 is not a file line — dropped
    // from the state but counted in nothing: the corpus numbers every line ≥ 1,
    // and a hypothetical 0 would corrupt the output convention, so it goes.
    ++report.events_read;
    for (const auto& kv : e.lines) {
      if (kv.first == 0) continue;
      state[kv.first] = kv.second;
    }
  }
  report.numbers = state.size();
  if (state.empty()) return RecoverStatus::Empty;
  report.max_number = state.rbegin()->first;
  for (std::size_t n = 1; n <= report.max_number && report.gap_numbers.size() < 32; ++n) {
    if (state.find(n) == state.end()) report.gap_numbers.push_back(n);
  }
  if (!report.gap_numbers.empty() || report.edits_missed > 0) {
    // Gaps still materialize the state — line numbers are PRESERVED (a missing
    // line becomes an empty line, never a silent shift): this is what
    // --allow-gaps writes. Status stays Gaps; the caller decides.
    std::string partial;
    for (std::size_t n = 1; n <= report.max_number; ++n) {
      auto it = state.find(n);
      partial += (it != state.end()) ? it->second : std::string();
      partial += "\n";
    }
    out_bytes = std::move(partial);
    report.reconstructed_sha256 = sha256_hex(out_bytes);
    return RecoverStatus::Gaps;
  }
  std::string out;
  for (const auto& kv : state) {
    out += kv.second;
    out += "\n";
  }
  out_bytes = std::move(out);
  report.reconstructed_sha256 = sha256_hex(out_bytes);
  return RecoverStatus::Ok;
}

// One event of one session file into recover evidence (both roads).
inline void recover_event_line(const fleet::Json& ev, const std::string& session, const std::string& file,
                               std::size_t line_no, const std::string& needle_lower,
                               std::vector<RecoverEvent>& out) {
  const Json* jt = ev.find("type");
  if (jt == nullptr || !jt->is_string()) return;
  const std::string ty = jt->as_string();
  if (ty != "tool/call" && ty != "tool/result") return;
  const Json* data = ev.find("data");
  if (data == nullptr || !data->is_object()) return;
  long long t = -1;
  const Json* jtime = ev.find("time");
  if (jtime != nullptr && jtime->is_number()) t = jtime->as_int64();
  long long seq = 0;
  const Json* jseq = ev.find("seq");
  if (jseq != nullptr && jseq->is_number()) seq = jseq->as_int64();
  const std::string prov = fs::path(file).filename().string() + ":" + std::to_string(line_no);
  if (ty == "tool/call") {
    const Json* name = data->find("name");
    if (name == nullptr || !name->is_string()) return;
    const std::string n = name->as_string();
    if (n != "write" && n != "edit") return;
    const Json* args = data->find("arguments");
    if (args == nullptr) return;
    std::optional<fleet::Json> decoded;
    if (args->is_string()) {
      fleet::Json::ParseErr pe;
      decoded = fleet::Json::parse(args->as_string(), &pe);
    } else if (args->is_object()) {
      decoded = *args;
    }
    if (!decoded.has_value() || !decoded->is_object()) return;
    const Json* jfp = decoded->find("file_path");
    if (jfp == nullptr || !jfp->is_string()) return;
    std::string hay = jfp->as_string();
    std::transform(hay.begin(), hay.end(), hay.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (hay.find(needle_lower) == std::string::npos) return;
    RecoverEvent e;
    e.time = t;
    e.seq = seq;
    e.session = session;
    e.prov = prov;
    if (n == "write") {
      e.kind = RecoverKind::Write;
      const Json* jc = decoded->find("content");
      if (jc != nullptr && jc->is_string()) e.content = jc->as_string();
    } else {
      e.kind = RecoverKind::Edit;
      const Json* jo = decoded->find("old_string");
      const Json* jn = decoded->find("new_string");
      const Json* jr = decoded->find("replace_all");
      if (jo != nullptr && jo->is_string()) e.old_s = jo->as_string();
      if (jn != nullptr && jn->is_string()) e.new_s = jn->as_string();
      if (jr != nullptr && jr->is_bool()) e.replace_all = jr->as_bool();
    }
    out.push_back(std::move(e));
    return;
  }
  // tool/result: the read road — the structured meta.lines payload
  BlockChunk c;
  std::string why;
  if (!block_chunk_from_event(ev, session, file, line_no, c, why)) return;
  std::string hay = c.path;
  std::transform(hay.begin(), hay.end(), hay.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  if (hay.find(needle_lower) == std::string::npos) return;
  RecoverEvent e;
  e.kind = RecoverKind::Read;
  e.time = t;
  e.seq = seq;
  e.session = session;
  e.prov = prov;
  e.lines = std::move(c.lines);
  out.push_back(std::move(e));
}

// The collector road: every evidence event in the root whose path carries the
// (lowercased) needle — writes, edits and numbered reads alike.
inline bool collect_recover_events(const fs::path& root, const std::string& needle_lower,
                                   std::vector<RecoverEvent>& out, std::string& why) {
  std::vector<fs::path> files;
  if (!list_session_files(root, files, why)) return false;
  for (const auto& f : files) {
    std::string text;
    std::string why_f;
    if (!read_file_all(f, text, why_f)) continue;  // an unreadable file is named by index
    if (is_zstd_name(f.filename().string())) {
      std::string dec;
      if (!zstd_decode_all(text, dec, why_f)) continue;
      text = std::move(dec);
    }
    std::string session_id;
    std::size_t pos = 0;
    std::size_t line_no = 0;
    const std::string file_s = f.string();
    while (pos <= text.size()) {
      const std::size_t eol = text.find('\n', pos);
      const bool last = (eol == std::string::npos);
      const std::string ln = text.substr(pos, last ? std::string::npos : eol - pos);
      if (!ln.empty()) {
        ++line_no;
        std::string line(ln);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
          fleet::Json::ParseErr pe;
          const std::optional<fleet::Json> j = fleet::Json::parse(line, &pe);
          if (j.has_value()) {
            const Json* jt = j->find("type");
            if (jt != nullptr && jt->is_string() && jt->as_string() == "session") {
              const Json* jid = j->find("id");
              if (jid != nullptr && jid->is_string() && !jid->as_string().empty()) session_id = jid->as_string();
            }
            recover_event_line(*j, session_id, file_s, line_no, needle_lower, out);
          }
        }
      }
      if (last) break;
      pos = eol + 1;
    }
  }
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
    if (!fs::is_directory(qdir, ec)) { why = qdir.string() + " exists and is not a directory"; return false; }
#if defined(__unix__) || defined(__APPLE__)
    std::error_code pe;
    const auto perms = fs::status(qdir, pe).permissions();
    if (pe) { why = "cannot read permissions of " + qdir.string(); return false; }
    const auto loose = fs::perms::group_read | fs::perms::group_write | fs::perms::group_exec |
                       fs::perms::others_read | fs::perms::others_write | fs::perms::others_exec;
    if ((perms & loose) != fs::perms::none) {
      why = qdir.string() + " is a quarantine dir and its permissions are looser than 0700";
      return false;
    }
#endif
    return true;
  }
  if (!fs::create_directories(qdir, ec)) { why = "cannot create " + qdir.string() + ": " + ec.message(); return false; }
#if defined(__unix__) || defined(__APPLE__)
  fs::permissions(qdir, fs::perms::owner_all, ec);  // 0700
  if (ec) { why = "created " + qdir.string() + " but cannot set 0700: " + ec.message(); return false; }
#endif
  return true;
}

inline ExtractResult extract_row(const fs::path& qdir, const PayloadRow& row) {
  ExtractResult r;
  if (!quarantine_ready(qdir, r.why)) return r;
  const fs::path payload = qdir / (row.sha256 + ".bin");
  const fs::path sidecar = qdir / (row.sha256 + ".json");
  {
    std::ofstream f(payload, std::ios::binary | std::ios::trunc);
    if (!f) { r.why = "cannot write " + payload.string(); return r; }
    f.write(row.bytes.data(), static_cast<std::streamsize>(row.bytes.size()));
    f.close();
    if (!f) { r.why = "write error on " + payload.string(); return r; }
  }
#if defined(__unix__) || defined(__APPLE__)
  {
    std::error_code ec;
    fs::permissions(payload, fs::perms::owner_read | fs::perms::owner_write, ec);  // 0600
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
    std::ofstream f(sidecar, std::ios::trunc);
    if (!f) { r.why = "cannot write " + sidecar.string(); return r; }
    f << Json::make_object(std::move(m)).dump();
    f.close();
  }
#if defined(__unix__) || defined(__APPLE__)
  {
    std::error_code ec;
    fs::permissions(sidecar, fs::perms::owner_read | fs::perms::owner_write, ec);  // 0600
  }
#endif
  r.ok = true;
  r.payload_path = payload.string();
  r.sidecar_path = sidecar.string();
  return r;
}

}  // namespace fleet::sessioncat

#endif  // FLEET_SESSIONCAT_HPP