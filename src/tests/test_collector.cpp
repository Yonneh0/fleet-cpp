// MODULE 3 tests — the board rules, offline. No sockets, no ssh, no files, no threads
// started. Suite name: "collector" (21 FLEET_CASEs — counted 2026-12-04 with `grep -c
// '^FLEET_CASE'`, and corroborated by run-03's suite-02.log, where this suite answers exactly 21:
// the 10 copied in, the 5 RULING 2 serve-gpu cases, and 6 that landed afterwards with the count
// never restated. Older versions of this header claimed "9" where the base held 10 and "15" where
// it holds 21 — drift noted, method stated, nothing fixed past.)
//
// Harness: FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (core/test.hpp).
// FLEET_CHECK_EQ STREAMS both operands (test.hpp:55-56), so it is used only where an
// operator<< exists (std::string, integrals, size_t). Scoped enums (sshx::State, Code) have
// no stream overload and are compared with plain FLEET_CHECK — same rule test_config.cpp:4-6
// follows.
//
// What is NOT here, honestly: the scrape loop (Collector::tick) performs I/O and
// is exercised by the live drill against the hosts in config/board.toml, not by this file.
// Everything DECISIONAL — the state vocabulary, the policy table, probe/serve parsing,
// synthesis, staleness, the ring, the cursor, the serializer — is here, on embedded fixtures.
//
// Integration note: src/servers/collector.cpp is NOT picked up by the
// current `src/core/*.cpp` wildcard, so the fleet-test rule must add it (NOT
// control_server.cpp, which owns main()).

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/config.hpp" // fleet::config::{BoardConfig,HostCfg,ServeSpec}
#include "core/json.hpp"   // fleet::Json — used to re-parse what we serialize
#include "core/sshx.hpp"   // fleet::sshx::State for the mapping table
#include "core/test.hpp"
#include "servers/collector.hpp"

// Defined in src/servers/collector.cpp, outside the public header: the probe-fail
// event-code composer. Forward-declared here so this suite can pin its bounding law
// (only a well-formed short "exit <digits>" detail may ride the ring) without a
// collector.hpp edit this lane is not scoped to make.
namespace fleet::collector {
std::string probe_fail_code(const fleet::Result& r);
}

namespace {

namespace col = fleet::collector;
using fleet::Json;

// ---- fixtures ------------------------------------------------------------
// Exactly what fleet-probe prints on one Linux box (module 2b): top-level cpu keys, mem,
// disk[] with an unobservable second row, one net row, two gpu rows (nvidia power null,
// amd mostly null), and the three board keys. Written by hand from the probe's emission
// order — if the probe and this fixture ever disagree, THIS test is the thing that must
// change deliberately, not silently.
const char* kProbeLine =
    R"JSON({"up_s":12345,"load_pct":12.5,"clock_mhz":2400,"temp_c":46.3,"power_w":88.25,)JSON"
    R"JSON("mem":{"used_gib":10.5,"total_gib":31.3,"swap_used_gib":0.0},)JSON"
    R"JSON("disk":[{"mnt":"/","used_gib":120.5,"total_gib":937.3,"pct":13},)JSON"
    R"JSON({"mnt":"/data","used_gib":null,"total_gib":1863.0,"pct":null}],)JSON"
    R"JSON("net":[{"if":"enp1s0","rx_mibs":12.25,"tx_mibs":3.5}],)JSON"
    R"JSON("gpu":[{"name":"NVIDIA GeForce RTX 3060","util_pct":37,"mem_used_mib":1024,)JSON"
    R"JSON("mem_total_mib":12288,"temp_c":61,"power_w":null,"fan_pct":45,"source":"nvidia-smi"},)JSON"
    R"JSON({"name":"amdgpu","util_pct":0,"mem_used_mib":null,"mem_total_mib":null,"temp_c":null,)JSON"
    R"JSON("power_w":null,"fan_pct":null,"source":"amd-sysfs"}],)JSON"
    R"JSON("cpu_model":"AMD Ryzen 9 5950X 16-Core Processor","cpu_cores":32,"hostname":"nuc"})JSON";

// A strata /metrics line: engine/live/totals/hardware blocks.
const char* kMetricsLine =
    R"JSON({"engine":{"version":"0.9.3","model":"qwen3.8-flash-next-unsloth-ud-iq4_xs-v31",)JSON"
    R"JSON("context":262144,"vram_free_mib":19844},"live":{"state":"idle"},)JSON"
    R"JSON("totals":{"requests":174},"hardware":{"gpu_util":99,"gpu_temp":71,"gpu_power":312.5},)JSON"
    R"JSON("conversation_cache":{"hits":12}})JSON";

// The REAL X1 /metrics answer, sampled live 2026-12-01 and kept on disk as
// metrics_x1_sample.json at the root of this work tree. The suite opens no files, so the fields
// that matter are copied here verbatim — hardware.gpu_util 94, gpu_temp 66, gpu_power 263.345,
// gpu_mem_used 23715995648 BYTES, gpu_mem_total 25769803776 BYTES, and
// hardware_static.gpu_name "NVIDIA GeForce RTX 3090". The same sample publishes
// hardware_static.gpu_vram_total_mib:null, which is precisely why the BYTE field is the only
// honest source for a total.
const char* kMetricsX1Real =
    R"JSON({"engine":{"model":"qwen3.8-flash-next-unsloth-ud-iq4_xs-v31","context":262144,)JSON"
    R"JSON("vram_free_mib":1300},"live":{"state":"reading"},"totals":{"requests":297},)JSON"
    R"JSON("hardware":{"gpu_util":94,"gpu_temp":66,"gpu_power":263.345,)JSON"
    R"JSON("gpu_mem_used":23715995648,"gpu_mem_total":25769803776},)JSON"
    R"JSON("hardware_static":{"gpu_name":"NVIDIA GeForce RTX 3090","gpu_count":1}})JSON";

// One host's config the way load_board would hand it over (no TOML parsing here: the config
// suite owns that).
fleet::config::BoardConfig two_host_cfg() {
  fleet::config::BoardConfig c;
  fleet::config::HostCfg nuc;
  nuc.id = "nuc";
  nuc.name = "nuc";
  nuc.role = "dev";
  nuc.os = "linux";
  nuc.host = "10.255.0.9";
  nuc.user = "yonneh";
  nuc.key = "/home/yonneh/.ssh/id_ai";
  nuc.transport = "ssh";
  fleet::config::HostCfg x1 = nuc;
  x1.id = "x1";
  x1.name = "x1";
  x1.role = "workstation";
  x1.os = "windows";
  x1.host = "10.255.0.3";
  x1.transport = "none";
  x1.has_serve = true;
  x1.serve.port = 8080;
  x1.serve.url = "http://10.255.0.3:8080";
  c.hosts = {nuc, x1};
  c.meta.interval_s = 2;
  return c;
}

col::HostEntry ready_host(const std::string& id) {
  col::HostEntry h;
  h.id = id;
  h.name = id;
  h.role = "dev";
  h.os = "linux";
  h.state = "ready";
  h.stale = false;
  return h;
}

bool nulls_has(const Json& host, const std::string& path) {
  const Json* n = host.find("nulls");
  if (n == nullptr || !n->is_array())
    return false;
  for (const Json& v : n->as_array()) {
    if (v.is_string() && v.as_string() == path)
      return true;
  }
  return false;
}

// Re-parse the serialized board with the project's STRICT parser. Anything we emit that is
// not strictly valid JSON (a bad escape, a NaN, a trailing comma) fails here rather than in
// the browser console.
Json reparsed(const Json& board) {
  const std::string text = board.dump();
  Json::ParseErr err;
  const auto back = Json::parse(text, &err);
  FLEET_CHECK(back.has_value());
  if (!back.has_value())
    throw fleet::AssertionFail("re-parse failed: " + err.message);
  return *back;
}

const Json& host0(const Json& board) {
  const Json* hosts = board.find("hosts");
  FLEET_CHECK(hosts != nullptr && hosts->is_array());
  FLEET_CHECK(hosts->as_array().size() >= 1u);
  return hosts->as_array()[0];
}

} // namespace

