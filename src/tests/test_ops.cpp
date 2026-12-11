// N3 ops tests — the honesty surface after the named-ops law retired (2026-12-11).
// Harness: FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (test.hpp:35-58). Conventions from
// the neighbours: load_ok/load_fails shape from test_config.cpp, the unstarted Collector
// pattern from test_collector.cpp:288 (ctor only → no thread, no I/O).
//
// Coverage map:
//   1      config after-state: [[ops]] is now a boot refusal (N3)
//   2      the honesty map: status_for (the full Code map)
//   3-5    ring rows: verb law, concurrent-push uniqueness, cap-wrap survival
//   6-7    the nudge lifecycle: request_tick before start / coalesced while running
// The named-ops machinery itself (allowlist parse law, template substitution, classify,
// request-body law, the /api/op route, its auth-gate pin, the N2 Live-refusal pin, and
// the finish/Outcome shaping that lost its last caller) was deleted WITH its subject in
// N3; every deleted case name is listed in the N3 report for the commit message.
#include <atomic>
#include <cstdint>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/config.hpp"       // load_board — the strict loader; [[ops]] is now refused
#include "core/ops.hpp"          // the module under test: status_for
#include "core/test.hpp"
#include "servers/collector.hpp" // Collector (unstarted pattern) + EventRow

namespace {

using fleet::config::BoardConfig;

// Load `toml` expecting success; returns the parsed board (fails the case otherwise).
BoardConfig load_ok(const std::string& toml) {
  BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(err.empty());
  return cfg;
}

// Load `toml` expecting a BadArgs refusal naming `needle`; a FRESH cfg must stay empty
// (strong guarantee: `out` is untouched on failure — config.hpp:44-46).
void load_fails(const std::string& toml, const std::string& needle) {
  BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::BadArgs);
  FLEET_CHECK(!r.hint.empty()); // honesty: every refusal ships a next step
  FLEET_CHECK(cfg.hosts.empty());
  FLEET_CHECK(err.find(needle) != std::string::npos);
}

// The minimal host table every board config rides on (id "nuc", ssh shape).
const char* kHosts = R"TOML(
[[hosts]]
id = "nuc"
host = "10.255.0.9"
user = "ops"
key = "/k"
)TOML";

// A transport="none" host far from every wired address (no serve, not the memoryd
// endpoint) → its scrape path provably performs NO I/O (collector.cpp:1004-1018), which
// is what lets the started-Collector tests run offline.
BoardConfig io_free_cfg() {
  return load_ok(R"TOML(
[[hosts]]
id = "nuc"
host = "10.9.9.9"
transport = "none"
)TOML");
}

// A monotonic fake clock: the Collector's injected NowFn (test_collector pattern).
uint64_t fake_clock_step() {
  static std::atomic<uint64_t> t{1000};
  return t.fetch_add(1);
}

} // namespace

// ---- 1: the [[ops]] law is GONE — a config that declares it is refused -------
// N3 after-state, pinned red-first on 2026-12-11: before the config law was removed
// this case FAILED at the !r.ok() check, because [[ops]] still parsed. The refusal is
// the loader's EXISTING unknown-key law — loud, never a silent half-load.

FLEET_CASE(ops, config_ops_section_refused) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "fold"
host = "nuc"
command = "/bin/true"
)TOML",
             "unknown key \"ops\"");
}

// ---- 2: the honesty map (status_for — the one Code→HTTP mapping) ------------

FLEET_CASE(ops, status_map_all) {
  using fleet::Code;
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Ok), 200);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::AuthFailed), 401);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::BadArgs), 400);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::CapabilityUnavailable), 403);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::HostUnreachable), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::RemoteError), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::TransportSeveredRisk), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Timeout), 504);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::QueueFull), 503);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::SessionGone), 503);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Internal), 500);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::StoreRejected), 500);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::LintFail), 500);
}

// ---- 3-5: the ring rows (same seq law, same ring — proven, not asserted) ----

