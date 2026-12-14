// sessioncat.cpp — the session-forensics CLI (SF-1, PLAN §5). Thin main() over
// the pure surface in sessioncat.hpp (the runner-header pattern: the test TU
// reaches that surface through the TEST_SRCS wildcard; this TU owns main() and
// joins no wildcard, the Makefile:14-15 law).
//
// COMMANDS (exit-code law, zstdcat.cpp:18-23 pattern: 0 success / 1 failure /
// 2 bad usage):
//   sessioncat index <root> [--out FILE] [--preview] [--jobs N] [--strict]
//                    [--jsonl] [--include GLOB] [--exclude GLOB]
//       Index a session root recursively. Per-file metadata ONLY — {file, id,
//       bytes, decoded_bytes, compressed, sha256 (of the ON-DISK bytes: the
//       corpus chain of custody), events, parse_errors, first_error, salvaged,
//       first_ts, last_ts, created, cwd, title, origin, parent, depth,
//       user_messages, tool_calls}. No payload content appears anywhere unless
//       --preview (the first user message, capped — opt-in by the forensic
//       law). Duplicate on-disk sha256 groups are reported on stderr.
//   sessioncat search <root> [--id S] [--title S] [--cwd S] [--project S]
//                    [--origin root|subagent] [--parent S]
//                    [--since MS|YYYY-MM-DD] [--until MS|YYYY-MM-DD]
//                    [--out FILE] [--strict] [--jsonl]
//                    [--include GLOB] [--exclude GLOB]
//       Filter the corpus by session metadata; rows have the index shape.
//       Substring filters are case-insensitive; a DATE bound is UTC (since =
//       the start of that day, until = its end). A time window excludes files
//       with no timestamped events.
//   sessioncat detail <file> [--out FILE]
//       The parsed conversation surface of ONE session file (user/assistant
//       messages, tool calls + results, files touched), capped and flagged
//       exactly like the web door's /api/sessions/detail.
//   sessioncat verify <quarantine-dir> [--out FILE]
//       Re-hash every quarantined payload against its sidecar (sha256 + len)
//       and report orphans. Exit 1 on any mismatch, missing payload, or orphan.
//   sessioncat inventory <root> [--floor N] [--tag TAG] [--session ID]
//                    [--out FILE] [--strict] [--jsonl]
//                    [--include GLOB] [--exclude GLOB]
//       Payload inventory: every embedded string ≥ the floor (default 64,
//       named at sessioncat.hpp), tagged read-result | write-payload |
//       numbered-block | image-b64. Rows = {session, file, line, tag, len,
//       sha256} — NEVER contents (transcripts carry tokens and secrets).
//       --jsonl streams one row per line (stats go to stderr).
//   sessioncat extract <root> <key> <quarantine-dir>
//       Dump ONE payload (key = the row's sha256) VERBATIM into the quarantine
//       dir (created 0700, files 0600, refused if the dir would sit inside the
//       indexed root) with a provenance sidecar {session, file, line, len,
//       sha256, tag}.
//   sessioncat stitch <root> --path SUBSTR --out FILE [--report FILE]
//                    [--cache FILE] [--rebuild-cache] [--dry-run]
//       Rebuild a file from the line-numbered read payloads (data.meta.lines)
//       whose path carries SUBSTR. Gaps, overlaps and disagreements between
//       duplicate reads are reported; an anomaly refuses the write and exits 1
//       — the stitcher never silently patches or picks winners. --cache keeps
//       the raw evidence stream for later recover/stitch queries.
//   sessioncat recover <root> --path SUBSTR --out FILE [--report FILE]
//                    [--allow-gaps] [--cache FILE] [--rebuild-cache] [--dry-run]
//       The last-known-state rebuild (operator law 2026-12-11): BOTH roads on
//       one event-time timeline — write/edit tool calls (intent, decoded
//       arguments) and numbered reads (disk truth, data.meta.lines). A write/
//       edit whose tool/result came back isError is DROPPED (it never landed);
//       a write/edit whose result never arrived is kept and counted
//       unconfirmed. Sort by (time, seq, provenance): a write replaces, an
//       edit patches (ambiguous edits are REPORTED misses, never winners), a
//       later read overwrites its lines. Every path matching SUBSTR joins one
//       lineage. Ok exits 0 and writes; Empty refuses, exit 1; Gaps refuses
//       exit 1 UNLESS --allow-gaps, which writes and reports the gaps honestly.
//       --dry-run reports without writing.
//   sessioncat tree <corpus> --as-of DATE|EPOCHMS --out DIR
//                    (--root PROJDIR [--root ...] | --auto-roots)
//                    [--staging DIR] [--cache FILE] [--rebuild-cache]
//                    [--report FILE] [--force]
//       Point-in-time reconstruction of whole file trees. --auto-roots derives
//       the project roots from the corpus's own session cwds. An existing file
//       under --out refuses the WHOLE restore unless --force.
//   sessioncat help | sessioncat --version
//
// The reconstruction convention (lines joined with "\n", every line terminated so
// the last line's "\n" is the trailing one) is the one the corpus proved
// 2026-12-05: a 317-line objects.h read re-stitches byte-identical to the live
// src/gitcore/objects.h (sha256 fc1310af…28201). The project_studio_spec.md
// acceptance (sha256 C41D3AB9…5470) still needs the NUC corpus — BLOCKED, NUC off.
#include "tools/sessioncat.hpp"
#include "core/version.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h> // _O_BINARY
#include <io.h>    // _fileno, _setmode
#endif