// 1 — assembly: probe line + serve scrape → one merged host entry, and nulls[] carries every
//     null scalar path (gpu power null when absent is the case the web page paints gray).
FLEET_CASE(collector, assemble_probe_and_serve_with_nulls) {
  col::HostEntry h = ready_host("nuc");
  std::string why;
  FLEET_CHECK(col::merge_probe_json(h, kProbeLine, why));
  FLEET_CHECK(why.empty());

  // Probe → cpu/mem/disk/net/gpus/up_s, each from the same tick.
  FLEET_CHECK(h.cpu.model.has_value());
  FLEET_CHECK_EQ(*h.cpu.model, "AMD Ryzen 9 5950X 16-Core Processor");
  FLEET_CHECK(h.cpu.cores.has_value());
  FLEET_CHECK_EQ(*h.cpu.cores, 32ull);
  FLEET_CHECK_EQ(*h.cpu.load_pct, 12.5);
  FLEET_CHECK_EQ(*h.cpu.clock_mhz, 2400);
  FLEET_CHECK_EQ(*h.cpu.temp_c, 46.3);
  FLEET_CHECK_EQ(*h.cpu.power_w, 88.25);
  FLEET_CHECK_EQ(*h.up_s, 12345);
  FLEET_CHECK_EQ(*h.mem.used_gib, 10.5);
  FLEET_CHECK_EQ(h.disk.size(), 2u);
  FLEET_CHECK_EQ(h.disk[0].mnt, "/");
  FLEET_CHECK_EQ(*h.disk[0].pct, 13);
  FLEET_CHECK(!h.disk[1].used_gib.has_value()); // null in = null out, not 0
  FLEET_CHECK(!h.disk[1].pct.has_value());
  FLEET_CHECK_EQ(h.net.size(), 1u);
  FLEET_CHECK_EQ(h.net[0].iface, "enp1s0");
  FLEET_CHECK(!h.net[0].link.has_value()); // the probe observes no link state
  FLEET_CHECK_EQ(h.gpus.size(), 2u);
  FLEET_CHECK_EQ(h.gpus[0].name, "NVIDIA GeForce RTX 3060");
  FLEET_CHECK_EQ(*h.gpus[0].util_pct, 37);
  FLEET_CHECK(!h.gpus[0].power_w.has_value()); // the null the page must show as gray
  FLEET_CHECK_EQ(*h.gpus[1].util_pct, 0);      // 0 is a measurement, not a hole

  // Serve scrape → serves[0]. url/port come from config, never from the body.
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.9:8080";
  const col::ServeRow s = col::serve_row_from_body(sp, true, 200, kMetricsLine);
  FLEET_CHECK(s.ok);
  FLEET_CHECK(!s.fail_detail.has_value());
  FLEET_CHECK_EQ(*s.model, "qwen3.8-flash-next-unsloth-ud-iq4_xs-v31");
  FLEET_CHECK_EQ(*s.live_state, "idle");
  FLEET_CHECK_EQ(*s.requests, 174);
  FLEET_CHECK_EQ(*s.ctx_size, 262144);
  FLEET_CHECK_EQ(*s.vram_free_mib, 19844);
  FLEET_CHECK_EQ(*s.gpu_util_pct, 99);
  FLEET_CHECK_EQ(*s.gpu_temp_c, 71);
  FLEET_CHECK_EQ(*s.gpu_power_w, 312.5);
  FLEET_CHECK(!s.ctx_used.has_value()); // strata publishes no used-ctx figure: honest null
  h.serves.push_back(s);

  col::BoardState b;
  b.interval_s = 2;
  b.hosts = {h};
  b.status = col::board_status(b.hosts);
  // Emitter-side kind, checked on the PRE-parse object: the collector emits cores through
  // u_opt -> Json::make_uint (json.hpp:22), which really is Kind::UInt64.
  {
    const Json pre = col::board_to_json(b, {});
    const Json* pre_cpu = pre.find("hosts")->as_array()[0].find("cpu");
    FLEET_CHECK(pre_cpu != nullptr);
    FLEET_CHECK(pre_cpu->find("cores") != nullptr);
    FLEET_CHECK(pre_cpu->find("cores")->is_uint64());
  }
  const Json board = reparsed(col::board_to_json(b, {})); // strict round-trip

  const Json& hj = host0(board);
  FLEET_CHECK(hj.find("id") != nullptr);
  FLEET_CHECK_EQ(hj.find("id")->as_string(), "nuc");
  FLEET_CHECK_EQ(hj.find("state")->as_string(), "ready");
  FLEET_CHECK(!hj.find("stale")->as_bool());
  FLEET_CHECK(hj.find("memory")->is_null()); // the P3 slot, null by design
  const Json& cpu = *hj.find("cpu");
  FLEET_CHECK(cpu.find("cores") != nullptr);
  // Round-tripped numbers: the strict PARSER stores anything inside int64 range as Int64
  // (json.hpp:12), so asking for the uint64 kind — or calling as_uint64(), which is a bare
  // return (no assert, json.cpp:503) and reads 0 in every build mode — would be testing
  // the parser's normalization, not our emitter. is_number + as_int64 is the honest read.
  FLEET_CHECK(cpu.find("cores")->is_number());
  FLEET_CHECK_EQ(cpu.find("cores")->as_int64(), 32);
  FLEET_CHECK_EQ(cpu.find("model")->as_string(), "AMD Ryzen 9 5950X 16-Core Processor");
  // The count is part of the contract: every null scalar in the body has exactly one path
  // here, so a new nullable field that forgets to register is caught as a count change.
  FLEET_CHECK_EQ(hj.find("nulls")->as_array().size(), 11u);
  // Every null path, spelled the way the page consumes it: "<host_id>.<field.path>".
  FLEET_CHECK(nulls_has(hj, "nuc.age_s")); // never observed → no age to print
  FLEET_CHECK(nulls_has(hj, "nuc.disk[1].used_gib"));
  FLEET_CHECK(nulls_has(hj, "nuc.disk[1].pct"));
  FLEET_CHECK(nulls_has(hj, "nuc.net[0].link"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[0].power_w"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[1].mem_used_mib"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[1].mem_total_mib"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[1].temp_c"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[1].power_w"));
  FLEET_CHECK(nulls_has(hj, "nuc.gpus[1].fan_pct"));
  FLEET_CHECK(nulls_has(hj, "nuc.serves[0].ctx_used"));
  // A value that IS observed must never appear in nulls, and neither may the null SLOT
  // "memory" (an absent subsystem, not an unmeasured scalar).
  FLEET_CHECK(!nulls_has(hj, "nuc.gpus[0].util_pct"));
  FLEET_CHECK(!nulls_has(hj, "nuc.serves[0].requests"));
  FLEET_CHECK(!nulls_has(hj, "nuc.memory"));
}

// 2 — the pinned §6 A0 vocabulary, exhaustively, including what must NEVER be emitted.
FLEET_CASE(collector, state_mapping_pinned_vocabulary) {
  struct Row {
    fleet::sshx::State s;
    const char* want;
  };
  const Row rows[] = {
      {fleet::sshx::State::ready, "ready"},     {fleet::sshx::State::auth_failed, "auth"},
      {fleet::sshx::State::refused, "refused"}, {fleet::sshx::State::filtered, "filtered"},
      {fleet::sshx::State::down, "down"},       {fleet::sshx::State::error, "error"},
  };
  for (const Row& r : rows) {
    FLEET_CHECK_EQ(std::string(col::board_state(r.s)), r.want);
    // The old literals and the unobservable rung must never leak onto the wire.
    FLEET_CHECK(std::string(col::board_state(r.s)) != "auth_failed");
    FLEET_CHECK(std::string(col::board_state(r.s)) != "listening");
  }
  // "listening" is in the pinned legend but NOT producible by sshx v1 (a stalled handshake
  // arrives as error): no rung of any kind may claim it.
  bool saw_down = false, saw_error = false;
  for (const Row& r : rows) {
    if (std::string(col::board_state(r.s)) == "down")
      saw_down = true;
    if (std::string(col::board_state(r.s)) == "error")
      saw_error = true;
  }
  FLEET_CHECK(saw_down && saw_error);
}

// 3 — staleness math on an INJECTED clock, plus the constructor's injection path and the
//     seq seed that comes from it.
FLEET_CASE(collector, staleness_with_injected_clock) {
  uint64_t fake_ms = 1700000000000ull; // a fixed instant; nothing here reads the real clock
  const col::NowFn clock = [&fake_ms]() { return fake_ms; };

  {
    // The Collector takes the clock through the ctor (brief). Not started → no thread, no
    // I/O: only the seeded cache and the start row are observable.
    col::Collector c(two_host_cfg(), clock);
    FLEET_CHECK(!c.running());
    const col::BoardState snap = c.snapshot();
    FLEET_CHECK_EQ(snap.hosts.size(), 2u);
    FLEET_CHECK_EQ(snap.interval_s, 2);
    for (const col::HostEntry& h : snap.hosts) {
      FLEET_CHECK(h.stale);              // never observed → gray (G14)
      FLEET_CHECK(!h.age_s.has_value()); // ...and there is no age to print
      FLEET_CHECK_EQ(h.state, "down");
    }
    FLEET_CHECK_EQ(snap.status, "degraded");
    FLEET_CHECK_EQ(snap.ts, col::format_hms(fake_ms));
    const auto evs = c.events_after(0);
    FLEET_CHECK_EQ(evs.size(), 1u);
    FLEET_CHECK_EQ(evs[0].verb, "start");
    // Addendum 3: the seq counter starts at this boot's epoch SECONDS (from the injected
    // clock, so the assertion is exact rather than "large").
    FLEET_CHECK_EQ(evs[0].seq, fake_ms / 1000ull);
  }

  col::HostEntry h = ready_host("nuc");
  h.have_full = true;
  h.last_full_ms = fake_ms;

  col::apply_staleness(h, fake_ms + 2000ull, 2, false);
  FLEET_CHECK(!h.stale);
  FLEET_CHECK_EQ(*h.age_s, 2ull);

  // Boundary, stated exactly: stale is age STRICTLY greater than 3 * interval_s.
  col::apply_staleness(h, fake_ms + 6000ull, 2, false);
  FLEET_CHECK(!h.stale);
  FLEET_CHECK_EQ(*h.age_s, 6ull);
  col::apply_staleness(h, fake_ms + 6001ull, 2, false);
  FLEET_CHECK(h.stale);
  FLEET_CHECK_EQ(*h.age_s, 6ull);

  // A clock that stepped backwards yields age 0, never an underflowed giant.
  col::apply_staleness(h, fake_ms - 5000ull, 2, false);
  FLEET_CHECK(!h.stale);
  FLEET_CHECK_EQ(*h.age_s, 0ull);

  // Never-updated host: stale with no age (this is the boot state of every card).
  col::HostEntry fresh = ready_host("r9");
  fresh.have_full = false;
  col::apply_staleness(fresh, fake_ms, 2, false);
  FLEET_CHECK(fresh.stale);
  FLEET_CHECK(!fresh.age_s.has_value());

  // board_status is the strict reading: every host ready AND fresh, or degraded.
  col::HostEntry a = ready_host("a");
  a.stale = false;
  a.state = "ready";
  col::HostEntry b = ready_host("b");
  b.stale = false;
  b.state = "auth"; // authenticated-out is NOT an ok board, even if not "down"
  FLEET_CHECK_EQ(std::string(col::board_status({a})), "ok");
  FLEET_CHECK_EQ(std::string(col::board_status({a, b})), "degraded");
  b.state = "ready";
  b.stale = true;
  FLEET_CHECK_EQ(std::string(col::board_status({a, b})), "degraded");
}

// 3b — RULING (2026-12-01): a LADDER-ONLY host (policy forbids exec, so its only full update is
//      the ladder pass every kRetryTicks TICKS) is stale only past
//      max(kStaleTicks × kRetryTicks × interval_s, kLadderFloorS). The measurement behind it:
//      with 8 hosts scraped serially the loop period is 3-5 s of wall time even at
//      interval_s = 2, so a 6 s cap grays healthy, freshly re-proved boxes about half the
//      time. A flag that cries wolf is a flag that gets ignored.
FLEET_CASE(collector, ladder_only_staleness_floor) {
  const uint64_t t0 = 1796180000000ull; // arbitrary fixed epoch ms; no wall clock in this suite
  // At interval_s = 2 the cadence term is 3*3*2 = 18 s, so the 30 s floor is what binds. If the
  // constants ever move, this assertion says which one the boundary below is actually testing.
  FLEET_CHECK_EQ(static_cast<long long>(col::kStaleTicks) * col::kRetryTicks * 2, 18);
  FLEET_CHECK_EQ(static_cast<long long>(col::kLadderFloorS), 30);

  col::HostEntry r9 = ready_host("r9"); // the walled garden: ladder is all it can ever do
  r9.have_full = true;
  r9.last_full_ms = t0;

  col::apply_staleness(r9, t0 + 28000ull, 2, true);
  FLEET_CHECK(!r9.stale);           // 28 s: re-proved recently enough
  FLEET_CHECK_EQ(*r9.age_s, 28ull); // age_s is still the RAW gap — only the reading changed
  col::apply_staleness(r9, t0 + 30000ull, 2, true);
  FLEET_CHECK(!r9.stale); // boundary is strictly greater, same as the probe cap
  FLEET_CHECK_EQ(*r9.age_s, 30ull);
  col::apply_staleness(r9, t0 + 31000ull, 2, true);
  FLEET_CHECK(r9.stale); // 31 s: now the ladder really is overdue
  FLEET_CHECK_EQ(*r9.age_s, 31ull);

  // The contrast that makes the ruling legible: the SAME gap on a probe-driven host is stale,
  // because that host is refreshed every tick and 31 s of silence is 15 missed ticks.
  col::HostEntry nuc = ready_host("nuc");
  nuc.have_full = true;
  nuc.last_full_ms = t0;
  col::apply_staleness(nuc, t0 + 31000ull, 2, false);
  FLEET_CHECK(nuc.stale);
  FLEET_CHECK_EQ(*nuc.age_s, 31ull);

  // Never-updated still wins over any cap: no observation, no age to print, ladder-only or not.
  col::HostEntry cold = ready_host("r9");
  cold.have_full = false;
  col::apply_staleness(cold, t0 + 90000ull, 2, true);
  FLEET_CHECK(cold.stale);
  FLEET_CHECK(!cold.age_s.has_value());
}

// 4 — ring cap, numeric cursor (contract A: seq, never the ts string), including the real
//     after= wiring through fleet::http::parse_query + parse_seq.
FLEET_CASE(collector, ring_cap_and_numeric_cursor) {
  col::EventRing ring(1);
  for (int i = 1; i <= 600; ++i) {
    col::EventRow e;
    e.verb = "probe";
    e.status = "fail";
    e.host = "h" + std::to_string(i % 3);
    e.code = "timeout";
    ring.push(std::move(e));
  }
  FLEET_CHECK_EQ(ring.size(), col::kEventCap);
  FLEET_CHECK_EQ(col::kEventCap, 500u);
  FLEET_CHECK_EQ(ring.dropped(), 100u); // loss is published, not silent
  const auto all = ring.snapshot();
  FLEET_CHECK_EQ(all.size(), 500u);
  FLEET_CHECK_EQ(all.front().seq, 101ull);
  FLEET_CHECK_EQ(all.back().seq, 600ull);
  for (std::size_t i = 1; i < all.size(); ++i)
    FLEET_CHECK(all[i].seq > all[i - 1].seq);

  // STRICTLY greater, no off-by-one: the cursor row itself is never re-sent.
  FLEET_CHECK_EQ(ring.after_seq(599ull).size(), 1u);
  FLEET_CHECK_EQ(ring.after_seq(600ull).size(), 0u);
  FLEET_CHECK_EQ(ring.after_seq(0ull).size(), 500u);
  FLEET_CHECK_EQ(ring.after_seq(100ull).size(), 500u); // 100 is already gone; all remain
  FLEET_CHECK_EQ(ring.after_seq(500ull).size(), 100u);

  // push OWNS seq: a caller-supplied value is overwritten, so nothing can duplicate or skip.
  col::EventRing r2(1000);
  col::EventRow forged;
  forged.seq = 777777;
  forged.ts = "23:59:59";
  r2.push(std::move(forged));
  col::EventRow twin;
  twin.ts = "23:59:59"; // same second, same wall clock — the ts cannot order these two
  r2.push(std::move(twin));
  // HARNESS TRAP, measured the hard way: FLEET_CHECK_EQ binds `const auto& _a = (expr)`
  // (test.hpp:51) and only reads it in the failure branch, so an operand that designates
  // memory INSIDE a temporary — snapshot() returns by value — dangles before it is compared
  // and prints garbage (first sighting: 26083849946 vs 1000). Bind the vector to a local
  // first; every operand below follows that rule.
  const std::vector<col::EventRow> r2rows = r2.snapshot();
  FLEET_CHECK_EQ(r2rows[0].seq, 1000ull);
  const auto both = r2.after_seq(0ull);
  FLEET_CHECK_EQ(both.size(), 2u);
  FLEET_CHECK(both[0].seq < both[1].seq);
  FLEET_CHECK_EQ(both[0].ts, both[1].ts);           // identical stamps...
  FLEET_CHECK_EQ(r2.after_seq(1000ull).size(), 1u); // ...and the cursor still splits them
  r2.clear();                                       // rows gone, seq NEVER reset
  col::EventRow after_clear;
  r2.push(std::move(after_clear));
  const std::vector<col::EventRow> r2after = r2.snapshot();
  FLEET_CHECK_EQ(r2after[0].seq, 1002ull);

  // Wiring (the same calls /api/events makes): the canonical http query parser plus our
  // seq policy. parse_query percent-decodes keys AND values and keeps wire order; the first
  // after= wins; a value parse_seq rejects is REFUSED (the route answers 400).
  const col::CursorDecision plain = col::events_cursor("after=101&x=2");
  FLEET_CHECK(plain.present && !plain.refused);
  FLEET_CHECK_EQ(plain.cursor, 101ull);
  const col::CursorDecision none = col::events_cursor("");
  FLEET_CHECK(!none.present && !none.refused && none.cursor == 0);
  const col::CursorDecision empty = col::events_cursor("host=nuc&after=");
  FLEET_CHECK(empty.present && !empty.refused && empty.cursor == 0); // whole ring
  const col::CursorDecision junk = col::events_cursor("after=12abc");
  FLEET_CHECK(junk.present && junk.refused && junk.cursor == 0);
  const col::CursorDecision signed_ = col::events_cursor("after=+5"); // "+" stays "+"
  FLEET_CHECK(signed_.refused);
  const col::CursorDecision pct = col::events_cursor("after=%31%32%33"); // → "123"
  FLEET_CHECK(!pct.refused);
  FLEET_CHECK_EQ(pct.cursor, 123ull);
  const col::CursorDecision space = col::events_cursor("after=%20"); // decoded " " → refuse
  FLEET_CHECK(space.refused);
  const col::CursorDecision dup = col::events_cursor("after=7&after=9"); // first wins
  FLEET_CHECK(!dup.refused && dup.cursor == 7ull);
  const col::CursorDecision noval = col::events_cursor("after"); // key with no '='
  FLEET_CHECK(!noval.refused && noval.cursor == 0);
  // parse_seq itself: digits only, and an overflow is refused rather than wrapped.
  uint64_t v = 0;
  FLEET_CHECK(col::parse_seq("0", v) && v == 0);
  FLEET_CHECK(!col::parse_seq("", v));
  FLEET_CHECK(!col::parse_seq(" 12", v));
  FLEET_CHECK(!col::parse_seq("12 ", v));
  FLEET_CHECK(!col::parse_seq("-1", v));
  FLEET_CHECK(!col::parse_seq("1.5", v));
  FLEET_CHECK(!col::parse_seq("18446744073709551616", v)); // 2^64: refused, not wrapped
}

// The refusal for a broken after= carries the house quartet, not a bare error
// key: one refusal voice across the board (defect D-9). The body lives beside
// the cursor policy so the route and this suite read the same bytes.
FLEET_CASE(collector, the_events_after_refusal_speaks_the_house_quartet) {
  const fleet::Json body = col::events_after_refusal_json();
  FLEET_CHECK(body.is_object());
  const fleet::Json* code = body.find("code");
  const fleet::Json* message = body.find("message");
  const fleet::Json* detail = body.find("detail");
  const fleet::Json* hint = body.find("hint");
  FLEET_CHECK(code != nullptr && code->is_string());
  FLEET_CHECK(message != nullptr && message->is_string());
  FLEET_CHECK(detail != nullptr && detail->is_string());
  FLEET_CHECK(hint != nullptr && hint->is_string());
  if (code != nullptr && code->is_string())
    FLEET_CHECK(code->as_string() == fleet::to_string(fleet::Code::BadArgs));
  if (hint != nullptr && hint->is_string())
    FLEET_CHECK(!hint->as_string().empty());
  FLEET_CHECK(body.find("error") == nullptr);
}

// D-11(c): a future after= must not echo back as the door's cursor. The echoed
// cursor is clamped to the last seq that exists, so a poller never believes it
// consumed rows that do not exist. The clamp is pure; the route applies it.
FLEET_CASE(collector, the_events_cursor_clamps_to_the_head_not_the_ask) {
  uint64_t fake_ms = 1700000000000ull;
  const col::NowFn clock = [&fake_ms]() { return fake_ms; };
  col::Collector c(two_host_cfg(), clock);
  const std::vector<col::EventRow> evs = c.events_after(0);
  FLEET_CHECK_EQ(evs.size(), 1u);
  const uint64_t head = evs[0].seq;
  FLEET_CHECK_EQ(c.events_head_last(), head);
  FLEET_CHECK_EQ(col::clamp_cursor_to_head(head, head), head);
  FLEET_CHECK_EQ(col::clamp_cursor_to_head(head + 100, head), head);
  FLEET_CHECK_EQ(col::clamp_cursor_to_head(head - 1, head), head - 1);
}

// 5 — the X1 synthesis rule: serve-measured GPU figures become a gpus[] row ONLY for
//     transport=="none" hosts.
FLEET_CASE(collector, serve_gpu_synthesis_only_for_transport_none) {
  col::ServeRow measured;
  measured.port = 8080;
  measured.url = "http://10.255.0.3:8080";
  measured.ok = true;
  measured.gpu_util_pct = 55;
  measured.gpu_temp_c = 70;
  measured.gpu_power_w = 120.5;

  // transport="none" (X1 shape): the board shows a GPU without an agent on the box.
  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.state = "down";
  x1.serves.push_back(measured);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  FLEET_CHECK_EQ(x1.gpus[0].name, "serve-gpu"); // no published name → the fallback still stands
  FLEET_CHECK_EQ(*x1.gpus[0].util_pct, 55);
  FLEET_CHECK_EQ(*x1.gpus[0].temp_c, 70);
  FLEET_CHECK_EQ(*x1.gpus[0].power_w, 120.5);
  // DISCLOSED FLIP SITE (RULING 2). The comment here used to read "vram_free_mib is FREE
  // memory: it cannot honestly answer mem_used_mib / mem_total_mib, so those stay null" — an
  // absolute that is no longer the rule: strata publishes hardware.gpu_mem_used / gpu_mem_total
  // and the synthetic row now carries them (cases 10, 12, 13). The two checks below are left
  // EXACTLY as they were and still pass, because this hand-built ServeRow publishes no byte
  // fields at all: null here means "this serve did not say", which is what case 12 pins.
  FLEET_CHECK(!x1.gpus[0].mem_used_mib.has_value());
  FLEET_CHECK(!x1.gpus[0].mem_total_mib.has_value());
  FLEET_CHECK(!x1.gpus[0].fan_pct.has_value());
  // THE LIVE BUG, now pinned: a second tick with DIFFERENT numbers must REFRESH the row.
  // The first implementation returned early whenever a serve-gpu row existed, so the card
  // froze at the first scrape (seen on the NUC: serve-gpu 31 % / 64 C next to serves[0]
  // 99 % / 66 C in the same document). One row, moving with the serve.
  measured.gpu_util_pct = 91;
  measured.gpu_temp_c = 63;
  measured.gpu_power_w = 251.25;
  x1.serves[0] = measured;
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  FLEET_CHECK_EQ(*x1.gpus[0].util_pct, 91);
  FLEET_CHECK_EQ(*x1.gpus[0].temp_c, 63);
  FLEET_CHECK_EQ(*x1.gpus[0].power_w, 251.25);
  // And when this tick's serve stops measuring, the derived row goes away with it: a figure
  // copied from an observation may not outlive that observation (same law as D-8).
  x1.serves[0].ok = false;
  x1.serves[0].gpu_util_pct.reset();
  x1.serves[0].gpu_temp_c.reset();
  x1.serves[0].gpu_power_w.reset();
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 0u);
  // ...and comes back when the serve is good again.
  x1.serves[0] = measured;
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  FLEET_CHECK_EQ(*x1.gpus[0].util_pct, 91);

  // ssh-capable host: it reports its own gpus[]; synthesizing would double-count.
  col::HostEntry nuc = ready_host("nuc");
  nuc.serves.push_back(measured);
  col::synthesize_serve_gpu(nuc);
  FLEET_CHECK_EQ(nuc.gpus.size(), 0u);

  // A failed scrape measures nothing → no row.
  col::HostEntry down = ready_host("x1");
  down.sshless = true;
  col::ServeRow failed = measured;
  failed.ok = false;
  failed.gpu_util_pct.reset();
  failed.gpu_temp_c.reset();
  failed.gpu_power_w.reset();
  down.serves.push_back(failed);
  col::synthesize_serve_gpu(down);
  FLEET_CHECK_EQ(down.gpus.size(), 0u);

  // An ok scrape that measured no GPU figure → still no row (nulls are not a zero).
  col::HostEntry nogpu = ready_host("x1");
  nogpu.sshless = true;
  col::ServeRow quiet = measured;
  quiet.gpu_util_pct.reset();
  quiet.gpu_temp_c.reset();
  quiet.gpu_power_w.reset();
  nogpu.serves.push_back(quiet);
  col::synthesize_serve_gpu(nogpu);
  FLEET_CHECK_EQ(nogpu.gpus.size(), 0u);
}

// 6 — strata garbage: ok:false + nulls + a reason, never a crash and never a fake number.
FLEET_CASE(collector, strata_garbage_yields_nulls_not_crash) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.4:8080";

  const col::ServeRow not_json = col::serve_row_from_body(sp, true, 200, "strata said hello");
  FLEET_CHECK(!not_json.ok);
  FLEET_CHECK(not_json.fail_detail.has_value());
  FLEET_CHECK(!not_json.model.has_value());
  FLEET_CHECK(!not_json.requests.has_value());
  FLEET_CHECK(!not_json.gpu_power_w.has_value());
  // Config facts survive a garbage body — port/url are not read from the wire.
  FLEET_CHECK_EQ(not_json.port, 8080);
  FLEET_CHECK_EQ(not_json.url, "http://10.255.0.4:8080");

  const col::ServeRow array_root = col::serve_row_from_body(sp, true, 200, "[1,2,3]");
  FLEET_CHECK(!array_root.ok);

  const col::ServeRow wrong_parent =
      col::serve_row_from_body(sp, true, 200, R"JSON({"engine":42,"live":{"state":"idle"}})JSON");
  FLEET_CHECK(!wrong_parent.ok);
  FLEET_CHECK(wrong_parent.fail_detail->find("engine") != std::string::npos);

  const col::ServeRow wrong_leaf =
      col::serve_row_from_body(sp, true, 200, R"JSON({"totals":{"requests":"many"}})JSON");
  FLEET_CHECK(!wrong_leaf.ok);

  const col::ServeRow nan = col::serve_row_from_body(sp, true, 200, "{}");
  FLEET_CHECK(nan.ok); // the endpoint ANSWERED; the figures simply do not exist
  FLEET_CHECK(!nan.gpu_util_pct.has_value());
  FLEET_CHECK(!nan.fail_detail.has_value());

  const col::ServeRow transport_dead = col::serve_row_from_body(sp, false, 0, "");
  FLEET_CHECK(!transport_dead.ok);
  FLEET_CHECK(transport_dead.fail_detail.has_value());

  const col::ServeRow http_503 = col::serve_row_from_body(sp, true, 503, kMetricsLine);
  FLEET_CHECK(!http_503.ok); // a completed 503 is still "not answering /metrics"
  FLEET_CHECK(http_503.fail_detail->find("503") != std::string::npos);
  FLEET_CHECK(!http_503.requests.has_value());
}

