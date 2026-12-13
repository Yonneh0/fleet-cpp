// memoryctl.cpp — P2 memory-store CLI over the committed src/core/store.{hpp,cpp}.
//
// Placement law [LEAD-RULED OQ-52 (a)+(c)]: this main()-carrying TU lives at src/servers/
// memoryctl.cpp, is NEVER a fleet-test input (Makefile:14-15 precedent — "control_server.cpp
// owns main(): it is NEVER a fleet-test input"), and links ONLY through the named-TU rule
// into $(BUILD)/memoryctl — binary name EXACTLY memoryctl (PLAN §2 verbatim name wins
// fleet-* symmetry; accepted cost on record in the brief §6 ledger). The wildcard law is
// untouched: nothing here sits in src/core or src/tests.
//
// CLI output law (brief §3 law 7 = PLAN §8 L205 "zero non-JSON stdout" + §7 L201
// "Logging to stderr only"): at most ONE machine-readable JSON document on stdout per
// invocation; the honesty quartet {code,message,detail,hint} mirrors into it (codes are
// the frozen set — no new codes; to_string(Code) emits those names). Anything else —
// hook noise for git — goes to stderr. Zero-getenv law: every knob arrives via argv;
// hook modes use the git-injected cwd (the repo root), never environment reads.
//
// Hook modes [LEAD-RULED OQ-53 (c) fused + OQ-54 (a)]: dispatch on basename(argv[0]).
// pre-commit = the FULL gate over STAGED content: validate every staged events/*.jsonl
// line (validate_event_line; prior-id set = committed tail + staged history — the staged
// blob of an append-only daily file IS committed content + staged lines) AND view drift
// = fold_collect(staged events) vs STAGED views/ bytes. commit-msg = honest NO-OP.
// Whole-worktree checking is REJECTED (OQ-54 (c) — false-positive machine).
//
// Two helper subcommands exist because the executor brief needs them mechanically:
//   schema-dump — E-4: "meta/schema.json ... via memoryctl schema-dump path" (artifact #6,
//             qa A-1); writes schema_dump(default); UNRATIFIED caps note lives in the
//             adjacent ledger row (OQ-57 (c) ruling), not inside the document. Op name
//             EXACTLY "schema-dump" per LEAD-RULING OQ-60 (blessed 5th op; PLAN L46's
//             three ops exceeded by one, ruled by the lead).
//   id-seed — E-6: the 20 demo events use SEEDED ids (next_unique_id_seeded law); the
//             caller must be able to NAME those ids (claim_id references come later),
//             so id_from_seed gets a print path. RULED 2026-12-02 (p2harden ck0, Q3):
//             this is the blessed SIXTH exposed op — PLAN L46's three ops exceeded by
//             two, both by lead ruling (schema-dump = OQ-60, id-seed = this one), and
//             the P1.au ledger records it. Name stays `id-seed` (rename ruled NO).
//
// git calls from inside the binary are data (OQ-54 text: "invoking git diff --cached
// from inside the binary is allowed"); G1 governs our deliverable shape (this IS a
// compiled ELF), not the use of git as a data source.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "core/honesty.hpp"
#include "core/json.hpp"
#include "core/store.hpp"

namespace fsx = std::filesystem;

// M-8 fix-batch: pclose returns the RAW wait status (exit 1 arrives as 256).
// Every caller here only ever compares `!= 0`, which is correct by luck; the
// normalization below makes the value the child's actual exit code, so a
// future `== 1` cannot silently misread. Guard shape (stated for the executor
// because this TU is built blind on NUC gcc-15): the POSIX branch compiles on
// NUC (__unix__ defined by gcc, <sys/wait.h> present) and the else-branch is
// the base behavior verbatim, so a non-POSIX syntax probe still compiles.
#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <sys/wait.h>
#endif

static int exit_status_of(int raw) {
  if (raw < 0)
    return -1; // pclose itself failed
#if defined(WIFEXITED) && defined(WEXITSTATUS)
  if (WIFEXITED(raw))
    return WEXITSTATUS(raw);
#if defined(WIFSIGNALED) && defined(WTERMSIG)
  if (WIFSIGNALED(raw))
    return 128 + WTERMSIG(raw); // shell convention
#endif
  return 1; // abnormal: non-zero, honest
#else
  return raw;
#endif
}

// ---------- small io + string helpers (this TU owns the disk half) ----------

// M-6 fix-batch (completion): the module's read_lines refuses > 16 MiB; the
// CLI's two slurps carry the SAME ceiling. `over` (optional) reports a crossed
// bound so the caller refuses honestly instead of treating "too big" as
// "absent" (which would silently fall back to defaults — the exact dishonesty
// M-7 exists to prevent).
constexpr std::uint64_t kMaxCliFileBytes = 16ull << 20;

static bool read_all(const std::string& path, std::string& out, bool* over = nullptr) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  if (over != nullptr && out.size() > kMaxCliFileBytes) {
    out.clear();
    *over = true;
  }
  return true;
}

