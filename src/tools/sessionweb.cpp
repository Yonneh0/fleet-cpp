// sessionweb.cpp — SF-3 extraction/management page host (PLAN §5).
//
// A self-contained, X1-capable server for the session-forensics surface:
//   * transport   core/http_server (win_posix compat on X1, links -lws2_32)
//   * forensics   tools/sessioncat.hpp pure surface (index/inventory/extract/stitch)
//   * framing     core/json + core/http
// NO libssh2, NO gitcore — it must build and run on X1 exactly like sessioncat.
//
// The forensic law rides along UNCHANGED from the CLI, with one deliberate
// addition the browser page required (operator order 2026-12-05):
//   * /api/sessions and /api/sessions/inventory emit METADATA ONLY — never
//     payload contents (transcripts carry tokens and secrets).
//   * /api/sessions/detail DOES serve conversation text (user messages,
//     assistant messages, tool-call/result previews) — the page exists to
//     recover instructions from past sessions. It is bounded (documented caps,
//     flagged truncation, capped row counts) and it binds 127.0.0.1 ONLY: the
//     text never leaves the box. It is NOT a quarantine road.
//   * payload bytes reach disk ONLY via /api/sessions/extract into the quarantine
//     dir (0700, refused if it would sit inside the indexed root), with a provenance
//     sidecar. Nothing recovered enters the tree without that step + lead review.
//   * /api/sessions/stitch reports gaps/conflicts and NEVER silently patches or
//     picks winners; an anomaly refuses the write.
//
// usage: sessionweb <corpus-root> [port] [quarantine-dir] [--store <memoryd store root>]
//   corpus-root     directory to index (session *.zstd files, recursively)
//   port            listen port (default 9333); binds 127.0.0.1 only
//   quarantine-dir  extract/stitch output (default <tmp>/sessioncat-quarantine)
//   --store         a memoryd store root to ALSO serve: the sessions memoryd has
//                   consolidated (sessions/index.jsonl + blobs/) become readable at
//                   /api/store/sessions and /api/store/sessions/detail, through the
//                   same parser and serializer a corpus file uses — one renderer, so
//                   a session does not look different because of which half of the
//                   system happens to hold its bytes.
//
// The page is served from the static web root at /sessions.html.
#include "core/http_server.hpp"
#include "core/version.hpp"
#include "tools/sessioncat.hpp"
#include "tools/store_sessions.hpp"
#include "tools/sessionweb_policy.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace sc = fleet::sessioncat;
namespace ss = fleet::storesess;
namespace fs = std::filesystem;
using fleet::Json;
using fleet::http::Request;
using fleet::http::Response;