// 6b — D-7 CLOSED AS A CONFIG ARTIFACT, and this case is why the parser is innocent.
//
// Captured live 2026-12-05 from the endpoint config/nuc-board.toml used to declare as a serve
// (10.255.0.4:8080/metrics, the ONE sanctioned UM780 touch: a single GET to the serve's own
// endpoint, the same class collector.cpp:1380 makes). The board said `bad_json` every ~20 s and
// filled 161 of 301 ring rows with it. The answer was HTTP 200, Server: llama.cpp,
// Content-Type: text/plain; version=0.0.4, 2959 B, sha256 882eed6fd3d9225c…, all 16 series
// `llamacpp:*`. Below is that body verbatim (excerpted, not rewritten): the leading HELP/TYPE
// comment pairs are the whole first half, and the two labelled counters are its tail — kept
// because `{position="0"}` is the shape most likely to tempt a "looks like JSON" heuristic.
// Counters only; no credential can live in this shape, and none was present.
const char* kMetricsPrometheusLlamaCpp = R"PROM(
# HELP llamacpp:prompt_tokens_total Number of prompt tokens processed, excluding cached tokens
# TYPE llamacpp:prompt_tokens_total counter
llamacpp:prompt_tokens_total 4.21347e+06
# HELP llamacpp:prompt_tokens_cached_total Number of prompt tokens reused from the cache
# TYPE llamacpp:prompt_tokens_cached_total counter
llamacpp:prompt_tokens_cached_total 9.02772e+07
# HELP llamacpp:tokens_predicted_total Number of generation tokens processed
# TYPE llamacpp:tokens_predicted_total counter
llamacpp:tokens_predicted_total 2.3166e+06
llamacpp:spec_decode_num_accepted_tokens_per_pos_total{position="0"} 860863
llamacpp:spec_decode_num_accepted_tokens_per_pos_total{position="1"} 428926
)PROM";