FLEET_CASE(ops, ring_row_verb) {
  // Brief case: a row lands with verb op-<name> + host + dur_ms on the collector's
  // OWN ring — caller-supplied seq is overwritten by the ring's law.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  fleet::collector::EventRow e;
  e.seq = 999; // must be ignored: push owns seq
  e.status = "ok";
  e.host = "nuc";
  e.verb = "op-fold";
  e.dur_ms = 42;
  c.push_event(std::move(e));
  const auto rows = c.events_after(0);
  const fleet::collector::EventRow* found = nullptr;
  for (const auto& r : rows) {
    if (r.verb == "op-fold") {
      FLEET_CHECK(found == nullptr); // exactly one
      found = &r;
    }
  }
  FLEET_CHECK(found != nullptr);
  FLEET_CHECK_EQ(found->host, "nuc");
  FLEET_CHECK_EQ(found->dur_ms, 42);
  FLEET_CHECK(found->status == "ok");
  FLEET_CHECK(found->seq != 999); // the ring assigned it (contract A)
}

FLEET_CASE(ops, ring_concurrent_push) {
  // Two events the same instant is the general case of N handler threads.
  // 4×25 push_event from 4 threads: every row present, seq unique, seq strictly
  // increasing in ring order — ring_mu_ + push-owns-seq hold under the race.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  std::vector<std::thread> ts;
  for (int t = 0; t < 4; ++t) {
    ts.emplace_back([&c, t] {
      for (int i = 0; i < 25; ++i) {
        fleet::collector::EventRow e;
        e.status = "ok";
        e.host = "nuc";
        e.verb = "op-t" + std::to_string(t) + "-" + std::to_string(i);
        c.push_event(std::move(e));
      }
    });
  }
  for (auto& th : ts)
    th.join();
  const auto rows = c.events_after(0);
  std::set<uint64_t> seqs;
  uint64_t prev = 0;
  int mine = 0;
  for (const auto& r : rows) {
    if (r.verb.compare(0, 4, "op-t") != 0)
      continue; // op-t<N>-<i> rows only
    ++mine;
    FLEET_CHECK(seqs.insert(r.seq).second); // unique
    if (mine > 1)
      FLEET_CHECK(r.seq > prev); // ring order is seq order
    prev = r.seq;
  }
  FLEET_CHECK_EQ(mine, 100);
}

FLEET_CASE(ops, ring_row_survives_wrap) {
  // Amendment last: op rows survive the 500-cap. Push cap+20 op rows: the ring holds
  // exactly kCap, dropped() publishes the loss, seq stays monotone ACROSS the wrap, and
  // the newest op row — the one the operator just queried — is always on the board.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  const int kFill = static_cast<int>(fleet::collector::kEventCap) + 20;
  for (int i = 0; i < kFill; ++i) {
    fleet::collector::EventRow e;
    e.status = "ok";
    e.verb = "op-fill-" + std::to_string(i);
    c.push_event(std::move(e));
  }
  const auto rows = c.events_after(0);
  FLEET_CHECK_EQ(rows.size(), fleet::collector::kEventCap);
  FLEET_CHECK(c.events_dropped() >= 20u);
  for (std::size_t i = 1; i < rows.size(); ++i) {
    FLEET_CHECK(rows[i].seq > rows[i - 1].seq); // monotone across the boundary
  }
  FLEET_CHECK(rows.back().verb == "op-fill-" + std::to_string(kFill - 1));
}

// ---- 6-7: the nudge lifecycle (request_tick outlived its only door; it is
// collector machinery, and its laws are pinned here as before) ----------------

FLEET_CASE(ops, request_tick_before_start_false) {
  // The startup race — a nudge BEFORE the loop exists answers honestly "not queued"
  // (false) the first time and every time; nothing hangs, nothing is lost pretending
  // to be queued.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  FLEET_CHECK(!c.request_tick());
  FLEET_CHECK(!c.request_tick()); // idempotent refusal, still no hang
  FLEET_CHECK(!c.running());
}

FLEET_CASE(ops, request_tick_running_coalesced) {
  // With the loop running (transport=none host → provably I/O-free tick), two nudges
  // both answer "accepted" and coalesce into the single pending flag: the loop
  // consumes it post-tick, so the worst case is one extra pass, never two queued
  // nudges and never a stuck one. stop() then refuses new nudges.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  FLEET_CHECK(c.start().ok());
  FLEET_CHECK(c.running());
  FLEET_CHECK(c.request_tick());
  FLEET_CHECK(c.request_tick()); // coalesced: same flag, second accept is a no-op nudge
  c.stop();
  FLEET_CHECK(!c.running());
  FLEET_CHECK(!c.request_tick()); // a dying loop's flag died with it (stop clears it)
}