namespace {

// ---------------------------------------------------------------------------
// configuration — set once in main(), read-only from the worker threads after
// ---------------------------------------------------------------------------
struct Config {
  fs::path corpus_root;
  fs::path quarantine_dir;
  // A memoryd store root to ALSO read (its sessions/ tables and blobs/). Empty means
  // the consolidated doors answer 503 with the reason — a different sentence from an
  // empty list: "not wired up on this host" versus "nothing has ever been pushed".
  fs::path store_root;
};
Config g_cfg;

// ---------------------------------------------------------------------------
// The index cache and the project name are the SHARED surface (sc::index_cached
// / sc::project_of in sessioncat.hpp) — this host runs no logic of its own
// beyond transport: query parsing, response serialization, door policy.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// JSON response helpers
// ---------------------------------------------------------------------------
Response json_res(int status, const std::string& text) {
  Response res;
  res.set_status(status);
  res.set_header("Content-Type", "application/json; charset=utf-8");
  res.body = text;
  return res;
}

Response error_res(int status, const std::string& message) {
  std::vector<Json::Pair> m;
  m.push_back({"error", Json::make_string(message)});
  return json_res(status, Json::make_object(std::move(m)).dump());
}

std::map<std::string, std::string> query_of(const Request& req) {
  std::map<std::string, std::string> out;
  for (const auto& kv : fleet::http::parse_query(req.raw_query)) {
    out.emplace(kv.first, kv.second);
  }
  return out;
}

// Parse the request body as a JSON object. Copies the body out first (the
// handler-lifetime rule: req.body dies with the connection buffer).
std::optional<Json> body_json(const Request& req, std::string& why) {
  const std::string text(req.body);
  Json::ParseErr pe;
  auto j = Json::parse(text, &pe);
  if (!j) {
    why = "body: " + pe.message;
    return std::nullopt;
  }
  if (!j->is_object()) {
    why = "body must be a JSON object";
    return std::nullopt;
  }
  return j;
}

// ---------------------------------------------------------------------------
// GET /api/sessions — the session list (index). Metadata ONLY (+ the list
// preview: the first user message, capped at kPreviewCap — the page's first
// glance at a session). Served from the index cache: first call decodes the
// corpus once, later calls answer from memory unless a file changed.
// ---------------------------------------------------------------------------
void handle_sessions(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(g_cfg.corpus_root, files, why)) {
    res = error_res(500, "index: " + why);
    return;
  }
  std::vector<Json> rows;
  for (const auto& f : files) {
    sc::SessionIndex meta;
    if (!sc::index_cached(f, meta, why)) {
      // a file that cannot be read is REPORTED, never silently skipped
      std::vector<Json::Pair> e;
      e.push_back({"file", Json::make_string(f.string())});
      e.push_back({"error", Json::make_string(why)});
      rows.push_back(Json::make_object(std::move(e)));
      continue;
    }
    std::vector<Json::Pair> m;
    m.push_back({"file", Json::make_string(meta.file)});
    m.push_back({"id", Json::make_string(meta.id)});
    m.push_back({"project", Json::make_string(sc::project_of(f, g_cfg.corpus_root))});
    m.push_back({"bytes", Json::make_int(static_cast<long long>(meta.bytes))});
    m.push_back({"decoded_bytes", Json::make_int(static_cast<long long>(meta.decoded_bytes))});
    m.push_back({"compressed", Json::make_bool(meta.compressed)});
    m.push_back({"sha256", Json::make_string(meta.sha256)});
    m.push_back({"events", Json::make_int(static_cast<long long>(meta.events))});
    m.push_back({"parse_errors", Json::make_int(static_cast<long long>(meta.parse_errors))});
    m.push_back({"first_error", Json::make_string(meta.first_error)});
    m.push_back({"salvaged", Json::make_int(static_cast<long long>(meta.salvaged))});
    m.push_back({"first_ts", Json::make_int(meta.first_ts)});
    m.push_back({"last_ts", Json::make_int(meta.last_ts)});
    m.push_back({"created", Json::make_string(meta.created)});
    m.push_back({"cwd", Json::make_string(meta.cwd)});
    m.push_back({"title", Json::make_string(meta.title)});
    m.push_back({"origin", Json::make_string(meta.origin)});
    m.push_back({"parent", Json::make_string(meta.parent)});
    m.push_back({"depth", Json::make_int(meta.depth)});
    m.push_back({"preview", Json::make_string(meta.preview)});
    m.push_back({"user_messages", Json::make_int(static_cast<long long>(meta.user_messages))});
    m.push_back({"tool_calls", Json::make_int(static_cast<long long>(meta.tool_calls))});
    rows.push_back(Json::make_object(std::move(m)));
  }
  res = json_res(200, Json::make_array(std::move(rows)).dump());
}

// ---------------------------------------------------------------------------
// GET /api/sessions/detail?file=<abs path> — the parsed conversation surface
// of ONE session: user messages, assistant messages, tool calls, tool results,
// files touched. Text is capped and truncation is flagged. The file MUST sit
// under the corpus root (an arbitrary-path read is refused — the door answers
// the corpus, not the filesystem).
// ---------------------------------------------------------------------------
void handle_detail(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  const auto q = query_of(req);
  const auto it = q.find("file");
  if (it == q.end() || it->second.empty()) {
    res = error_res(400, "query needs ?file=<absolute session file path>");
    return;
  }
  std::string why;
  std::error_code ec;
  const fs::path want = fs::absolute(it->second, ec);
  if (ec) {
    res = error_res(400, "cannot resolve the file path");
    return;
  }
  const fs::path root_abs = fs::absolute(g_cfg.corpus_root, ec);
  if (ec) {
    res = error_res(500, "corpus root: " + ec.message());
    return;
  }
  // lexical containment check (the door serves the corpus, nothing else):
  // boundary- and case-aware, so "C:\corpusX" is not "under" "C:\corpus" and
  // a different-case spelling of the same root still resolves
  if (!sc::path_within(root_abs, want)) {
    res = error_res(400, "the file is outside the indexed corpus");
    return;
  }
  if (!fs::is_regular_file(want, ec) || ec) {
    res = error_res(404, "no such session file: " + want.string());
    return;
  }
  sc::SessionDetail d;
  if (!sc::parse_session_detail(want, d, why)) {
    res = error_res(500, "detail: " + why);
    return;
  }
  // The SAME serializer the CLI's `detail` command runs (sessioncat.hpp). The
  // page and the CLI therefore cannot disagree about a session's shape; the
  // audit of 2026-12-13 found two hand-copied emitters here, and the web copy
  // was the one silently missing reasoning, images, plans, Q&A and coverage.
  // ?full=1 lifts every cap: the page's "recover this session" action.
  const bool full = q.count("full") != 0 &&
                    (q.at("full") == "1" || q.at("full") == "true" || q.at("full") == "yes");
  const sc::DetailOptions o = full ? sc::DetailOptions::full() : sc::DetailOptions{};
  res = json_res(200, sc::detail_to_json(d, o));
}