FLEET_CASE(collector, llama_cpp_prometheus_feed_is_not_a_fleet_serve) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.4:8080";

  // A completed 200 whose body is Prometheus text: refused, not tolerated. This refusal is the
  // contract — a serve row is live/perf parity or it is absent (G15 honest absence), and this
  // feed publishes NONE of the eight gate fields (engine.model, live.state,
  // totals.requests, engine.context, engine.vram_free_mib, hardware.gpu_util, hardware.gpu_temp,
  // hardware.gpu_power), so there is nothing to parse INTO them. Tolerating it would mean
  // inventing a model name and a GPU temperature.
  const col::ServeRow prom = col::serve_row_from_body(sp, true, 200, kMetricsPrometheusLlamaCpp);
  FLEET_CHECK(!prom.ok);
  FLEET_CHECK(prom.fail_detail.has_value());
  if (prom.fail_detail) {
    // The refusal is the JSON gate's own words (collector.cpp:785), i.e. "the answer is
    // not the metrics JSON", not a transport complaint.
    FLEET_CHECK(prom.fail_detail->find("metrics JSON invalid") != std::string::npos);
  }
  // Every figure stays an honest null — no zero, no derivation, no fake card.
  FLEET_CHECK(!prom.model.has_value());
  FLEET_CHECK(!prom.live_state.has_value());
  FLEET_CHECK(!prom.requests.has_value());
  FLEET_CHECK(!prom.ctx_size.has_value());
  FLEET_CHECK(!prom.vram_free_mib.has_value());
  FLEET_CHECK(!prom.gpu_util_pct.has_value());
  FLEET_CHECK(!prom.gpu_temp_c.has_value());
  FLEET_CHECK(!prom.gpu_power_w.has_value());
  FLEET_CHECK(prom.recent.empty());
  // Config facts survive the garbage, as always: port/url are never read back from the wire.
  FLEET_CHECK_EQ(prom.port, 8080);
  FLEET_CHECK_EQ(prom.url, "http://10.255.0.4:8080");

  // THE CONTRAST THAT CLOSES IT: the same gate, the same port, the same path — a serve
  // that DOES speak fleet JSON passes. So the gate is satisfiable and the strict parse is
  // not the defect; the config entry naming a stock llama.cpp port as a fleet serve was.
  const col::ServeRow fleet_serve = col::serve_row_from_body(sp, true, 200, kMetricsLine);
  FLEET_CHECK(fleet_serve.ok);
  FLEET_CHECK_EQ(fleet_serve.url, "http://10.255.0.4:8080");
}

// 7 — the POLICY TABLE: who may never be exec'd, and that the refusal names the rule.
FLEET_CASE(collector, exec_policy_table) {
  fleet::config::HostCfg r9;
  r9.id = "r9";
  r9.os = "linux";
  r9.transport = "ssh";
  std::string why;
  FLEET_CHECK(col::exec_forbidden(r9, why));
  // The whole sentence, not a substring. This pin used to check find("serves.md") under a
  // comment reading "the refusal cites its source" — and the file it named had left the tree, so
  // the pin was proving the refusal pointed at a dead path. Exact equality is what makes that
  // comment true now: the refusal cites RULES.md ## machine, which the operator can open, and any
  // future edit to this sentence has to be a decision.
  FLEET_CHECK_EQ(why,
                 "host \"r9\" is the fleet's walled garden: read-only by default, no exec without "
                 "an explicit operator instruction for that task (RULES.md ## machine)");

  fleet::config::HostCfg msi = r9;
  msi.id = "msi";
  msi.os = "windows";
  FLEET_CHECK(col::exec_forbidden(msi, why));
  FLEET_CHECK_EQ(
      why, "no windows fleet-probe exists yet, so an exec on \"msi\" (os=windows) has nothing to "
           "run — its state still comes from the ssh ladder (RULES.md ## machine)");

  fleet::config::HostCfg x1 = r9;
  x1.id = "x1";
  x1.os = "windows";
  x1.transport = "none";
  FLEET_CHECK(col::exec_forbidden(x1, why));

  // An ordinary Linux ssh host is allowed, and carries no refusal text.
  fleet::config::HostCfg nuc = r9;
  nuc.id = "nuc";
  nuc.os = "linux";
  nuc.transport = "ssh";
  why.clear();
  FLEET_CHECK(!col::exec_forbidden(nuc, why));
  FLEET_CHECK(why.empty());

  // A Linux host with transport="none" cannot be exec'd either: no ssh coords exist.
  fleet::config::HostCfg quiet = nuc;
  quiet.id = "quiet";
  quiet.transport = "none";
  FLEET_CHECK(col::exec_forbidden(quiet, why));
  FLEET_CHECK(!why.empty());
}

// 8 — a garbage probe line changes NOTHING: state stays, last-good values stay, and the
//     refusal says why (the rule the brief calls probe_bad).
FLEET_CASE(collector, probe_bad_changes_nothing) {
  col::HostEntry h = ready_host("um780");
  std::string why;
  FLEET_CHECK(col::merge_probe_json(h, kProbeLine, why));
  h.have_full = true;
  h.last_full_ms = 1000ull;
  const std::string good =
      col::board_to_json(col::BoardState{col::format_hms(0), 0, "ok", {h}, 2}, {}).dump();

  const char* bad_lines[] = {
      "",                                           // empty
      "not json at all\n",                          // prose from a crashed probe
      R"JSON({"up_s":12345,"load_pct":)JSON",       // truncated mid-line
      R"JSON({"load_pct":"twelve"})JSON",           // string where a number goes
      R"JSON({"gpu":[{"util_pct":10}]})JSON",       // gpu row without a name
      R"JSON([1,2,3])JSON",                         // root not an object
      R"JSON({"cpu_cores":-4,"load_pct":1.0})JSON", // negative core count
  };
  for (const char* bad : bad_lines) {
    col::HostEntry copy = h;
    why.clear();
    FLEET_CHECK(!col::merge_probe_json(copy, bad, why));
    FLEET_CHECK(!why.empty()); // every refusal says what was wrong
    // Nothing moved: same state, same stamps, and the serialized entry is byte-identical.
    FLEET_CHECK_EQ(copy.state, "ready");
    FLEET_CHECK_EQ(copy.last_full_ms, 1000ull);
    const std::string after =
        col::board_to_json(col::BoardState{col::format_hms(0), 0, "ok", {copy}, 2}, {}).dump();
    FLEET_CHECK_EQ(after, good);
  }

  // And a fresh null REPLACES an older number: one tick, one story. Here the line is valid
  // JSON, the box simply stopped reporting temp_c — showing yesterday's 46.3 would be the lie.
  col::HostEntry partial = h;
  why.clear();
  FLEET_CHECK(col::merge_probe_json(partial, R"JSON({"up_s":99,"load_pct":1.0})JSON", why));
  FLEET_CHECK(!partial.cpu.temp_c.has_value());
  FLEET_CHECK(!partial.cpu.model.has_value());
  FLEET_CHECK_EQ(*partial.up_s, 99);
  FLEET_CHECK_EQ(partial.gpus.size(), 0u); // gpu absent → no rows, not the previous two
}

// 9 — the wire shape itself: key order per the board-shape block, meta
// counts, event objects
//     carrying seq first, and status flipping ok only when the whole fleet is ready+fresh.
FLEET_CASE(collector, board_wire_shape_and_meta) {
  col::HostEntry a = ready_host("nuc");
  a.age_s = 0;
  col::HostEntry b = ready_host("x1");
  b.sshless = true;
  b.state = "down";
  b.stale = true;

  col::BoardState bs;
  bs.ts = "00:00:00";
  bs.ts_epoch = 0;
  bs.interval_s = 2;
  bs.hosts = {a, b};
  bs.status = col::board_status(bs.hosts);
  FLEET_CHECK_EQ(bs.status, "degraded");

  std::vector<col::EventRow> evs(2);
  evs[0].ts = "00:00:01";
  evs[0].verb = "state";
  evs[0].status = "refused";
  evs[0].host = "x1";
  evs[0].dur_ms = 1002;
  evs[1].ts = "00:00:02";
  evs[1].verb = "serve";
  evs[1].status = "ok";
  evs[1].host = "r9";
  col::EventRing ring(1000);
  for (col::EventRow& e : evs)
    ring.push(std::move(e));
  const std::vector<col::EventRow> stamped = ring.snapshot();

  const Json board = reparsed(col::board_to_json(bs, stamped));

  std::vector<std::string> top_keys;
  for (const Json::Pair& p : board.members())
    top_keys.push_back(p.key);
  const std::vector<std::string> want_top = {"ts", "ts_epoch", "status", "hosts", "events", "meta"};
  FLEET_CHECK(top_keys == want_top);

  std::vector<std::string> host_keys;
  for (const Json::Pair& p : host0(board).members())
    host_keys.push_back(p.key);
  const std::vector<std::string> want_host = {"id",    "name",   "role",   "os",   "state", "stale",
                                              "age_s", "up_s",   "cpu",    "mem",  "disk",  "net",
                                              "gpus",  "serves", "memory", "nulls"};
  FLEET_CHECK(host_keys == want_host);

  // cpu/gpus/serves sub-keys too — the page reads by key and the schema is BINDING.
  std::vector<std::string> cpu_keys;
  for (const Json::Pair& p : host0(board).find("cpu")->members())
    cpu_keys.push_back(p.key);
  const std::vector<std::string> want_cpu = {"model",     "cores",  "load_pct",
                                             "clock_mhz", "temp_c", "power_w"};
  FLEET_CHECK(cpu_keys == want_cpu);

  const Json& meta = *board.find("meta");
  FLEET_CHECK_EQ(meta.find("interval_s")->as_int64(), 2);
  // as_int64, not as_uint64: these were emitted with make_uint but the strict parser stores
  // in-range values as Int64 (json.hpp:12), and as_uint64 on an Int64 is assert-only — it
  // would have read 0 here in a release build and called that a passing board.
  FLEET_CHECK_EQ(meta.find("hosts_total")->as_int64(), 2);
  FLEET_CHECK_EQ(meta.find("hosts_stale")->as_int64(), 1);

  // Events: seq FIRST in every object (contract A), stamp from the ring, no zeros invented.
  const Json& events = *board.find("events");
  FLEET_CHECK(events.is_array());
  FLEET_CHECK_EQ(events.as_array().size(), 2u);
  const Json& e0 = events.as_array()[0];
  FLEET_CHECK_EQ(e0.members()[0].key, "seq");
  FLEET_CHECK_EQ(e0.find("seq")->as_int64(), 1000); // same int64-range normalization as meta
  FLEET_CHECK_EQ(e0.find("verb")->as_string(), "state");
  FLEET_CHECK_EQ(e0.find("status")->as_string(), "refused"); // pinned vocabulary in events
  FLEET_CHECK_EQ(e0.find("dur_ms")->as_int64(), 1002);
  FLEET_CHECK_EQ(e0.members()[1].key, "ts");

  // Whole fleet ready+fresh flips the board to ok — and nothing else does.
  bs.hosts[1].state = "ready";
  bs.hosts[1].stale = false;
  bs.hosts[1].age_s = 1;
  bs.status = col::board_status(bs.hosts);
  FLEET_CHECK_EQ(bs.status, "ok");
}