static bool write_all(const std::string& path, const std::string& bytes) {
  std::error_code ec;
  fsx::create_directories(fsx::path(path).parent_path(), ec);
  if (ec)
    return false;
  std::ofstream f(path, std::ios::binary);
  if (!f)
    return false;
  f << bytes;
  f.flush();
  return f.good();
}

static std::vector<std::string> split_lines(const std::string& blob) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : blob) {
    if (c == '\n') {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty())
    out.push_back(cur); // unterminated tail line
  return out;
}

static int run_capture(const std::string& cmd, std::string& out) {
#if defined(_WIN32)
  FILE* p = ::_popen(cmd.c_str(), "r");
#else
  FILE* p = ::popen(cmd.c_str(), "r");
#endif
  if (!p)
    return -1;
  int c = 0;
  while ((c = std::fgetc(p)) != EOF)
    out.push_back(static_cast<char>(c));
  // M-8 fix-batch: the child's exit code, not the raw wait status.
#if defined(_WIN32)
  return exit_status_of(::_pclose(p));
#else
  return exit_status_of(::pclose(p));
#endif
}

// Shell-aware quoting for the one shell popen() actually spawns. This was the whole
// reason the native gate refused a perfectly good commit: cmd.exe does NOT strip
// single quotes, so the POSIX pathspec `-- 'views'` reached git as the literal
// pathspec 'views', listed nothing, and the hook concluded "view drift" with
// have_sha256="" while views WERE staged. A quoting bug that produces an empty
// result instead of an error is the worst kind: the gate looks like it found drift.
#if defined(_WIN32)
inline constexpr const char* kDevNull = "nul";
inline bool arg_unsafe(const std::string& s) {
  return s.find('"') != std::string::npos || s.find('%') != std::string::npos;
}
inline std::string qarg(const std::string& s) { return "\"" + s + "\""; }
#else
inline constexpr const char* kDevNull = "/dev/null";
inline bool arg_unsafe(const std::string& s) { return s.find('\'') != std::string::npos; }
inline std::string qarg(const std::string& s) { return "'" + s + "'"; }
#endif

// git ls-files -z --stage entries: "<mode> <sha> <perm>\t<path>", NUL-separated
// (M-2 fix-batch: -z gives RAW paths, NUL-delimited — core.quotePath escaping
// never applies and no quote-interpolation can corrupt any byte in a path).
static bool index_list(const std::string& filter,
                       std::vector<std::pair<std::string, std::string>>& out) {
  std::string raw;
  if (arg_unsafe(filter))
    return false; // never hand a reinterpretable pathspec to the shell
  if (run_capture("git ls-files -z --stage -- " + qarg(filter), raw) != 0)
    return false;
  const auto eat_entry = [&](const std::string& entry) {
    const std::size_t sp1 = entry.find(' ');
    const std::size_t sp2 = entry.find(' ', sp1 + 1);
    const std::size_t tab = entry.find('\t');
    if (sp1 == std::string::npos || sp2 == std::string::npos || tab == std::string::npos)
      return;
    out.push_back({entry.substr(sp1 + 1, sp2 - sp1 - 1), entry.substr(tab + 1)});
  };
  std::string entry;
  for (const char ch : raw) {
    if (ch == '\0') {
      eat_entry(entry);
      entry.clear();
      continue;
    }
    entry.push_back(ch);
  }
  if (!entry.empty())
    eat_entry(entry);
  return true;
}

// blob read obeying the module's file-read bound: M-6 parity with
// kMaxStoreFileBytes = 16ull << 20 (store.cpp) — read_lines refuses > 16 MiB,
// a staged blob gets the same cap. Returns 0 ok, 1 git failure, 2 over bound;
// M-3 fix-batch: BOTH failures FAIL the gate honestly — no silent skip.
constexpr std::uint64_t kMaxBlobBytes = 16ull << 20;

static int blob_of(const std::string& sha, std::string& out) {
  if (arg_unsafe(sha))
    return 1; // a sha we cannot quote safely is a refusal, not a guess
  std::string cmd = "git cat-file -p " + qarg(sha) + " 2>" + kDevNull;
  const int rc = run_capture(cmd, out);
  if (rc != 0)
    return 1;
  if (out.size() > kMaxBlobBytes)
    return 2;
  return 0;
}

static std::string member_find(const fleet::Json& ev, const std::string& key) {
  const fleet::Json* v = ev.find(key);
  if (v && v->is_string())
    return v->as_string();
  return {};
}

// ---------- the one JSON document (honesty quartet + machine extras) ----------

struct DocExtras {
  std::vector<fleet::Json::Pair> members;
};

// M-7 fix-batch: "schema":"defaults" flag — honest disclosure when meta/schema.json
// is absent and module DEFAULTS are in force. Single-shot single-threaded CLI:
// a file-level static is the smallest carrier (flagged mechanical choice).
static std::string g_schema_used; // "" = untouched; "defaults"; or "meta/schema.json"