namespace {

namespace sc = fleet::sessioncat;
namespace fs = std::filesystem; // the hpp's alias lives inside fleet::sessioncat; bare fs::
                                // uses in this TU need it in scope as well
using fleet::Json;

void usage(std::FILE* out) {
  std::fputs("sessioncat — session forensics (SF-1)\n"
             "\n"
             "usage:\n"
             "  sessioncat index <root> [--out FILE] [--preview] [--jobs N] [--strict]\n"
             "                [--jsonl] [--include GLOB] [--exclude GLOB]\n"
             "  sessioncat search <root> [--id S] [--title S] [--cwd S] [--project S]\n"
             "                [--origin root|subagent] [--parent S] [--since MS|DATE]\n"
             "                [--until MS|DATE] [--out FILE] [--strict] [--jsonl]\n"
             "                [--include GLOB] [--exclude GLOB]\n"
             "  sessioncat detail <file> [--out FILE] [--full]\n  sessioncat dump <session-file> --out DIR\n"
             "  sessioncat verify <quarantine-dir> [--out FILE]\n"
             "  sessioncat inventory <root> [--floor N] [--tag TAG] [--session ID]\n"
             "                [--out FILE] [--strict] [--jsonl] [--include GLOB]\n"
             "                [--exclude GLOB]\n"
             "  sessioncat extract <root> <key> <quarantine-dir>\n"
             "  sessioncat stitch <root> --path SUBSTR --out FILE [--report FILE]\n"
             "                [--cache FILE] [--rebuild-cache] [--dry-run]\n"
             "  sessioncat recover <root> --path SUBSTR --out FILE [--report FILE]\n"
             "                [--allow-gaps] [--cache FILE] [--rebuild-cache] [--dry-run]\n"
             "  sessioncat tree <corpus> --as-of DATE|EPOCHMS --out DIR\n"
             "                (--root PROJDIR [--root ...] | --auto-roots)\n"
             "                [--staging DIR] [--cache FILE] [--rebuild-cache]\n"
             "                [--report FILE] [--force]\n"
             "  sessioncat help | sessioncat --version\n"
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
  std::vector<std::string> get_all(std::string_view k) const {
    std::vector<std::string> out;
    for (const auto& kv : opts)
      if (kv.first == k)
        out.push_back(kv.second);
    return out;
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

bool quiet_mode(const Args& a) { return a.has("quiet"); }

bool write_out(const std::string& text, const std::string& out_path, std::string& why) {
  if (out_path.empty()) {
    std::fputs(text.c_str(), stdout);
    std::fflush(stdout);
    return true;
  }
  // Binary on purpose. In text mode Windows rewrites every "\n" to "\r\n", so
  // the same index of the same corpus yields different bytes on the two
  // platforms and any sha taken over an index artifact is platform-dependent.
  // zstdcat.cpp:61-67 states the same law for the decoder's stdout; the audit
  // of 2026-12-13 measured this tool's --out JSONL carrying 0d 0a row endings.
  std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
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

// The index-row serializer, shared by index and search so the two doors can
// never drift: same fields, same order.
Json index_row_json(const sc::SessionIndex& m, bool preview) {
  std::vector<Json::Pair> v;
  v.push_back({"file", Json::make_string(m.file)});
  v.push_back({"id", Json::make_string(m.id)});
  v.push_back({"bytes", Json::make_int(static_cast<long long>(m.bytes))});
  v.push_back({"decoded_bytes", Json::make_int(static_cast<long long>(m.decoded_bytes))});
  v.push_back({"compressed", Json::make_bool(m.compressed)});
  v.push_back({"sha256", Json::make_string(m.sha256)});
  v.push_back({"events", Json::make_int(static_cast<long long>(m.events))});
  v.push_back({"parse_errors", Json::make_int(static_cast<long long>(m.parse_errors))});
  v.push_back({"first_error", Json::make_string(m.first_error)});
  v.push_back({"salvaged", Json::make_int(static_cast<long long>(m.salvaged))});
  v.push_back({"first_ts", Json::make_int(m.first_ts)});
  v.push_back({"last_ts", Json::make_int(m.last_ts)});
  v.push_back({"created", Json::make_string(m.created)});
  v.push_back({"cwd", Json::make_string(m.cwd)});
  v.push_back({"title", Json::make_string(m.title)});
  v.push_back({"origin", Json::make_string(m.origin)});
  v.push_back({"parent", Json::make_string(m.parent)});
  v.push_back({"depth", Json::make_int(m.depth)});
  v.push_back({"user_messages", Json::make_int(static_cast<long long>(m.user_messages))});
  v.push_back({"tool_calls", Json::make_int(static_cast<long long>(m.tool_calls))});
  if (preview)
    v.push_back({"preview", Json::make_string(m.preview)});
  return Json::make_object(std::move(v));
}

// --include/--exclude parse (repeatable options -> pattern lists)
bool file_filters(const Args& a, std::vector<std::string>& include,
                  std::vector<std::string>& exclude, std::string& why) {
  include = a.get_all("include");
  exclude = a.get_all("exclude");
  for (const auto& p : include)
    if (p.empty()) {
      why = "--include takes a non-empty glob";
      return false;
    }
  for (const auto& p : exclude)
    if (p.empty()) {
      why = "--exclude takes a non-empty glob";
      return false;
    }
  return true;
}

// ---------------------------------------------------------------------------
// A reconstruction's "ok" is only as good as what the line model can see, and
// the line model cannot see a file's final terminator, its line endings, or a
// BOM (sessioncat.hpp, FidelityNote). So every stitch/recover report carries
// the note in JSON (sc::fidelity_json, in the header, so both roads emit one
// shape), and the notes are also spoken to stderr here: an operator who reads
// only the word "ok" must still be told that the file's last byte was invented
// by this tool.
void fidelity_stderr(const char* who, const sc::FidelityNote& f) {
  std::fprintf(stderr, "%s: line endings recovered: %s (%zu line(s) carried a \\r)\n", who,
               f.line_endings.c_str(), f.crlf_lines);
  for (const auto& n : f.notes)
    std::fprintf(stderr, "%s: FIDELITY %s\n", who, n.c_str());
}

// ---------------------------------------------------------------------------
// index
// ---------------------------------------------------------------------------
struct IndexSlot {
  sc::SessionIndex meta;
  bool ok = false;
  std::string why;
};

int cmd_index(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("index: <root> is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  std::vector<std::string> include, exclude;
  std::string why_f;  std::string why;
  if (!file_filters(a, include, exclude, why_f)) {
    std::fprintf(stderr, "index: %s\n", why_f.c_str());
    return 2;
  }
  std::vector<fs::path> files;
  if (!sc::list_session_files(root, files, why, include, exclude)) {
    std::fprintf(stderr, "index: %s\n", why.c_str());
    return 1;
  }
  std::size_t jobs = 1;
  if (a.has("jobs")) {
    try {
      const long long j = std::stoll(a.get("jobs"));
      if (j < 1 || j > 64) {
        std::fputs("index: --jobs must be 1..64\n", stderr);
        return 2;
      }
      jobs = static_cast<std::size_t>(j);
    } catch (...) {
      std::fputs("index: --jobs is not a number\n", stderr);
      return 2;
    }
  }
  std::vector<IndexSlot> slots(files.size());
  if (jobs == 1 || files.size() <= 1) {
    for (std::size_t i = 0; i < files.size(); ++i)
      slots[i].ok = sc::index_one(files[i], slots[i].meta, slots[i].why);
  } else {
    // Files are independent: parallel scan, results land in per-file slots,
    // serialized back in corpus order. Peak memory = jobs x largest file.
    std::vector<std::thread> th;
    for (std::size_t t = 0; t < jobs && t < files.size(); ++t) {
      th.emplace_back([&slots, &files, jobs, t]() {
        for (std::size_t i = t; i < files.size(); i += jobs)
          slots[i].ok = sc::index_one(files[i], slots[i].meta, slots[i].why);
      });
    }
    for (auto& x : th)
      x.join();
  }
  const bool preview = a.has("preview");
  const bool jsonl = a.has("jsonl");
  std::string out_text;
  std::size_t tot_events = 0, tot_parse_errors = 0, tot_salvaged = 0, n_files = 0, n_err = 0;
  // duplicate detection: same on-disk sha256 in more than one file
  std::map<std::string, std::vector<std::string>> by_sha;
  if (jsonl) {
    for (std::size_t i = 0; i < slots.size(); ++i) {
      std::string line;
      if (!slots[i].ok) {
        ++n_err;
        std::vector<Json::Pair> e;
        e.push_back({"file", Json::make_string(files[i].string())});
        e.push_back({"error", Json::make_string(slots[i].why)});
        line = Json::make_object(std::move(e)).dump();
      } else {
        const sc::SessionIndex& m = slots[i].meta;
        ++n_files;
        tot_events += m.events;
        tot_parse_errors += m.parse_errors;
        tot_salvaged += m.salvaged;
        if (!m.sha256.empty())
          by_sha[m.sha256].push_back(m.file);
        line = index_row_json(m, preview).dump();
      }
      out_text += line;
      out_text += "\n";
    }
  } else {
    std::vector<Json> rows;
    for (std::size_t i = 0; i < slots.size(); ++i) {
      if (!slots[i].ok) {
        ++n_err;
        std::vector<Json::Pair> e;
        e.push_back({"file", Json::make_string(files[i].string())});
        e.push_back({"error", Json::make_string(slots[i].why)});
        rows.push_back(Json::make_object(std::move(e)));
        continue;
      }
      const sc::SessionIndex& m = slots[i].meta;
      ++n_files;
      tot_events += m.events;
      tot_parse_errors += m.parse_errors;
      tot_salvaged += m.salvaged;
      if (!m.sha256.empty())
        by_sha[m.sha256].push_back(m.file);
      rows.push_back(index_row_json(m, preview));
    }
    out_text = Json::make_array(std::move(rows)).dump();
  }
  std::string why2;
  if (!write_out(out_text, a.get("out"), why2)) {
    std::fprintf(stderr, "index: %s\n", why2.c_str());
    return 1;
  }
  // duplicate groups (same on-disk bytes under two names)
  std::size_t dup_groups = 0;
  for (const auto& [sha, fl] : by_sha)
    if (fl.size() > 1)
      ++dup_groups;
  if (!quiet_mode(a)) {
    std::fprintf(stderr, "sessioncat: %zu files, %zu events, %zu parse errors, %zu salvaged",
                 n_files + n_err, tot_events, tot_parse_errors, tot_salvaged);
    if (n_err)
      std::fprintf(stderr, ", %zu unreadable", n_err);
    if (dup_groups)
      std::fprintf(stderr, ", %zu duplicate sha256 groups", dup_groups);
    std::fputs("\n", stderr);
    if (dup_groups) {
      std::size_t shown = 0;
      for (const auto& [sha, fl] : by_sha) {
        if (fl.size() < 2 || shown++ >= 3)
          continue;
        std::fprintf(stderr, "sessioncat: duplicate content (%s…):", sha.substr(0, 12).c_str());
        for (const auto& f : fl)
          std::fprintf(stderr, " %s", f.c_str());
        std::fputs("\n", stderr);
      }
    }
  }
  if (a.has("strict") && (tot_parse_errors > 0 || n_err > 0))
    return 1;
  return 0;
}

// ---------------------------------------------------------------------------
// search — the corpus filtered by session metadata (index rows out)
// ---------------------------------------------------------------------------
int cmd_search(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("search: <root> is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  std::vector<std::string> include, exclude;
  std::string why_f;  std::string why;
  if (!file_filters(a, include, exclude, why_f)) {
    std::fprintf(stderr, "search: %s\n", why_f.c_str());
    return 2;
  }
  std::vector<fs::path> files;
  if (!sc::list_session_files(root, files, why, include, exclude)) {
    std::fprintf(stderr, "search: %s\n", why.c_str());
    return 1;
  }
  const std::string f_id = a.get("id"), f_title = a.get("title"), f_cwd = a.get("cwd"),
                    f_project = a.get("project"), f_origin = a.get("origin"),
                    f_parent = a.get("parent");
  long long since = -1, until = -1;
  if (a.has("since")) {
    long long v = 0;
    std::string w;
    if (!sc::parse_day_start(a.get("since"), v, w)) {
      std::fprintf(stderr, "search: --since: %s\n", w.c_str());
      return 2;
    }
    since = v; // a DATE bound is the FIRST millisecond of that day, UTC
  }
  if (a.has("until")) {
    long long v = 0;
    std::string w;
    if (!sc::parse_as_of(a.get("until"), v, w)) {
      std::fprintf(stderr, "search: --until: %s\n", w.c_str());
      return 2;
    }
    until = v; // a DATE bound is already the end of that day
  }
  const auto sub = [](const std::string& hay, const std::string& needle) {
    if (needle.empty())
      return true;
    return sc::ascii_lower(hay).find(sc::ascii_lower(needle)) != std::string::npos;
  };
  const bool jsonl = a.has("jsonl");
  std::string out_text;
  std::size_t matched = 0, n_err = 0;
  std::vector<Json> err_rows;
  for (const auto& f : files) {
    sc::SessionIndex meta;
    if (!sc::index_one(f, meta, why)) {
      ++n_err;
      // error rows are visible in BOTH modes: a file that cannot be read is
      // named, never silently dropped from a filter result
      std::vector<Json::Pair> e;
      e.push_back({"file", Json::make_string(f.string())});
      e.push_back({"error", Json::make_string(why)});
      if (jsonl) {
        out_text += Json::make_object(std::move(e)).dump();
        out_text += "\n";
      } else {
        err_rows.push_back(Json::make_object(std::move(e)));
      }
      continue;
    }
    if (!sub(meta.id, f_id) || !sub(meta.title, f_title) || !sub(meta.cwd, f_cwd) ||
        !sub(sc::project_of(f, root), f_project) || !sub(meta.parent, f_parent))
      continue;
    if (!f_origin.empty() && sc::ascii_lower(meta.origin) != sc::ascii_lower(f_origin))
      continue;
    if (since >= 0 && (meta.last_ts < since))
      continue;
    if (until >= 0 && (meta.first_ts < 0 || meta.first_ts > until))
      continue;
    ++matched;
    out_text += index_row_json(meta, false).dump();
    out_text += "\n";
  }
  if (!jsonl && (!out_text.empty() || !err_rows.empty())) {
    // array mode: wrap the streamed rows back into a JSON array — every
    // accumulated line is one complete object; joining with commas and
    // bracketing is byte-exact JSON without a second parse. Error rows lead.
    std::string wrapped = "[";
    bool first = true;
    for (const auto& e : err_rows) {
      if (!first)
        wrapped += ",";
      wrapped += e.dump();
      first = false;
    }
    std::size_t pos = 0;
    while (pos < out_text.size()) {
      std::size_t eol = out_text.find('\n', pos);
      if (eol == std::string::npos)
        eol = out_text.size();
      if (eol > pos) {
        if (!first)
          wrapped += ",";
        wrapped += out_text.substr(pos, eol - pos);
        first = false;
      }
      pos = eol + 1;
    }
    wrapped += "]";
    out_text = wrapped;
  }
  if (!jsonl && out_text.empty())
    out_text = "[]"; // an empty result is still a valid JSON array
  std::string why2;
  if (!write_out(out_text, a.get("out"), why2)) {
    std::fprintf(stderr, "search: %s\n", why2.c_str());
    return 1;
  }
  if (!quiet_mode(a))
    std::fprintf(stderr, "sessioncat: %zu match(es) of %zu file(s)%s\n", matched, files.size(),
                 n_err ? ", some unreadable" : "");
  if (a.has("strict") && n_err > 0)
    return 1;
  return 0;
}

// ---------------------------------------------------------------------------
// detail — the parsed conversation surface of ONE session file
// ---------------------------------------------------------------------------
int cmd_detail(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("detail: <file> is required\n", stderr);
    return 2;
  }
  const fs::path file = a.positional[0];
  sc::SessionDetail d;
  std::string why;
  if (!sc::parse_session_detail(file, d, why)) {
    std::fprintf(stderr, "detail: %s\n", why.c_str());
    return 1;
  }
  // ONE serializer for both doors (the CLI here, /api/sessions/detail in
  // sessionweb). It used to be two hand-copied emitters of different shapes.
  // --full lifts every cap: the preview road and the recovery road are the same
  // code, differing only in how much of the file they are allowed to show.
  const sc::DetailOptions o = a.has("full") ? sc::DetailOptions::full() : sc::DetailOptions{};
  std::string why2;
  if (!write_out(sc::detail_to_json(d, o), a.get("out"), why2)) {
    std::fprintf(stderr, "detail: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// dump — the whole-session recovery road (events verbatim + transcript + manifest)
// ---------------------------------------------------------------------------
int cmd_dump(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("dump: <session-file> is required\n", stderr);
    return 2;
  }
  const std::string out_dir = a.get("out");
  if (out_dir.empty()) {
    std::fputs("dump: --out DIR is required (the recovery dir; it must not sit inside "
               "the session file's own directory)\n",
               stderr);
    return 2;
  }
  sc::DumpReport rep;
  std::string why;
  if (!sc::dump_session(a.positional[0], out_dir, rep, why)) {
    std::fprintf(stderr, "dump: %s\n", why.c_str());
    return 1;
  }
  if (!quiet_mode(a)) {
    std::fprintf(stderr,
                 "dump: %s\n  events.jsonl %llu bytes (sha256 %s…)\n  transcript %zu rows\n"
                 "  manifest  %s\n",
                 rep.out_dir.c_str(),
                 static_cast<unsigned long long>(rep.decoded_bytes),
                 rep.stream_sha256.substr(0, 16).c_str(), rep.transcript_rows,
                 rep.manifest_path.c_str());
    if (rep.salvaged_lines != 0)
      std::fprintf(stderr,
                   "  NOTE %zu line(s) in this file carry unpaired surrogates; events.jsonl keeps "
                   "them verbatim, the parse roads replace them with U+FFFD\n",
                   rep.salvaged_lines);
    if (rep.bom_present)
      std::fprintf(stderr, "  NOTE the decoded stream opens with a UTF-8 BOM\n");
  }
  return 0;
}

// ---------------------------------------------------------------------------
// verify — the quarantine's chain of custody
// ---------------------------------------------------------------------------
int cmd_verify(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("verify: <quarantine-dir> is required\n", stderr);
    return 2;
  }
  sc::VerifyReport rep;
  std::string why;
  if (!sc::verify_quarantine(a.positional[0], rep, why)) {
    std::fprintf(stderr, "verify: %s\n", why.c_str());
    return 1;
  }
  std::vector<Json::Pair> m;
  m.push_back({"checked", Json::make_int(static_cast<long long>(rep.checked))});
  m.push_back({"ok", Json::make_int(static_cast<long long>(rep.ok))});
  m.push_back({"mismatched", Json::make_int(static_cast<long long>(rep.mismatched))});
  m.push_back({"missing_payload", Json::make_int(static_cast<long long>(rep.missing_payload))});
  m.push_back({"orphan_payloads", Json::make_int(static_cast<long long>(rep.orphan_payloads))});
  std::vector<Json> probs;
  for (const auto& p : rep.problems)
    probs.push_back(Json::make_string(p));
  m.push_back({"problems", Json::make_array(std::move(probs))});
  const bool clean = rep.mismatched == 0 && rep.missing_payload == 0 && rep.orphan_payloads == 0;
  m.push_back({"verdict", Json::make_string(clean ? "ok" : "problems")});
  std::string why2;
  if (!write_out(Json::make_object(std::move(m)).dump(), a.get("out"), why2)) {
    std::fprintf(stderr, "verify: %s\n", why2.c_str());
    return 1;
  }
  if (!quiet_mode(a))
    std::fprintf(stderr, "sessioncat: verify %zu checked, %zu ok, verdict %s\n", rep.checked,
                 rep.ok, clean ? "ok" : "PROBLEMS");
  return clean ? 0 : 1;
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
  std::vector<std::string> include, exclude;
  std::string why_f;  std::string why;
  if (!file_filters(a, include, exclude, why_f)) {
    std::fprintf(stderr, "inventory: %s\n", why_f.c_str());
    return 2;
  }
  std::vector<fs::path> files;
  if (!sc::list_session_files(root, files, why, include, exclude)) {
    std::fprintf(stderr, "inventory: %s\n", why.c_str());
    return 1;
  }
  const bool jsonl = a.has("jsonl");
  // --jsonl streams rows as they are found (stdout = pure row stream);
  // the default buffers and wraps them in the stats object.
  std::string stream;
  std::vector<sc::PayloadRow> rows;
  sc::ScanStats st;
  const std::function<void(sc::PayloadRow&)> emit = [&](sc::PayloadRow& r) {
    if (jsonl) {
      if (!sc::row_matches_filters(r, tag_filter, session_filter))
        return;
      std::vector<Json::Pair> m;
      m.push_back({"session", Json::make_string(r.session)});
      m.push_back({"file", Json::make_string(r.file)});
      m.push_back({"line", Json::make_int(static_cast<long long>(r.line))});
      m.push_back({"tag", Json::make_string(r.tag)});
      m.push_back({"len", Json::make_int(static_cast<long long>(r.len))});
      m.push_back({"sha256", Json::make_string(r.sha256)});
      stream += Json::make_object(std::move(m)).dump();
      stream += "\n";
    } else {
      rows.push_back(r);
    }
  };
  std::size_t n_err = 0;
  for (const auto& f : files) {
    sc::SessionIndex meta;
    std::string why_file;
    if (!sc::scan_session_file(f, floor, &emit, st, meta, why_file)) {
      ++n_err; // an unreadable file is named by index, not fatal here
      continue;
    }
  }
  if (!jsonl) {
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
    std::string why2;
    if (!write_out(Json::make_object(std::move(root_obj)).dump(), a.get("out"), why2)) {
      std::fprintf(stderr, "inventory: %s\n", why2.c_str());
      return 1;
    }
  } else {
    std::string why2;
    if (!write_out(stream, a.get("out"), why2)) {
      std::fprintf(stderr, "inventory: %s\n", why2.c_str());
      return 1;
    }
  }
  if (!quiet_mode(a))
    std::fprintf(stderr, "sessioncat: %zu files, %zu rows tagged, %zu parse errors%s\n",
                 files.size(), st.tagged, st.parse_errors, n_err ? ", some unreadable" : "");
  if (a.has("strict") && (st.parse_errors > 0 || n_err > 0))
    return 1;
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
  const bool key_hex =
      std::all_of(key.begin(), key.end(), [](unsigned char ch) { return std::isxdigit(ch); });
  if (key.size() != 64 || !key_hex) {
    std::fputs("extract: the key is the row's sha256 — 64 hex characters\n", stderr);
    return 2;
  }
  // the quarantine must not sit inside the indexed root (the accident class).
  // Boundary- and case-aware: a raw string prefix would refuse "C:\corpusX"
  // for root "C:\corpus" (wrong) and admit it under a different spelling
  // (wrong the other way).
  std::error_code ec;
  const fs::path root_abs = fs::absolute(root, ec);
  const fs::path qdir_abs = fs::absolute(qdir, ec);
  if (!ec && sc::path_within(root_abs, qdir_abs)) {
    std::fputs("extract: the quarantine dir must not sit inside the indexed root\n", stderr);
    return 1;
  }
  // The lookup is the SHARED surface (find_payload_by_sha): the web host runs
  // the identical function, so "first occurrence stands" cannot diverge.
  sc::PayloadRow found;
  std::string why_f;
  if (!sc::find_payload_by_sha(root, key, found, why_f)) {
    if (!why_f.empty()) {
      std::fprintf(stderr, "extract: %s\n", why_f.c_str()); // root unreadable
      return 1;
    }
    std::fprintf(stderr, "extract: no payload in the corpus carries the key %s\n", key.c_str());
    return 1;
  }
  const sc::ExtractResult r = sc::extract_row(qdir, found);
  if (!r.ok) {
    std::fprintf(stderr, "extract: %s\n", r.why.c_str());
    return 1;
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
  std::string why2;
  if (!write_out(Json::make_object(std::move(m)).dump(), a.get("out"), why2)) {
    std::fprintf(stderr, "extract: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// The raw evidence cache: one scan materialises EVERY write/edit/read event
// (post error-filtering); recover/stitch then answer any needle from it.
// ---------------------------------------------------------------------------
namespace {

// Load the raw cache (or rebuild it). Returns false with `why` set on a hard
// failure; on an unusable cache the caller falls back to a fresh scan.
bool raw_cache_load_or_build(const fs::path& root, const std::string& cache_file,
                             bool rebuild, std::vector<sc::RawEvent>& raws,
                             sc::CollectStats& cstats, std::string& why) {
  std::vector<fs::path> files;
  std::string why_list;
  if (!sc::list_session_files(root, files, why_list)) {
    why = why_list;
    return false;
  }
  if (!rebuild && !cache_file.empty() && fs::exists(cache_file)) {
    std::string w2;
    if (sc::read_raw_events_cache(cache_file, root.string(), files.size(), raws, cstats, w2))
      return true;
    std::fprintf(stderr, "recover: cache unusable (%s) - rescanning\n", w2.c_str());
  }
  if (!sc::collect_raw_events(root, raws, why, &cstats))
    return false;
  if (!cache_file.empty() && !rebuild) {
    std::string w3;
    if (sc::write_raw_events_cache(raws, cache_file, root.string(), files.size(), cstats, w3))
      std::fprintf(stderr, "recover: cache written: %s (%zu events)\n", cache_file.c_str(),
                   raws.size());
    else
      std::fprintf(stderr, "recover: cache NOT written (%s) - continuing without\n", w3.c_str());
  }
  return true;
}

sc::RecoverEvent recover_event_from_raw(const sc::RawEvent& r) {
  sc::RecoverEvent e;
  e.kind = r.kind;
  e.time = r.time;
  e.seq = r.seq;
  e.session = r.session;
  e.prov = r.prov;
  e.content = r.content;
  e.old_s = r.old_s;
  e.new_s = r.new_s;
  e.replace_all = r.replace_all;
  e.lines = r.lines;
  e.total_lines = r.total_lines;
  return e;
}

} // namespace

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
  const bool dry_run = a.has("dry-run");
  std::error_code ec;
  if (!dry_run && fs::exists(out_path, ec)) {
    std::fprintf(
        stderr,
        "stitch: %s already stands; the tool never overwrites a file it did not write this run\n",
        out_path.string().c_str());
    return 1;
  }
  const std::string needle_lower = sc::ascii_lower(needle);
  std::vector<sc::BlockChunk> chunks;
  sc::ScanStats st;
  const std::string cache_file = a.get("cache");
  if (!cache_file.empty() || a.has("rebuild-cache")) {
    // the raw evidence cache road: one scan answers every needle
    std::vector<sc::RawEvent> raws;
    sc::CollectStats cstats;
    std::string why;
    if (!raw_cache_load_or_build(root, cache_file, a.has("rebuild-cache"), raws, cstats, why)) {
      std::fprintf(stderr, "stitch: %s\n", why.c_str());
      return 1;
    }
    for (const auto& r : raws) {
      if (r.kind != sc::RecoverKind::Read)
        continue;
      if (sc::ascii_lower(r.path).find(needle_lower) == std::string::npos)
        continue;
      sc::BlockChunk c;
      c.session = r.session;
      // prov is "file:line" — split on the LAST colon for provenance fields
      const std::string::size_type colon = r.prov.rfind(':');
      if (colon != std::string::npos) {
        c.file = r.prov.substr(0, colon);
        c.line = 0;
        try {
          c.line = static_cast<std::size_t>(std::stoull(r.prov.substr(colon + 1)));
        } catch (...) {
          c.line = 0;
        }
      } else {
        c.file = r.prov;
      }
      c.path = r.path;
      c.offset = 0;
      c.total_lines = r.total_lines;
      c.lines = r.lines;
      chunks.push_back(std::move(c));
    }
  } else {
    std::vector<fs::path> files;
    std::string why;
    if (!sc::list_session_files(root, files, why)) {
      std::fprintf(stderr, "stitch: %s\n", why.c_str());
      return 1;
    }
    for (const auto& f : files) {
      std::string why_f;
      // an unreadable file is named by index, not fatal here
      sc::scan_session_file_blocks(f, needle_lower, chunks, st, why_f);
    }
  }
  std::string reconstructed;
  sc::StitchReport report;
  const sc::StitchStatus status = sc::stitch_chunks(chunks, reconstructed, report);
  std::vector<Json::Pair> rep;
  rep.push_back({"status",
                 Json::make_string(status == sc::StitchStatus::Ok          ? "ok"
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
  // The note goes with EVERY status, not just Ok: the refusal is where an
  // operator needs to know how long the file was and how far the evidence
  // reaches. The sha256/output pair is the only Ok-exclusive part, because a
  // refusal has neither.
  sc::fidelity_json(rep, report.fidelity);
  fidelity_stderr("stitch", report.fidelity);
  if (status == sc::StitchStatus::Ok) {
    rep.push_back({"sha256", Json::make_string(report.reconstructed_sha256)});
    rep.push_back({"output", Json::make_string(out_path.string())});
  }
  if (status != sc::StitchStatus::Ok) {
    // an anomaly is REPORTED and the write is refused — never patched, never
    // picked. --report is honored HERE too: a refusal is exactly when the report
    // is worth keeping (a conflict list runs to hundreds of entries), and
    // splattering it across a terminal instead is how the answer gets lost.
    const std::string rep_path = a.get("report");
    std::string why2;
    if (!write_out(Json::make_object(std::move(rep)).dump(), rep_path, why2)) {
      std::fprintf(stderr, "stitch: %s\n", why2.c_str());
      return 1;
    }
    std::fprintf(stderr, "stitch: %s — the reconstruction is refused%s\n",
                 status == sc::StitchStatus::Empty  ? "no numbered block matches the path"
                 : status == sc::StitchStatus::Gaps ? "the line numbers leave gaps"
                                                    : "duplicate reads disagree",
                 rep_path.empty() ? "" : ("; report written to " + rep_path).c_str());
    return 1;
  }
  if (!dry_run) {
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
  const bool dry_run = a.has("dry-run");
  std::error_code ec;
  if (!dry_run && fs::exists(out_path, ec)) {
    std::fprintf(
        stderr,
        "recover: %s already stands; the tool never overwrites a file it did not write this run\n",
        out_path.string().c_str());
    return 1;
  }
  const std::string needle_lower = sc::ascii_lower(needle);
  std::vector<sc::RecoverEvent> evs;
  sc::CollectStats cstats;
  const std::string cache_file = a.get("cache");
  const bool via_cache = !cache_file.empty() || a.has("rebuild-cache");
  if (via_cache) {
    std::vector<sc::RawEvent> raws;
    std::string why;
    if (!raw_cache_load_or_build(root, cache_file, a.has("rebuild-cache"), raws, cstats, why)) {
      std::fprintf(stderr, "recover: %s\n", why.c_str());
      return 1;
    }
    for (const auto& r : raws) {
      if (sc::ascii_lower(r.path).find(needle_lower) == std::string::npos)
        continue;
      evs.push_back(recover_event_from_raw(r));
    }
  } else {
    std::string why;
    if (!sc::collect_recover_events(root, needle_lower, evs, why, &cstats)) {
      std::fprintf(stderr, "recover: %s\n", why.c_str());
      return 1;
    }
  }
  // Anchor on the latest FULL read — the file as it stood on disk at that
  // instant (numbered lines exactly 1..totalLines). Everything before it is
  // superseded by observed truth, so a missed or misapplied edit in the
  // discarded history can no longer corrupt the recovery; only the deltas
  // after the anchor are replayed, and any edit they miss stays honestly
  // reported. This mirrors recover_tree's anchoring (sessioncat.hpp) — without
  // it, replaying the whole history stitches overlapping reads and stale edits
  // into duplicate/truncated blocks. A file with no full read keeps the
  // whole-history replay (anchor stays -1).
  // "FULL" means lines exactly 1..totalLines (data.meta.totalLines): a
  // PARTIAL read (offset/limit, or any read whose numbered lines are not the
  // whole file) is NOT the file's truth and must never anchor — doing so used
  // to discard the entire history and recover the file as the partial window.
  std::stable_sort(evs.begin(), evs.end(),
                   [](const sc::RecoverEvent& x, const sc::RecoverEvent& y) {
                     if (x.time != y.time)
                       return x.time < y.time;
                     if (x.seq != y.seq)
                       return x.seq < y.seq;
                     return x.prov < y.prov;
                   });
  long anchor = -1;
  for (std::size_t i = 0; i < evs.size(); ++i) {
    const sc::RecoverEvent& e = evs[i];
    if (e.kind != sc::RecoverKind::Read || e.lines.empty())
      continue;
    if (e.total_lines == 0 || e.lines.size() != e.total_lines)
      continue; // not a full read: totalLines unknown or the lines are a window
    bool contig = true;
    for (const auto& kv : e.lines)
      if (kv.first < 1 || kv.first > e.total_lines) {
        contig = false;
        break;
      }
    if (contig)
      anchor = static_cast<long>(i);
  }
  if (anchor >= 0) {
    std::fprintf(stderr,
                 "recover: anchored on full read #%ld of %zu (t=%lld); %zu earlier "
                 "event(s) superseded by observed disk truth\n",
                 anchor + 1, evs.size(), evs[static_cast<std::size_t>(anchor)].time,
                 static_cast<std::size_t>(anchor));
    evs.erase(evs.begin(), evs.begin() + anchor);
  }
  std::string reconstructed;
  sc::RecoverReport rep;
  const sc::RecoverStatus status = sc::replay_recover(evs, reconstructed, rep);
  // collection honesty rides in the report: failed intents dropped, unconfirmed kept
  rep.dropped_failed = cstats.dropped_failed;
  rep.unconfirmed = cstats.unconfirmed;
  std::vector<Json::Pair> jrep;
  jrep.push_back({"status",
                 Json::make_string(status == sc::RecoverStatus::Ok     ? "ok"
                                   : status == sc::RecoverStatus::Gaps ? "gaps"
                                                                      : "empty")});
  jrep.push_back({"events_write", Json::make_int(static_cast<long long>(rep.events_write))});
  jrep.push_back({"events_edit", Json::make_int(static_cast<long long>(rep.events_edit))});
  jrep.push_back({"events_read", Json::make_int(static_cast<long long>(rep.events_read))});
  jrep.push_back({"edits_applied", Json::make_int(static_cast<long long>(rep.edits_applied))});
  jrep.push_back({"edits_missed", Json::make_int(static_cast<long long>(rep.edits_missed))});
  jrep.push_back({"dropped_failed", Json::make_int(static_cast<long long>(rep.dropped_failed))});
  jrep.push_back({"unconfirmed", Json::make_int(static_cast<long long>(rep.unconfirmed))});
  jrep.push_back({"numbers", Json::make_int(static_cast<long long>(rep.numbers))});
  jrep.push_back({"max_number", Json::make_int(static_cast<long long>(rep.max_number))});
  std::vector<Json> gaps;
  for (std::size_t g : rep.gap_numbers)
    gaps.push_back(Json::make_int(static_cast<long long>(g)));
  jrep.push_back({"gap_numbers", Json::make_array(std::move(gaps))});
  jrep.push_back({"first_time", Json::make_int(rep.first_time)});
  jrep.push_back({"last_time", Json::make_int(rep.last_time)});
  sc::fidelity_json(jrep, rep.fidelity);
  fidelity_stderr("recover", rep.fidelity);
  const bool write_ok =
      (status == sc::RecoverStatus::Ok) || (status == sc::RecoverStatus::Gaps && allow_gaps);
  if (write_ok && !dry_run) {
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
  if (dry_run) {
    jrep.push_back({"dry_run", Json::make_bool(true)});
    if (write_ok)
      jrep.push_back({"sha256", Json::make_string(sc::sha256_hex(reconstructed))});
  }
  if (!write_ok) {
    // Same law as stitch: --report is honored on the refusal, where it matters.
    const std::string rep_path = a.get("report");
    std::string why2;
    if (!write_out(Json::make_object(std::move(jrep)).dump(), rep_path, why2)) {
      std::fprintf(stderr, "recover: %s\n", why2.c_str());
      return 1;
    }
    std::fprintf(stderr, "recover: %s — no file was written%s\n",
                 status == sc::RecoverStatus::Empty
                     ? "no write, edit, or read evidence matches the path"
                     : "gaps or missed edits remain (pass --allow-gaps to write anyway)",
                 rep_path.empty() ? "" : ("; report written to " + rep_path).c_str());
    return 1;
  }
  std::string why2;
  if (!write_out(Json::make_object(std::move(jrep)).dump(), a.get("report"), why2)) {
    std::fprintf(stderr, "recover: %s\n", why2.c_str());
    return 1;
  }
  return 0;
}

// ---------------------------------------------------------------------------
// tree — recover a whole file tree at a point in time (1-command operation)
// ---------------------------------------------------------------------------
int cmd_tree(const Args& a) {
  if (a.positional.empty()) {
    std::fputs("tree: <root> is required\n", stderr);
    return 2;
  }
  if (!a.has("as-of") || a.get("as-of").empty()) {
    std::fputs("tree: --as-of DATE|EPOCHMS is required\n", stderr);
    return 2;
  }
  if (!a.has("out") || a.get("out").empty()) {
    std::fputs("tree: --out DIR is required\n", stderr);
    return 2;
  }
  const fs::path root = a.positional[0];
  long long as_of = 0;
  std::string why;
  if (!sc::parse_as_of(a.get("as-of"), as_of, why)) {
    std::fprintf(stderr, "tree: %s\n", why.c_str());
    return 2;
  }
  std::vector<std::string> roots;
  for (const auto& kv : a.opts)
    if (kv.first == "root" && !kv.second.empty())
      roots.push_back(kv.second);
  if (roots.empty() && a.has("auto-roots")) {
    // derive the project roots from the corpus's own session cwds
    std::vector<std::string> cwds;
    std::string wwhy;
    if (!sc::collect_session_cwds(root, cwds, wwhy)) {
      std::fprintf(stderr, "tree: --auto-roots: %s\n", wwhy.c_str());
      return 1;
    }
    roots = std::move(cwds);
    if (!quiet_mode(a))
      std::fprintf(stderr, "tree: auto-roots derived %zu root(s) from session cwds\n",
                   roots.size());
  }
  if (roots.empty()) {
    std::fputs("tree: --root PROJDIR is required (repeatable), or --auto-roots\n", stderr);
    return 2;
  }
  const std::string staging = a.get("staging");
  const std::string cacheFile = a.get("cache");
  std::vector<sc::TreeEvent> events;
  sc::CollectStats cstats;
  bool loaded = false;
  if (!cacheFile.empty() && !a.has("rebuild-cache")) {
    std::string w2;
    if (sc::read_tree_events_cache(cacheFile, root.string(), events, w2, &cstats))
      loaded = true;
    else
      std::fprintf(stderr, "tree: cache unusable (%s) - rescanning\n", w2.c_str());
  }
  if (!loaded) {
    if (!sc::collect_tree_events(root, roots, events, why, staging, &cstats)) {
      std::fprintf(stderr, "tree: %s\n", why.c_str());
      return 1;
    }
    if (!cacheFile.empty()) {
      std::string w3;
      if (sc::write_tree_events_cache(events, root.string(), cacheFile, w3, &cstats))
        std::fprintf(stderr, "tree: cache written: %s (%zu events)\n", cacheFile.c_str(),
                     events.size());
      else
        std::fprintf(stderr, "tree: cache NOT written (%s) - continuing without\n", w3.c_str());
    }
  } else {
    std::fprintf(stderr, "tree: cache loaded: %s (%zu events)\n", cacheFile.c_str(),
                 events.size());
  }
  sc::TreeReport rep;
  if (!sc::recover_tree(events, a.get("out"), as_of, rep, why, a.has("force"))) {
    std::fprintf(stderr, "tree: %s\n", why.c_str());
    return 1;
  }
  // recover_tree resets its report; the collection honesty stats ride alongside
  rep.dropped_failed = cstats.dropped_failed;
  rep.unconfirmed = cstats.unconfirmed;
  std::vector<Json::Pair> j;
  j.push_back({"as_of", Json::make_int(rep.as_of)});
  j.push_back({"events_collected", Json::make_int(static_cast<long long>(events.size()))});
  j.push_back({"events_after_cutoff", Json::make_int(static_cast<long long>(rep.events_after_cutoff))});
  j.push_back({"files_restored", Json::make_int(static_cast<long long>(rep.files_restored))});
  j.push_back({"files_with_gaps", Json::make_int(static_cast<long long>(rep.files_with_gaps))});
  j.push_back({"total_missed_edits", Json::make_int(static_cast<long long>(rep.total_missed_edits))});
  j.push_back({"files_anchored", Json::make_int(static_cast<long long>(rep.files_anchored))});
  j.push_back({"dropped_failed", Json::make_int(static_cast<long long>(rep.dropped_failed))});
  j.push_back({"unconfirmed", Json::make_int(static_cast<long long>(rep.unconfirmed))});
  std::vector<Json> gf;
  for (const auto& s : rep.gap_files)
    gf.push_back(Json::make_string(s));
  j.push_back({"gap_files", Json::make_array(std::move(gf))});
  std::string why2;
  if (!write_out(Json::make_object(std::move(j)).dump(), a.get("report"), why2)) {
    std::fprintf(stderr, "tree: %s\n", why2.c_str());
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
#ifdef _WIN32
  // The byte-faithfulness law of zstdcat.cpp:61-67, applied to this tool's own
  // stdout. With the default text mode, a `--jsonl` stream piped to a file
  // arrives with \r\n endings on Windows and \n endings on Linux — measured
  // 2026-12-13 — so an index captured here is not byte-reproducible anywhere
  // else. Forensic output is bytes, not display text.
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  const std::string cmd = argv[1];
  if (cmd == "help" || cmd == "-h" || cmd == "--help") {
    usage(stdout);
    return 0;
  }
  if (cmd == "--version" || cmd == "-V" || cmd == "version") {
    std::printf("sessioncat %s\n", fleet::version::version_string().c_str());
    return 0;
  }
  const Args a = parse_args(argc, argv, 2);
  if (cmd == "index")
    return cmd_index(a);
  if (cmd == "search")
    return cmd_search(a);
  if (cmd == "detail")
    return cmd_detail(a);
  if (cmd == "dump")
    return cmd_dump(a);
  if (cmd == "verify")
    return cmd_verify(a);
  if (cmd == "inventory")
    return cmd_inventory(a);
  if (cmd == "extract")
    return cmd_extract(a);
  if (cmd == "stitch")
    return cmd_stitch(a);
  if (cmd == "recover")
    return cmd_recover(a);
  if (cmd == "tree")
    return cmd_tree(a);
  std::fprintf(stderr, "sessioncat: unknown command \"%s\"\n", cmd.c_str());
  usage(stderr);
  return 2;
}
