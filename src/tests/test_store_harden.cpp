// test_store_harden ??? store/queue hardening fixtures (suite token `storeh`; NEW
// TU only: the TEST_SRCS wildcard law, src/tests/*.cpp, joins fleet-test with
// no Makefile edit ??? same law that carried test_memoryd_boundary.cpp; memoryd_
// svc.cpp is already an explicit fleet-test input, so Queue fixtures link with
// no rule either). Base: LIVE HEAD dd2018a.
//
// Every claim below was MEASURED first on the box (probe logs kept in the pack
// under proof/); nothing is pinned from memory. Two tickets, hardening TESTS
// only ??? no product code is touched by this pack:
//
//   T1 fold/lint entry-type validation (measured reality on dd2018a):
//     an event entry whose field TYPE is wrong ??? a required-string field given
//     a number/bool/null (`id`, `op`, `ts`, ???), `source` given a string,
//     `refs` given a string, `confidence` given a string, `supersedes`/optional
//     ts fields given numbers ??? is REFUSED at fold time (Code::StoreRejected,
//     msg names the offending daily file, the reason travels in detail) and
//     LOCATED by lint (LINT_FAIL with a per-line row {file, line, reason} plus
//     a fold-inconsistency row). The rejection is honest for every shape tried.
//     The honest GAP (documented by these cases, product code NOT touched ???
//     verdict READY-WITH-FIXES): for a line that parses as JSON but is NOT an
//     object ("42", "[]") or carries duplicate object keys, the per-line row
//     that lint ships for every other violation class is ABSENT; the reason
//     travels ONLY inside the fold-inconsistency row (input-event index, not
//     file/line), and fold_check's detail leaves the reason position after
//     "events-<name>: " empty. An unparseable line, by contrast, DOES ship the
//     per-line row ("parse error at offset N: ..."). Rejection itself stays
//     honest in all shapes ??? nothing malformed passes fold or lint.
//
//   T2 Queue::load depth-vs-max (measured reality on dd2018a):
//     load() treats max as the CONFIG bound and the file as the disk truth.
//     A pending.jsonl whose depth is AT or OVER max loads OK ??? the whole file
//     is loaded in order, never truncated (the fail-closed law binds unreadable
//     or undecodable lines only). depth()/snapshot() carry the measured count;
//     the next push refuses QUEUE_FULL naming the BOUND (not the depth),
//     "nothing was queued", the file stays untouched; drain rewrites and the
//     bound opens again; a fresh load sees the same depth. max = 0 with an
//     existing file behaves the same degenerate way: load healthy, push refuses
//     "(0 entries)". Pinned verbatim below.
//
// OQ-62 drain/rotate is OUT OF SCOPE (P7) ??? drain appears here only as the
// already-ruled recovery step the Queue header states (its rewrite law is not
// re-exercised beyond what the at/over-max load semantics need).
//
// Counted-cases law honored: fixtures may be built in loops, every assertion is
// explicit at case level (no FLEET_CHECK minted inside a loop); FLEET_CHECK_EQ
// gets named locals only; Code:: values are asserted with FLEET_CHECK (fleet::
// Code has no stream operator). Fixtures own `t_storeh_*` roots, cleaned before
// and after. Fixture strings are trigger-free for the secret-scan law.

#include "servers/memoryd_svc.hpp"

#include "core/private_fs.hpp"
#include "core/store.hpp"
#include "core/test.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <sys/stat.h> // T3/D-10: mode_t + umask (the hostile-umask half, POSIX only)

namespace fsx = std::filesystem;