static int emit_document(const fleet::Result& r, DocExtras&& x) {
  std::vector<fleet::Json::Pair> m;
  m.push_back({"code", fleet::Json::make_string(fleet::to_string(r.code))});
  m.push_back({"message", fleet::Json::make_string(r.message)});
  m.push_back({"detail", fleet::Json::make_string(r.detail)});
  m.push_back({"hint", fleet::Json::make_string(r.hint)});
  if (g_schema_used == "defaults")
    m.push_back({"schema", fleet::Json::make_string("defaults")}); // flag: defaults in force
  for (auto& e : x.members)
    m.push_back(std::move(e));
  std::cout << fleet::Json::make_object(std::move(m)).dump() << "\n";
  return r.ok() ? 0 : 1;
}

// hook failures also log one short line to stderr — "git hook noise is stderr"
// (brief §3 law 7: the ONE JSON document stays on stdout; stderr carries the
// human-visible refusal so proof records' stderr fields are meaningful).
static int emit_hook_failure(const fleet::Result& r, DocExtras&& x, const char* who) {
  if (!r.ok())
    std::cerr << who << ": REJECT " << fleet::to_string(r.code) << " " << r.message << "\n";
  return emit_document(r, std::move(x));
}

// ---------- schema loading (schema_parse for every run; defaults if absent) ----

static bool load_schema(const std::string& root, fleet::store::StoreSchema& lim,
                        fleet::Result& err) {
  const std::string p = (fsx::path(root) / "meta" / "schema.json").string();
  std::string text;
  bool over = false;
  if (!read_all(p, text, &over)) {
    g_schema_used = "defaults"; // M-7: flag carrier — emit_document discloses it
    return true;                // absent: module defaults
  }
  if (over) {
    // M-6 fix-batch: an over-bound schema is NOT "absent" — refusing here is
    // what keeps the defaults flag honest (a silent fall-back would validate
    // against caps nobody wrote down, with no visible reason).
    err = fleet::Result::fail(fleet::Code::StoreRejected,
                              "meta/schema.json exceeds the 16 MiB read bound",
                              "the document is a few hundred bytes; rebuild it with schema-dump");
    return false;
  }
  g_schema_used = "meta/schema.json";
  const fleet::Result r = fleet::store::schema_parse(text, lim);
  if (!r.ok()) {
    err = r;
    return false;
  }
  return true;
}

// ---------- gather staged/committed event ids (prior-id set law) -------------

static std::set<std::string> gather_ids(const std::string& root) {
  std::set<std::string> ids;
  fleet::store::ScanReport rep;
  fleet::store::scan_dir((fsx::path(root) / "events").string(), false, rep);
  for (const std::string& name : rep.files) {
    std::vector<std::string> lines;
    const fleet::Result r =
        fleet::store::read_lines((fsx::path(root) / "events" / name).string(), lines);
    if (!r.ok())
      continue;
    for (const std::string& line : lines) {
      fleet::Json ev;
      if (!fleet::store::parse_event_line(line, ev).ok())
        continue;
      const std::string id = member_find(ev, "id");
      if (!id.empty())
        ids.insert(id);
    }
  }
  return ids;
}

// ---------- CLI: fold / fold --check / lint / commit / schema-dump / id-seed --

static int cmd_fold(const std::string& root) {
  std::vector<std::string> lines;
  fleet::store::ScanReport rep;
  fleet::store::scan_dir((fsx::path(root) / "events").string(), false, rep);
  if (rep.no_directory) {
    // M-11 fix-batch: one condition, one code. The module answers an absent
    // events/ with StoreRejected (fold_check: "no events/ directory in the
    // store"); the CLI must not call the same state Internal.
    const fleet::Result r =
        fleet::Result::fail(fleet::Code::StoreRejected, "no events/ directory under the store root",
                            "run store init first");
    return emit_document(r, {});
  }
  if (!rep.io_error.empty()) {
    fleet::Result r =
        fleet::Result::fail(fleet::Code::StoreRejected, "events/ scan failed",
                            "check filesystem state"); // M-11: module parity (cannot scan events/)
    r.detail = rep.io_error;
    return emit_document(r, {});
  }
  for (const std::string& name : rep.files) {
    std::vector<std::string> file_lines;
    const fleet::Result r =
        fleet::store::read_lines((fsx::path(root) / "events" / name).string(), file_lines);
    if (!r.ok()) {
      fleet::Result d = fleet::Result::fail(fleet::Code::StoreRejected, r.message, r.hint);
      d.detail = name;
      return emit_document(d, {});
    }
    lines.insert(lines.end(), file_lines.begin(), file_lines.end());
  }
  std::vector<fleet::store::FoldFile> files;
  const fleet::Result fc = fleet::store::fold_collect(lines, files);
  if (!fc.ok())
    return emit_document(fc, {});
  // M-1 fix-batch: stale-views prune — files under views/ that this fold did NOT
  // produce are removed from disk; the removal set is reported honestly, "removed":[...]
  // is ALWAYS present (empty when nothing was stale). Module scan_dir gives names
  // RELATIVE to the scanned dir (recursed); fold paths carry the views/ prefix.
  std::set<std::string> want_paths;
  for (const fleet::store::FoldFile& f : files)
    want_paths.insert(f.path);
  std::vector<std::string> removed;
  fleet::store::ScanReport vrep;
  fleet::store::scan_dir((fsx::path(root) / "views").string(), true, vrep);
  for (const std::string& rel : vrep.files) {
    const std::string full = "views/" + rel;
    if (want_paths.count(full) != 0)
      continue;
    std::error_code ec;
    fsx::remove((fsx::path(root) / full).string(), ec);
    if (!ec)
      removed.push_back(full); // report only what was actually removed
  }
  for (const fleet::store::FoldFile& f : files) {
    if (!write_all((fsx::path(root) / f.path).string(), f.bytes)) {
      fleet::Result d =
          fleet::Result::fail(fleet::Code::Internal, "could not write regenerated view file",
                              "check permissions of the store root");
      d.detail = f.path;
      return emit_document(d, {});
    }
  }
  DocExtras x;
  std::vector<fleet::Json> written;
  for (const fleet::store::FoldFile& f : files)
    written.push_back(fleet::Json::make_string(f.path));
  x.members.push_back({"written", fleet::Json::make_array(std::move(written))});
  std::vector<fleet::Json> removed_json;
  for (const std::string& r : removed)
    removed_json.push_back(fleet::Json::make_string(r));
  x.members.push_back({"removed", fleet::Json::make_array(std::move(removed_json))});
  const fleet::Result ok =
      fleet::Result::success(); // "regenerates views/ deterministically" (L92) — done
  return emit_document(ok, std::move(x));
}