// ---------------------------------------------------------------------------
// GET /api/sessions/inventory — payload inventory (metadata ONLY).
//   ?session=<id>  &tag=<tag>  &floor=<n>
// ---------------------------------------------------------------------------
void handle_inventory(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  const auto q = query_of(req);
  std::size_t floor = sc::kDefaultPayloadFloor;
  if (auto it = q.find("floor"); it != q.end() && !it->second.empty()) {
    try {
      const long long f = std::stoll(it->second);
      if (f < 0) {
        res = error_res(400, "floor must not be negative");
        return;
      }
      floor = static_cast<std::size_t>(f);
    } catch (...) {
      res = error_res(400, "floor is not a number");
      return;
    }
  }
  const std::string tag_filter = q.count("tag") ? q.at("tag") : std::string();
  const std::string session_filter = q.count("session") ? q.at("session") : std::string();
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(g_cfg.corpus_root, files, why)) {
    res = error_res(500, "inventory: " + why);
    return;
  }
  std::vector<sc::PayloadRow> rows;
  sc::ScanStats st;
  const std::function<void(sc::PayloadRow&)> emit = [&](sc::PayloadRow& r) { rows.push_back(r); };
  for (const auto& f : files) {
    sc::SessionIndex meta;
    std::string why_f;
    if (!sc::scan_session_file(f, floor, &emit, st, meta, why_f))
      continue; // unreadable named by index
  }
  std::vector<Json> out_rows;
  for (const auto& r : rows) {
    if (!sc::row_matches_filters(r, tag_filter, session_filter))
      continue;
    std::vector<Json::Pair> m;
    m.push_back({"session", Json::make_string(r.session)});
    m.push_back({"file", Json::make_string(r.file)});
    m.push_back({"line", Json::make_int(static_cast<long long>(r.line))});
    m.push_back({"tag", Json::make_string(r.tag)});
    m.push_back({"len", Json::make_int(static_cast<long long>(r.len))});
    m.push_back({"sha256", Json::make_string(r.sha256)});
    out_rows.push_back(Json::make_object(std::move(m)));
  }
  std::vector<Json::Pair> root_obj;
  root_obj.push_back({"floor", Json::make_int(static_cast<long long>(floor))});
  root_obj.push_back({"files_scanned", Json::make_int(static_cast<long long>(files.size()))});
  std::vector<Json::Pair> stats;
  stats.push_back({"lines", Json::make_int(static_cast<long long>(st.lines))});
  stats.push_back({"parse_errors", Json::make_int(static_cast<long long>(st.parse_errors))});
  stats.push_back({"strings", Json::make_int(static_cast<long long>(st.strings))});
  stats.push_back({"above_floor", Json::make_int(static_cast<long long>(st.above_floor))});
  stats.push_back({"tagged", Json::make_int(static_cast<long long>(st.tagged))});
  stats.push_back({"untagged", Json::make_int(static_cast<long long>(st.untagged))});
  root_obj.push_back({"stats", Json::make_object(std::move(stats))});
  root_obj.push_back({"rows", Json::make_array(std::move(out_rows))});
  res = json_res(200, Json::make_object(std::move(root_obj)).dump());
}