namespace fleet::storeh {
using namespace fleet::store;
using namespace memd;
namespace {

// ---- fixture helpers (builders/measure only: no assertion inside a loop) ----

bool wfile(const std::string& path, const std::string& body) {
  std::error_code ec;
  fsx::create_directories(fsx::path(path).parent_path(), ec);
  if (ec)
    return false;
  std::ofstream f(path, std::ios::binary);
  if (!f)
    return false;
  f << body;
  f.flush();
  return static_cast<bool>(f);
}

void clear_root(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

const std::string kDayFile = "events-2026-12-02.jsonl";
const std::string kEvFile = "events/" + kDayFile;

// One store per probe line: the single-event daily file, fold --check, then
// lint. Returned bytes are MEASURED, never synthesized.
struct Measured {
  Result fold_res;
  Result lint_res;
  std::vector<LintViolation> rows;
};

Measured measure_store_entry(const std::string& root, const std::string& line) {
  Measured m;
  wfile(root + "/events/" + kDayFile, line + "\n");
  StoreSchema lim; // default caps ??? no size law is exercised here
  std::vector<FoldCheckRow> frows;
  m.fold_res = fold_check(root, lim, frows);
  m.lint_res = lint_store(root, lim, m.rows);
  return m;
}

bool has_exact_row(const std::vector<LintViolation>& vs, const std::string& file,
                   std::uint64_t line, const std::string& why) {
  for (const LintViolation& v : vs) {
    if (v.file == file && v.line_no == line && v.why == why)
      return true;
  }
  return false;
}

bool has_row_with(const std::vector<LintViolation>& vs, const std::string& file, std::uint64_t line,
                  const std::string& needle) {
  for (const LintViolation& v : vs) {
    if (v.file == file && v.line_no == line && v.why.find(needle) != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::size_t count_rows_for(const std::vector<LintViolation>& vs, const std::string& file) {
  std::size_t n = 0;
  for (const LintViolation& v : vs) {
    if (v.file == file)
      ++n;
  }
  return n;
}

// The entry-type probes: base-valid event bytes with exactly ONE field given
// the wrong JSON type. Needles are the exact stable wording the validators
// emit (measured; lint rows carry them verbatim).
std::vector<std::pair<std::string, std::string>> entry_type_probes() {
  std::vector<std::pair<std::string, std::string>> p;
  p.emplace_back(
      R"({"id": 42, "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}})",
      "field id must be a string");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": true, "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}})",
      "field op must be a string");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": 5.5, "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}})",
      "field ts must be a string");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": "str"})",
      "source must be an object");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}, "refs": "notarray"})",
      "refs must be null or an array of strings");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}, "confidence": "0.5"})",
      "confidence must be null or a number in [0,1]");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}, "supersedes": 7})",
      "supersedes must be null or ^c-[0-9a-f]{10}$");
  p.emplace_back(
      R"({"id": "c-0000000000", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}, "valid_from": 7})",
      "invalid optional ts field: valid_from");
  return p;
}

std::string envelope(const std::string& kind) {
  return "{\"kind\": \"" + kind + "\", \"actor\": \"model\", \"ts\": \"2026-12-02T04:00:00Z\"}\n";
}

// ---- T1a: fold refuses every entry-type violation, reason in detail --------

FLEET_CASE(storeh, fold_entry_type_rejections) {
  const std::string root0 = "t_storeh_fold_types";
  clear_root(root0);
  const auto probes = entry_type_probes();
  std::vector<Measured> mm;
  for (std::size_t i = 0; i < probes.size(); ++i) {
    mm.push_back(measure_store_entry(root0 + "/" + std::to_string(i), probes[i].first));
  }
  FLEET_CHECK_EQ(mm.size(), 8u);
  FLEET_CHECK(mm[0].fold_res.message.find("events in store do not validate") != std::string::npos);
  const Measured& m0 = mm[0];
  const Measured& m1 = mm[1];
  const Measured& m2 = mm[2];
  const Measured& m3 = mm[3];
  const Measured& m4 = mm[4];
  const Measured& m5 = mm[5];
  const Measured& m6 = mm[6];
  const Measured& m7 = mm[7];
  FLEET_CHECK(m0.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m1.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m2.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m3.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m4.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m5.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m6.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m7.fold_res.code == fleet::Code::StoreRejected);
  const std::string d0 = m0.fold_res.detail;
  const std::string d1 = m1.fold_res.detail;
  const std::string d2 = m2.fold_res.detail;
  const std::string d3 = m3.fold_res.detail;
  const std::string d4 = m4.fold_res.detail;
  const std::string d5 = m5.fold_res.detail;
  const std::string d6 = m6.fold_res.detail;
  const std::string d7 = m7.fold_res.detail;
  FLEET_CHECK(d0.find(kDayFile) != std::string::npos);
  FLEET_CHECK(d0.find("field id must be a string") != std::string::npos);
  FLEET_CHECK(d1.find("field op must be a string") != std::string::npos);
  FLEET_CHECK(d2.find("field ts must be a string") != std::string::npos);
  FLEET_CHECK(d3.find("source must be an object") != std::string::npos);
  FLEET_CHECK(d4.find("refs must be null or an array of strings") != std::string::npos);
  FLEET_CHECK(d5.find("confidence must be null or a number in [0,1]") != std::string::npos);
  FLEET_CHECK(d6.find("supersedes must be null or ^c-[0-9a-f]{10}$") != std::string::npos);
  FLEET_CHECK(d7.find("invalid optional ts field: valid_from") != std::string::npos);
  clear_root(root0);
}