// 10 — RULING 2 on REAL numbers: the byte counts and the static name of the live X1 sample
//      reach the board's synthetic gpus[] row. The expected MiB are arithmetic, worked longhand
//      rather than eyeballed (1 MiB = 1048576 B):
//        used   23715995648 / 1048576 = 22617, remainder 352256  (22617 × 1048576 = 23715643392)
//        total  25769803776 / 1048576 = 24576, remainder 0       (24 GiB to the byte)
//      Floor, not round: 22617.335… prints 22617.
FLEET_CASE(collector, serve_gpu_real_sample_fills_name_and_memory) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.3:8080";

  // S1 — the parse carries the bytes and the name across UNCONVERTED; converting is S2's job.
  const col::ServeRow row = col::serve_row_from_body(sp, true, 200, kMetricsX1Real);
  FLEET_CHECK(row.ok);
  FLEET_CHECK(row.gpu_name.has_value());
  const std::string parsed_name = row.gpu_name.value_or("");
  FLEET_CHECK_EQ(parsed_name, "NVIDIA GeForce RTX 3090");
  const int64_t used_bytes = row.gpu_mem_used_bytes.value_or(-1);
  const int64_t total_bytes = row.gpu_mem_total_bytes.value_or(-1);
  FLEET_CHECK_EQ(used_bytes, 23715995648LL);
  FLEET_CHECK_EQ(total_bytes, 25769803776LL);
  // util / temp / power: the path the ruling does not touch, still read from the same sample.
  FLEET_CHECK_EQ(*row.gpu_util_pct, 94);
  FLEET_CHECK_EQ(*row.gpu_temp_c, 66);
  FLEET_CHECK_EQ(*row.gpu_power_w, 263.345);

  // S2 — the synthetic row: real name, memory from the floor division, fan still an honest null.
  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.state = "down";
  x1.serves.push_back(row);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  const std::string gpu_name = x1.gpus[0].name;
  FLEET_CHECK_EQ(gpu_name, "NVIDIA GeForce RTX 3090"); // verbatim, NOT "serve-gpu"
  const int64_t used_mib = x1.gpus[0].mem_used_mib.value_or(-1);
  const int64_t total_mib = x1.gpus[0].mem_total_mib.value_or(-1);
  FLEET_CHECK_EQ(used_mib, 22617);  // floor(23715995648 / 1048576), 352256 B dropped
  FLEET_CHECK_EQ(total_mib, 24576); // 25769803776 / 1048576, exact
  FLEET_CHECK_EQ(*x1.gpus[0].util_pct, 94);
  FLEET_CHECK_EQ(*x1.gpus[0].temp_c, 66);
  FLEET_CHECK_EQ(*x1.gpus[0].power_w, 263.345);
  FLEET_CHECK(!x1.gpus[0].fan_pct.has_value());
  FLEET_CHECK(x1.gpus[0].synth_serve_gpu); // ownership flag, so the next tick finds this row

  // Wire shape: a filled pair is no longer listed under nulls, the still-null fan is, and the
  // gpus[] object carries the real name and the two MiB figures.
  col::BoardState bs;
  bs.ts = "00:00:00";
  bs.ts_epoch = 0;
  bs.interval_s = 2;
  bs.status = "degraded";
  bs.hosts = {x1};
  const Json board = reparsed(col::board_to_json(bs, {}));
  const Json& hj = host0(board);
  FLEET_CHECK(!nulls_has(hj, "x1.gpus[0].mem_used_mib"));
  FLEET_CHECK(!nulls_has(hj, "x1.gpus[0].mem_total_mib"));
  FLEET_CHECK(nulls_has(hj, "x1.gpus[0].fan_pct"));
  const Json* gpus = hj.find("gpus");
  FLEET_CHECK(gpus != nullptr && gpus->is_array() && gpus->as_array().size() == 1u);
  const Json& g0 = gpus->as_array()[0];
  const std::string wire_name = g0.find("name")->as_string();
  FLEET_CHECK_EQ(wire_name, "NVIDIA GeForce RTX 3090");
  FLEET_CHECK_EQ(g0.find("mem_used_mib")->as_int64(), 22617);
  FLEET_CHECK_EQ(g0.find("mem_total_mib")->as_int64(), 24576);

  // serves[] keeps its pinned key set (gpu_name / gpu_mem_*_bytes stay internal — the card's name
  // and memory belong on gpus[]). P13-B EXTENDS the set ADDITIVELY: the
  // §6-pinned core (port … gpu_power_w) is UNTOUCHED in order; the new keys append after it.
  const Json* serves = hj.find("serves");
  FLEET_CHECK(serves != nullptr && serves->is_array() && serves->as_array().size() == 1u);
  std::vector<std::string> serve_keys;
  for (const Json::Pair& p : serves->as_array()[0].members())
    serve_keys.push_back(p.key);
  const std::vector<std::string> want_serve = {"port",
                                               "url",
                                               "ok",
                                               "model",
                                               "live_state",
                                               "requests",
                                               "ctx_used",
                                               "ctx_size",
                                               "vram_free_mib",
                                               "gpu_util_pct",
                                               "gpu_temp_c",
                                               "gpu_power_w",
                                               "live_prompt_tokens",
                                               "gpu_clock_mhz",
                                               "gpu_clock_max_mhz",
                                               "gpu_mem_clock_mhz",
                                               "gpu_pcie_gen",
                                               "perf",
                                               "recent",
                                               "cache",
                                               "history"};
  FLEET_CHECK(serve_keys == want_serve);
}

// 11 — the name rule and its fallback. hardware_static.gpu_name is published verbatim; a box
//      that publishes none still shows "serve-gpu", so nothing on the board changes for hosts
//      whose serve does not answer that key. A wrong-typed name is UNOBSERVED, not a refusal:
//      an enrichment field may not turn a live serve into a dead one.
FLEET_CASE(collector, serve_gpu_name_falls_back_when_static_absent) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.3:8080";

  const char* no_name_bodies[] = {
      R"JSON({"hardware":{"gpu_util":50}})JSON", // no hardware_static block at all
      R"JSON({"hardware":{"gpu_util":50},"hardware_static":{"gpu_name":null}})JSON",
      R"JSON({"hardware":{"gpu_util":50},"hardware_static":{"gpu_name":3090}})JSON",
  };
  for (const char* body : no_name_bodies) {
    const col::ServeRow row = col::serve_row_from_body(sp, true, 200, body);
    FLEET_CHECK(row.ok); // present, live serve — the bad/absent name changed nothing
    FLEET_CHECK(!row.fail_detail.has_value());
    FLEET_CHECK(!row.gpu_name.has_value());
    col::HostEntry x1 = ready_host("x1");
    x1.sshless = true;
    x1.serves.push_back(row);
    col::synthesize_serve_gpu(x1);
    FLEET_CHECK_EQ(x1.gpus.size(), 1u);
    const std::string gpu_name = x1.gpus[0].name;
    FLEET_CHECK_EQ(gpu_name, "serve-gpu"); // kSynthGpuName, today's spelling, unchanged
  }

  // Bytes published but no name: fallback NAME, filled MEMORY (the two rules are independent).
  const col::ServeRow bytes_only =
      col::serve_row_from_body(sp, true, 200,
                               R"JSON({"hardware":{"gpu_util":50,"gpu_mem_used":1048576,)JSON"
                               R"JSON("gpu_mem_total":2097152}})JSON");
  FLEET_CHECK(bytes_only.ok);
  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(bytes_only);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  const std::string fallback_name = x1.gpus[0].name;
  FLEET_CHECK_EQ(fallback_name, "serve-gpu");
  const int64_t one_mib = x1.gpus[0].mem_used_mib.value_or(-1);
  const int64_t two_mib = x1.gpus[0].mem_total_mib.value_or(-1);
  FLEET_CHECK_EQ(one_mib, 1); // 1048576 / 1048576
  FLEET_CHECK_EQ(two_mib, 2); // 2097152 / 1048576

  // An empty published name is that box's own answer: verbatim, not silently rewritten into
  // "serve-gpu". The row is still findable next tick because identity is the flag, not the name.
  const col::ServeRow empty =
      col::serve_row_from_body(sp, true, 200,
                               R"JSON({"hardware":{"gpu_util":50},)JSON"
                               R"JSON("hardware_static":{"gpu_name":""}})JSON");
  FLEET_CHECK(empty.ok);
  FLEET_CHECK(empty.gpu_name.has_value());
  const std::string empty_name = empty.gpu_name.value_or("x");
  FLEET_CHECK_EQ(empty_name, "");
  col::HostEntry x2 = ready_host("x1");
  x2.sshless = true;
  x2.serves.push_back(empty);
  col::synthesize_serve_gpu(x2);
  FLEET_CHECK_EQ(x2.gpus.size(), 1u);
  const std::string verbatim_empty = x2.gpus[0].name;
  FLEET_CHECK_EQ(verbatim_empty, "");
  FLEET_CHECK(x2.gpus[0].synth_serve_gpu);
}

// 12 — absent bytes keep today's nulls: the ruling ADDS, it does not invent. A serve that
//      answers with util and a name but no memory leaves mem_used_mib / mem_total_mib null and
//      both paths still land under nulls, exactly as before RULING 2.
FLEET_CASE(collector, serve_gpu_absent_bytes_keep_mem_null) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.3:8080";

  const col::ServeRow no_mem = col::serve_row_from_body(
      sp, true, 200,
      R"JSON({"hardware":{"gpu_util":77,"gpu_temp":70},)JSON"
      R"JSON("hardware_static":{"gpu_name":"NVIDIA GeForce RTX 3090"}})JSON");
  FLEET_CHECK(no_mem.ok);
  FLEET_CHECK(!no_mem.gpu_mem_used_bytes.has_value());
  FLEET_CHECK(!no_mem.gpu_mem_total_bytes.has_value());

  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(no_mem);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  const std::string gpu_name = x1.gpus[0].name;
  FLEET_CHECK_EQ(gpu_name, "NVIDIA GeForce RTX 3090");
  FLEET_CHECK(!x1.gpus[0].mem_used_mib.has_value());
  FLEET_CHECK(!x1.gpus[0].mem_total_mib.has_value());
  FLEET_CHECK(!x1.gpus[0].fan_pct.has_value());

  col::BoardState bs;
  bs.ts = "00:00:00";
  bs.ts_epoch = 0;
  bs.interval_s = 2;
  bs.status = "degraded";
  bs.hosts = {x1};
  const Json board = reparsed(col::board_to_json(bs, {}));
  const Json& hj = host0(board);
  // Today's behavior, preserved: the unmeasured pair is listed as an honest null.
  FLEET_CHECK(nulls_has(hj, "x1.gpus[0].mem_used_mib"));
  FLEET_CHECK(nulls_has(hj, "x1.gpus[0].mem_total_mib"));
  FLEET_CHECK(nulls_has(hj, "x1.gpus[0].fan_pct"));

  // A negative byte count is not a measurement: dropped as unobserved, never clamped to zero,
  // and it does not refuse the row. A sub-MiB figure is different in kind — floor(1048575 /
  // 1048576) = 0 remainder 1048575 is a measured ZERO, so it is a value, not a null.
  const col::ServeRow junk =
      col::serve_row_from_body(sp, true, 200,
                               R"JSON({"hardware":{"gpu_util":77,"gpu_mem_used":-1,)JSON"
                               R"JSON("gpu_mem_total":1048575}})JSON");
  FLEET_CHECK(junk.ok);
  FLEET_CHECK(!junk.gpu_mem_used_bytes.has_value());
  const int64_t tiny_bytes = junk.gpu_mem_total_bytes.value_or(-1);
  FLEET_CHECK_EQ(tiny_bytes, 1048575);
  col::HostEntry x2 = ready_host("x1");
  x2.sshless = true;
  x2.serves.push_back(junk);
  col::synthesize_serve_gpu(x2);
  FLEET_CHECK_EQ(x2.gpus.size(), 1u);
  FLEET_CHECK(!x2.gpus[0].mem_used_mib.has_value());
  FLEET_CHECK(x2.gpus[0].mem_total_mib.has_value());
  const int64_t zero_mib = *x2.gpus[0].mem_total_mib;
  FLEET_CHECK_EQ(zero_mib, 0);
}

