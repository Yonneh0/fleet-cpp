// sessioncat.cpp — the session-forensics CLI (SF-1, PLAN §5). Thin main() over
// the pure surface in sessioncat.hpp (the runner-header pattern: the test TU
// reaches that surface through the TEST_SRCS wildcard; this TU owns main() and
// joins no wildcard, the Makefile:14-15 law).
//
// COMMANDS (exit-code law, zstdcat.cpp:18-23 pattern: 0 success / 1 failure /
// 2 bad usage):
//   sessioncat index <root> [--out FILE]
//       Index a session root recursively. Per-file metadata ONLY — {file, id,
//       bytes, decoded_bytes, compressed, events, parse_errors, first_error,
//       first_ts, last_ts, created}. No payload content appears anywhere.
//   sessioncat inventory <root> [--floor N] [--tag TAG] [--session ID] [--out FILE]
//       Payload inventory: every embedded string ≥ the floor (default 64,
//       named at sessioncat.hpp), tagged read-result | write-payload |
//       numbered-block | image-b64. Rows = {session, file, line, tag, len,
//       sha256} — NEVER contents (transcripts carry tokens and secrets).
//   sessioncat extract <root> <key> <quarantine-dir>
//       Dump ONE payload (key = the row's sha256) VERBATIM into the quarantine
//       dir (created 0700, files 0600, refused if the dir would sit inside the
//       indexed root) with a provenance sidecar {session, file, line, len,
//       sha256, tag}.
//   sessioncat stitch <root> --path SUBSTR --out FILE
//       Rebuild a file from the line-numbered read payloads (data.meta.lines)
//       whose path carries SUBSTR. Gaps, overlaps and disagreements between
//       duplicate reads are reported; an anomaly refuses the write and exits 1
//       — the stitcher never silently patches or picks winners.
//   sessioncat recover <root> --path SUBSTR --out FILE [--report FILE] [--allow-gaps]
//       The last-known-state rebuild (operator law 2026-12-11): BOTH roads on
//       one event-time timeline — write/edit tool calls (intent, decoded
//       arguments) and numbered reads (disk truth, data.meta.lines). Sort by
//       (time, seq, provenance): a write replaces, an edit patches (ambiguous
//       edits are REPORTED misses, never winners), a later read overwrites its
//       lines. Every path matching SUBSTR joins one lineage — the recovered
//       file's project had a rough rename history (api-server → imagegen →
//       open-local-services, measured in the corpus), and renames are evolution.
//       Ok exits 0 and writes; Empty refuses, exit 1; Gaps refuses exit 1
//       UNLESS --allow-gaps, which writes and reports the gaps honestly.
//
//   sessioncat help
//
// The reconstruction convention (lines joined with "\n", every line terminated so
// the last line's "\n" is the trailing one) is the one the corpus proved
// 2026-12-05: a 317-line objects.h read re-stitches byte-identical to the live
// src/gitcore/objects.h (sha256 fc1310af…28201). The project_studio_spec.md
// acceptance (sha256 C41D3AB9…5470) still needs the NUC corpus — BLOCKED, NUC off.
#include "tools/sessioncat.hpp"

#include <cctype>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace sc = fleet::sessioncat;
namespace fs = std::filesystem; // the hpp's alias lives inside fleet::sessioncat; bare fs::
                                // uses in this TU need it in scope as well
using fleet::Json;

void usage(std::FILE* out) {
  std::fputs("sessioncat — session forensics (SF-1)\n"
             "\n"
             "usage:\n"
             "  sessioncat index <root> [--out FILE]\n"
             "  sessioncat inventory <root> [--floor N] [--tag TAG] [--session ID] [--out FILE]\n"
             "  sessioncat extract <root> <key> <quarantine-dir>\n"
             "  sessioncat stitch <root> --path SUBSTR --out FILE [--report FILE]\n"
             "  sessioncat recover <root> --path SUBSTR --out FILE [--report FILE] [--allow-gaps]\n"
             "  sessioncat help\n"
             "\n"
             "exit: 0 success, 1 failure, 2 bad usage\n",
             out);
}

struct Args {
  std::vector<std::string> positional;
  std::vector<std::pair<std::string, std::string>> opts;
  bool has(std::string_view k) const {
    for (const auto& kv : opts)
      if (kv.first == k)
        return true;
    return false;
  }
  std::string get(std::string_view k, const std::string& dflt = {}) const {
    for (const auto& kv : opts)
      if (kv.first == k)
        return kv.second;
    return dflt;
  }
};