// ---- T1b: lint LOCATES every entry-type violation (per-line rows) ---------

FLEET_CASE(storeh, lint_entry_type_rows) {
  const std::string root0 = "t_storeh_lint_types";
  clear_root(root0);
  const auto probes = entry_type_probes();
  std::vector<Measured> mm;
  for (std::size_t i = 0; i < probes.size(); ++i) {
    mm.push_back(measure_store_entry(root0 + "/" + std::to_string(i), probes[i].first));
  }
  FLEET_CHECK_EQ(mm.size(), 8u);
  FLEET_CHECK(mm[0].lint_res.code == fleet::Code::LintFail);
  const Measured& m0 = mm[0];
  const Measured& m1 = mm[1];
  const Measured& m2 = mm[2];
  const Measured& m3 = mm[3];
  const Measured& m4 = mm[4];
  const Measured& m5 = mm[5];
  const Measured& m6 = mm[6];
  const Measured& m7 = mm[7];
  FLEET_CHECK(has_exact_row(m0.rows, kEvFile, 1u, "field id must be a string"));
  FLEET_CHECK(has_exact_row(m1.rows, kEvFile, 1u, "field op must be a string"));
  FLEET_CHECK(has_exact_row(m2.rows, kEvFile, 1u, "field ts must be a string"));
  FLEET_CHECK(has_exact_row(m3.rows, kEvFile, 1u, "source must be an object"));
  FLEET_CHECK(has_exact_row(m4.rows, kEvFile, 1u, "refs must be null or an array of strings"));
  FLEET_CHECK(has_exact_row(m5.rows, kEvFile, 1u, "confidence must be null or a number in [0,1]"));
  FLEET_CHECK(has_exact_row(m6.rows, kEvFile, 1u, "supersedes must be null or ^c-[0-9a-f]{10}$"));
  FLEET_CHECK(has_exact_row(m7.rows, kEvFile, 1u, "invalid optional ts field: valid_from"));
  // the fold-inconsistency row carries the SAME reason (fold's own refusal
  // path) ??? the location double-report is honest, both directions exist.
  FLEET_CHECK(has_row_with(m0.rows, "events", 0u, "field id must be a string"));
  clear_root(root0);
}

// ---- T1c: the honest GAP pinned (reality; product code NOT touched) --------
// Non-object lines and duplicate-key lines are STILL refused honestly (fold
// StoreRejected, lint LINT_FAIL) ??? but their location shape differs from
// every other violation class: no per-line row, reason only inside the
// fold-inconsistency row, and fold's detail reason position is empty after
// "events-<name>: ". An unparseable line DOES ship the per-line row. This
// case documents that measured reality; it does not ask the product to change.

