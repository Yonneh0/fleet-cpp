#pragma once
// session_wire.hpp — the ATTACHMENT and MANIFEST wire law, shared by the pusher
// (src/servers/session_push.cpp) and the receiver (src/servers/memoryd_svc.cpp).
// Header-only, inline, like sessioncat.hpp: two ends holding two copies of one
// shape is how they drift, and this audit has already measured what drift costs.
//
// WHY THIS EXISTS — measured 2026-12-13 over the reference corpus (485 session
// files, 847,910 events): the files carry 649 image references / 517 unique
// attachments / 140,543,906 recorded bytes, and the store held ZERO of them.
// Not "some missing" — zero, proven by hashing every local attachment object
// against every corpus attachmentId. The reason is structural, not accidental:
// session_push walks transcripts and ships DECODED TEXT chunks, and memoryd's
// session_delta consumer files TEXT blobs. The reference (`attachmentId:
// "sha256:…"`) travels with the session; the bytes it names never leave the box
// that made them. A fleet backup that cannot show one image is half a backup,
// and — worse — nothing on either side could answer the question "do I hold
// them?", because neither end had ever represented the concept.
//
// THE THREE ROLES THIS ADDS (and only these; session_delta is untouched):
//   session_object   one base64 chunk of ONE attachment, addressed by the
//                    sha256 that already names it. Completeness is SELF-PROVING:
//                    when all chunks are in, the receiver hashes the assembly and
//                    compares it to the id it was asked for. No trust needed.
//   session_manifest what one session FILE is: decoded-stream length and sha256,
//                    how many chunks its text claimed, and the attachmentIds it
//                    references. This is what lets the receiver say COMPLETE, or
//                    name exactly what is missing. Before this, the store held
//                    fragments and could not tell a whole session from a truncation.
//   coverage         the account: per session file, text declared vs held; per
//                    attachment, referenced vs held. Missing items are NAMED.
//
// SIZE LAW: memoryd refuses payload text above schema.max_text_bytes (default
// 16384, store.hpp:84 — DATA, per-store). A base64 chunk is text, so the raw
// payload of one object chunk is THREE QUARTERS of that bound: 12288 raw bytes
// encode to exactly 16384 characters, with no padding and nothing to spare.
// Like the pusher's text cap (session_push_svc.hpp:22) this is a COMPILED-IN
// DEFAULT that must not exceed the target store's configured bound; reading the
// remote schema is the same open item that law names.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/json.hpp"
#include "core/store.hpp" // fleet::store::sha256_hex — the repo's own SHA-256

