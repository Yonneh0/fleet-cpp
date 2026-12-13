// src/tests/test_appendbench.cpp — the store hot-path MEASUREMENT (batch B5, unit B5d).
//
// MEASUREMENT ONLY — this TU refactors nothing. It exists because specs/conformance_matrix.md
// §B and the store law note that commit_event re-reads and re-parses the whole daily file on
// every append (src/core/store.cpp:891-914: read_lines, then a JSON parse of EVERY line to
// harvest ids and the tail ts), and lint_store walks the events again (store.cpp:1436-1465,
// and a second read at :1482-1489 for the fold). The live NUC store is empty, so there is no
// production signal; this case manufactures the signal.
//
// It synthesizes N events into ONE daily file through the real append path, times the FIRST
// hundred appends against the LAST hundred (the O(n)-per-append growth made visible), times a
// full lint pass, and prints all of it to stderr. The printed numbers are MEASUREMENTS, not
// pins: no timing is asserted (wall-clock is not a stable product). What IS asserted is the
// structural correctness of the fixture — every commit lands, the daily file holds exactly N
// lines, and the folded store lints clean — so the measurement is taken over a store that is
// actually coherent.
//
// Suite name is `appendbench`. Checked against every existing suite both directions: no
// existing suite contains `appendbench`, and `appendbench` contains no existing suite name.
// The obvious `storebench` was rejected on purpose: it CONTAINS the existing suite `store`,
// so `FILTER=store` would drag these (slow, noisy) cases into every store run. `appendbench`
// is selected only by its own filter. Zero cases is never a pass (src/core/test.cpp:69-71).
//
// Case count: 1 FLEET_CASE block.
#include "core/store.hpp"
#include "core/test.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace fsx = std::filesystem;

namespace fleet::store {
namespace {

// One valid event line, the mk_ev shape (test_memoryctl.cpp:55-73 precedent): id/op/claim_id/
// ts/scope/actor/text/source{kind,ref,quote}. source.quote is present because the quote law
// refuses a summary-only event (test_memoryctl.cpp:75-92).
std::string ev_line(const std::string& id, const std::string& claim_id, const std::string& ts,
                    const std::string& text) {
  std::vector<fleet::Json::Pair> src;
  src.push_back({"kind", fleet::Json::make_string("doc")});
  src.push_back({"ref", fleet::Json::make_string("file:x")});
  src.push_back({"quote", fleet::Json::make_string("a quote that satisfies the quote law")});
  std::vector<fleet::Json::Pair> m;
  m.push_back({"id", fleet::Json::make_string(id)});
  m.push_back({"op", fleet::Json::make_string("note")});
  m.push_back({"claim_id", fleet::Json::make_string(claim_id)});
  m.push_back({"ts", fleet::Json::make_string(ts)});
  m.push_back({"scope", fleet::Json::make_string("fleet")});
  m.push_back({"actor", fleet::Json::make_string("operator")});
  m.push_back({"text", fleet::Json::make_string(text)});
  m.push_back({"source", fleet::Json::make_object(std::move(src))});
  return fleet::Json::make_object(std::move(m)).dump();
}

// A valid ts inside one day (2026-12-02), second < 86400, so daily_file_name maps every
// event to the same events-2026-12-02.jsonl and the append-order bound advances monotonically.
std::string ts_at(int second) {
  const int h = second / 3600;
  const int m = (second / 60) % 60;
  const int s = second % 60;
  char buf[32];
  std::snprintf(buf, sizeof buf, "2026-12-02T%02d:%02d:%02dZ", h, m, s);
  return buf;
}

// A valid event id: "^c-[0-9a-f]{10}$" (store.cpp:273-283), unique per k.
std::string id_at(int k) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "c-%010x", static_cast<unsigned>(k));
  return buf;
}

void write_file(const fsx::path& p, const std::string& bytes) {
  std::error_code mkec;
  fsx::create_directories(p.parent_path(), mkec);
  std::ofstream out(p, std::ios::binary);
  out << bytes;
}

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

} // anonymous namespace