// 13 — THE LAW, with the new fields on the row: exactly one synthetic row, refreshed in place
//      every tick, REMOVED when this tick's serve is not ok. The NAME now changes between
//      ticks too, which is precisely what a name-keyed search could not survive: identity is
//      the ownership flag, so a rename refreshes instead of orphaning a duplicate, and a dead
//      serve still removes the row it happened to name.
FLEET_CASE(collector, serve_gpu_update_in_place_and_vanish_with_real_name) {
  col::ServeRow first;
  first.port = 8080;
  first.url = "http://10.255.0.3:8080";
  first.ok = true;
  first.gpu_util_pct = 94;
  first.gpu_temp_c = 66;
  first.gpu_power_w = 263.345;
  first.gpu_name = "NVIDIA GeForce RTX 3090";
  first.gpu_mem_used_bytes = 23715995648LL;  // → 22617 MiB
  first.gpu_mem_total_bytes = 25769803776LL; // → 24576 MiB

  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(first);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  FLEET_CHECK(x1.gpus[0].synth_serve_gpu);

  // TICK 2 — different numbers AND a different published name. One row, refreshed, not two.
  col::ServeRow second = first;
  second.gpu_util_pct = 31;
  second.gpu_temp_c = 64;
  second.gpu_power_w = 88.5;
  second.gpu_name = "NVIDIA GeForce RTX 4090";
  second.gpu_mem_used_bytes = 8589934591LL;   // 8 GiB minus one byte → 8191 MiB, not 8192
  second.gpu_mem_total_bytes = 12884901888LL; // 12 GiB → 12288 MiB
  x1.serves[0] = second;
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u); // the duplicate a name-keyed search would have left behind
  const std::string renamed = x1.gpus[0].name;
  FLEET_CHECK_EQ(renamed, "NVIDIA GeForce RTX 4090");
  const int64_t used_mib = x1.gpus[0].mem_used_mib.value_or(-1);
  const int64_t total_mib = x1.gpus[0].mem_total_mib.value_or(-1);
  FLEET_CHECK_EQ(used_mib, 8191);
  FLEET_CHECK_EQ(total_mib, 12288);
  FLEET_CHECK_EQ(*x1.gpus[0].util_pct, 31);
  FLEET_CHECK_EQ(*x1.gpus[0].temp_c, 64);
  FLEET_CHECK_EQ(*x1.gpus[0].power_w, 88.5);
  FLEET_CHECK(!x1.gpus[0].fan_pct.has_value());

  // TICK 3 — this tick's serve is not ok: the derived row leaves WITH the observation, whatever
  // it is named today.
  x1.serves[0].ok = false;
  x1.serves[0].gpu_util_pct.reset();
  x1.serves[0].gpu_temp_c.reset();
  x1.serves[0].gpu_power_w.reset();
  x1.serves[0].gpu_name.reset();
  x1.serves[0].gpu_mem_used_bytes.reset();
  x1.serves[0].gpu_mem_total_bytes.reset();
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 0u); // no orphan named "…4090" survives its serve

  // TICK 4 — and it comes back, named and filled from the fresh answer.
  x1.serves[0] = first;
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 1u);
  const std::string back = x1.gpus[0].name;
  FLEET_CHECK_EQ(back, "NVIDIA GeForce RTX 3090");
  const int64_t restored = x1.gpus[0].mem_used_mib.value_or(-1);
  FLEET_CHECK_EQ(restored, 22617);

  // A MEASURED row is never synthesis's to touch: the flag, not the name, decides ownership —
  // even when the synthetic row is the one carrying a real-looking name.
  col::HostEntry both = ready_host("x1");
  both.sshless = true;
  col::GpuRow measured;
  measured.name = "NVIDIA GeForce RTX 3060";
  measured.util_pct = 37;
  measured.mem_used_mib = 1024;
  measured.mem_total_mib = 12288;
  both.gpus.push_back(measured);
  both.serves.push_back(first);
  col::synthesize_serve_gpu(both);
  FLEET_CHECK_EQ(both.gpus.size(), 2u);
  const std::string kept = both.gpus[0].name;
  FLEET_CHECK_EQ(kept, "NVIDIA GeForce RTX 3060");
  const int64_t kept_mem = both.gpus[0].mem_used_mib.value_or(-1);
  FLEET_CHECK_EQ(kept_mem, 1024); // the measured row was not refreshed with serve figures
  FLEET_CHECK(!both.gpus[0].synth_serve_gpu);
  const std::string synth_row = both.gpus[1].name;
  FLEET_CHECK_EQ(synth_row, "NVIDIA GeForce RTX 3090");
  FLEET_CHECK(both.gpus[1].synth_serve_gpu);
  // The serve dies: only the synthetic row leaves, the measured row stays.
  both.serves[0].ok = false;
  both.serves[0].gpu_util_pct.reset();
  both.serves[0].gpu_temp_c.reset();
  both.serves[0].gpu_power_w.reset();
  col::synthesize_serve_gpu(both);
  FLEET_CHECK_EQ(both.gpus.size(), 1u);
  const std::string survivor = both.gpus[0].name;
  FLEET_CHECK_EQ(survivor, "NVIDIA GeForce RTX 3060");
}

// 14 — the gate did NOT move with the ruling: a serve that publishes a name and memory
// but no
//      util / temp / power still gets NO row. Memory alone does not mean "this serve measured
//      the box", and a null is not a zero.
FLEET_CASE(collector, serve_gpu_gate_still_needs_util_temp_or_power) {
  col::ServeRow mem_only;
  mem_only.port = 8080;
  mem_only.url = "http://10.255.0.3:8080";
  mem_only.ok = true;
  mem_only.gpu_name = "NVIDIA GeForce RTX 3090";
  mem_only.gpu_mem_used_bytes = 23715995648LL;
  mem_only.gpu_mem_total_bytes = 25769803776LL;

  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(mem_only);
  col::synthesize_serve_gpu(x1);
  FLEET_CHECK_EQ(x1.gpus.size(), 0u); // no row, and no invented util either
}

// The memoryd slot (P3): the LIVE /status payload maps leaf-for-leaf, an unobserved leaf
// joins the nulls list, and a garbage body degrades the slot instead of hiding it. The body
// below is the measured live answer (2026-12-02, memoryd on the NUC), not an invented one.
FLEET_CASE(collector, memory_slot_maps_the_live_status_payload) {
  std::string why;
  col::MemorySlot slot;
  const bool mapped = col::memory_slot_from_body(
      "{\"tiers\":{\"t0_fuel\":0,\"t1\":2,\"t2\":0,\"t3\":15,\"t4\":1},"
      "\"scopes\":{\"fleet\":17},\"queue\":{\"depth\":1,\"max\":1024},"
      "\"last_fold_sha256\":{\"views/context.md\":\"83ab7faa\"},"
      "\"fold_check\":{\"code\":\"OK\",\"message\":\"\",\"detail\":\"\",\"hint\":\"\"},"
      "\"window_manager\":{\"windows_run\":0,\"compute_seconds_7nights\":null},"
      "\"measured_at\":\"2026-12-02T15:44:13Z\",\"store_root\":\"/home/yonneh/memory\"}",
      slot, why);
  FLEET_CHECK(mapped);
  FLEET_CHECK(why.empty());
  FLEET_CHECK(slot.ok);
  FLEET_CHECK_EQ(slot.code, "OK");
  FLEET_CHECK(slot.t0.has_value() && *slot.t0 == 0); // tiers.t0_fuel (OQ-03 on the label)
  FLEET_CHECK(slot.t1.has_value() && *slot.t1 == 2);
  FLEET_CHECK(slot.t3.has_value() && *slot.t3 == 15);
  FLEET_CHECK(slot.t4.has_value() && *slot.t4 == 1);
  FLEET_CHECK(slot.queue_depth.has_value() && *slot.queue_depth == 1);
  FLEET_CHECK(slot.queue_max.has_value() && *slot.queue_max == 1024);
  FLEET_CHECK(slot.fold.has_value() && *slot.fold == "OK");
  FLEET_CHECK(slot.measured_at.has_value() && *slot.measured_at == "2026-12-02T15:44:13Z");

  // Serialization: the object replaces the null slot, and the slot's OWN nulls join the
  // host's path list ("nuc.memory.t2") — exactly what the serializer comment promises.
  col::HostEntry h = ready_host("nuc");
  h.memory = slot;
  h.memory->t2.reset(); // one leaf unobserved: the list must say so, the cell prints "--"
  col::BoardState b;
  b.interval_s = 2;
  b.hosts = {h};
  b.status = col::board_status(b.hosts);
  const Json board = reparsed(col::board_to_json(b, {}));
  const Json& hj = host0(board);
  const Json* mem = hj.find("memory");
  FLEET_CHECK(mem != nullptr && !mem->is_null());
  FLEET_CHECK(mem->find("ok")->as_bool());
  FLEET_CHECK_EQ(mem->find("code")->as_string(), "OK");
  FLEET_CHECK(mem->find("t3")->is_number());
  FLEET_CHECK(mem->find("t2")->is_null());
  FLEET_CHECK(nulls_has(hj, "nuc.memory.t2"));
  FLEET_CHECK(!nulls_has(hj, "nuc.memory.t3"));
  FLEET_CHECK(!nulls_has(hj, "nuc.memory")); // still a SLOT, never a bare null path
}

// A body that is not the memory contract must produce a DEGRADED slot (publishable, with
// the reason), never an absent one — "the answer was garbage" is itself an observation.
FLEET_CASE(collector, memory_slot_garbage_degrades_never_hides) {
  std::string why;
  col::MemorySlot slot;
  FLEET_CHECK(!col::memory_slot_from_body("not json", slot, why));
  FLEET_CHECK(!slot.ok);
  FLEET_CHECK(!slot.t0.has_value());
  FLEET_CHECK(!why.empty());

  // No "tiers" spine = refused, so a queue number that did arrive is NOT published: a card
  // may not mix one contract's leaf with another response's.
  std::string why2;
  col::MemorySlot s2;
  FLEET_CHECK(!col::memory_slot_from_body("{\"queue\":{\"depth\":7}}", s2, why2));
  FLEET_CHECK(!s2.ok);
  FLEET_CHECK(!s2.queue_depth.has_value());

  col::HostEntry h = ready_host("nuc");
  h.memory = s2;
  h.memory->code = "bad_json"; // the caller owns the code; the mapper leaves it empty
  h.memory->message = why2;
  col::BoardState b;
  b.interval_s = 2;
  b.hosts = {h};
  b.status = col::board_status(b.hosts);
  const Json board = reparsed(col::board_to_json(b, {}));
  const Json& hj = host0(board);
  const Json* mem = hj.find("memory");
  FLEET_CHECK(mem != nullptr && !mem->is_null());
  FLEET_CHECK(!mem->find("ok")->as_bool());
  FLEET_CHECK_EQ(mem->find("code")->as_string(), "bad_json");
  FLEET_CHECK(mem->find("t0")->is_null());
  FLEET_CHECK(nulls_has(hj, "nuc.memory.t0"));
}

// D-10 (round9, 2026-12-02): the memory-slot lane is TRANSITION-ONLY — first-fail emits,
// every repeat while the state holds is SILENT (whatever code the tick carried), and
// recovery emits once. Pinned on the pure emit law (memory_lane_emit, collector.hpp):
// network-free like every mapper case in this file, so the LAW is what fails when this
// case fails, not the live memoryd.
FLEET_CASE(collector, memory_lane_emits_on_transitions_only) {
  bool have_seen = false;
  bool ok_seen = false;
  FLEET_CHECK(col::memory_lane_emit(have_seen, ok_seen, false));  // first-fail: emits
  FLEET_CHECK(!col::memory_lane_emit(have_seen, ok_seen, false)); // repeat-silent...
  FLEET_CHECK(!col::memory_lane_emit(have_seen, ok_seen, false));
  FLEET_CHECK(!col::memory_lane_emit(have_seen, ok_seen, false));
  FLEET_CHECK(col::memory_lane_emit(have_seen, ok_seen, true));  // recover-emits (once)
  FLEET_CHECK(!col::memory_lane_emit(have_seen, ok_seen, true)); // healthy stays quiet
  FLEET_CHECK(col::memory_lane_emit(have_seen, ok_seen, false)); // re-fail emits again
  // Fresh lane (host seen for the first time healthy): first observation emits once, then
  // silence — a first-OK must not pre-arm suppression of the next flip either.
  bool fresh_have = false;
  bool fresh_ok = false;
  FLEET_CHECK(col::memory_lane_emit(fresh_have, fresh_ok, true));
  FLEET_CHECK(!col::memory_lane_emit(fresh_have, fresh_ok, true));
}

// dev-x1-board-1 — the serving box's own row must be markable fresh by its one observation
// channel. A transport="none" host with NO serve (the NUC row in config/nuc-board.toml) is
// observed by nothing else but the memoryd probe, which scrape_host runs for the host whose
// wired address IS this run's memoryd endpoint; that probe deliberately never calls set_state
// (P4 ruling), so before this law no path could lift the box off down. Measured live on the
// NUC 2026-12-12: GET /api/board answered hosts[nuc] state=down stale=true age_s=null while the
// SAME host's memory.ok=true code=OK — the box answered memoryd and the board still called it
// down. The pure predicate below is the decision scrape_host stamps on; RED first because the
// predicate did not exist, so a serveless transport-none host row could not be marked fresh.
FLEET_CASE(collector, serveless_transport_none_host_fresh_from_its_memoryd_slot) {
  // Boot row: nothing observed. Not the memoryd host yet -> no slot, not up, stays down.
  col::HostEntry h;
  FLEET_CHECK_EQ(h.state, std::string("down"));
  FLEET_CHECK(!h.memory.has_value());
  FLEET_CHECK(!col::memoryd_slot_observed_up(h));

  // A DEGRADED slot is an observation, but not an "up" one: memoryd answered badly. It must not
  // lift the host (a dead memoryd degrades the card; it neither raises nor drops the host).
  col::MemorySlot degraded;
  degraded.ok = false;
  degraded.code = "http_500";
  h.memory = degraded;
  FLEET_CHECK(!col::memoryd_slot_observed_up(h));

  // An OK slot is the box answering this tick: observed up. This is what scrape_host stamps on.
  col::MemorySlot good;
  good.ok = true;
  good.code = "OK";
  h.memory = good;
  FLEET_CHECK(col::memoryd_slot_observed_up(h));

  // The consequence the law buys: stamped ready + fresh, the row stops reading stale and stops
  // dragging the board to degraded. Mirrors what scrape_host does once the predicate is true.
  const uint64_t t0 = 1700000000000ull;
  h.state = "ready";
  h.last_full_ms = t0;
  h.have_full = true;
  col::apply_staleness(h, t0 + 1000ull, 2, false);
  FLEET_CHECK(!h.stale);
  FLEET_CHECK_EQ(*h.age_s, 1ull);
  FLEET_CHECK_EQ(std::string(col::board_status({h})), std::string("ok"));
}