static int cmd_fold_check(const std::string& root) {
  fleet::store::StoreSchema lim{};
  fleet::Result serr;
  if (!load_schema(root, lim, serr))
    return emit_document(serr, {});
  std::vector<fleet::store::FoldCheckRow> rows;
  const fleet::Result r = fleet::store::fold_check(root, lim, rows);
  DocExtras x;
  std::vector<fleet::Json> doc_rows;
  for (const fleet::store::FoldCheckRow& row : rows) {
    doc_rows.push_back(
        fleet::Json::make_object({{"path", fleet::Json::make_string(row.path)},
                                  {"want_sha256", fleet::Json::make_string(row.want_sha256)},
                                  {"have_sha256", fleet::Json::make_string(row.have_sha256)}}));
  }
  x.members.push_back({"rows", fleet::Json::make_array(std::move(doc_rows))});
  // "Tags happen only after the check passes" (L93-94): failure exits non-zero —
  // the tag step of any caller chains on this exit code. fold_check's own
  // failure message already names the tag law.
  return emit_document(r, std::move(x));
}

static int cmd_lint(const std::string& root) {
  fleet::store::StoreSchema lim{};
  fleet::Result serr;
  if (!load_schema(root, lim, serr))
    return emit_document(serr, {});
  std::vector<fleet::store::LintViolation> violations;
  const fleet::Result r = fleet::store::lint_store(root, lim, violations);
  DocExtras x;
  std::vector<fleet::Json> rows;
  for (const fleet::store::LintViolation& v : violations) {
    rows.push_back(fleet::Json::make_object({{"file", fleet::Json::make_string(v.file)},
                                             {"line", fleet::Json::make_uint(v.line_no)},
                                             {"why", fleet::Json::make_string(v.why)}}));
  }
  x.members.push_back({"violations", fleet::Json::make_array(std::move(rows))});
  return emit_document(r, std::move(x));
}

static int cmd_commit(const std::string& root, const std::string& raw_line) {
  fleet::store::StoreSchema lim{};
  fleet::Result serr;
  if (!load_schema(root, lim, serr))
    return emit_document(serr, {});
  const std::set<std::string> seen = gather_ids(root);
  fleet::Json ev;
  const fleet::Result p = fleet::store::parse_event_line(raw_line, ev);
  if (!p.ok())
    return emit_document(p, {});
  const fleet::Result v = fleet::store::validate_event(ev, lim, seen, "");
  if (!v.ok())
    return emit_document(v, {});
  // "commit itself appends the caller's bytes VERBATIM — canonical bytes are what the
  // CLI supplies" (store.hpp event-gate block): canonicalize FIRST.
  std::string canonical;
  const fleet::Result c = fleet::store::canonical_event(ev, canonical);
  if (!c.ok())
    return emit_document(c, {});
  std::string target;
  const fleet::Result cm = fleet::store::commit_event(root, canonical, lim, seen, target);
  DocExtras x;
  // M-10 fix-batch (lead ruling 2026-12-02 ck0 Q2): the three write-outcome
  // members are published ONLY on success. On a refusal the honest document
  // says nothing happened — it does not carry `path:""`, `event_id:""`,
  // `line_sha256:""` members that a parser could mistake for real values.
  // (Members absent = no claim made; empty strings = a claim of an empty
  // path/id — the dishonest shape the audit flagged.)
  if (cm.ok()) {
    x.members.push_back({"path", fleet::Json::make_string(target)});
    x.members.push_back({"event_id", fleet::Json::make_string(member_find(ev, "id"))});
    x.members.push_back(
        {"line_sha256", fleet::Json::make_string(fleet::store::sha256_hex(canonical))});
  }
  return emit_document(cm, std::move(x));
}

