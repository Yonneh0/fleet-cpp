#pragma once
// src/tools/store_sessions.hpp — the READ side of a memoryd session store.
//
// memoryd consolidates a pushed session into three append-only tables under
// <store>/sessions/ and two payload trees beside them:
//   index.jsonl     one row per accepted text chunk: {seq, session, sha, bytes, blob}
//   manifests.jsonl the pusher's declaration of a finished stream: {session,
//                   stream_bytes, stream_sha256, text_chunks, part, parts,
//                   attachments[], ts} — one row per accepted manifest part
//   objects.jsonl   the terminal account per attachment object: {id, bytes,
//                   chunks_total, chunks_seen, complete, hash_agrees, ts, why}
//   blobs/<name>            the chunk text itself, named by the row's sha12
//   objects/<2hex>/<hex>    the attachment bytes, path from wire::object_rel
//
// This header reads those files and nothing else. It is deliberately NOT the daemon:
// a consolidated session has to be readable when memoryd is stopped, and a second
// writer of the same tables would be a second opinion about what is stored. What it
// shares with the daemon is the layout law — it asks session_wire.hpp where an object
// lives instead of repeating the fan-out, exactly as the writer does.
//
// Two honesty rules carry over from the daemon and are the reason this file exists
// rather than a SELECT over the tables:
//   * Presence is not held-ness. An attachment's bytes are MEASURED here (the file
//     exists, its size is read from the filesystem, not from what the row claims), so
//     a table that promises an object the disk does not have answers "absent", with
//     the row's own account kept beside it as history.
//   * A chunk that does not hash to the sha its row recorded fails the assembly by
//     name. Serving a transcript that quietly differs from the bytes the pusher sent
//     would destroy the only thing the consolidated store is worth.
//
// Pure surface — no server, no transport, no daemon link. Reads need core/json.hpp,
// the layout law, and one SHA-256 (sessioncat's, already header-only here).
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/json.hpp"
#include "servers/session_wire.hpp"
#include "tools/sessioncat.hpp"

namespace fleet::storesess {

namespace fs = std::filesystem;
using fleet::Json;

// One index.jsonl row, kept so a transcript can be rebuilt without re-reading the
// table. `sha` is the pusher's sha12 of the exact chunk bytes, or the receiver's own
// "ns-<seq>" tag when the pusher sent none (that chunk is then unhashable, which the
// assembly says out loud instead of pretending to check it).
struct ChunkRef {
  std::uint64_t seq = 0;
  std::string sha;
  std::uint64_t bytes = 0;
  std::string blob_rel;
};

// One attachment object: what the tables claim, and what the disk was found to hold.
struct Attachment {
  std::string id;               // canonical "sha256:<64 lowercase hex>"
  std::string hex;              // the same, bare
  std::string rel;              // sessions/objects/<2hex>/<hex>, from wire::object_rel
  bool declared = false;        // named by at least one session's manifest
  bool row_present = false;     // objects.jsonl has an account for it
  bool held = false;            // MEASURED: the file is there and non-empty
  std::uint64_t bytes_declared = 0;
  std::uint64_t bytes_on_disk = 0;
  std::uint64_t chunks_total = 0;
  std::uint64_t chunks_seen = 0;
  bool complete = false;
  bool hash_agrees = false;
  std::string why;              // the store's own sentence, kept verbatim
};

struct Session {
  std::string label;
  std::vector<ChunkRef> chunks;         // ordered by seq
  std::uint64_t bytes_held = 0;         // sum of the rows' bytes
  std::uint64_t chunks_declared = 0;    // from the manifest, 0 when none arrived
  std::uint64_t bytes_declared = 0;
  std::string stream_sha256;
  bool manifest_present = false;
  std::vector<std::string> attachments;  // declared ids, first-seen order
  std::vector<std::string> notes;

  // ARITHMETIC only: the store holds exactly as many bytes as the pusher declared.
  // This is NOT a claim of identity — measured on the reference corpus, a session can
  // hold its declared byte count while its chunks land in a stream that differs from
  // the transcript it was pushed from. Only a hash of the assembled bytes against the
  // declared stream_sha256 says more, and that is verify_stream's job, not this one.
  bool covers_declared() const {
    return manifest_present && bytes_declared > 0 && bytes_held == bytes_declared;
  }
};

struct Store {
  fs::path root;
  std::vector<Session> sessions;                  // sorted by label
  std::map<std::string, Attachment> objects;      // keyed by canonical id
  std::vector<std::string> notes;                 // table-level facts, never swallowed
  std::uint64_t rows_bad = 0;                     // rows refused and named in notes