FLEET_CASE(appendbench, measure_append_growth_and_a_full_lint_pass) {
  const int N = 2000; // sized so Tier-1 stays seconds; see the report for the measured cost
  std::error_code ec;
  fsx::path root = fsx::temp_directory_path(ec);
  if (ec)
    root = fsx::path(".");
  const auto seed = Clock::now().time_since_epoch().count();
  root /= "fleet-appendbench-" + std::to_string(seed);

  // The corpus: N unique ids, monotonically increasing ts, one day, one scope.
  std::vector<std::string> lines;
  lines.reserve(N);
  for (int k = 0; k < N; ++k)
    lines.push_back(ev_line(id_at(k), id_at(k + 1000000), ts_at(k), "a measured note"));

  StoreSchema lim;
  std::set<std::string> seen; // the caller's belt; commit harvests the file's own ids anyway
  int committed = 0;
  auto t_all0 = Clock::now();
  auto t_head0 = Clock::now();
  for (int k = 0; k < 100 && k < N; ++k) {
    std::string target;
    if (commit_event(root.string(), lines[static_cast<std::size_t>(k)], lim, seen, target).ok())
      ++committed;
  }
  auto t_head1 = Clock::now();
  for (int k = 100; k < N - 100; ++k) {
    std::string target;
    if (commit_event(root.string(), lines[static_cast<std::size_t>(k)], lim, seen, target).ok())
      ++committed;
  }
  auto t_tail0 = Clock::now();
  for (int k = std::max(0, N - 100); k < N; ++k) {
    std::string target;
    if (commit_event(root.string(), lines[static_cast<std::size_t>(k)], lim, seen, target).ok())
      ++committed;
  }
  auto t_tail1 = Clock::now();
  auto t_all1 = Clock::now();

  const double head_ms = ms_since(t_head0, t_head1);
  const double tail_ms = ms_since(t_tail0, t_tail1);
  const double all_ms = ms_since(t_all0, t_all1);

  // Fold the committed lines into the views side-table so the store is coherent and the
  // lint pass below measures a clean store, not a drift report (the build_tree law,
  // test_memoryctl.cpp:118-134).
  std::vector<FoldFile> folded;
  const Result fc = fold_collect(lines, folded);
  FLEET_CHECK(fc.ok());
  for (const FoldFile& f : folded)
    write_file(root / fsx::path(f.path), f.bytes);

  std::vector<LintViolation> violations;
  auto t_lint0 = Clock::now();
  const Result lint = lint_store(root.string(), lim, violations);
  auto t_lint1 = Clock::now();
  const double lint_ms = ms_since(t_lint0, t_lint1);

  // ---- the measurement, to stderr (not asserted) ----------------------------
  std::fprintf(stderr,
               "[appendbench] N=%d events in one daily file\n"
               "[appendbench] first-100 appends : %8.2f ms  (%7.3f ms/append)\n"
               "[appendbench] last-100  appends : %8.2f ms  (%7.3f ms/append)\n"
               "[appendbench] growth ratio tail/head : %.1fx\n"
               "[appendbench] all %d appends     : %8.2f ms\n"
               "[appendbench] full lint pass     : %8.2f ms  (violations=%zu, ok=%s)\n",
               N, head_ms, head_ms / 100.0, tail_ms, tail_ms / 100.0,
               head_ms > 0.0 ? tail_ms / head_ms : 0.0, N, all_ms, lint_ms, violations.size(),
               lint.ok() ? "true" : "false");

  // ---- the structural pins (the only assertions) ---------------------------
  FLEET_CHECK_EQ(committed, N); // every append landed
  std::vector<std::string> daily;
  const Result rl = read_lines((root / "events" / "events-2026-12-02.jsonl").string(), daily);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(daily.size(), static_cast<std::size_t>(N)); // the file holds exactly N lines
  FLEET_CHECK(lint.ok()); // the folded store is coherent: lint reports nothing
  FLEET_CHECK_EQ(violations.size(), 0u);

  std::error_code rm;
  fsx::remove_all(root, rm);
}

} // namespace fleet::store