Args parse_args(int argc, char** argv, int from) {
  Args a;
  for (int i = from; i < argc; ++i) {
    std::string s(argv[i]);
    if (s.size() > 2 && s[0] == '-' && s[1] == '-') {
      const std::string key = s.substr(2);
      std::string value;
      if (i + 1 < argc &&
          !(argv[i + 1][0] == '-' && argv[i + 1][1] == '-' && argv[i + 1][2] != 0)) {
        value = argv[++i];
      }
      a.opts.emplace_back(key, std::move(value));
    } else {
      a.positional.push_back(std::move(s));
    }
  }
  return a;
}

bool write_out(const std::string& text, const std::string& out_path, std::string& why) {
  if (out_path.empty()) {
    std::fputs(text.c_str(), stdout);
    std::fflush(stdout);
    return true;
  }
  std::ofstream f(out_path, std::ios::trunc);
  if (!f) {
    why = "cannot write " + out_path;
    return false;
  }
  f << text;
  f.close();
  if (!f) {
    why = "write error on " + out_path;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// index
// ---------------------------------------------------------------------------
int cmd_index(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("index: <root> is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(root, files, why)) {
    std::fprintf(stderr, "index: %s\n", why.c_str());
    return 1;
  }
  std::vector<Json> rows;
  for (const auto& f : files) {
    sc::SessionIndex meta;
    if (!sc::index_one(f, meta, why)) {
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
    m.push_back({"bytes", Json::make_int(static_cast<long long>(meta.bytes))});
    m.push_back({"decoded_bytes", Json::make_int(static_cast<long long>(meta.decoded_bytes))});
    m.push_back({"compressed", Json::make_bool(meta.compressed)});
    m.push_back({"events", Json::make_int(static_cast<long long>(meta.events))});
    m.push_back({"parse_errors", Json::make_int(static_cast<long long>(meta.parse_errors))});
    m.push_back({"first_error", Json::make_string(meta.first_error)});
    m.push_back({"first_ts", Json::make_int(meta.first_ts)});
    m.push_back({"last_ts", Json::make_int(meta.last_ts)});
    m.push_back({"created", Json::make_string(meta.created)});
    rows.push_back(Json::make_object(std::move(m)));
  }
  std::string why2;
  if (!write_out(Json::make_array(std::move(rows)).dump(), a.get("out"), why2)) {
    std::fprintf(stderr, "index: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// inventory
// ---------------------------------------------------------------------------
int cmd_inventory(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("inventory: <root> is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  std::size_t floor = sc::kDefaultPayloadFloor;
  if (a.has("floor")) {
    try {
      const long long f = std::stoll(a.get("floor"));
      if (f < 0) {
        std::fputs("inventory: --floor must not be negative\n", stderr);
        return 2;
      }
      floor = static_cast<std::size_t>(f);
    } catch (...) {
      std::fputs("inventory: --floor is not a number\n", stderr);
      return 2;
    }
  }
  const std::string tag_filter = a.get("tag");
  const std::string session_filter = a.get("session");
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(root, files, why)) {
    std::fprintf(stderr, "inventory: %s\n", why.c_str());
    return 1;
  }
  std::vector<sc::PayloadRow> rows;
  sc::ScanStats st;
  const std::function<void(sc::PayloadRow&)> emit = [&](sc::PayloadRow& r) { rows.push_back(r); };
  for (const auto& f : files) {
    sc::SessionIndex meta;
    std::string why_f;
    if (!sc::scan_session_file(f, floor, &emit, st, meta, why_f)) {
      // an unreadable file is named by index, not fatal here
      continue;
    }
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
  std::string why2;
  if (!write_out(Json::make_object(std::move(root_obj)).dump(), a.get("out"), why2)) {
    std::fprintf(stderr, "inventory: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// extract
// ---------------------------------------------------------------------------
int cmd_extract(const Args& a) {
  if (a.positional.size() < 3) {
    std::fputs("extract: <root> <key> <quarantine-dir> are required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  const std::string key = a.positional[1];
  const fs::path qdir = a.positional[2];
  if (key.empty() || key.size() != 64) {
    std::fputs("extract: the key is the row's sha256 — 64 hex characters\n", stderr);
    return 2;
  }
  // the quarantine must not sit inside the indexed root (the accident class)
  std::error_code ec;
  const fs::path root_abs = fs::absolute(root, ec);
  const fs::path qdir_abs = fs::absolute(qdir, ec);
  if (!ec && qdir_abs.string().rfind(root_abs.string(), 0) == 0) {
    std::fputs("extract: the quarantine dir must not sit inside the indexed root\n", stderr);
    return 1;
  }
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(root, files, why)) {
    std::fprintf(stderr, "extract: %s\n", why.c_str());
    return 1;
  }
  std::optional<sc::PayloadRow> found;
  sc::ScanStats st;
  const std::function<void(sc::PayloadRow&)> emit = [&](sc::PayloadRow& r) {
    if (!found && r.sha256 == key)
      found = r; // first occurrence stands; payloads with one sha are one payload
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
    std::fprintf(stderr, "extract: no payload in the corpus carries the key %s\n", key.c_str());
    return 1;
  }
  const sc::ExtractResult r = sc::extract_row(qdir, *found);
  if (!r.ok) {
    std::fprintf(stderr, "extract: %s\n", r.why.c_str());
    return 1;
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
  std::string why2;
  if (!write_out(Json::make_object(std::move(m)).dump(), a.get("out"), why2)) {
    std::fprintf(stderr, "extract: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// stitch
// ---------------------------------------------------------------------------
int cmd_stitch(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("stitch: <root> is required\n", stderr);
    return 2;
  }
  if (!a.has("path") || a.get("path").empty()) {
    std::fputs("stitch: --path SUBSTR is required\n", stderr);
    return 2;
  }
  if (!a.has("out") || a.get("out").empty()) {
    std::fputs("stitch: --out FILE is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  const std::string needle = a.get("path");
  const fs::path out_path = a.get("out");
  std::error_code ec;
  if (fs::exists(out_path, ec)) {
    std::fprintf(
        stderr,
        "stitch: %s already stands; the tool never overwrites a file it did not write this run\n",
        out_path.string().c_str());
    return 1;
  }
  std::vector<fs::path> files;
  std::string why;
  if (!sc::list_session_files(root, files, why)) {
    std::fprintf(stderr, "stitch: %s\n", why.c_str());
    return 1;
  }
  std::string needle_lower = needle;
  std::transform(needle_lower.begin(), needle_lower.end(), needle_lower.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  std::vector<sc::BlockChunk> chunks;
  sc::ScanStats st;
  for (const auto& f : files) {
    std::string why_f;
    // an unreadable file is named by index, not fatal here
    sc::scan_session_file_blocks(f, needle_lower, chunks, st, why_f);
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
    rep.push_back({"sha256", Json::make_string(report.reconstructed_sha256)});
    rep.push_back({"output", Json::make_string(out_path.string())});
  }
  if (status != sc::StitchStatus::Ok) {
    // an anomaly is REPORTED and the write is refused — never patched, never picked
    std::string why2;
    write_out(Json::make_object(std::move(rep)).dump(), "", why2); // stdout: the report
    std::fprintf(stderr, "stitch: %s — the reconstruction is refused\n",
                 status == sc::StitchStatus::Empty  ? "no numbered block matches the path"
                 : status == sc::StitchStatus::Gaps ? "the line numbers leave gaps"
                                                    : "duplicate reads disagree");
    return 1;
  }
  {
    std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      std::fprintf(stderr, "stitch: cannot write %s\n", out_path.string().c_str());
      return 1;
    }
    f.write(reconstructed.data(), static_cast<std::streamsize>(reconstructed.size()));
    f.close();
    if (!f) {
      std::fprintf(stderr, "stitch: write error on %s\n", out_path.string().c_str());
      return 1;
    }
  }
  std::string why2;
  if (!write_out(Json::make_object(std::move(rep)).dump(), a.get("report"), why2)) {
    std::fprintf(stderr, "stitch: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// recover
// ---------------------------------------------------------------------------
int cmd_recover(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("recover: <root> is required\n", stderr);
    return 2;
  }
  if (!a.has("path") || a.get("path").empty()) {
    std::fputs("recover: --path SUBSTR is required\n", stderr);
    return 2;
  }
  if (!a.has("out") || a.get("out").empty()) {
    std::fputs("recover: --out FILE is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  const std::string needle = a.get("path");
  const fs::path out_path = a.get("out");
  const bool allow_gaps = a.has("allow-gaps");
  std::error_code ec;
  if (fs::exists(out_path, ec)) {
    std::fprintf(
        stderr,
        "recover: %s already stands; the tool never overwrites a file it did not write this run\n",
        out_path.string().c_str());
    return 1;
  }
  std::string needle_lower = needle;
  std::transform(needle_lower.begin(), needle_lower.end(), needle_lower.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  if (!sc::collect_recover_events(root, needle_lower, evs, why)) {
    std::fprintf(stderr, "recover: %s\n", why.c_str());
    return 1;
  }
  std::string reconstructed;
  sc::RecoverReport rep;
  const sc::RecoverStatus status = sc::replay_recover(evs, reconstructed, rep);
  std::vector<Json::Pair> jrep;
  jrep.push_back({"status", Json::make_string(status == sc::RecoverStatus::Ok     ? "ok"
                                              : status == sc::RecoverStatus::Gaps ? "gaps"
                                                                                  : "empty")});
  jrep.push_back({"events_write", Json::make_int(static_cast<long long>(rep.events_write))});
  jrep.push_back({"events_edit", Json::make_int(static_cast<long long>(rep.events_edit))});
  jrep.push_back({"events_read", Json::make_int(static_cast<long long>(rep.events_read))});
  jrep.push_back({"edits_applied", Json::make_int(static_cast<long long>(rep.edits_applied))});
  jrep.push_back({"edits_missed", Json::make_int(static_cast<long long>(rep.edits_missed))});
  jrep.push_back({"numbers", Json::make_int(static_cast<long long>(rep.numbers))});
  jrep.push_back({"max_number", Json::make_int(static_cast<long long>(rep.max_number))});
  std::vector<Json> gaps;
  for (std::size_t g : rep.gap_numbers)
    gaps.push_back(Json::make_int(static_cast<long long>(g)));
  jrep.push_back({"gap_numbers", Json::make_array(std::move(gaps))});
  jrep.push_back({"first_time", Json::make_int(rep.first_time)});
  jrep.push_back({"last_time", Json::make_int(rep.last_time)});
  const bool write_ok =
      (status == sc::RecoverStatus::Ok) || (status == sc::RecoverStatus::Gaps && allow_gaps);
  if (write_ok) {
    jrep.push_back({"sha256", Json::make_string(sc::sha256_hex(reconstructed))});
    jrep.push_back({"output", Json::make_string(out_path.string())});
    std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
    if (!f) {
      std::fprintf(stderr, "recover: cannot write %s\n", out_path.string().c_str());
      return 1;
    }
    f.write(reconstructed.data(), static_cast<std::streamsize>(reconstructed.size()));
    f.close();
    if (!f) {
      std::fprintf(stderr, "recover: write error on %s\n", out_path.string().c_str());
      return 1;
    }
  }
  if (!write_ok) {
    std::string why2;
    write_out(Json::make_object(std::move(jrep)).dump(), "", why2); // stdout: the report
    std::fprintf(stderr, "recover: %s — no file was written\n",
                 status == sc::RecoverStatus::Empty
                     ? "no write, edit, or read evidence matches the path"
                     : "gaps or missed edits remain (pass --allow-gaps to write anyway)");
    return 1;
  }
  std::string why2;
  if (!write_out(Json::make_object(std::move(jrep)).dump(), a.get("report"), why2)) {
    std::fprintf(stderr, "recover: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage(stderr);
    return 2;
  }
  const std::string cmd = argv[1];
  if (cmd == "help" || cmd == "-h" || cmd == "--help") {
    usage(stdout);
    return 0;
  }
  const Args a = parse_args(argc, argv, 2);
  if (cmd == "index")
    return cmd_index(a);
  if (cmd == "inventory")
    return cmd_inventory(a);
  if (cmd == "extract")
    return cmd_extract(a);
  if (cmd == "stitch")
    return cmd_stitch(a);
  if (cmd == "recover")
    return cmd_recover(a);
  std::fprintf(stderr, "sessioncat: unknown command \"%s\"\n", cmd.c_str());
  usage(stderr);
  return 2;
}