// ---------------------------------------------------------------------------
// POST /api/sessions/extract — dump ONE payload (key = sha256) into quarantine.
//   body: {"sha256": "<64 hex>"}
// ---------------------------------------------------------------------------
void handle_extract(const Request& req, Response& res) {
  if (req.method != "POST") {
    res = error_res(405, "use POST");
    return;
  }
  std::string why;
  auto body = body_json(req, why);
  if (!body) {
    res = error_res(400, why);
    return;
  }
  const Json* key_j = body->find("sha256");
  if (!key_j || !key_j->is_string()) {
    res = error_res(400, "body needs {\"sha256\": \"<64 hex>\"}");
    return;
  }
  const std::string key = key_j->as_string();
  const bool key_hex = std::all_of(key.begin(), key.end(),
                                   [](unsigned char ch) { return std::isxdigit(ch); });
  if (key.size() != 64 || !key_hex) {
    res = error_res(400, "the key is the row's sha256 — 64 hex characters");
    return;
  }
  // the quarantine must not sit inside the indexed root (the accident class);
  // boundary- and case-aware (sc::path_within), not a raw string prefix
  std::error_code ec;
  const fs::path root_abs = fs::absolute(g_cfg.corpus_root, ec);
  const fs::path qdir_abs = fs::absolute(g_cfg.quarantine_dir, ec);
  if (!ec && sc::path_within(root_abs, qdir_abs)) {
    res = error_res(400, "the quarantine dir must not sit inside the indexed root");
    return;
  }
  // The lookup is the SHARED surface (sc::find_payload_by_sha) — the CLI runs
  // the identical function, so "first occurrence stands" cannot diverge.
  sc::PayloadRow found;
  std::string why_f;
  if (!sc::find_payload_by_sha(g_cfg.corpus_root, key, found, why_f)) {
    if (!why_f.empty()) {
      res = error_res(500, "extract: " + why_f);
      return;
    }
    res = error_res(404, "no payload in the corpus carries the key " + key);
    return;
  }
  const sc::ExtractResult r = sc::extract_row(g_cfg.quarantine_dir, found);
  if (!r.ok) {
    res = error_res(500, "extract: " + r.why);
    return;
  }
  std::vector<Json::Pair> m;
  m.push_back({"payload", Json::make_string(r.payload_path)});
  m.push_back({"sidecar", Json::make_string(r.sidecar_path)});
  m.push_back({"session", Json::make_string(found.session)});
  m.push_back({"file", Json::make_string(found.file)});
  m.push_back({"line", Json::make_int(static_cast<long long>(found.line))});
  m.push_back({"len", Json::make_int(static_cast<long long>(found.len))});
  m.push_back({"sha256", Json::make_string(found.sha256)});
  m.push_back({"tag", Json::make_string(found.tag)});
  res = json_res(200, Json::make_object(std::move(m)).dump());
}

// ---------------------------------------------------------------------------
// POST /api/sessions/stitch — rebuild a file from numbered-block reads.
//   body: {"path": "<substr>"}
// Returns the StitchReport; on Ok the reconstructed bytes are written into the
// quarantine dir and the path is reported. Gaps/conflicts are REPORTED, never
// patched — the write is refused.
// ---------------------------------------------------------------------------
void handle_stitch(const Request& req, Response& res) {
  if (req.method != "POST") {
    res = error_res(405, "use POST");
    return;
  }
  std::string why;
  auto body = body_json(req, why);
  if (!body) {
    res = error_res(400, why);
    return;
  }
  const Json* path_j = body->find("path");
  if (!path_j || !path_j->is_string() || path_j->as_string().empty()) {
    res = error_res(400, "body needs {\"path\": \"<substr>\"}");
    return;
  }
  const std::string needle = path_j->as_string();
  std::vector<fs::path> files;
  if (!sc::list_session_files(g_cfg.corpus_root, files, why)) {
    res = error_res(500, "stitch: " + why);
    return;
  }
  const std::string needle_lower = sc::ascii_lower(needle);
  std::vector<sc::BlockChunk> chunks;
  sc::ScanStats st;
  for (const auto& f : files) {
    std::string why_f;
    sc::scan_session_file_blocks(f, needle_lower, chunks, st, why_f); // unreadable named by index
  }
  std::string reconstructed;
  sc::StitchReport report;
  const sc::StitchStatus status = sc::stitch_chunks(chunks, reconstructed, report);

  std::vector<Json::Pair> rep;
  rep.push_back({"status", Json::make_string(status == sc::StitchStatus::Ok          ? "ok"
                                             : status == sc::StitchStatus::Gaps      ? "gaps"
                                             : status == sc::StitchStatus::Conflicts ? "conflicts"
                                                                                     : "empty")});
  rep.push_back({"chunks", Json::make_int(static_cast<long long>(report.chunks))});
  rep.push_back({"numbers", Json::make_int(static_cast<long long>(report.numbers))});
  rep.push_back({"max_number", Json::make_int(static_cast<long long>(report.max_number))});
  rep.push_back({"overlaps", Json::make_int(static_cast<long long>(report.overlaps))});
  std::vector<Json> gaps;
  for (std::size_t g : report.gap_numbers)
    gaps.push_back(Json::make_int(static_cast<long long>(g)));
  rep.push_back({"gap_numbers", Json::make_array(std::move(gaps))});
  std::vector<Json> conflicts;
  for (const auto& c : report.conflicts)
    conflicts.push_back(Json::make_string(c));
  rep.push_back({"conflicts", Json::make_array(std::move(conflicts))});
  // Same note, both statuses — including the 409 refusals, where the caller most
  // needs to know WHY (a declared 84-line file whose evidence holds 70 is a
  // different repair than a mid-file hole). One serializer in the header, so the
  // door and the CLI cannot drift into two shapes of the same claim.
  sc::fidelity_json(rep, report.fidelity);

  if (status == sc::StitchStatus::Ok) {
    // derived content is evidence — it lands in the quarantine dir, never the tree
    static std::atomic<long long> seq{0};
    const fs::path out_path = g_cfg.quarantine_dir / ("stitched-" + std::to_string(++seq) + ".txt");
    std::error_code ec;
    fs::create_directories(g_cfg.quarantine_dir, ec);
    std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      res = error_res(500, "stitch: cannot write " + out_path.string());
      return;
    }
    f.write(reconstructed.data(), static_cast<std::streamsize>(reconstructed.size()));
    f.close();
    if (!f) {
      res = error_res(500, "stitch: write error on " + out_path.string());
      return;
    }
    rep.push_back({"sha256", Json::make_string(report.reconstructed_sha256)});
    rep.push_back({"output", Json::make_string(out_path.string())});
  }
  res = json_res(status == sc::StitchStatus::Ok ? 200 : 409,
                 Json::make_object(std::move(rep)).dump());
}