static int cmd_schema(const std::string& root) {
  const fleet::store::StoreSchema def{}; // kickoff defaults; UNRATIFIED — note lives in
                                         // the adjacent ledger row (OQ-57 (c) ruling)
  const std::string doc = fleet::store::schema_dump(def);
  if (!write_all((fsx::path(root) / "meta" / "schema.json").string(), doc)) {
    const fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, "could not write meta/schema.json",
                            "check the store root permissions");
    return emit_document(r, {});
  }
  DocExtras x;
  x.members.push_back({"written", fleet::Json::make_string("meta/schema.json")});
  x.members.push_back({"schema_sha256", fleet::Json::make_string(fleet::store::sha256_hex(doc))});
  const fleet::Result ok = fleet::Result::success();
  return emit_document(ok, std::move(x));
}

static int cmd_id_seed(const std::string& seed) {
  const std::string id = fleet::store::id_from_seed(seed);
  if (!fleet::store::id_valid(id)) { // cannot happen; honest belt, no silent success
    const fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, "seed derivation produced an invalid id",
                            "report to the store lane");
    return emit_document(r, {});
  }
  DocExtras x;
  x.members.push_back({"id", fleet::Json::make_string(id)});
  const fleet::Result ok = fleet::Result::success();
  return emit_document(ok, std::move(x));
}

// ---------- CLI: init — offline store bootstrap (defect D-1) ----------------

#if defined(__unix__) || defined(__APPLE__)
// D-10 addendum: git's created .git files (objects/refs/logs) AND every file
// init writes inherit the CALLING process's umask — the fleet default leaves
// them world-readable. One guard over the whole init covers everything the
// command creates (.git included): owner-only, restored on scope exit.
// Windows keeps prior behavior (win_posix.hpp law — no umask there).
struct UmaskGuard {
  mode_t old = ::umask(0077);
  ~UmaskGuard() { ::umask(old); }
};
#endif