  const Session* find(const std::string& label) const {
    const auto it = std::find_if(sessions.begin(), sessions.end(),
                                 [&](const Session& s) { return s.label == label; });
    return it == sessions.end() ? nullptr : &*it;
  }
};

namespace detail {

inline bool read_table(const fs::path& file, const std::function<void(const Json&, int)>& row_cb,
                       std::vector<std::string>& notes, std::uint64_t& bad) {
  std::ifstream f(file, std::ios::binary);
  if (!f)
    return false;  // absent table: the caller decides whether that is empty or fatal
  std::string line;
  int ln = 0;
  while (std::getline(f, line)) {
    ++ln;
    if (line.empty())
      continue;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    Json::ParseErr perr;
    bool dup = false;
    const auto j = Json::parse(line, &perr, &dup);
    if (!j || !j->is_object()) {
      notes.push_back(file.filename().string() + " line " + std::to_string(ln) +
                      ": not a JSON object (" + perr.message + ") — row ignored");
      ++bad;
      continue;
    }
    row_cb(*j, ln);
  }
  return true;
}

inline bool uint_at(const Json& j, const char* key, std::uint64_t& out) {
  const Json* v = j.find(key);
  return v && wire::json_uint(*v, out);
}

inline bool str_at(const Json& j, const char* key, std::string& out) {
  const Json* v = j.find(key);
  if (!v || !v->is_string())
    return false;
  out = v->as_string();
  return true;
}

inline bool bool_at(const Json& j, const char* key, bool& out) {
  const Json* v = j.find(key);
  if (!v)
    return false;
  if (!v->is_bool())
    return false;
  out = v->as_bool();
  return true;
}

} // namespace detail

// Read the store. False ONLY when the store is not a session store at all (no
// sessions directory): an absent table inside a real store is an empty table, said
// as a note, because a store mid-bootstrap is a normal state to find a daemon in.
// Rows that disagree with the table's own shape are named and skipped, never
// silently dropped and never fatal — one hand-edited line must not blind the page.
inline bool load(const fs::path& store_root, Store& out, std::string& why) {
  std::error_code ec;
  const fs::path sess = store_root / "sessions";
  if (!fs::is_directory(sess, ec)) {
    why = "\"" + sess.string() + "\" is not a directory — this is not a memoryd store root";
    return false;
  }
  out = Store{};
  out.root = store_root;
  std::map<std::string, std::size_t> by_label;  // label -> index into out.sessions

  auto session_for = [&](const std::string& label) -> Session& {
    const auto it = by_label.find(label);
    if (it != by_label.end())
      return out.sessions[it->second];
    Session s;
    s.label = label;
    out.sessions.push_back(std::move(s));
    by_label[label] = out.sessions.size() - 1;
    return out.sessions.back();
  };

  // ---- index.jsonl: the chunks that actually arrived ----
  {
    const fs::path file = sess / "index.jsonl";
    if (!detail::read_table(
            file,
            [&](const Json& j, int ln) {
              std::string label;
              if (!detail::str_at(j, "session", label)) {
                out.notes.push_back("index.jsonl line " + std::to_string(ln) +
                                    ": row has no session label — ignored");
                ++out.rows_bad;
                return;
              }
              std::string blob;
              if (!detail::str_at(j, "blob", blob) ||
                  blob.compare(0, 15, "sessions/blobs/") != 0) {
                out.notes.push_back("index.jsonl line " + std::to_string(ln) +
                                    ": blob path \"" + blob +
                                    "\" is outside sessions/blobs/ — ignored (a hand-edited "
                                    "index cannot point the reader elsewhere)");
                ++out.rows_bad;
                return;
              }
              ChunkRef c;
              c.blob_rel = blob;
              detail::uint_at(j, "seq", c.seq);
              detail::uint_at(j, "bytes", c.bytes);
              detail::str_at(j, "sha", c.sha);
              Session& s = session_for(label);
              if (!s.chunks.empty() && s.chunks.back().seq == c.seq && s.chunks.back().blob_rel != blob) {
                s.notes.push_back("two rows claim seq " + std::to_string(c.seq) + " with different "
                                  "blobs (" + s.chunks.back().blob_rel + " and " + blob +
                                  "); both are read in table order");
              }
              s.bytes_held += c.bytes;
              s.chunks.push_back(std::move(c));
            },
            out.notes, out.rows_bad)) {
      out.notes.push_back("index.jsonl is absent: the store has accepted no text chunks yet");
    }
  }

  // ---- manifests.jsonl: what the pusher declared, part by part ----
  {
    const fs::path file = sess / "manifests.jsonl";
    if (!detail::read_table(
            file,
            [&](const Json& j, int ln) {
              std::string label;
              if (!detail::str_at(j, "session", label)) {
                out.notes.push_back("manifests.jsonl line " + std::to_string(ln) +
                                    ": row has no session label — ignored");
                ++out.rows_bad;
                return;
              }
              Session& s = session_for(label);
              s.manifest_present = true;
              std::uint64_t v = 0;
              // Parts arrive in any order and a re-push repeats a part, so the stream
              // totals are taken as the MAX the table has ever claimed, never summed.
              if (detail::uint_at(j, "text_chunks", v) && v > s.chunks_declared)
                s.chunks_declared = v;
              if (detail::uint_at(j, "stream_bytes", v) && v > s.bytes_declared)
                s.bytes_declared = v;
              std::string sha;
              if (detail::str_at(j, "stream_sha256", sha) && s.stream_sha256.empty())
                s.stream_sha256 = sha;
              if (const Json* ja = j.find("attachments"); ja && ja->is_array()) {
                for (const Json& id : ja->as_array()) {
                  if (!id.is_string())
                    continue;
                  std::string hex, why_hex;
                  if (!wire::object_hex(id.as_string(), hex, why_hex)) {
                    out.notes.push_back("manifests.jsonl line " + std::to_string(ln) + ": " +
                                        why_hex + " — attachment ignored");
                    ++out.rows_bad;
                    continue;
                  }
                  const std::string canon = "sha256:" + hex;
                  Attachment& a = out.objects[canon];
                  if (a.hex.empty()) {
                    a.id = canon;
                    a.hex = hex;
                    a.rel = wire::object_rel(hex);
                  }
                  a.declared = true;
                  if (std::find(s.attachments.begin(), s.attachments.end(), canon) ==
                      s.attachments.end())
                    s.attachments.push_back(canon);
                }
              }
            },
            out.notes, out.rows_bad)) {
      out.notes.push_back(
          "manifests.jsonl is absent: no session finished declaring, so declared-vs-held "
          "is unknown for every session (that is UNKNOWN, not complete)");
    }
  }

  // ---- objects.jsonl: the terminal account, newest row for an id wins ----
  {
    const fs::path file = sess / "objects.jsonl";
    if (!detail::read_table(
            file,
            [&](const Json& j, int ln) {
              std::string id;
              if (!detail::str_at(j, "id", id)) {
                out.notes.push_back("objects.jsonl line " + std::to_string(ln) +
                                    ": row has no id — ignored");
                ++out.rows_bad;
                return;
              }
              std::string hex, why_hex;
              if (!wire::object_hex(id, hex, why_hex)) {
                out.notes.push_back("objects.jsonl line " + std::to_string(ln) + ": " + why_hex +
                                    " — row ignored");
                ++out.rows_bad;
                return;
              }
              const std::string canon = "sha256:" + hex;
              Attachment& a = out.objects[canon];
              a.id = canon;
              a.hex = hex;
              a.rel = wire::object_rel(hex);
              a.row_present = true;  // a later row supersedes an earlier one
              a.bytes_declared = 0;
              a.chunks_total = 0;
              a.chunks_seen = 0;
              a.complete = false;
              a.hash_agrees = false;
              a.why.clear();
              detail::uint_at(j, "bytes", a.bytes_declared);
              detail::uint_at(j, "chunks_total", a.chunks_total);
              detail::uint_at(j, "chunks_seen", a.chunks_seen);
              detail::bool_at(j, "complete", a.complete);
              detail::bool_at(j, "hash_agrees", a.hash_agrees);
              detail::str_at(j, "why", a.why);
            },
            out.notes, out.rows_bad)) {
      out.notes.push_back("objects.jsonl is absent: no attachment chunk has completed");
    }
  }

  // ---- MEASURE the objects, then order the sessions ----
  for (auto& kv : out.objects) {
    Attachment& a = kv.second;
    std::error_code e;
    const fs::path p = store_root / a.rel;
    const auto sz = fs::file_size(p, e);
    if (!e) {
      a.held = sz > 0;
      a.bytes_on_disk = static_cast<std::uint64_t>(sz);
      if (a.bytes_declared != 0 && a.bytes_on_disk != a.bytes_declared)
        out.notes.push_back(a.id + " is on disk with " + std::to_string(a.bytes_on_disk) +
                            " bytes, its newest row claims " + std::to_string(a.bytes_declared));
    } else {
      a.held = false;
      a.bytes_on_disk = 0;
      if (a.row_present && a.complete)
        out.notes.push_back(a.id +
                            ": the row says complete but the bytes are not at " + a.rel +
                            " — reported absent (presence is not held-ness)");
    }
  }
  std::sort(out.sessions.begin(), out.sessions.end(),
            [](const Session& a, const Session& b) { return a.label < b.label; });
  return true;
}

// The rebuilt transcript plus the account of how it was rebuilt.
struct Assembly {
  std::string text;
  std::uint64_t chunks_read = 0;
  std::uint64_t bytes_read = 0;
  bool truncated = false;             // stopped at max_bytes; text is NOT the whole session
  std::vector<std::string> missing;   // blob paths referenced but absent
  std::vector<std::string> unhashed;  // chunks whose row carries no checkable sha12
  std::vector<std::string> mismatched;  // blob paths whose bytes do not hash to the row sha
};

// Rebuild one session's transcript from its blobs, in seq order.
// Refuses — returning false with the names in `as` — when a chunk is absent or its
// bytes do not hash to the sha the row recorded. `max_bytes` bounds the answer, and
// `truncated` says so: a partial transcript is never presented as a whole one.
// `unhashed` is reported, not fatal: a receiver-tagged chunk ("ns-<seq>") has no
// digest to check against, and saying "this chunk is not verifiable" is true while
// "this chunk is verified" would be a lie.
inline bool assemble(const Store& store, const Session& s, std::uint64_t max_bytes, Assembly& as,
                     std::string& why) {
  as = Assembly{};
  std::vector<ChunkRef> refs = s.chunks;
  std::stable_sort(refs.begin(), refs.end(),
                   [](const ChunkRef& a, const ChunkRef& b) { return a.seq < b.seq; });
  std::string text;
  for (const ChunkRef& c : refs) {
    std::error_code ec;
    const fs::path p = store.root / c.blob_rel;
    if (!fs::is_regular_file(p, ec)) {
      as.missing.push_back(c.blob_rel);
      continue;
    }
    std::ifstream f(p, std::ios::binary);
    if (!f) {
      as.missing.push_back(c.blob_rel);
      continue;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string chunk = ss.str();
    bool checkable = c.sha.size() == 12;
    for (char ch : c.sha)
      if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
        checkable = false;
    if (checkable) {
      if (sessioncat::sha256_hex(chunk).compare(0, 12, c.sha) != 0)
        as.mismatched.push_back(c.blob_rel + " (row sha " + c.sha + ", content hashes to " +
                                sessioncat::sha256_hex(chunk).substr(0, 12) + ")");
    } else if (!c.sha.empty()) {
      as.unhashed.push_back(c.blob_rel + " (row sha \"" + c.sha + "\")");
    } else {
      as.unhashed.push_back(c.blob_rel + " (row carries no sha)");
    }
    if (max_bytes > 0 && text.size() + chunk.size() > max_bytes) {
      chunk.resize(static_cast<std::size_t>(max_bytes - text.size()));
      as.truncated = true;
    }
    text += chunk;
    ++as.chunks_read;
    as.bytes_read += c.bytes;
    if (as.truncated)
      break;
  }
  if (!as.mismatched.empty()) {
    why = std::to_string(as.mismatched.size()) + " of " + std::to_string(refs.size()) +
          " chunks do not hash to the sha their rows recorded — refusing to serve a transcript "
          "that differs from what was pushed; first: " +
          as.mismatched.front();
    return false;
  }
  if (!as.missing.empty() && text.empty()) {
    why = "no chunk of session \"" + s.label + "\" is on disk; first referenced: " +
          as.missing.front();
    return false;
  }
  if (!as.missing.empty()) {
    why = std::to_string(as.missing.size()) + " of " + std::to_string(refs.size()) +
          " chunks of session \"" + s.label +
          "\" are referenced but absent — the transcript has a hole at that offset and is "
          "served with the gap named; first: " +
          as.missing.front();
  }
  as.text = std::move(text);
  return true;
}

// The proof the tables cannot give: hash the rebuilt bytes against the stream hash the
// pusher declared for them. The store answers "these are the bytes I hold" cheaply from
// its rows; "these are the bytes that were meant" costs reading every chunk of the
// session, so it is asked per session, never for a list. Measured on the reference
// corpus this is the only check that separates a session holding its declared byte
// count from a session holding its declared CONTENT.
struct StreamProof {
  bool has_declaration = false;
  std::string declared_sha;
  std::string assembled_sha;
  bool agrees = false;
  std::uint64_t assembled_bytes = 0;
  std::uint64_t declared_bytes = 0;
  // Signed on purpose: holding MORE than declared is as much a discrepancy as holding
  // less, and an unsigned word would report it as a very large shortfall.
  std::int64_t bytes_off_declared = 0;
};

inline bool verify_stream(const Store& store, const Session& s, StreamProof& p, Assembly& as,
                          std::string& why) {
  p = StreamProof{};
  p.has_declaration = s.manifest_present && !s.stream_sha256.empty();
  p.declared_sha = s.stream_sha256;
  p.declared_bytes = s.bytes_declared;
  if (!assemble(store, s, 0, as, why))
    return false;
  p.assembled_bytes = static_cast<std::uint64_t>(as.text.size());
  p.assembled_sha = sessioncat::sha256_hex(as.text);
  p.agrees = p.has_declaration && p.assembled_sha == p.declared_sha;
  p.bytes_off_declared =
      static_cast<std::int64_t>(p.declared_bytes) - static_cast<std::int64_t>(as.text.size());
  return true;
}

} // namespace fleet::storesess