// ---------------------------------------------------------------------------
// The consolidated road: sessions that live in a memoryd store (sessions/index.jsonl
// + blobs/) rather than as .zstd files under the corpus root. This is the point of
// pushing sessions at all — they have to be readable here, not only restorable.
//
// It reads the FILES, never the daemon: a consolidated session must be readable with
// memoryd stopped, and asking the daemon would make the page depend on a process
// whose job is to be busy draining. Where an object lives is asked of session_wire
// (tools/store_sessions.hpp), so the reader and the writer cannot disagree about the
// fan-out.
//
// The detail road answers with EXACTLY detail_to_json's shape — the same call the
// ?file= door and the CLI make — so there is ONE renderer and a session does not
// look different because of which half of the system holds its bytes. The store-only
// facts (declared versus held, the attachment account) ride on /api/store/sessions,
// which the page loads for its list.
//
// Same law as the file road: it binds 127.0.0.1 only, answers are bounded, and
// truncation is flagged rather than hidden.
// ---------------------------------------------------------------------------
std::mutex g_store_mu;
std::shared_ptr<ss::Store> g_store;  // the parsed tables, re-read when they change
std::string g_store_sig;

// The cache key is the tables' own fingerprint (size + last write), not a TTL: the
// drain appends while the page is open, and "refresh to see the session that landed
// a second ago" is the behaviour the operator expects.
std::string store_signature() {
  std::string sig;
  for (const char* t : {"sessions/index.jsonl", "sessions/manifests.jsonl",
                        "sessions/objects.jsonl"}) {
    std::error_code ec;
    const fs::path p = g_cfg.store_root / t;
    const auto sz = fs::file_size(p, ec);
    if (ec) {
      sig += "absent|";
      continue;
    }
    const auto wt = fs::last_write_time(p, ec);
    sig += std::to_string(static_cast<unsigned long long>(sz)) + "@" +
           std::to_string(wt.time_since_epoch().count()) + "|";
  }
  return sig;
}

std::shared_ptr<ss::Store> store_cached(std::string& why) {
  std::lock_guard<std::mutex> lk(g_store_mu);
  const std::string sig = store_signature();
  if (g_store && g_store_sig == sig)
    return g_store;
  auto fresh = std::make_shared<ss::Store>();
  if (!ss::load(g_cfg.store_root, *fresh, why))
    return nullptr;
  g_store = fresh;
  g_store_sig = sig;
  return g_store;
}

Json store_object_json(const ss::Attachment& a) {
  std::vector<Json::Pair> p;
  p.push_back({"id", Json::make_string(a.id)});
  p.push_back({"declared", Json::make_bool(a.declared)});
  p.push_back({"row_present", Json::make_bool(a.row_present)});
  // MEASURED here: a row claiming an object the disk does not have answers "absent".
  p.push_back({"held", Json::make_bool(a.held)});
  p.push_back({"bytes_declared", Json::make_uint(a.bytes_declared)});
  p.push_back({"bytes_on_disk", Json::make_uint(a.bytes_on_disk)});
  p.push_back({"chunks_total", Json::make_uint(a.chunks_total)});
  p.push_back({"chunks_seen", Json::make_uint(a.chunks_seen)});
  p.push_back({"complete", Json::make_bool(a.complete)});
  p.push_back({"hash_agrees", Json::make_bool(a.hash_agrees)});
  if (!a.why.empty())
    p.push_back({"why", Json::make_string(a.why)});
  return Json::make_object(std::move(p));
}

