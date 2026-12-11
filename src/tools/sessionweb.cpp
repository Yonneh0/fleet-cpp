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
// usage: sessionweb <corpus-root> [port] [quarantine-dir]
//   corpus-root     directory to index (session *.zstd files, recursively)
//   port            listen port (default 9333); binds 127.0.0.1 only
//   quarantine-dir  extract/stitch output (default <tmp>/sessioncat-quarantine)
//
// The page is served from the static web root at /sessions.html.
#include "core/http_server.hpp"
#include "tools/sessioncat.hpp"
#include "tools/sessionweb_policy.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace sc = fleet::sessioncat;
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
};
Config g_cfg;

// ---------------------------------------------------------------------------
// Index cache — the sessions list over a real corpus is a FULL decode of every
// session (measured: 162 files, ~640 MB decoded, ~1-2 min). The page reloads
// that list constantly; re-decoding per request makes the page unusable. The
// cache keys on (path, size, last-write-time): a file that changed is re-indexed,
// everything else is served from memory. The first request pays the decode once.
// ---------------------------------------------------------------------------
struct CacheEntry {
  std::uint64_t size = 0;
  long long mtime_ticks = 0;
  sc::SessionIndex meta;
};
std::mutex g_cache_mu;
std::map<std::string, CacheEntry> g_cache;

bool index_cached(const fs::path& f, sc::SessionIndex& meta, std::string& why) {
  std::error_code ec;
  const std::uint64_t sz = fs::file_size(f, ec);
  if (ec) {
    meta = sc::SessionIndex{};
    why = "cannot stat " + f.string();
    return false;
  }
  const auto mt = fs::last_write_time(f, ec);
  if (ec) {
    meta = sc::SessionIndex{};
    why = "cannot stat mtime of " + f.string();
    return false;
  }
  const long long mt_ticks = static_cast<long long>(mt.time_since_epoch().count());
  const std::string key = f.string();
  {
    std::lock_guard<std::mutex> lk(g_cache_mu);
    const auto it = g_cache.find(key);
    if (it != g_cache.end() && it->second.size == sz && it->second.mtime_ticks == mt_ticks) {
      meta = it->second.meta;
      return true;
    }
  }
  sc::SessionIndex m;
  if (!sc::index_one(f, m, why))
    return false;
  {
    std::lock_guard<std::mutex> lk(g_cache_mu);
    g_cache[key] = CacheEntry{sz, mt_ticks, m};
  }
  meta = m;
  return true;
}