FLEET_CASE(storeh, fold_lint_structural_line_reality) {
  const std::string root0 = "t_storeh_struct";
  clear_root(root0);
  const std::string dup_line =
      R"({"id": "c-0000000000", "id": "c-0000000001", "op": "assert", "claim_id": "c-1111111111", "ts": "2026-12-02T04:00:00Z", "scope": "fleet", "actor": "model", "text": "x", "source": {"kind": "web", "ref": "r", "quote": "q"}})";
  std::vector<Measured> mm;
  for (const std::string& line :
       {std::string("42"), std::string("[]"), dup_line, std::string("{")}) {
    mm.push_back(measure_store_entry(root0 + "/" + std::to_string(mm.size()), line));
  }
  FLEET_CHECK_EQ(mm.size(), 4u);
  const Measured& m0 = mm[0]; // "42"
  const Measured& m1 = mm[1]; // "[]"
  const Measured& m2 = mm[2]; // duplicate keys
  const Measured& m3 = mm[3]; // "{" ??? unparseable
  // refusal is honest in all four shapes:
  FLEET_CHECK(m0.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m1.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m2.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m3.fold_res.code == fleet::Code::StoreRejected);
  FLEET_CHECK(m0.lint_res.code == fleet::Code::LintFail);
  FLEET_CHECK(m1.lint_res.code == fleet::Code::LintFail);
  FLEET_CHECK(m2.lint_res.code == fleet::Code::LintFail);
  FLEET_CHECK(m3.lint_res.code == fleet::Code::LintFail);
  // the GAP shape, measured: fold detail = "events-<name>: " with an EMPTY
  // reason for the three structural lines...
  const std::string want_det = kDayFile + ": ";
  const std::string det0 = m0.fold_res.detail;
  const std::string det1 = m1.fold_res.detail;
  const std::string det2 = m2.fold_res.detail;
  FLEET_CHECK_EQ(det0, want_det);
  FLEET_CHECK_EQ(det1, want_det);
  FLEET_CHECK_EQ(det2, want_det);
  // ...and lint ships NO per-line row for them; the reason travels only in the
  // fold-inconsistency row (input-event index, not file/line):
  FLEET_CHECK_EQ(count_rows_for(m0.rows, kEvFile), 0u);
  FLEET_CHECK_EQ(count_rows_for(m1.rows, kEvFile), 0u);
  FLEET_CHECK_EQ(count_rows_for(m2.rows, kEvFile), 0u);
  FLEET_CHECK(has_row_with(m0.rows, "events", 0u, "event is not a JSON object"));
  FLEET_CHECK(has_row_with(m1.rows, "events", 0u, "event is not a JSON object"));
  FLEET_CHECK(has_row_with(m2.rows, "events", 0u, "duplicate object keys in event line"));
  // contrast (measured): the unparseable line DOES ship the per-line row ???
  // this is why the gap above is a location-shape gap, not a missed refusal.
  FLEET_CHECK(has_exact_row(m3.rows, kEvFile, 1u, "parse error at offset 1: expected string key"));
  const std::string det3 = m3.fold_res.detail;
  FLEET_CHECK(det3.find("parse error at offset 1: expected string key") != std::string::npos);
  clear_root(root0);
}

// ---- T2a: load at the bound ??? disk truth, no refusal on load ---------------

FLEET_CASE(storeh, queue_load_at_max_stays_loadable) {
  const std::string root = "t_storeh_qatmax";
  clear_root(root);
  const std::string body = envelope("alpha") + envelope("beta");
  FLEET_CHECK(wfile(root + "/state/pending.jsonl", body));
  Queue q;
  const Result ld = q.load(root + "/state", 2);
  FLEET_CHECK(ld.ok());
  FLEET_CHECK_EQ(q.depth(), 2u);
  FLEET_CHECK_EQ(q.max(), 2u);
  // at the bound the NEXT push is the refusal ??? the bound binds depth, the
  // load never latches or drops.
  const Result p = q.push(QueueEntry{"claim", "", "model", "2026-12-02T04:00:00Z", ""});
  FLEET_CHECK(!p.ok());
  FLEET_CHECK(p.code == fleet::Code::QueueFull);
  const std::string pmsg = p.message;
  FLEET_CHECK(pmsg.find("(2 entries)") != std::string::npos);
  const std::string phint = p.hint;
  FLEET_CHECK(phint.find("nothing was queued") != std::string::npos);
  // the refusal wrote NOTHING: the file still carries exactly the loaded two.
  std::vector<std::string> disk;
  const Result rl = read_lines(root + "/state/pending.jsonl", disk);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(disk.size(), 2u);
  FLEET_CHECK_EQ(q.depth(), 2u);
  // crash-honest: a fresh load sees the same depth.
  Queue q2;
  const Result lr = q2.load(root + "/state", 2);
  FLEET_CHECK(lr.ok());
  FLEET_CHECK_EQ(q2.depth(), 2u);
  clear_root(root);
}

// ---- T2b: load OVER the bound ??? never truncated, order preserved -----------