// [FLOOD FIX 2026-12-04 — nucops §6] THE LAW: a failing lane keeps its throttle while a SIBLING
// lane on the same host succeeds. Reproduced from the live board, not invented: um780's /metrics
// answered garbage every tick while its probe merged fine every tick, and the pre-fix HostRt held
// ONE shared last_fail_key/last_fail_repeat pair for all four lanes ("Reset by any success", its
// own comment said). So the probe's success cleared the serve lane's throttle every tick, the
// serve failure was a "first occurrence" every tick, and D-10's 1-in-10 never engaged. Ring census
// during the flood: 497 of 500 rows the single key serve|fail|bad_json, consecutive, longest run
// 177, 0.40 rows/s against a 2 s tick; a working throttle keeps 53 of those 500. NO EXISTING CASE
// HAD ONE LANE SUCCEEDING WHILE ANOTHER FAILED — that exact gap is what hid the defect.
// Pinned on the pure per-lane helper and the lane-scoped resets the wiring performs. BOUND, stated
// so nobody over-reads it: HostRt is private, so this pins the LAW and the verb→lane mapping; the
// wiring is pinned by the live acceptance pair (one collector uptime, the same 45 s window the
// contract names: 18 rows before the pin, ~3 after).
FLEET_CASE(collector, a_failing_lane_keeps_its_throttle_while_a_sibling_lane_succeeds) {
  const auto idx = [](col::FailLaneId id) { return static_cast<std::size_t>(id); };
  // (a) The mapping is injective over the named lanes, and an unlisted verb gets its OWN slot
  // rather than colliding with a named one.
  FLEET_CHECK(idx(col::fail_lane_of("serve")) != idx(col::fail_lane_of("probe")));
  FLEET_CHECK(idx(col::fail_lane_of("probe")) != idx(col::fail_lane_of("probe_bad")));
  FLEET_CHECK(idx(col::fail_lane_of("memory")) != idx(col::fail_lane_of("serve")));
  FLEET_CHECK(idx(col::fail_lane_of("some_future_verb")) == idx(col::FailLaneId::other));

  // (b) The live shape for 23 ticks (~45 s at interval_s=2 — the window the contract names):
  // serve fails with the SAME key every tick; the probe merges fine every tick and a probe success
  // resets the PROBE lanes only. First + every 10th = 3 serve rows.
  col::FailLane lanes[static_cast<std::size_t>(col::FailLaneId::count)];
  int serve_emits = 0;
  for (int tick = 0; tick < 23; ++tick) {
    if (col::fail_lane_emit(lanes[idx(col::fail_lane_of("serve"))], "serve|fail|bad_json"))
      ++serve_emits;
    lanes[idx(col::fail_lane_of("probe"))] = col::FailLane{};
    lanes[idx(col::fail_lane_of("probe_bad"))] = col::FailLane{};
  }
  FLEET_CHECK_EQ(serve_emits, 3);

  // (c) THE COUNTER-FACTUAL, kept on purpose: the same 23 ticks through ONE shared slot — the
  // pre-fix shape, where any success anywhere clears the only state there is — emit every tick.
  // This is 497-of-500 in miniature, and it documents what "the throttle exists but never engaged"
  // looks like in numbers. If someone ever reintroduces a shared slot, THIS is the line to delete.
  col::FailLane shared;
  int flooded = 0;
  for (int tick = 0; tick < 23; ++tick) {
    if (col::fail_lane_emit(shared, "serve|fail|bad_json"))
      ++flooded;
    shared = col::FailLane{};
  }
  FLEET_CHECK_EQ(flooded, 23);

  // (d) Recovery and flip, on the serve lane alone: clearing its slot makes the next failure a
  // first occurrence (emits once), then silence while the same key holds — and none of this ever
  // touches the probe lane's state.
  lanes[idx(col::fail_lane_of("serve"))] = col::FailLane{};
  FLEET_CHECK(col::fail_lane_emit(lanes[idx(col::fail_lane_of("serve"))], "serve|fail|bad_json"));
  FLEET_CHECK(!col::fail_lane_emit(lanes[idx(col::fail_lane_of("serve"))], "serve|fail|bad_json"));
  FLEET_CHECK_EQ(lanes[idx(col::fail_lane_of("probe"))].have, false);
  // A changed code on the same lane resets that lane (nothing new is hidden), so a serve lane that
  // alternates bad_json/TIMEOUT still speaks on every change.
  FLEET_CHECK(col::fail_lane_emit(lanes[idx(col::fail_lane_of("serve"))], "serve|fail|TIMEOUT"));
}

// [LEAD-RULED 2026-12-04 — memoryd-401 fix, nucops spec §3] The scrape presents MEMORYD's
// credential, never the board's own inbound secret. The live symptom was a card frozen at
// {ok:false, code:"http_401"} under the fresh-token-per-daemon posture: the /api/memory/* proxy
// was rewired to [memory].token_file when the hop landed, and this scrape was not, so it handed
// memoryd the board's own token and was refused. Pinned on the PURE selector (probe_token_file,
// collector.hpp) — no socket, no temp files, no token bytes anywhere — so when this case fails
// it is the SELECTION LAW that failed, not the environment.
FLEET_CASE(collector, memory_probe_selects_the_memoryd_token_file) {
  fleet::config::BoardConfig c;
  c.meta.token_file = "/tmp/probe-A-meta-inbound.token"; // the board's OWN inbound secret
  c.memory.configured = true;
  c.memory.host = "10.255.0.9";
  c.memory.port = 9121;
  c.memory.token_file = "/tmp/probe-B-memoryd-hop.token"; // memoryd's own 0600 file
  // Two distinct paths: the ONLY selection that can ever authenticate at memoryd's gate.
  FLEET_CHECK_EQ(col::probe_token_file(c), "/tmp/probe-B-memoryd-hop.token");
  // The selector must be stable, not state-derived: same config, same answer.
  FLEET_CHECK_EQ(col::probe_token_file(c), c.memory.token_file);
  FLEET_CHECK(col::probe_token_file(c) != c.meta.token_file);
}

// The NO-FALLBACK law, which is the part a future refactor could silently undo. An empty
// [memory].token_file means the hop carries NO credential — the same posture the proxy already
// keeps (memory_proxy.cpp:220-224 omits the header for an empty token; an absent [memory]
// table is "announced", control_server.cpp:858-862). Falling back to meta.token_file would
// re-conflate the two secrets R4 exists to keep apart and hide the divergence the red card
// surfaces, so the honest answer here is EMPTY, which the caller renders {code:"no_token"}.
FLEET_CASE(collector, memory_probe_has_no_fallback_to_the_meta_token) {
  fleet::config::BoardConfig c;
  c.meta.token_file = "/tmp/probe-A-meta-inbound.token"; // SET, and still must not be used
  // (a) no [memory] table at all: `configured` false, token_file default-empty.
  FLEET_CHECK(!c.memory.configured);
  FLEET_CHECK(c.memory.token_file.empty());
  FLEET_CHECK(col::probe_token_file(c).empty());
  // (b) table written, token_file left empty: same answer — `configured` does not grant a
  // credential, the path does. This is the case that pins "empty = no credential".
  c.memory.configured = true;
  c.memory.host = "10.255.0.9";
  FLEET_CHECK(col::probe_token_file(c).empty());
  // (c) and the meta path is untouched by all of it: the selector never reads that field.
  FLEET_CHECK_EQ(c.meta.token_file, "/tmp/probe-A-meta-inbound.token");
}

// ---- P13-B monitor-parity: full serve-feed parse, additive schema, collector-side percentiles --
// Fixtures are a REDACTED shape-mirror of the measured live X1 /metrics
// feed: engine/live/requests/conversation_cache/hardware/hardware_static/history. No secrets, no
// real host addresses, no token bytes — invented representative numbers in the measured KEY
// SHAPES.

// A full-shape feed with a 13-long requests[] window (to prove the N=12 cap), clocks, cache, and
// bounded history arrays. Every numeric chosen so the collector-side percentiles are hand-checkable
// integers: decode_tok_s / duration_s = 10..130 (13), first_engine_token_s = 1..13.
const char* kMetricsParity =
    R"JSON({"engine":{"model":"redacted-model","context":262144,"vram_free_mib":1300},)JSON"
    R"JSON("live":{"state":"generating","prompt_tokens":146051},)JSON"
    R"JSON("totals":{"requests":1492},"hardware":{"gpu_util":96,"gpu_temp":68,"gpu_power":274.0,)JSON"
    R"JSON("gpu_clock_mhz":1965,"gpu_clock_max_mhz":2100,"gpu_mem_clock_mhz":10601,)JSON"
    R"JSON("gpu_pcie_gen":4,"gpu_mem_used":23715995648,"gpu_mem_total":25769803776},)JSON"
    R"JSON("hardware_static":{"gpu_name":"redacted-gpu"},)JSON"
    R"JSON("conversation_cache":{"enabled":true,"budget_mib":24320,"slots":4,"parked":4,)JSON"
    R"JSON("evictions":66,"parks":535,"restores":408},)JSON"
    R"JSON("requests":[)JSON"
    R"JSON({"id":"a0","time":1013.5,"finish":"stop","prompt_tokens":196135,"reused":193461,"output_tokens":3205,"first_engine_token_s":1.0,"decode_tok_s":10.0,"duration_s":10.0,"hit_rate":0.85},)JSON"
    R"JSON({"id":"a1","time":1012.0,"finish":"stop","prompt_tokens":193466,"reused":192362,"output_tokens":714,"first_engine_token_s":2.0,"decode_tok_s":20.0,"duration_s":20.0,"hit_rate":0.83},)JSON"
    R"JSON({"id":"a2","time":1011.0,"finish":"stop","prompt_tokens":192367,"reused":191011,"output_tokens":1048,"first_engine_token_s":3.0,"decode_tok_s":30.0,"duration_s":30.0,"hit_rate":0.85},)JSON"
    R"JSON({"id":"a3","time":1010.0,"finish":"stop","prompt_tokens":191016,"reused":189991,"output_tokens":732,"first_engine_token_s":4.0,"decode_tok_s":40.0,"duration_s":40.0,"hit_rate":0.87},)JSON"
    R"JSON({"id":"a4","time":1009.0,"finish":"stop","prompt_tokens":189996,"reused":188954,"output_tokens":49,"first_engine_token_s":5.0,"decode_tok_s":50.0,"duration_s":50.0,"hit_rate":0.83},)JSON"
    R"JSON({"id":"a5","time":1008.0,"finish":"stop","prompt_tokens":188959,"reused":185794,"output_tokens":1016,"first_engine_token_s":6.0,"decode_tok_s":60.0,"duration_s":60.0,"hit_rate":0.87},)JSON"
    R"JSON({"id":"a6","time":1007.0,"finish":"stop","prompt_tokens":185799,"reused":184539,"output_tokens":1606,"first_engine_token_s":7.0,"decode_tok_s":70.0,"duration_s":70.0,"hit_rate":0.80},)JSON"
    R"JSON({"id":"a7","time":1006.0,"finish":"stop","prompt_tokens":184544,"reused":182395,"output_tokens":974,"first_engine_token_s":8.0,"decode_tok_s":80.0,"duration_s":80.0,"hit_rate":0.82},)JSON"
    R"JSON({"id":"a8","time":1005.0,"finish":"stop","prompt_tokens":182400,"reused":181146,"output_tokens":1947,"first_engine_token_s":9.0,"decode_tok_s":90.0,"duration_s":90.0,"hit_rate":0.88},)JSON"
    R"JSON({"id":"a9","time":1004.0,"finish":"stop","prompt_tokens":181151,"reused":177577,"output_tokens":278,"first_engine_token_s":10.0,"decode_tok_s":100.0,"duration_s":100.0,"hit_rate":0.82},)JSON"
    R"JSON({"id":"a10","time":1003.0,"finish":"stop","prompt_tokens":177582,"reused":10209,"output_tokens":3442,"first_engine_token_s":11.0,"decode_tok_s":110.0,"duration_s":110.0,"hit_rate":0.81},)JSON"
    R"JSON({"id":"a11","time":1002.0,"finish":"error","prompt_tokens":196622,"reused":195405,"output_tokens":2627,"first_engine_token_s":12.0,"decode_tok_s":120.0,"duration_s":120.0,"hit_rate":0.88},)JSON"
    R"JSON({"id":"DROP","time":1001.0,"finish":"stop","prompt_tokens":1,"reused":0,"output_tokens":1,"first_engine_token_s":13.0,"decode_tok_s":130.0,"duration_s":130.0,"hit_rate":0.50}])JSON"
    R"JSON(,"history":{"gpu_util":[0,1,2,3,null,5],"gpu_clock_mhz":[1900,1950,1965],"cpu":[10,20,30],)JSON"
    R"JSON("disk_write_mb":[9,9]}})JSON";