// The project a session belongs to: the first path component under the corpus
// root (the DSH store's project dirs, e.g. "--C-Projects--"). "" when the file
// sits directly in the root.
std::string project_of(const fs::path& f) {
  std::error_code ec;
  const fs::path rel = fs::relative(f, g_cfg.corpus_root, ec);
  if (ec)
    return "";
  const std::string s = rel.string();
  const std::size_t cut = s.find_first_of("\\/");
  if (cut == std::string::npos)
    return "";
  return s.substr(0, cut);
}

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
    if (!index_cached(f, meta, why)) {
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
    m.push_back({"project", Json::make_string(project_of(f))});
    m.push_back({"bytes", Json::make_int(static_cast<long long>(meta.bytes))});
    m.push_back({"decoded_bytes", Json::make_int(static_cast<long long>(meta.decoded_bytes))});
    m.push_back({"compressed", Json::make_bool(meta.compressed)});
    m.push_back({"events", Json::make_int(static_cast<long long>(meta.events))});
    m.push_back({"parse_errors", Json::make_int(static_cast<long long>(meta.parse_errors))});
    m.push_back({"first_error", Json::make_string(meta.first_error)});
    m.push_back({"first_ts", Json::make_int(meta.first_ts)});
    m.push_back({"last_ts", Json::make_int(meta.last_ts)});
    m.push_back({"created", Json::make_string(meta.created)});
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
  // lexical containment check (the door serves the corpus, nothing else)
  std::string want_s = want.lexically_normal().string();
  std::string root_s = root_abs.lexically_normal().string();
  if (want_s.rfind(root_s, 0) != 0) {
    res = error_res(400, "the file is outside the indexed corpus");
    return;
  }
  if (!fs::is_regular_file(want, ec) || ec) {
    res = error_res(404, "no such session file: " + want_s);
    return;
  }
  sc::SessionDetail d;
  if (!sc::parse_session_detail(want, d, why)) {
    res = error_res(500, "detail: " + why);
    return;
  }
  auto msg_arr = [](const std::vector<sc::DetailMessage>& msgs) {
    std::vector<Json> out;
    for (const auto& m : msgs) {
      std::vector<Json::Pair> p;
      p.push_back({"line", Json::make_int(static_cast<long long>(m.line))});
      p.push_back({"time", Json::make_int(m.time)});
      p.push_back({"text", Json::make_string(m.text)});
      p.push_back({"truncated", Json::make_bool(m.truncated)});
      out.push_back(Json::make_object(std::move(p)));
    }
    return Json::make_array(std::move(out));
  };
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
  std::vector<Json> results;
  for (const auto& r : d.tool_results) {
    std::vector<Json::Pair> p;
    p.push_back({"line", Json::make_int(static_cast<long long>(r.line))});
    p.push_back({"time", Json::make_int(r.time)});
    p.push_back({"call_id", Json::make_string(r.call_id)});
    p.push_back({"preview", Json::make_string(r.preview)});
    p.push_back({"truncated", Json::make_bool(r.truncated)});
    results.push_back(Json::make_object(std::move(p)));
  }
  std::vector<Json> files;
  for (const auto& f : d.files)
    files.push_back(Json::make_string(f));
  std::vector<Json::Pair> root_obj;
  root_obj.push_back({"file", Json::make_string(d.file)});
  root_obj.push_back({"session_id", Json::make_string(d.session_id)});
  root_obj.push_back({"cwd", Json::make_string(d.cwd)});
  root_obj.push_back({"created", Json::make_string(d.created)});
  root_obj.push_back({"total_events", Json::make_int(static_cast<long long>(d.total_events))});
  root_obj.push_back({"user_messages", msg_arr(d.user_messages)});
  root_obj.push_back({"assistant_messages", msg_arr(d.assistant_messages)});
  root_obj.push_back({"tool_calls", Json::make_array(std::move(calls))});
  root_obj.push_back({"tool_results", Json::make_array(std::move(results))});
  root_obj.push_back({"files", Json::make_array(std::move(files))});
  std::vector<Json::Pair> totals;
  totals.push_back(
      {"user_messages", Json::make_int(static_cast<long long>(d.user_messages_total))});
  totals.push_back(
      {"assistant_messages", Json::make_int(static_cast<long long>(d.assistant_messages_total))});
  totals.push_back({"tool_calls", Json::make_int(static_cast<long long>(d.tool_calls_total))});
  totals.push_back({"tool_results", Json::make_int(static_cast<long long>(d.tool_results_total))});
  root_obj.push_back({"totals", Json::make_object(std::move(totals))});
  std::vector<Json::Pair> caps;
  caps.push_back({"text", Json::make_int(static_cast<long long>(sc::kDetailTextCap))});
  caps.push_back({"args", Json::make_int(static_cast<long long>(sc::kDetailArgsCap))});
  caps.push_back({"result_preview", Json::make_int(static_cast<long long>(sc::kDetailResultCap))});
  caps.push_back({"rows_per_type", Json::make_int(static_cast<long long>(sc::kDetailRowsCap))});
  root_obj.push_back({"caps", Json::make_object(std::move(caps))});
  res = json_res(200, Json::make_object(std::move(root_obj)).dump());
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
    if (!tag_filter.empty() && r.tag != tag_filter)
      continue;
    if (!session_filter.empty() && r.session != session_filter)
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
  if (key.size() != 64) {
    res = error_res(400, "the key is the row's sha256 — 64 hex characters");
    return;
  }
  // the quarantine must not sit inside the indexed root (the accident class)
  std::error_code ec;
  const fs::path root_abs = fs::absolute(g_cfg.corpus_root, ec);
  const fs::path qdir_abs = fs::absolute(g_cfg.quarantine_dir, ec);
  if (!ec && qdir_abs.string().rfind(root_abs.string(), 0) == 0) {
    res = error_res(400, "the quarantine dir must not sit inside the indexed root");
    return;
  }
  std::vector<fs::path> files;
  if (!sc::list_session_files(g_cfg.corpus_root, files, why)) {
    res = error_res(500, "extract: " + why);
    return;
  }
  std::optional<sc::PayloadRow> found;
  sc::ScanStats st;
  const std::function<void(sc::PayloadRow&)> emit = [&](sc::PayloadRow& r) {
    if (!found && r.sha256 == key)
      found = r; // first occurrence stands
  };
  for (const auto& f : files) {
    sc::SessionIndex meta;
    std::string why_f;
    if (!sc::scan_session_file(f, 0, &emit, st, meta, why_f))
      continue; // floor 0: the key decides
    if (found)
      break;
  }
  if (!found) {
    res = error_res(404, "no payload in the corpus carries the key " + key);
    return;
  }
  const sc::ExtractResult r = sc::extract_row(g_cfg.quarantine_dir, *found);
  if (!r.ok) {
    res = error_res(500, "extract: " + r.why);
    return;
  }
  std::vector<Json::Pair> m;
  m.push_back({"payload", Json::make_string(r.payload_path)});
  m.push_back({"sidecar", Json::make_string(r.sidecar_path)});
  m.push_back({"session", Json::make_string(found->session)});
  m.push_back({"file", Json::make_string(found->file)});
  m.push_back({"line", Json::make_int(static_cast<long long>(found->line))});
  m.push_back({"len", Json::make_int(static_cast<long long>(found->len))});
  m.push_back({"sha256", Json::make_string(found->sha256)});
  m.push_back({"tag", Json::make_string(found->tag)});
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
  std::string needle_lower = needle;
  for (char& ch : needle_lower)
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "sessionweb — SF-3 extraction/management host\n"
                         "usage: sessionweb <corpus-root> [port] [quarantine-dir]\n");
    return 2;
  }
  g_cfg.corpus_root = argv[1];
  int port = 9333;
  if (argc >= 3) {
    try {
      port = std::stoi(argv[2]);
    } catch (...) {
      port = 9333;
    }
  }
  if (argc >= 4) {
    g_cfg.quarantine_dir = argv[3];
  } else {
    g_cfg.quarantine_dir = fs::temp_directory_path() / "sessioncat-quarantine";
  }
  std::error_code ec;
  if (!fs::is_directory(g_cfg.corpus_root, ec)) {
    std::fprintf(stderr, "sessionweb: corpus root \"%s\" is not a directory\n", argv[1]);
    return 1;
  }
  fleet::httpsrv::Server srv;
  srv.route("/api/sessions", handle_sessions);
  srv.route("/api/sessions/detail", handle_detail);
  srv.route("/api/sessions/inventory", handle_inventory);
  srv.route("/api/sessions/extract", handle_extract);
  srv.route("/api/sessions/stitch", handle_stitch);
  // F0: the static-restriction gate — one line, no door literals. The policy is the
  // allowlist the header hands to the Server; the check sits inside serve_static
  // (after the traversal refusals, before the file open), and routes are consulted
  // before the static fallback, so the five doors above can never be touched by it
  // — there is no door list here to go stale. set_static_dir stays: the one allowed
  // page is served from it, and serve_static's traversal guard stays as the second
  // gate behind this one — added, never a replacement.
  sessionweb_policy::install_sessionweb_static_policy(srv);
  srv.set_static_dir("web");
  const fleet::Result started = srv.start(port, "127.0.0.1");
  if (!started.ok()) {
    std::fprintf(stderr, "sessionweb: cannot start on port %d: %s\n", port,
                 started.message.c_str());
    return 1;
  }
  std::printf("sessionweb: corpus %s\n", g_cfg.corpus_root.string().c_str());
  std::printf("sessionweb: quarantine %s\n", g_cfg.quarantine_dir.string().c_str());
  std::printf("sessionweb: page  http://127.0.0.1:%d/sessions.html\n", srv.chosen_port());
  std::fflush(stdout);
  for (;;)
    std::this_thread::sleep_for(std::chrono::hours(1)); // block until interrupted
  return 0;
}