// GET /api/store/sessions — every consolidated session with the store's own account:
// chunks and bytes HELD (summed from the rows that arrived), chunks and bytes
// DECLARED by the pusher's manifest, and the attachment account. A session with no
// manifest yet answers manifest:false — completeness UNKNOWN, which is not the claim
// "complete", and the page says so.
void handle_store_sessions(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  if (g_cfg.store_root.empty()) {
    res = error_res(503, "this host has no session store: start it with --store <store root>");
    return;
  }
  std::string why;
  const auto store = store_cached(why);
  if (!store) {
    res = error_res(503, "cannot read the store at " + g_cfg.store_root.string() + ": " + why);
    return;
  }
  std::vector<Json::Pair> root;
  root.push_back({"store_root", Json::make_string(g_cfg.store_root.string())});
  std::vector<Json> rows;
  std::uint64_t bytes_held_total = 0, bytes_declared_total = 0;
  for (const ss::Session& s : store->sessions) {
    std::vector<Json::Pair> p;
    p.push_back({"session", Json::make_string(s.label)});
    p.push_back({"chunks_held", Json::make_uint(static_cast<std::uint64_t>(s.chunks.size()))});
    p.push_back({"bytes_held", Json::make_uint(s.bytes_held)});
    p.push_back({"chunks_declared", Json::make_uint(s.chunks_declared)});
    p.push_back({"bytes_declared", Json::make_uint(s.bytes_declared)});
    p.push_back({"manifest", Json::make_bool(s.manifest_present)});
    p.push_back({"stream_sha256", Json::make_string(s.stream_sha256)});
    // ARITHMETIC, and named as such. Comparing chunk COUNTS was the first version of
    // this field and it lied: measured on the reference corpus a session held 6,814
    // rows for a stream its manifest declared in 6,810, and was still 114,689 bytes
    // short of its own declared content. Only the hash says more, and /api/store/
    // sessions/verify is where that is paid for.
    p.push_back({"covers_declared", Json::make_bool(s.covers_declared())});
    std::vector<Json> atts;
    std::uint64_t att_held = 0;
    for (const std::string& id : s.attachments) {
      const auto it = store->objects.find(id);
      const bool held = it != store->objects.end() && it->second.held;
      if (held)
        ++att_held;
      std::vector<Json::Pair> ap;
      ap.push_back({"id", Json::make_string(id)});
      ap.push_back({"held", Json::make_bool(held)});
      if (it != store->objects.end()) {
        ap.push_back({"bytes", Json::make_uint(it->second.bytes_declared)});
        if (!it->second.why.empty())
          ap.push_back({"why", Json::make_string(it->second.why)});
      } else {
        ap.push_back({"why", Json::make_string("no chunk of this object has ever arrived")});
      }
      atts.push_back(Json::make_object(std::move(ap)));
    }
    p.push_back({"attachments", Json::make_array(std::move(atts))});
    p.push_back({"attachments_held", Json::make_uint(att_held)});
    if (!s.notes.empty()) {
      std::vector<Json> ns;
      for (const std::string& n : s.notes)
        ns.push_back(Json::make_string(n));
      p.push_back({"notes", Json::make_array(std::move(ns))});
    }
    rows.push_back(Json::make_object(std::move(p)));
    bytes_held_total += s.bytes_held;
    bytes_declared_total += s.bytes_declared;
  }
  root.push_back({"sessions", Json::make_array(std::move(rows))});
  std::vector<Json> objs;
  std::uint64_t obj_held = 0;
  for (const auto& kv : store->objects) {
    if (kv.second.held)
      ++obj_held;
    objs.push_back(store_object_json(kv.second));
  }
  root.push_back({"objects", Json::make_array(std::move(objs))});
  root.push_back(
      {"session_count", Json::make_uint(static_cast<std::uint64_t>(store->sessions.size()))});
  root.push_back({"bytes_held_total", Json::make_uint(bytes_held_total)});
  root.push_back({"bytes_declared_total", Json::make_uint(bytes_declared_total)});
  root.push_back(
      {"attachment_count", Json::make_uint(static_cast<std::uint64_t>(store->objects.size()))});
  root.push_back({"attachments_held_total", Json::make_uint(obj_held)});
  root.push_back({"rows_bad", Json::make_uint(store->rows_bad)});
  std::vector<Json> notes;
  for (const std::string& n : store->notes)
    notes.push_back(Json::make_string(n));
  root.push_back({"notes", Json::make_array(std::move(notes))});
  res = json_res(200, Json::make_object(std::move(root)).dump());
}