FLEET_CASE(storeh, queue_load_over_max_never_truncates) {
  const std::string root = "t_storeh_qover";
  clear_root(root);
  const std::string body = envelope("alpha") + envelope("beta") + envelope("gamma");
  FLEET_CHECK(wfile(root + "/state/pending.jsonl", body));
  Queue q;
  const Result ld = q.load(root + "/state", 2);
  FLEET_CHECK(ld.ok());
  FLEET_CHECK_EQ(q.depth(), 3u);
  FLEET_CHECK_EQ(q.max(), 2u);
  // the whole file loaded, in order, nothing dropped or reordered:
  const auto snap = q.snapshot();
  FLEET_CHECK_EQ(snap.size(), 3u);
  const std::string s0 = snap[0].kind;
  const std::string s2 = snap[2].kind;
  FLEET_CHECK_EQ(s0, std::string("alpha"));
  FLEET_CHECK_EQ(s2, std::string("gamma"));
  // over the bound, the next push refuses naming the BOUND (not the depth),
  // and NOTHING is written ??? the file stays at its three lines.
  const Result p = q.push(QueueEntry{"claim", "", "model", "2026-12-02T04:00:00Z", ""});
  FLEET_CHECK(!p.ok());
  FLEET_CHECK(p.code == fleet::Code::QueueFull);
  const std::string pmsg = p.message;
  FLEET_CHECK(pmsg.find("(2 entries)") != std::string::npos);
  const std::string phint = p.hint;
  FLEET_CHECK(phint.find("nothing was queued") != std::string::npos);
  std::vector<std::string> disk;
  const Result rl = read_lines(root + "/state/pending.jsonl", disk);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(disk.size(), 3u);
  FLEET_CHECK_EQ(q.depth(), 3u);
  // recovery is the ruled drain (OQ-62 rotate/drain itself stays P7, out of
  // scope): draining past the bound makes pushes legal again.
  std::vector<QueueEntry> drained;
  const Result d = q.drain_and_rewrite(2, drained);
  FLEET_CHECK(d.ok());
  FLEET_CHECK_EQ(drained.size(), 2u);
  const std::string d0 = drained[0].kind;
  FLEET_CHECK_EQ(d0, std::string("alpha"));
  const std::string ddet = d.detail;
  FLEET_CHECK(ddet.find("drained 2, remaining 1") != std::string::npos);
  FLEET_CHECK_EQ(q.depth(), 1u);
  const Result p2 = q.push(QueueEntry{"claim", "", "model", "2026-12-02T04:00:00Z", ""});
  FLEET_CHECK(p2.ok());
  const std::string p2det = p2.detail;
  FLEET_CHECK(p2det.find("queued (depth 2 of 2)") != std::string::npos);
  FLEET_CHECK_EQ(q.depth(), 2u);
  const Result rl2 = read_lines(root + "/state/pending.jsonl", disk);
  FLEET_CHECK(rl2.ok());
  FLEET_CHECK_EQ(disk.size(), 2u);
  // crash-honest again: a fresh load sees the post-drain-and-push state.
  Queue q2;
  const Result lr = q2.load(root + "/state", 2);
  FLEET_CHECK(lr.ok());
  FLEET_CHECK_EQ(q2.depth(), 2u);
  clear_root(root);
}

// ---- T2c: the degenerate bound with history ??? same load semantics ----------

FLEET_CASE(storeh, queue_load_zero_max_with_history) {
  const std::string root = "t_storeh_qzero";
  clear_root(root);
  FLEET_CHECK(wfile(root + "/state/pending.jsonl", envelope("alpha")));
  Queue q;
  const Result ld = q.load(root + "/state", 0);
  FLEET_CHECK(ld.ok());
  FLEET_CHECK_EQ(q.depth(), 1u);
  FLEET_CHECK_EQ(q.max(), 0u);
  // load never rejects for depth-vs-max ??? even at the degenerate bound the
  // disk truth loads; only the push law refuses.
  const Result p = q.push(QueueEntry{"claim", "", "model", "2026-12-02T04:00:00Z", ""});
  FLEET_CHECK(!p.ok());
  FLEET_CHECK(p.code == fleet::Code::QueueFull);
  const std::string pmsg = p.message;
  FLEET_CHECK(pmsg.find("(0 entries)") != std::string::npos);
  std::vector<std::string> disk;
  const Result rl = read_lines(root + "/state/pending.jsonl", disk);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(disk.size(), 1u);
  clear_root(root);
}