// 16 — full-feed parse: every P13 key reaches the row; N=12 caps the 13-long window newest-first
//      (the 13th, id "DROP", is beyond the window and must NOT appear); collector-side percentiles
//      are nearest-rank over the SHIPPED 12 (10..120), hand-checked below.
FLEET_CASE(collector, serve_parity_full_parse_window_and_percentiles) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.3:8080";
  const col::ServeRow s = col::serve_row_from_body(sp, true, 200, kMetricsParity);
  FLEET_CHECK(s.ok);
  FLEET_CHECK(!s.fail_detail.has_value());

  // scalars that light the new board cells.
  FLEET_CHECK_EQ(*s.live_prompt_tokens, 146051);
  FLEET_CHECK_EQ(*s.gpu_clock_mhz, 1965);
  FLEET_CHECK_EQ(*s.gpu_clock_max_mhz, 2100);
  FLEET_CHECK_EQ(*s.gpu_mem_clock_mhz, 10601);
  FLEET_CHECK_EQ(*s.gpu_pcie_gen, 4);

  // recent[] window: N capped to 12, newest-first (feed order a0..a11 kept).
  FLEET_CHECK_EQ(s.recent.size(), 12u);
  const std::string first_id = s.recent[0].id.value_or("");
  FLEET_CHECK_EQ(first_id, "a0");
  const std::string last_id = s.recent[11].id.value_or("");
  FLEET_CHECK_EQ(last_id, "a11");
  FLEET_CHECK(s.recent[0].finish.has_value()); // present (the strict readers found a string)
  const std::string last_finish = s.recent[11].finish.value_or("");
  FLEET_CHECK_EQ(last_finish, "error");

  // Percentiles over the shipped 12 (decode_tok_s 10..120 ascending). Nearest-rank:
  //   p50 = ceil(0.50*12)-1 = 5 -> v[5]=60 ; p95 = ceil(0.95*12)-1 = 11 -> v[11]=120
  //   p99 = ceil(0.99*12)-1 = 11 -> v[11]=120.  (v = 10,20,...,120.)
  FLEET_CHECK_EQ(*s.perf_decode_tok_s.p50, 60.0);
  FLEET_CHECK_EQ(*s.perf_decode_tok_s.p95, 120.0);
  FLEET_CHECK_EQ(*s.perf_decode_tok_s.p99, 120.0);
  // first_engine_token_s over the shipped 12 = 1..12: p50 = v[5]=6.
  FLEET_CHECK_EQ(*s.perf_first_token_s.p50, 6.0);
  // duration_s over the shipped 12 = 10..120: p50 = v[5]=60.
  FLEET_CHECK_EQ(*s.perf_duration_s.p50, 60.0);

  // The window EXCLUDES the 13th (decode 130): a percentile must never read a row we did not ship,
  // so p95 stays 120 (not 130). This is the §D1 window-honesty invariant.
  FLEET_CHECK(*s.perf_decode_tok_s.p95 < 130.0);

  // cache block.
  FLEET_CHECK(s.cache.has_value());
  FLEET_CHECK(s.cache->enabled.value_or(false));
  FLEET_CHECK_EQ(*s.cache->budget_mib, 24320);
  FLEET_CHECK_EQ(*s.cache->slots, 4);
  FLEET_CHECK_EQ(*s.cache->evictions, 66);

  // history passthrough: only the kHistoryKeys the web draws. disk_write_mb is NOT scraped.
  bool saw_gpu_util = false, saw_gpu_clock = false, saw_cpu = false, saw_diskw = false;
  std::size_t gu_len = 0;
  for (const col::ServeHistorySeries& ser : s.history) {
    if (ser.key == "gpu_util") {
      saw_gpu_util = true;
      gu_len = ser.vals.size();
    } else if (ser.key == "gpu_clock_mhz")
      saw_gpu_clock = true;
    else if (ser.key == "cpu")
      saw_cpu = true;
    else if (ser.key == "disk_write_mb")
      saw_diskw = true;
  }
  FLEET_CHECK(saw_gpu_util);
  FLEET_CHECK(saw_gpu_clock);
  FLEET_CHECK(saw_cpu);
  FLEET_CHECK(!saw_diskw);    // a key the web does not render is not scraped
  FLEET_CHECK_EQ(gu_len, 6u); // [0,1,2,3,null,5] kept whole — the hole is preserved, not dropped
}

// 17 — null tolerance: the parity keys are ABSENT (today's kMetricsLine) → every P13 leaf is
//      unobserved, the serve is STILL ok, and none of the P13 leaves are pushed into nulls[] (the
//      quiet-emit law, notes §D5b): the nulls array stays the CORE-card list, byte-intact at 11.
FLEET_CASE(collector, serve_parity_absent_keys_stay_ok_and_unlisted) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.9:8080";
  // kMetricsLine has engine/live/totals/hardware (all strict-required) but NO prompt_tokens,
  // clocks, requests[], or the parity cache/history shapes (its conversation_cache has only
  // "hits").
  const col::ServeRow s = col::serve_row_from_body(sp, true, 200, kMetricsLine);
  FLEET_CHECK(s.ok);
  FLEET_CHECK(!s.live_prompt_tokens.has_value());
  FLEET_CHECK(!s.gpu_clock_mhz.has_value());
  FLEET_CHECK(!s.gpu_pcie_gen.has_value());
  FLEET_CHECK_EQ(s.recent.size(), 0u);
  FLEET_CHECK(!s.perf_decode_tok_s.p50.has_value()); // empty window → null, not 0
  FLEET_CHECK(!s.perf_first_token_s.p99.has_value());
  FLEET_CHECK_EQ(s.history.size(), 0u);

  // Serialize on an sshless host so serve[0] is emitted, then assert nulls[] is UNCHANGED.
  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(s);
  col::BoardState bs;
  bs.ts = "00:00:00";
  bs.ts_epoch = 0;
  bs.interval_s = 2;
  bs.status = "degraded";
  bs.hosts = {x1};
  const Json board = reparsed(col::board_to_json(bs, {}));
  const Json& hj = host0(board);
  // ctx_used is still a CORE null (listed). No P13 leaf is listed (quiet emit).
  FLEET_CHECK(nulls_has(hj, "x1.serves[0].ctx_used"));
  FLEET_CHECK(!nulls_has(hj, "x1.serves[0].live_prompt_tokens"));
  FLEET_CHECK(!nulls_has(hj, "x1.serves[0].gpu_clock_mhz"));
  FLEET_CHECK(!nulls_has(hj, "x1.serves[0].cache.parked"));
  FLEET_CHECK(!nulls_has(hj, "x1.serves[0].perf.decode_tok_s.p50"));

  // The new keys are PRESENT-but-null in the body (never omitted): the schema shape is stable.
  const Json& sv = hj.find("serves")->as_array()[0];
  FLEET_CHECK(sv.find("live_prompt_tokens") != nullptr && sv.find("live_prompt_tokens")->is_null());
  FLEET_CHECK(sv.find("recent") != nullptr && sv.find("recent")->is_array());
  FLEET_CHECK_EQ(sv.find("recent")->as_array().size(), 0u);
  FLEET_CHECK(sv.find("history") != nullptr && sv.find("history")->is_object());
  FLEET_CHECK(sv.find("perf") != nullptr && sv.find("perf")->is_object());
  FLEET_CHECK(sv.find("cache") != nullptr && sv.find("cache")->is_object());
  // perf.decode_tok_s.p50 present + null; cache.parked present + null.
  FLEET_CHECK(sv.find("perf")->find("decode_tok_s")->find("p50")->is_null());
  FLEET_CHECK(sv.find("cache")->find("parked")->is_null());
}

// 18 — history passthrough shape on the wire: hole stays a null (sparkline gap), not dropped, not
//      invented; only the kHistoryKeys appear; each is an array. Also that a non-array history
//      value is treated as absent (tolerant), never a refusal.
FLEET_CASE(collector, serve_parity_history_wire_shape_tolerant) {
  fleet::config::ServeSpec sp;
  sp.port = 8080;
  sp.url = "http://10.255.0.3:8080";
  const col::ServeRow s = col::serve_row_from_body(sp, true, 200, kMetricsParity);
  col::HostEntry x1 = ready_host("x1");
  x1.sshless = true;
  x1.serves.push_back(s);
  col::BoardState bs;
  bs.ts = "00:00:00";
  bs.ts_epoch = 0;
  bs.interval_s = 2;
  bs.status = "degraded";
  bs.hosts = {x1};
  const Json board = reparsed(col::board_to_json(bs, {}));
  const Json* hist = host0(board).find("serves")->as_array()[0].find("history");
  FLEET_CHECK(hist != nullptr && hist->is_object());
  const Json* gu = hist->find("gpu_util");
  FLEET_CHECK(gu != nullptr && gu->is_array());
  FLEET_CHECK_EQ(gu->as_array().size(), 6u);
  // Element 4 was a JSON null in the fixture ([0,1,2,3,null,5]) → must serialize as null (a
  // hole), not a fabricated 0.
  FLEET_CHECK(gu->as_array()[4].is_null());
  FLEET_CHECK(gu->as_array()[0].is_number());
  // disk_write_mb never scraped.
  FLEET_CHECK(hist->find("disk_write_mb") == nullptr);

  // Tolerance: history.gpu_util is a wrong type (object not array) → series treated ABSENT.
  const col::ServeRow bad = col::serve_row_from_body(
      sp, true, 200,
      R"JSON({"engine":{"model":"m","context":8,"vram_free_mib":1},)JSON"
      R"JSON("live":{"state":"idle"},"totals":{"requests":0},)JSON"
      R"JSON("hardware":{"gpu_util":0,"gpu_temp":0,"gpu_power":0},)JSON"
      R"JSON("history":{"gpu_util":{"not":"anarray"},"cpu":[1,2,3]}})JSON");
  FLEET_CHECK(bad.ok);
  bool gpu_util_present = false, cpu_present = false;
  for (const col::ServeHistorySeries& ser : bad.history) {
    if (ser.key == "gpu_util")
      gpu_util_present = true;
    if (ser.key == "cpu")
      cpu_present = true;
  }
  FLEET_CHECK(!gpu_util_present); // wrong-kind series dropped, not refused
  FLEET_CHECK(cpu_present);
}

// The probe-fail ring event must carry WHY a probe exited nonzero, bounded. sshx returns
// a nonzero remote exit as Code::RemoteError with detail "exit <status>" (core/sshx.hpp:54-59,
// sshx.cpp:483-487); the command's stdout/stderr is returned through exec's separate out-param,
// never through Result::detail. The ring is public to any token holder, so only a well-formed,
// short "exit <digits>" hint may ride the event code — that is what separates a missing probe
// (exit 127) from a crash — and any other detail is dropped rather than echoed.
FLEET_CASE(collector, probe_fail_code_forwards_only_a_bounded_exit_hint) {
  fleet::Result miss;
  miss.code = fleet::Code::RemoteError;
  miss.detail = "exit 127";
  const std::string miss_code = col::probe_fail_code(miss);
  FLEET_CHECK(miss_code.find("REMOTE_ERROR") != std::string::npos);
  FLEET_CHECK(miss_code.find("exit 127") != std::string::npos);

  // No detail -> the bare code, nothing invented after it.
  fleet::Result bare;
  bare.code = fleet::Code::RemoteError;
  const std::string bare_code = col::probe_fail_code(bare);
  FLEET_CHECK_EQ(bare_code, std::string("REMOTE_ERROR"));

  // Oversized detail cannot reach the ring: the bound drops it whole, so the event
  // carries no slice of it.
  fleet::Result huge;
  huge.code = fleet::Code::RemoteError;
  huge.detail = std::string(4096, 'A');
  const std::string huge_code = col::probe_fail_code(huge);
  FLEET_CHECK_EQ(huge_code, std::string("REMOTE_ERROR"));

  // Free text that merely resembles a remote reply or a secret read cannot reach the
  // ring either: kept short so this pins the shape rejection, not just the size bound.
  fleet::Result prose;
  prose.code = fleet::Code::RemoteError;
  prose.detail = "command not found";
  const std::string prose_code = col::probe_fail_code(prose);
  FLEET_CHECK_EQ(prose_code, std::string("REMOTE_ERROR"));

  // The "exit" prefix alone is not enough: a non-numeric remainder is dropped.
  fleet::Result shaped;
  shaped.code = fleet::Code::RemoteError;
  shaped.detail = "exit not-a-number";
  const std::string shaped_code = col::probe_fail_code(shaped);
  FLEET_CHECK_EQ(shaped_code, std::string("REMOTE_ERROR"));
}