namespace fleet {
namespace wire {

// ---- kinds (the two this audit opens) ----
inline constexpr const char* kKindObject = "session_object";
inline constexpr const char* kKindManifest = "session_manifest";

// ---- caps ----
inline constexpr std::size_t kChunkRaw = 12288;   // 12288 * 4 / 3 == 16384 exactly
inline constexpr std::size_t kChunkB64 = 16384;   // the encoded ceiling of one chunk
inline constexpr std::uint64_t kMaxObjectBytes = 64ull << 20; // one object's declared size
inline constexpr std::size_t kObjectHexLen = 64;  // sha256, lowercase hex
// A manifest line has to fit schema.max_line_bytes (default 65536), and each id
// costs ~72 characters, so 512 per part is the honest ceiling — and a session that
// references MORE is SPLIT across parts (see part/parts below), never truncated.
// A declaration that quietly stops at a cap is the same silent-partial defect this
// audit exists to close.
inline constexpr std::size_t kMaxAttachmentsPerManifest = 512;

// ---- base64 (the WIRE's own codec: encode here, strict decode here) ----
// The repo carries several base64 readers already (sessioncat.hpp:238,
// projectsvc.cpp:2519, imagesvc.cpp:160, voicesvc.cpp:100) that disagree on
// padding and whitespace. This one is the transport's: canonical RFC 4648,
// "=" padding only at the end, length a multiple of 4, and any other character
// refuses the whole string. A silently-lenient decoder is how a truncated
// payload becomes a corrupt image.
inline const char* b64_alphabet() {
  static const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  return a;
}

inline std::string b64_encode(const std::string& in) {
  const char* a = b64_alphabet();
  std::string o;
  o.reserve(((in.size() + 2) / 3) * 4);
  std::size_t i = 0;
  for (; i + 3 <= in.size(); i += 3) {
    const std::uint32_t v = (static_cast<std::uint8_t>(in[i]) << 16) |
                            (static_cast<std::uint8_t>(in[i + 1]) << 8) |
                            static_cast<std::uint8_t>(in[i + 2]);
    o.push_back(a[(v >> 18) & 63]);
    o.push_back(a[(v >> 12) & 63]);
    o.push_back(a[(v >> 6) & 63]);
    o.push_back(a[v & 63]);
  }
  const std::size_t rem = in.size() - i;
  if (rem == 1) {
    const std::uint32_t v = static_cast<std::uint8_t>(in[i]) << 16;
    o.push_back(a[(v >> 18) & 63]);
    o.push_back(a[(v >> 12) & 63]);
    o.push_back('=');
    o.push_back('=');
  } else if (rem == 2) {
    const std::uint32_t v =
        (static_cast<std::uint8_t>(in[i]) << 16) | (static_cast<std::uint8_t>(in[i + 1]) << 8);
    o.push_back(a[(v >> 18) & 63]);
    o.push_back(a[(v >> 12) & 63]);
    o.push_back(a[(v >> 6) & 63]);
    o.push_back('=');
  }
  return o;
}

// Strict: rejects any character outside the alphabet, padding anywhere but the
// end, a length that is not a multiple of 4, and a padding group whose leftover
// bits are not zero (that residue is data the encoder did not send).
inline bool b64_decode(const std::string& in, std::string& out, std::string& why) {
  static int rev[256];
  static bool init = false;
  if (!init) {
    for (int i = 0; i < 256; ++i)
      rev[i] = -1;
    const char* a = b64_alphabet();
    for (int i = 0; i < 64; ++i)
      rev[static_cast<unsigned char>(a[i])] = i;
    init = true;
  }
  out.clear();
  if (in.size() % 4 != 0) {
    why = "base64 length is not a multiple of 4 — a truncated payload is a refusal, not a payload";
    return false;
  }
  std::size_t pad = 0;
  while (pad < in.size() && in[in.size() - 1 - pad] == '=')
    ++pad;
  if (pad > 2) {
    why = "base64 carries more than two '=' of padding";
    return false;
  }
  std::uint32_t acc = 0;
  int bits = 0;
  for (std::size_t i = 0; i + pad < in.size(); ++i) {
    const int v = rev[static_cast<unsigned char>(in[i])];
    if (v < 0) {
      why = std::string("base64 carries a character that is not in the alphabet: '") + in[i] + "'";
      return false;
    }
    acc = (acc << 6) | static_cast<std::uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  // Any bits left over after the last whole byte are the padding group's
  // discarded tail, and they must be ZERO: "ab==" carries 12 bits for one byte,
  // and those 4 leftover bits are data the encoder never sent. Testing only for
  // six-or-more is how `ab==` slipped through as if it were canonical.
  if (bits > 0 && (acc & ((1u << bits) - 1u)) != 0) {
    why = "base64 padding leaves a non-zero residue — the bytes are not what the encoder wrote";
    return false;
  }
  return true;
}

// ---- the attachment id ----
// Json keeps Int64 and UInt64 in SEPARATE slots and a parsed decimal lands in
// the Int64 one (core/json.cpp:502-503), so reading `"n":1` with as_uint64()
// answers 0. That is not a curiosity: it is how a chunk ordinal becomes "chunk
// ordinal 0 is outside 1..0" and no object ever completes. Read every count
// through this; a double, a string or a negative is a refusal, never a zero.
inline bool json_uint(const Json& j, std::uint64_t& out) {
  if (j.is_uint64()) {
    out = j.as_uint64();
    return true;
  }
  if (j.is_int64()) {
    const std::int64_t v = j.as_int64();
    if (v < 0)
      return false;
    out = static_cast<std::uint64_t>(v);
    return true;
  }
  return false;
}

// Sessions write `attachmentId:"sha256:<64 lowercase hex>"`. Both spellings are
// accepted on the wire (a bare hex is the same address); the CANONICAL form the
// receiver files by is the bare 64 hex.
inline bool object_hex(const std::string& id, std::string& hex, std::string& why) {
  std::string s = id;
  if (s.size() > 7 && s.compare(0, 7, "sha256:") == 0)
    s = s.substr(7);
  if (s.size() != kObjectHexLen) {
    why = "attachment id must be sha256:<" + std::to_string(kObjectHexLen) +
          " lowercase hex> (or bare hex), got " + std::to_string(s.size()) + " characters";
    return false;
  }
  for (char c : s) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    if (!ok) {
      why = "attachment id carries a character outside lowercase hex: '" + std::string(1, c) + "'";
      return false;
    }
  }
  hex = s;
  return true;
}

// Where one object lives in the store. Two-level fan-out (the harness's own
// attachment-store shape) so a directory never holds the whole corpus, and the
// name is the id, so a store can be verified by walking it.
inline std::string object_rel(const std::string& hex) {
  return "sessions/objects/" + hex.substr(0, 2) + "/" + hex;
}

// ---- chunking (pure; both ends count chunks the same way) ----
inline std::size_t chunk_count(std::uint64_t bytes) {
  if (bytes == 0)
    return 0;
  return static_cast<std::size_t>((bytes + kChunkRaw - 1) / kChunkRaw);
}

// ---- the pusher's envelope builders (fixed key order, like body_build) ----
// Each carries payload.sha, the field /ingest dedups on (the session_delta law
// extended, not invented): sha12 over the exact bytes that make this item what
// it is, so a crash-retry of the SAME chunk is a dedupe and a retry of a
// DIFFERENT chunk is a new item. Object sha covers the ordinal too — a chunk of
// a repetitive object can repeat its content byte-for-byte, and only the
// ordinal says which one this is.
inline std::string object_sha12(const std::string& hex, std::size_t n, const std::string& raw) {
  return store::sha256_hex(hex + ":" + std::to_string(n) + ":" + raw).substr(0, 12);
}

inline std::string manifest_sha12(const std::string& session, const std::string& stream_sha256,
                                   std::size_t part) {
  return store::sha256_hex("manifest:" + session + ":" + stream_sha256 + ":" +
                           std::to_string(part))
      .substr(0, 12);
}

inline std::string object_body(const std::string& hex, std::size_t n, std::size_t total,
                               std::uint64_t declared_bytes, const std::string& raw_chunk) {
  std::string o = std::string("{\"kind\":\"") + kKindObject + "\",\"actor\":\"x1-session-push\"" +
                  ",\"payload\":{\"id\":\"sha256:" + hex + "\",\"n\":" + std::to_string(n) +
                  ",\"total\":" + std::to_string(total) +
                  ",\"bytes\":" + std::to_string(declared_bytes) + ",\"sha\":\"" +
                  object_sha12(hex, n, raw_chunk) + "\",\"blob\":\"" + b64_encode(raw_chunk) +
                  "\"}}";
  return o;
}

inline std::string manifest_body(const std::string& session_rel, std::uint64_t stream_bytes,
                                 const std::string& stream_sha256, std::size_t text_chunks,
                                 const std::vector<std::string>& attachment_ids, std::size_t part,
                                 std::size_t parts) {
  std::string ids;
  for (std::size_t i = 0; i < attachment_ids.size(); ++i) {
    if (i)
      ids += ",";
    ids += Json::make_string(attachment_ids[i]).dump();
  }
  std::string esc = Json::make_string(session_rel).dump();
  return std::string("{\"kind\":\"") + kKindManifest + "\",\"actor\":\"x1-session-push\"" +
         ",\"payload\":{\"session\":" + esc + ",\"stream_bytes\":" + std::to_string(stream_bytes) +
         ",\"stream_sha256\":\"" + stream_sha256 + "\",\"text_chunks\":" +
         std::to_string(text_chunks) + ",\"part\":" + std::to_string(part) + ",\"parts\":" +
         std::to_string(parts) + ",\"sha\":\"" + manifest_sha12(session_rel, stream_sha256, part) +
         "\",\"attachments\":[" + ids + "]}}";
}

// ---- what the receiver finds in a session transcript ----
// Scan the DECODED stream for the references the file makes. This is a scan of
// the exact bytes, not a JSON walk: the pusher must not fail to report a
// reference because one line of a huge transcript is malformed, and the
// reference pattern is fixed by the harness writer.
inline std::vector<std::string> attachments_referenced(const std::string& decoded) {
  std::vector<std::string> ids;
  static const std::string key = "\"attachmentId\":\"sha256:";
  std::size_t at = 0;
  while ((at = decoded.find(key, at)) != std::string::npos) {
    const std::size_t start = at + key.size();
    if (start + kObjectHexLen > decoded.size())
      break;
    std::string hex = decoded.substr(start, kObjectHexLen);
    bool ok = true;
    for (char c : hex) {
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
        ok = false;
        break;
      }
    }
    if (ok) {
      bool dup = false;
      for (const auto& h : ids)
        if (h == hex) {
          dup = true;
          break;
        }
      if (!dup)
        ids.push_back(std::move(hex));
    }
    at = start;
  }
  return ids;
}

// ---- the receiver's parse of one queued object entry ----
struct ObjectEnvelope {
  std::string hex;          // canonical 64-hex
  std::size_t n = 0;        // 1-based chunk ordinal
  std::size_t total = 0;
  std::uint64_t bytes = 0;  // declared object size
  std::string raw;          // decoded chunk bytes
};

inline bool parse_object(const std::string& payload_json, ObjectEnvelope& o, std::string& why) {
  Json::ParseErr perr;
  const auto j = Json::parse(payload_json, &perr);
  if (!j || !j->is_object()) {
    why = "payload is not a JSON object" + (j ? std::string() : ": " + perr.message);
    return false;
  }
  std::uint64_t nu = 0, nt = 0, nb = 0;
  const Json* ji = j->find("id");
  const Json* jn = j->find("n");
  const Json* jt = j->find("total");
  const Json* jb = j->find("bytes");
  const Json* jblob = j->find("blob");
  if (!ji || !ji->is_string()) {
    why = "needs a string id";
    return false;
  }
  if (!object_hex(ji->as_string(), o.hex, why))
    return false;
  if (!jn || !jt || !json_uint(*jn, nu) || !json_uint(*jt, nt)) {
    why = "needs integer n and total";
    return false;
  }
  if (!jb || !json_uint(*jb, nb)) {
    why = "needs integer bytes";
    return false;
  }
  if (!jblob || !jblob->is_string()) {
    why = "needs a base64 string blob";
    return false;
  }
  o.n = static_cast<std::size_t>(nu);
  o.total = static_cast<std::size_t>(nt);
  o.bytes = nb;
  if (o.n < 1 || o.total < 1 || o.n > o.total) {
    why = "chunk ordinal " + std::to_string(o.n) + " is outside 1.." + std::to_string(o.total);
    return false;
  }
  if (o.bytes > kMaxObjectBytes) {
    why = "declared object size " + std::to_string(o.bytes) + " exceeds the cap " +
          std::to_string(kMaxObjectBytes);
    return false;
  }
  if (o.total != chunk_count(o.bytes)) {
    why = "total=" + std::to_string(o.total) + " disagrees with bytes=" + std::to_string(o.bytes) +
          " at chunk size " + std::to_string(kChunkRaw) + " (expected " +
          std::to_string(chunk_count(o.bytes)) + ")";
    return false;
  }
  if (jblob->as_string().size() > kChunkB64) {
    why = "encoded chunk is " + std::to_string(jblob->as_string().size()) +
          " characters, above the transport ceiling " + std::to_string(kChunkB64);
    return false;
  }
  return b64_decode(jblob->as_string(), o.raw, why);
}

// ---- the receiver's parse of one queued manifest entry ----
struct ManifestEnvelope {
  std::string session;
  std::uint64_t stream_bytes = 0;
  std::string stream_sha256;
  std::size_t text_chunks = 0;
  std::size_t part = 0;  // 0-based split index (0 of 1 in the ordinary case)
  std::size_t parts = 1;
  std::vector<std::string> attachments; // canonical hex
};

inline bool parse_manifest(const std::string& payload_json, ManifestEnvelope& m,
                           std::string& why) {
  Json::ParseErr perr;
  const auto j = Json::parse(payload_json, &perr);
  if (!j || !j->is_object()) {
    why = "payload is not a JSON object" + (j ? std::string() : ": " + perr.message);
    return false;
  }
  const Json* js = j->find("session");
  const Json* jby = j->find("stream_bytes");
  const Json* jsh = j->find("stream_sha256");
  const Json* jtc = j->find("text_chunks");
  const Json* ja = j->find("attachments");
  if (!js || !js->is_string() || js->as_string().empty()) {
    why = "needs a non-empty string session";
    return false;
  }
  std::uint64_t nsb = 0, ntc = 0;
  if (!jby || !json_uint(*jby, nsb)) {
    why = "needs integer stream_bytes";
    return false;
  }
  if (!jsh || !jsh->is_string() || jsh->as_string().size() != kObjectHexLen) {
    why = "needs the decoded stream's sha256 (64 lowercase hex)";
    return false;
  }
  if (!jtc || !json_uint(*jtc, ntc)) {
    why = "needs integer text_chunks";
    return false;
  }
  std::uint64_t npt = 0, nps = 1;
  if (const Json* jpt = j->find("part"); jpt != nullptr && !json_uint(*jpt, npt)) {
    why = "part must be a non-negative integer";
    return false;
  }
  if (const Json* jps = j->find("parts"); jps != nullptr && !json_uint(*jps, nps)) {
    why = "parts must be a non-negative integer";
    return false;
  }
  if (nps < 1) {
    why = "parts must be >= 1";
    return false;
  }
  if (npt >= nps) {
    why = "part " + std::to_string(npt) + " is outside 0.." + std::to_string(nps - 1);
    return false;
  }
  if (!ja || !ja->is_array()) {
    why = "needs an attachments array (empty is honest; absent is not)";
    return false;
  }
  m.session = js->as_string();
  m.stream_bytes = nsb;
  m.stream_sha256 = jsh->as_string();
  m.text_chunks = static_cast<std::size_t>(ntc);
  m.part = static_cast<std::size_t>(npt);
  m.parts = static_cast<std::size_t>(nps);
  if (ja->as_array().size() > kMaxAttachmentsPerManifest) {
    why = "manifest lists " + std::to_string(ja->as_array().size()) + " attachments, above " +
          std::to_string(kMaxAttachmentsPerManifest);
    return false;
  }
  for (const Json& e : ja->as_array()) {
    if (!e.is_string()) {
      why = "every attachment must be a string";
      return false;
    }
    std::string hex;
    if (!object_hex(e.as_string(), hex, why))
      return false;
    m.attachments.push_back(std::move(hex));
  }
  return true;
}

// ---- the account the receiving side owes ----
// Held means PRESENT AND HASH-AGREEING: an object whose assembled bytes hash to
// its id. Anything else is named, never counted.
struct ObjectAccount {
  std::string hex;
  bool held = false;
  std::size_t chunks_seen = 0;
  std::size_t chunks_total = 0;
  std::uint64_t bytes = 0;
  bool hash_agrees = false;
  std::string why; // why not held: incomplete (n/total), hash mismatch, absent
};

struct SessionAccount {
  std::string session;
  bool manifest_present = false;
  std::uint64_t stream_bytes = 0;
  std::string stream_sha256;
  std::size_t text_chunks_declared = 0;
  std::size_t text_chunks_held = 0; // rows in the sessions index naming this session
  std::uint64_t text_bytes_held = 0;
  std::vector<ObjectAccount> attachments;
  std::size_t held_count = 0;
  std::size_t missing_count = 0;
  std::uint64_t held_bytes = 0;
  std::uint64_t missing_bytes = 0;
  std::string note; // the honest absence: "no manifest" for a pre-ATT session
};

inline Json account_json(const SessionAccount& a) {
  std::vector<Json::Pair> o;
  o.push_back({"session", Json::make_string(a.session)});
  o.push_back({"manifest_present", Json::make_bool(a.manifest_present)});
  o.push_back({"stream_bytes", Json::make_uint(a.stream_bytes)});
  o.push_back({"stream_sha256", Json::make_string(a.stream_sha256)});
  o.push_back({"text_chunks_declared", Json::make_uint(a.text_chunks_declared)});
  o.push_back({"text_chunks_held", Json::make_uint(a.text_chunks_held)});
  o.push_back({"text_bytes_held", Json::make_uint(a.text_bytes_held)});
  std::vector<Json> atts;
  for (const ObjectAccount& x : a.attachments) {
    std::vector<Json::Pair> p;
    p.push_back({"attachment_id", Json::make_string("sha256:" + x.hex)});
    p.push_back({"held", Json::make_bool(x.held)});
    p.push_back({"bytes", Json::make_uint(x.bytes)});
    p.push_back({"chunks_seen", Json::make_uint(x.chunks_seen)});
    p.push_back({"chunks_total", Json::make_uint(x.chunks_total)});
    p.push_back({"hash_agrees", Json::make_bool(x.hash_agrees)});
    if (!x.why.empty())
      p.push_back({"why", Json::make_string(x.why)});
    atts.push_back(Json::make_object(std::move(p)));
  }
  o.push_back({"attachments", Json::make_array(std::move(atts))});
  o.push_back({"attachments_held", Json::make_uint(a.held_count)});
  o.push_back({"attachments_missing", Json::make_uint(a.missing_count)});
  o.push_back({"bytes_held", Json::make_uint(a.held_bytes)});
  o.push_back({"bytes_missing", Json::make_uint(a.missing_bytes)});
  if (!a.note.empty())
    o.push_back({"note", Json::make_string(a.note)});
  return Json::make_object(std::move(o));
}

} // namespace wire
} // namespace fleet