// ---- T3 (D-10 / build3 OQ-8): every path the store CREATES is owner-only -------
//
// build3 OQ-8 measured the live NUC store: memoryd's own files landed group-
// readable (`-rw-rw-r--` = 0664 at the box's standing 0002 umask; the report
// wrote it as "0644") under 0775 directories, while the lane's token files are
// 0600, so claim `text` and `source.quote` were readable by any local user. The
// store's writer is store.cpp::commit_event; this case drives it and states the
// modes it must produce.
//
// The assertions are ABSOLUTE: the exact mode (0700 dir / 0600 file) AND, on top
// of it, (mode & 0077) == 0 — and they hold under ANY umask, because the fix
// states the mode at CREATION (mkdir()/open() take it as an argument) and the
// fchmod belt re-establishes it on the descriptor just opened. Both regimes are
// measured, in this order: first the suite's own INHERITED umask (nothing global
// is touched at that point, so no other case in this binary is affected), then the
// same cycle inside a scoped RAII umask(0) block whose destructor restores the
// previous value on every exit path, including an assertion throw — and every
// stat/assertion runs with that guard already gone. umask 0 is the hostile case:
// the pre-D-10 path (std::ofstream / fsx::create_directories, no mode argument
// anywhere) lands 0666 files under 0777 dirs there, so an unfixed tree fails at
// the widest margin instead of inheriting the box's lucky 0002.
//
// Windows is covered for the half of the law it can express: the file is created,
// appended twice and read back (the append moved onto an O_APPEND descriptor in
// the same change, so the content law — LF-only, append-only, nothing lost — is
// measured on both platforms). The group/world bits do not exist there
// (core/compat/win_posix.hpp:636-639, "Windows has no 0600"); the privacy law on
// NTFS is the DACL check auth.cpp applies to token files, so the mode assertions
// stand only where they mean something. Same guard idiom as test_auth.cpp:153.

namespace {

#if !defined(_WIN32)
// The mode of a path (low 9 bits), or 07777 as a sentinel: a path the store was
// supposed to create must never satisfy "private" by being missing.
unsigned mode9_d10(const fsx::path& p) {
  std::error_code ec;
  const fsx::file_status st = fsx::status(p, ec);
  if (ec || !fsx::exists(st))
    return 07777u;
  return static_cast<unsigned>(st.permissions()) & 0777u;
}

struct ScopedUmaskD10 {
  mode_t saved;
  explicit ScopedUmaskD10(mode_t m) : saved(::umask(m)) {}
  ~ScopedUmaskD10() { ::umask(saved); }
};
#endif

// One valid event per line; ids/claims unique, wording trigger-free for the
// store's own secret-scan law (store.cpp::secret_pattern_find).
std::string d10_event(const std::string& id, const std::string& claim, const std::string& ts) {
  return "{\"id\": \"" + id + "\", \"op\": \"assert\", \"claim_id\": \"" + claim +
         "\", \"ts\": \"" + ts +
         "\", \"scope\": \"fleet\", \"actor\": \"model\", "
         "\"text\": \"mode probe\", \"source\": {\"kind\": \"probe\", "
         "\"ref\": \"mode1-D-10\", \"quote\": \"stat says owner-only\"}}";
}

// One full write cycle, builders only (no assertion in here, so both halves of
// the case measure the identical path): the FIRST commit creates events/ and the
// daily file, the second appends to it, the third opens a second day. The bytes
// are then read back and re-folded — the fold half of the cycle; store.cpp
// creates no views/ itself (regen is the daemon's) and fold_collect is its pure,
// byte-deterministic core, so a green fold is what proves the created bytes are
// the store's own readable truth, not just bytes on a path.
struct D10Cycle {
  Result c1, c2, c3;
  std::string target1, target3;
  std::vector<std::string> day1, day2;
  Result read1, read2, fold_res;
};

D10Cycle run_cycle_d10(const std::string& root) {
  D10Cycle m;
  const StoreSchema lim;
  const std::set<std::string> seen; // the writer's own file scan (C-4) suffices
  std::string target;
  m.c1 = commit_event(root, d10_event("c-0a0a0a0a01", "c-1111111111", "2026-12-02T04:00:00Z"), lim,
                      seen, target);
  m.target1 = target;
  m.c2 = commit_event(root, d10_event("c-0a0a0a0a02", "c-2222222222", "2026-12-02T05:00:00Z"), lim,
                      seen, target);
  m.c3 = commit_event(root, d10_event("c-0a0a0a0a03", "c-3333333333", "2026-12-03T04:00:00Z"), lim,
                      seen, target);
  m.target3 = target;
  m.read1 = read_lines(root + "/events/events-2026-12-02.jsonl", m.day1);
  m.read2 = read_lines(root + "/events/events-2026-12-03.jsonl", m.day2);
  std::vector<std::string> all;
  all.insert(all.end(), m.day1.begin(), m.day1.end());
  all.insert(all.end(), m.day2.begin(), m.day2.end());
  std::vector<FoldFile> folded;
  m.fold_res = fold_collect(all, folded);
  return m;
}

#if !defined(_WIN32)
// The four paths one cycle creates — the store root included, because the writer
// creates the ancestors of events/ itself and therefore owns their modes too.
struct D10Modes {
  unsigned root_mode = 07777u, dir_mode = 07777u;
  unsigned day1_mode = 07777u, day2_mode = 07777u;
};

D10Modes stat_cycle_d10(const std::string& root) {
  D10Modes m;
  const fsx::path root_p(root);
  const fsx::path ev = root_p / "events";
  m.root_mode = mode9_d10(root_p);
  m.dir_mode = mode9_d10(ev);
  m.day1_mode = mode9_d10(ev / "events-2026-12-02.jsonl");
  m.day2_mode = mode9_d10(ev / "events-2026-12-03.jsonl");
  return m;
}
#endif

} // namespace