// The shape init produces is derived from code, not from a live store's
// accident. The root must be a DIRECTORY (memoryd_svc.cpp Service::init
// refuses any other store root). .git must answer the daemon's pinned runner
// `git --git-dir <root>/.git --work-tree <root>` (memoryd_svc.cpp git_run —
// the runner names NO branch anywhere: its ops are `add --` + `commit -m`
// only, so the daemon commits on whatever HEAD points at and the branch is
// git's own init default; the live store landing on 'master' agrees).
// events/ must EXIST: it is fold_check's first gate and its refusal hint IS
// "init the store before fold --check" (store.cpp fold_check) — /status runs
// fold_check on every scrape, so an absent events/ keeps the board red until
// the first write. The views-empty set must be fold's own output over ZERO
// events (views_compare byte-compares; a missing views/context.md is drift),
// written through the same path cmd_fold uses. meta/schema.json is NOT
// seeded: the daemon reads it only "when present" and schema-dump owns that
// document. memoryd stays the only writer of an INITIALIZED store: init
// prepares an EMPTY location, never commits, never repairs, never destroys.
static int cmd_init(const std::string& path) {
#if defined(__unix__) || defined(__APPLE__)
  const UmaskGuard umask_guard; // owner-only for everything init creates
#endif
  if (arg_unsafe(path)) {
    const fleet::Result r = fleet::Result::fail(
        fleet::Code::BadArgs, "the path cannot be carried safely through the shell",
        "the store path contains a character the quoting here cannot escape");
    return emit_document(r, {});
  }
  std::error_code ec;
  const bool exists = fsx::exists(path, ec);
  if (ec) {
    fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, "cannot stat the store path \"" + path + "\"",
                            "check filesystem state");
    r.detail = ec.message();
    return emit_document(r, {});
  }
  if (exists && !fsx::is_directory(path, ec)) {
    const fleet::Result r = fleet::Result::fail(
        fleet::Code::StoreRejected, "store path \"" + path + "\" is not a directory",
        "init only prepares a fresh location; move the file aside by hand");
    return emit_document(r, {});
  }
  if (exists) {
    // Idempotence law: an already-initialized store is refused, never
    // repaired or overwritten — .git is the store's marker.
    if (fsx::exists(fsx::path(path) / ".git", ec)) {
      const fleet::Result r = fleet::Result::fail(
          fleet::Code::StoreRejected, "store at \"" + path + "\" is already initialized",
          "init never repairs or overwrites; memoryd is the only writer of "
          "an initialized store");
      return emit_document(r, {});
    }
    bool nonempty = false;
    for (const auto& e : fsx::directory_iterator(path, ec)) {
      (void)e;
      nonempty = true;
      break; // one entry is enough; the listing is never published (it could
             // carry anything, secrets included — the refusal names the
             // path only)
    }
    if (ec) {
      fleet::Result r =
          fleet::Result::fail(fleet::Code::Internal, "cannot list the store path \"" + path + "\"",
                              "check filesystem state");
      r.detail = ec.message();
      return emit_document(r, {});
    }
    if (nonempty) {
      const fleet::Result r = fleet::Result::fail(
          fleet::Code::StoreRejected, "store path \"" + path + "\" is not empty",
          "init prepares an EMPTY location and never destroys anything — "
          "reconcile a partially-made store by hand");
      return emit_document(r, {});
    }
  }
  // git init creates <path> when it does not exist and initializes inside it
  // when it exists empty; stderr rides the capture (the daemon's git_run
  // merges 2>&1 the same way), so a refusal carries git's words verbatim.
  std::string gitout;
  const int grc = run_capture("git init -- " + qarg(path) + " 2>&1", gitout);
  if (grc != 0) {
    fleet::Result r = fleet::Result::fail(fleet::Code::Internal,
                                          "git init refused (exit " + std::to_string(grc) + ")",
                                          "fix git access on this host; nothing was committed");
    r.detail = gitout;
    return emit_document(r, {});
  }
  if (!fsx::exists(fsx::path(path) / ".git")) { // honest belt: git said ok
    const fleet::Result r = fleet::Result::fail(fleet::Code::Internal,
                                                "git init produced no .git under \"" + path + "\"",
                                                "report to the store lane");
    return emit_document(r, {});
  }
  std::vector<std::string> created;
  created.push_back(".git");
  // events/: fold_check's first gate — an empty store is EMPTY, not broken,
  // but the directory must exist for /status fold_check to clear at boot.
  fsx::create_directories(fsx::path(path) / "events", ec);
  if (ec) {
    fleet::Result r = fleet::Result::fail(fleet::Code::Internal,
                                          "could not create events/ under \"" + path + "\"",
                                          "check permissions of the store root");
    r.detail = ec.message();
    return emit_document(r, {});
  }
  created.push_back("events");
  // The views-empty set: fold over ZERO events, written through the same path
  // cmd_fold uses — byte-identical to what the daemon's first fold expects.
  std::vector<fleet::store::FoldFile> files;
  const fleet::Result fc = fleet::store::fold_collect({}, files);
  if (!fc.ok()) { // cannot happen on empty input; honest belt, never silent
    fleet::Result r = fc;
    r.message = "empty fold refused during init";
    return emit_document(r, {});
  }
  for (const fleet::store::FoldFile& f : files) {
    if (!write_all((fsx::path(path) / f.path).string(), f.bytes)) {
      fleet::Result r =
          fleet::Result::fail(fleet::Code::Internal, "could not write regenerated view file",
                              "check permissions of the store root");
      r.detail = f.path;
      return emit_document(r, {});
    }
    created.push_back(f.path);
  }
  // branch: read the unborn HEAD's symref (git writes "ref: refs/heads/<x>").
  std::string head;
  if (!read_all((fsx::path(path) / ".git" / "HEAD").string(), head)) {
    const fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, "cannot read .git/HEAD under \"" + path + "\"",
                            "inspect the store before use");
    return emit_document(r, {});
  }
  while (!head.empty() && (head.back() == '\n' || head.back() == '\r')) {
    head.pop_back();
  }
  const std::string symref = "ref: refs/heads/";
  std::string branch;
  if (head.rfind(symref, 0) == 0)
    branch = head.substr(symref.size());
  if (branch.empty()) {
    fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, ".git/HEAD does not point at an unborn branch",
                            "report to the store lane");
    r.detail = head;
    return emit_document(r, {});
  }
  DocExtras x;
  x.members.push_back({"did", fleet::Json::make_string("init")});
  x.members.push_back({"path", fleet::Json::make_string(path)});
  x.members.push_back({"branch", fleet::Json::make_string(branch)});
  std::vector<fleet::Json> created_json;
  for (const std::string& c : created) {
    created_json.push_back(fleet::Json::make_string(c));
  }
  x.members.push_back({"created", fleet::Json::make_array(std::move(created_json))});
  const fleet::Result ok = fleet::Result::success();
  return emit_document(ok, std::move(x));
}

// ---------- pre-commit hook: full gate over STAGED content (OQ-54 (a)) -------