// GET /api/store/sessions/detail?session=<label>  [&full=1]
// Rebuild the transcript from its blobs, then run the SHARED parse and serializer, so
// a consolidated session renders exactly like the file it was pushed from. Assembly
// refuses by name when a chunk's bytes contradict the sha its row recorded; absent
// chunks are answered with the gap named instead of a transcript that looks whole.
void handle_store_detail(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  if (g_cfg.store_root.empty()) {
    res = error_res(503, "this host has no session store: start it with --store <store root>");
    return;
  }
  const auto q = query_of(req);
  const auto it = q.find("session");
  if (it == q.end() || it->second.empty()) {
    res = error_res(400, "query needs ?session=<label as pushed>; /api/store/sessions lists them");
    return;
  }
  std::string why;
  const auto store = store_cached(why);
  if (!store) {
    res = error_res(503, "cannot read the store at " + g_cfg.store_root.string() + ": " + why);
    return;
  }
  const ss::Session* s = store->find(it->second);
  if (s == nullptr) {
    res = error_res(404, "no session \"" + it->second + "\" in this store; /api/store/sessions "
                         "lists every label it holds");
    return;
  }
  const bool full = q.count("full") != 0 &&
                    (q.at("full") == "1" || q.at("full") == "true" || q.at("full") == "yes");
  ss::Assembly as;
  if (!ss::assemble(*store, *s, full ? 0 : (64ull << 20), as, why)) {
    std::vector<Json::Pair> p;
    p.push_back({"error", Json::make_string(why)});
    p.push_back({"session", Json::make_string(s->label)});
    std::vector<Json> miss, mism, unh;
    for (const std::string& m : as.missing)
      miss.push_back(Json::make_string(m));
    for (const std::string& m : as.mismatched)
      mism.push_back(Json::make_string(m));
    for (const std::string& m : as.unhashed)
      unh.push_back(Json::make_string(m));
    p.push_back({"chunks_missing", Json::make_array(std::move(miss))});
    p.push_back({"chunks_mismatched", Json::make_array(std::move(mism))});
    p.push_back({"chunks_unhashed", Json::make_array(std::move(unh))});
    res = json_res(409, Json::make_object(std::move(p)).dump());
    return;
  }
  sc::SessionDetail d;
  if (!sc::parse_session_detail_text(fs::path(s->label), as.text, d, why)) {
    res = error_res(500, "detail: " + why);
    return;
  }
  const sc::DetailOptions o = full ? sc::DetailOptions::full() : sc::DetailOptions{};
  res = json_res(200, sc::detail_to_json(d, o));
}