FLEET_CASE(storeh, created_paths_are_owner_only) {
  const std::string root = fleet::tmp_dir() + "/t_storeh_d10";
  const std::string root_h = fleet::tmp_dir() + "/t_storeh_d10_h0";
  clear_root(root);
  clear_root(root_h);

  // Half 1: the suite's inherited umask (0002 on the NUC — the exact condition
  // build3 OQ-8 was measured under). No global state is touched for this half.
  const D10Cycle native = run_cycle_d10(root);
#if !defined(_WIN32)
  // Half 2: the hostile umask. Creation happens inside the guard; the guard is
  // gone before anything is measured or asserted.
  D10Cycle hostile;
  {
    const ScopedUmaskD10 zero_umask(0);
    hostile = run_cycle_d10(root_h);
  }
#endif

  // Both cycles wrote what an append promises.
  FLEET_CHECK(native.c1.ok());
  const std::string t1 = native.target1;
  FLEET_CHECK_EQ(t1, std::string("events/events-2026-12-02.jsonl"));
  FLEET_CHECK(native.c2.ok());
  FLEET_CHECK(native.c3.ok());
  const std::string t3 = native.target3;
  FLEET_CHECK_EQ(t3, std::string("events/events-2026-12-03.jsonl"));
  FLEET_CHECK(native.read1.ok());
  const std::size_t n1 = native.day1.size();
  FLEET_CHECK_EQ(n1, 2u);
  FLEET_CHECK(native.read2.ok());
  const std::size_t n2 = native.day2.size();
  FLEET_CHECK_EQ(n2, 1u);
  FLEET_CHECK(native.fold_res.ok());

#if !defined(_WIN32)
  FLEET_CHECK(hostile.c1.ok());
  FLEET_CHECK(hostile.c2.ok());
  FLEET_CHECK(hostile.c3.ok());
  FLEET_CHECK(hostile.read1.ok());
  const std::size_t hn1 = hostile.day1.size();
  FLEET_CHECK_EQ(hn1, 2u);
  FLEET_CHECK(hostile.read2.ok());
  const std::size_t hn2 = hostile.day2.size();
  FLEET_CHECK_EQ(hn2, 1u);
  FLEET_CHECK(hostile.fold_res.ok());

  const D10Modes nm = stat_cycle_d10(root);
  const unsigned root_mode = nm.root_mode;
  const unsigned dir_mode = nm.dir_mode;
  const unsigned day1_mode = nm.day1_mode;
  const unsigned day2_mode = nm.day2_mode;
  FLEET_CHECK_EQ(root_mode & 0077u, 0u);
  FLEET_CHECK_EQ(dir_mode & 0077u, 0u);
  FLEET_CHECK_EQ(day1_mode & 0077u, 0u);
  FLEET_CHECK_EQ(day2_mode & 0077u, 0u);
  FLEET_CHECK_EQ(root_mode, 0700u);
  FLEET_CHECK_EQ(dir_mode, 0700u);
  FLEET_CHECK_EQ(day1_mode, 0600u);
  FLEET_CHECK_EQ(day2_mode, 0600u);

  const D10Modes hm = stat_cycle_d10(root_h);
  const unsigned hroot_mode = hm.root_mode;
  const unsigned hdir_mode = hm.dir_mode;
  const unsigned hday1_mode = hm.day1_mode;
  const unsigned hday2_mode = hm.day2_mode;
  FLEET_CHECK_EQ(hroot_mode & 0077u, 0u);
  FLEET_CHECK_EQ(hdir_mode & 0077u, 0u);
  FLEET_CHECK_EQ(hday1_mode & 0077u, 0u);
  FLEET_CHECK_EQ(hday2_mode & 0077u, 0u);
  FLEET_CHECK_EQ(hroot_mode, 0700u);
  FLEET_CHECK_EQ(hdir_mode, 0700u);
  FLEET_CHECK_EQ(hday1_mode, 0600u);
  FLEET_CHECK_EQ(hday2_mode, 0600u);
#endif
  clear_root(root);
  clear_root(root_h);
}