static int hook_pre_commit() {
  fleet::store::StoreSchema lim{};
  fleet::Result serr;
  // M-9 fix-batch: the hook no longer ASSUMES its cwd is the repo top. Git
  // documents that cwd for `pre-commit`, but meta/schema.json must be read
  // from one named root whatever the invocation. Ask git; refuse honestly
  // (fail-closed) when it cannot answer. The rest of the gate reads the INDEX
  // (ls-files/cat-file paths are repo-relative), so the toplevel root and the
  // index agree by construction from any subdirectory.
  std::string top;
  const int trc = run_capture("git rev-parse --show-toplevel", top);
  while (!top.empty() && (top.back() == '\n' || top.back() == '\r'))
    top.pop_back();
  if (trc != 0 || top.empty()) {
    const fleet::Result r = fleet::Result::fail(
        fleet::Code::Internal, "cannot resolve the repository root",
        "git rev-parse --show-toplevel failed: run the hook inside the store repo");
    return emit_hook_failure(r, {}, "pre-commit");
  }
  if (!load_schema(top, lim, serr))
    return emit_hook_failure(serr, {}, "pre-commit");

  std::vector<std::pair<std::string, std::string>> idx;
  if (!index_list("events", idx)) {
    const fleet::Result r =
        fleet::Result::fail(fleet::Code::Internal, "git ls-files failed", "run inside a git repo");
    return emit_hook_failure(r, {}, "pre-commit");
  }
  std::set<std::string> seen_ids; // prior-id set = committed tail + staged history
  std::vector<std::string> all_event_lines;
  for (const auto& e : idx) {
    const std::string& path = e.second;
    if (path.rfind("events/", 0) != 0)
      continue;
    const std::string name = path.substr(7); // component directly under events/
    // M-5 fix-batch: daily-name grammar = MODULE layout-law parity. lint hard-
    // refuses non-daily names under events/ (store.cpp :1112-1118); the staged
    // gate now refuses exactly the same set, validating THROUGH the module:
    // rebuild the name from a ts candidate via daily_file_name() — equality IS
    // the grammar. Anything else under events/ (odd name, nested path) = refuse.
    bool daily = false;
    if (name.rfind("events-", 0) == 0 && name.size() >= 23 && name.find('/') == std::string::npos &&
        name.compare(name.size() - 6, 6, ".jsonl") == 0) {
      const std::optional<std::string> want_name =
          fleet::store::daily_file_name(name.substr(7, 10) + "T00:00:00Z");
      daily = want_name.has_value() && *want_name == name;
    }
    if (!daily) {
      fleet::Result d = fleet::Result::fail(
          fleet::Code::StoreRejected, "staged events file name violates the daily-name layout law",
          "only events-YYYY-MM-DD.jsonl directly under events/ (module layout law)");
      d.detail = path;
      return emit_hook_failure(d, {}, "pre-commit");
    }
    std::string raw;
    const int brc = blob_of(e.first, raw);
    if (brc != 0) {
      // M-3 fix-batch: blob read failure FAILS the gate honestly — no silent skip.
      fleet::Result d = fleet::Result::fail(
          fleet::Code::Internal,
          brc == 1 ? "could not read staged blob: git cat-file failed"
                   : "staged blob exceeds the 16 MiB read bound (kMaxStoreFileBytes parity)",
          "the gate refuses honestly (no silent skip)");
      d.detail = path;
      return emit_hook_failure(d, {}, "pre-commit");
    }
    std::string prior_ts; // positional law is per daily file
    for (const std::string& line : split_lines(raw)) {
      const fleet::Result v = fleet::store::validate_event_line(line, lim, seen_ids, prior_ts);
      if (!v.ok()) {
        fleet::Result d = v;
        d.hint = "fix the named line, or record an exception in "
                 "meta/lint_exceptions.jsonl (the only place an exception may live)";
        return emit_hook_failure(d, {}, "pre-commit");
      }
      fleet::Json ev;
      if (fleet::store::parse_event_line(line, ev).ok()) {
        const std::string id = member_find(ev, "id");
        if (!id.empty())
          seen_ids.insert(id);
        const std::string ts = member_find(ev, "ts");
        if (!ts.empty())
          prior_ts = ts;
      }
      all_event_lines.push_back(line);
    }
  }

  // drift = fold_collect(staged events) vs STAGED views/ bytes
  std::vector<fleet::store::FoldFile> files;
  const fleet::Result fc = fleet::store::fold_collect(all_event_lines, files);
  if (!fc.ok())
    return emit_hook_failure(fc, {}, "pre-commit");
  std::vector<std::pair<std::string, std::string>> vidx;
  if (!index_list("views", vidx)) {
    const fleet::Result r = fleet::Result::fail(
        fleet::Code::Internal, "git ls-files (views) failed", "run inside a git repo");
    return emit_hook_failure(r, {}, "pre-commit");
  }
  std::vector<fleet::Json> drift_rows;
  std::set<std::string> expected_paths;
  for (const fleet::store::FoldFile& f : files) {
    expected_paths.insert(f.path);
    std::string have;
    bool found = false;
    int hbrc = 0;
    for (const auto& e : vidx) {
      if (e.second != f.path)
        continue;
      found = true;
      hbrc = blob_of(e.first, have);
      break;
    }
    if (found && hbrc != 0) {
      // M-3 fix-batch: a failed/stale-bound blob read FAILS the gate honestly;
      // it must not masquerade as a byte-compare drift row.
      fleet::Result d = fleet::Result::fail(
          fleet::Code::Internal,
          hbrc == 1 ? "could not read staged views blob: git cat-file failed"
                    : "staged views blob exceeds the 16 MiB read bound (kMaxStoreFileBytes parity)",
          "the gate refuses honestly (no silent skip, no drift disguise)");
      d.detail = f.path;
      return emit_hook_failure(d, {}, "pre-commit");
    }
    if (!found || have != f.bytes) {
      drift_rows.push_back(fleet::Json::make_object(
          {{"path", fleet::Json::make_string(f.path)},
           {"want_sha256", fleet::Json::make_string(fleet::store::sha256_hex(f.bytes))},
           {"have_sha256",
            fleet::Json::make_string(found ? fleet::store::sha256_hex(have) : std::string())}}));
    }
  }
  for (const auto& e : vidx) {
    if (expected_paths.find(e.second) == expected_paths.end()) {
      drift_rows.push_back(
          fleet::Json::make_object({{"path", fleet::Json::make_string(e.second)},
                                    {"want_sha256", fleet::Json::make_string(std::string())},
                                    {"have_sha256", fleet::Json::make_string(std::string())}}));
    }
  }
  if (!drift_rows.empty()) {
    // "view drift" hook class (L95-96); events and views travel in ONE commit
    // (OQ-54 consequence law: the chicken-and-egg IS the commit-shape law).
    fleet::Result d = fleet::Result::fail(
        fleet::Code::StoreRejected, "view drift: staged views/ do not match fold of staged events",
        "stage the fold output with the events — one commit, events+views together");
    DocExtras x;
    x.members.push_back({"drift", fleet::Json::make_array(std::move(drift_rows))});
    return emit_hook_failure(d, std::move(x), "pre-commit");
  }

  const fleet::Result ok = fleet::Result::success();
  return emit_document(ok, {});
}