// GET /api/store/sessions/verify?session=<label>
// The one door that can answer "is this the session that was pushed": rebuild every
// chunk, hash the result, compare against the stream hash the pusher declared. Paid per
// session because it reads every byte of it — a list cannot afford this, which is
// exactly why the list answer above is arithmetic and says so.
void handle_store_verify(const Request& req, Response& res) {
  if (req.method != "GET") {
    res = error_res(405, "use GET");
    return;
  }
  if (g_cfg.store_root.empty()) {
    res = error_res(503, "this host has no session store: start it with --store <store root>");
    return;
  }
  const auto q = query_of(req);
  const auto it = q.find("session");
  if (it == q.end() || it->second.empty()) {
    res = error_res(400, "query needs ?session=<label as pushed>; /api/store/sessions lists them");
    return;
  }
  std::string why;
  const auto store = store_cached(why);
  if (!store) {
    res = error_res(503, "cannot read the store at " + g_cfg.store_root.string() + ": " + why);
    return;
  }
  const ss::Session* s = store->find(it->second);
  if (s == nullptr) {
    res = error_res(404, "no session \"" + it->second + "\" in this store; /api/store/sessions "
                         "lists every label it holds");
    return;
  }
  ss::StreamProof p;
  ss::Assembly as;
  if (!ss::verify_stream(*store, *s, p, as, why)) {
    res = error_res(409, "cannot rebuild this session to hash it: " + why);
    return;
  }
  std::vector<Json::Pair> out;
  out.push_back({"session", Json::make_string(s->label)});
  out.push_back({"has_declaration", Json::make_bool(p.has_declaration)});
  out.push_back({"declared_sha256", Json::make_string(p.declared_sha)});
  out.push_back({"assembled_sha256", Json::make_string(p.assembled_sha)});
  // False with a reason when there is no declaration to compare against — UNKNOWN, not
  // a verdict.
  out.push_back({"agrees", Json::make_bool(p.agrees)});
  out.push_back({"assembled_bytes", Json::make_uint(p.assembled_bytes)});
  out.push_back({"declared_bytes", Json::make_uint(p.declared_bytes)});
  out.push_back({"bytes_off_declared", Json::make_int(static_cast<long long>(p.bytes_off_declared))});
  out.push_back({"chunks_held", Json::make_uint(static_cast<std::uint64_t>(s->chunks.size()))});
  out.push_back({"chunks_declared", Json::make_uint(s->chunks_declared)});
  if (!as.missing.empty()) {
    std::vector<Json> miss;
    for (const std::string& m : as.missing)
      miss.push_back(Json::make_string(m));
    out.push_back({"chunks_missing", Json::make_array(std::move(miss))});
  }
  if (!as.unhashed.empty()) {
    std::vector<Json> unh;
    for (const std::string& m : as.unhashed)
      unh.push_back(Json::make_string(m));
    out.push_back({"chunks_unhashed", Json::make_array(std::move(unh))});
  }
  res = json_res(200, Json::make_object(std::move(out)).dump());
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "sessionweb — SF-3 extraction/management host\n"
                         "usage: sessionweb <corpus-root> [port] [quarantine-dir] "
                         "[bind] [--store <memoryd store root>]\n");
    return 2;
  }
  // Flags come out of argv first, so every existing positional invocation keeps its
  // exact meaning.
  std::vector<std::string> pos;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--store") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "sessionweb: --store wants a memoryd store root directory\n");
        return 2;
      }
      g_cfg.store_root = argv[++i];
    } else {
      pos.push_back(a);
    }
  }
  if (pos.empty()) {
    std::fprintf(stderr, "sessionweb: a corpus root is required\n");
    return 2;
  }
  g_cfg.corpus_root = pos[0];
  int port = 9333;
  if (pos.size() >= 2) {
    try {
      port = std::stoi(pos[1]);
    } catch (...) {
      port = 9333;
    }
  }
  if (pos.size() >= 3) {
    g_cfg.quarantine_dir = pos[2];
  } else {
    g_cfg.quarantine_dir = fs::temp_directory_path() / "sessioncat-quarantine";
  }
  // Bind address, fourth positional, default loopback: the LOCAL-ONLY law is the
  // default, not a wall. A deployment that must answer off-box passes its own
  // address here and owns that exposure; the default stays 127.0.0.1.
  std::string bind = "127.0.0.1";
  if (pos.size() >= 4) {
    bind = pos[3];
  }
  std::error_code ec;
  if (!fs::is_directory(g_cfg.corpus_root, ec)) {
    std::fprintf(stderr, "sessionweb: corpus root \"%s\" is not a directory\n",
                 g_cfg.corpus_root.string().c_str());
    return 1;
  }
  // --store was asked for explicitly, so a store that is not there is refused at
  // startup — loudly — instead of answering an empty session list on every refresh.
  if (!g_cfg.store_root.empty() && !fs::is_directory(g_cfg.store_root, ec)) {
    std::fprintf(stderr, "sessionweb: store root \"%s\" is not a directory\n",
                 g_cfg.store_root.string().c_str());
    return 1;
  }
  fleet::httpsrv::Server srv;
  srv.route("/api/sessions", handle_sessions);
  srv.route("/api/sessions/detail", handle_detail);
  srv.route("/api/sessions/inventory", handle_inventory);
  srv.route("/api/sessions/extract", handle_extract);
  srv.route("/api/sessions/stitch", handle_stitch);
  srv.route("/api/store/sessions", handle_store_sessions);
  srv.route("/api/store/sessions/detail", handle_store_detail);
  srv.route("/api/store/sessions/verify", handle_store_verify);
  // F0: the static-restriction gate — one line, no door literals. The policy is the
  // allowlist the header hands to the Server; the check sits inside serve_static
  // (after the traversal refusals, before the file open), and routes are consulted
  // before the static fallback, so the five doors above can never be touched by it
  // — there is no door list here to go stale. set_static_dir stays: the one allowed
  // page is served from it, and serve_static's traversal guard stays as the second
  // gate behind this one — added, never a replacement.
  sessionweb_policy::install_sessionweb_static_policy(srv);
  srv.set_static_dir("web");
  const fleet::Result started = srv.start(port, bind.c_str());
  if (!started.ok()) {
    std::fprintf(stderr, "sessionweb: cannot start on port %d: %s\n", port,
                 started.message.c_str());
    return 1;
  }
  std::printf("sessionweb: corpus %s\n", g_cfg.corpus_root.string().c_str());
  std::printf("sessionweb: quarantine %s\n", g_cfg.quarantine_dir.string().c_str());
  if (!g_cfg.store_root.empty())
    std::printf("sessionweb: store  %s\n", g_cfg.store_root.string().c_str());
  std::printf("sessionweb: version %s\n", fleet::version::version_string().c_str());
  std::printf("sessionweb: page  http://%s:%d/sessions.html\n", bind.c_str(), srv.chosen_port());
  std::fflush(stdout);
  for (;;)
    std::this_thread::sleep_for(std::chrono::hours(1)); // block until interrupted
  return 0;
}