// D-10 pack 2: the seams exported to private_fs.hpp land owner-only under a
// hostile umask exactly as the in-TU seams did, and the daemon-side belt states
// umask 0077 for the life of the process, returning the mask it replaced.
FLEET_CASE(storeh, private_fs_seams_and_umask_belt_under_hostile_umask) {
  const std::string root = fleet::tmp_dir() + "/t_storeh_d10b";
  clear_root(root);
  {
#if defined(_WIN32)
    // The half of the law this platform can express (file header above): the
    // seams create and append, the bytes read back. No mode bits — Windows has
    // no 0600 (win_posix.hpp:636-639) — and no umask to be hostile about.
    const std::string why = fleet::private_fs::create_private_dir(root + "/sub");
    FLEET_CHECK(why.empty());
    const int fd = fleet::private_fs::open_private_append(root + "/sub/day1");
    FLEET_CHECK(fd >= 0);
    if (fd >= 0) {
      FLEET_CHECK(fleet::private_fs::write_all(fd, "x\n", 2));
      FLEET_CHECK_EQ(fleet::private_fs::close_fd(fd), 0);
    }
    struct stat st{};
    FLEET_CHECK_EQ(::stat(root.c_str(), &st), 0);
    FLEET_CHECK_EQ(::stat((root + "/sub").c_str(), &st), 0);
    FLEET_CHECK_EQ(::stat((root + "/sub/day1").c_str(), &st), 0);
    std::ifstream back(root + "/sub/day1");
    std::string got;
    std::getline(back, got);
    FLEET_CHECK_EQ(got, std::string("x"));
#else
    const ScopedUmaskD10 guard(0);
    const std::string why = fleet::private_fs::create_private_dir(root + "/sub");
    FLEET_CHECK(why.empty());
    const int fd = fleet::private_fs::open_private_append(root + "/sub/day1");
    FLEET_CHECK(fd >= 0);
    if (fd >= 0) {
      FLEET_CHECK(fleet::private_fs::write_all(fd, "x\n", 2));
      FLEET_CHECK_EQ(fleet::private_fs::close_fd(fd), 0);
    }
    struct stat st{};
    FLEET_CHECK_EQ(::stat(root.c_str(), &st), 0);
    FLEET_CHECK_EQ(st.st_mode & 0777u, 0700u);
    FLEET_CHECK_EQ(::stat((root + "/sub").c_str(), &st), 0);
    FLEET_CHECK_EQ(st.st_mode & 0777u, 0700u);
    FLEET_CHECK_EQ(stat((root + "/sub/day1").c_str(), &st), 0);
    FLEET_CHECK_EQ(st.st_mode & 0777u, 0600u);
    FLEET_CHECK_EQ(st.st_mode & 0077u, 0u);
#endif
  }
#if defined(_WIN32)
  FLEET_CHECK_EQ(fleet::private_fs::tighten_umask(), 0);
#else
  const mode_t orig = ::umask(0002);
  FLEET_CHECK_EQ(fleet::private_fs::tighten_umask(), 0002);
  FLEET_CHECK_EQ(::umask(0002), 0077u);
  ::umask(orig);
#endif
  clear_root(root);
}

} // namespace
} // namespace fleet::storeh