// ---------- dispatch ----------

int main(int argc, char** argv) {
  std::string me = (argc > 0) ? argv[0] : std::string();
  // basename over either separator, and a trailing .exe is dropped: on Windows git runs
  // the hook from a copy named pre-commit.exe, and the dispatched name is the mode.
  const std::size_t slash = me.find_last_of("/\\");
  if (slash != std::string::npos)
    me = me.substr(slash + 1);
  if (me.size() > 4) {
    std::string tail = me.substr(me.size() - 4);
    for (char& c : tail)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (tail == ".exe")
      me = me.substr(0, me.size() - 4);
  }

  if (me == "commit-msg") {
    // message law pending — installed honest NO-OP (OQ-53/OQ-54 ruling: exit 0,
    // nothing checked; do not fake gate content).
    return 0;
  }
  if (me == "pre-commit")
    return hook_pre_commit();

  if (argc < 2) {
    const fleet::Result r = fleet::Result::fail(
        fleet::Code::BadArgs, "no command given",
        "usage: init <path> | fold [--check] <root> | lint <root> | commit <root> <line> "
        "| schema-dump <root> | id-seed <seed>; hook modes via basename(argv[0]): "
        "pre-commit, commit-msg");
    return emit_document(r, {});
  }
  const std::string cmd = argv[1];
  if (cmd == "init") {
    if (argc != 3) {
      const fleet::Result r =
          fleet::Result::fail(fleet::Code::BadArgs, "init needs exactly <path>", "see usage");
      return emit_document(r, {});
    }
    return cmd_init(argv[2]);
  }
  if (cmd == "fold") {
    const bool check = (argc >= 3 && std::strcmp(argv[2], "--check") == 0);
    if (check) {
      if (argc != 4) {
        const fleet::Result r = fleet::Result::fail(
            fleet::Code::BadArgs, "fold --check needs exactly <root>", "see usage");
        return emit_document(r, {});
      }
      return cmd_fold_check(argv[3]);
    }
    if (argc != 3) {
      const fleet::Result r =
          fleet::Result::fail(fleet::Code::BadArgs, "fold needs exactly <root>", "see usage");
      return emit_document(r, {});
    }
    return cmd_fold(argv[2]);
  }
  if (cmd == "lint") {
    if (argc != 3) {
      const fleet::Result r =
          fleet::Result::fail(fleet::Code::BadArgs, "lint needs exactly <root>", "see usage");
      return emit_document(r, {});
    }
    return cmd_lint(argv[2]);
  }
  if (cmd == "commit") {
    if (argc != 4) {
      const fleet::Result r = fleet::Result::fail(
          fleet::Code::BadArgs, "commit needs exactly <root> <line>", "see usage");
      return emit_document(r, {});
    }
    return cmd_commit(argv[2], argv[3]);
  }
  if (cmd == "schema-dump") {
    if (argc != 3) {
      const fleet::Result r = fleet::Result::fail(fleet::Code::BadArgs,
                                                  "schema-dump needs exactly <root>", "see usage");
      return emit_document(r, {});
    }
    return cmd_schema(argv[2]);
  }
  if (cmd == "id-seed") {
    if (argc != 3) {
      const fleet::Result r =
          fleet::Result::fail(fleet::Code::BadArgs, "id-seed needs exactly <seed>", "see usage");
      return emit_document(r, {});
    }
    return cmd_id_seed(argv[2]);
  }
  const fleet::Result r = fleet::Result::fail(
      fleet::Code::BadArgs, "unknown command",
      "usage: init <path> | fold [--check] <root> | lint <root> | commit <root> <line> "
      "| schema-dump <root> | id-seed <seed>; hook modes via basename(argv[0]): "
      "pre-commit, commit-msg");
  return emit_document(r, {});
}
