#pragma once
// MODULE 3 — fleet board collector (fleet-cpp, C++23). Linux/POSIX only.
//
// Owns the whole scrape loop that feeds the one-page fleet board (docs/PLAN.md §6 A0,
// docs/PLAN.md:320 (the board-shape block, elided: see that pointer) and publishes the last-good snapshot for the HTTP/MCP handler
// threads. Nothing here prints; the control server owns the process surface.
//
// THREAD CONTRACT (the load-bearing part; full argument in notes.md §4):
//   * ONE collector thread owns every sshx::Session and every fleet::httpclient call.
//     No other thread may touch either API, so libssh2's "serialize per session" rule and
//     the client's blocking design never need cross-reasoning.
//   * The published cache (BoardState) and the event ring are guarded by their own mutexes.
//     Handler threads (httpsrv worker threads) ONLY call snapshot()/events_after(), which
//     copy out of mutex-guarded memory and perform no I/O — a handler can never block on
//     the network, and a slow box cannot slow down /api/board.
//   * host_exec from the MCP route is HANDED OFF to the collector thread (request_exec).
//     The handler thread blocks on a condition variable until the result lands or its own
//     deadline expires; the sshx call still happens on the collector thread. Consequence,
//     stated honestly: an exec delays the scrape loop by up to its timeout, so one host may
//     show one extra tick of age. Chosen deliberately over a second thread owning sshx.
//
// HONESTY CONTRACT (docs/PLAN.md §7, honesty.hpp:26-27):
//   * null = unobserved, a number = observed. Every null scalar in a published host entry
//     also appears in that entry's "nulls" path list, so the page cannot paint a hole as a
//     zero and a reader can tell "not measured" from "measured zero" without the schema.
//   * Reachability is the sshx state ladder mapped 1:1 onto board state strings; an
//     authentication failure is never published as "ready" (docs/PLAN.md:127).
//   * A garbage probe/serve body changes NOTHING except an event row. Last-good stays.
//
// UNIT-TESTABILITY: every rule the board encodes is a free function or a small class below
// (board_state, exec_forbidden, merge_probe_json, serve_row_from_body, synthesize_serve_gpu,
// apply_staleness, board_status, format_hms, EventRing, board_to_json,
// memory_slot_from_body). They do no I/O, so
// src/tests/test_collector.cpp exercises them with embedded fixtures and an injected clock.
// The Collector class is the I/O shell around them; its own tests are the live drill.

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "core/auth.hpp"   // fleet::auth::load_token (the SAME module the gate uses)
#include "core/config.hpp"   // fleet::config::{BoardConfig,HostCfg,ServeSpec}
#include "core/honesty.hpp"  // fleet::Result, fleet::Code
#include "core/json.hpp"     // fleet::Json (strict parse of probe + /metrics bodies)
#include "core/sshx.hpp"     // fleet::sshx::{Session,State,Endpoint}

namespace fleet::collector {

// Milliseconds since the Unix epoch. Injected so staleness math and event timestamps are
// testable: the unit tests hand in a counter, the process hands in system_now_ms.
using NowFn = std::function<uint64_t()>;

// Real clock (CLOCK_REALTIME, ms). The board's ts/ts_epoch come from this.
uint64_t system_now_ms();

// ---- fixed tunables (single source of truth, all cited) ------------------
inline constexpr std::size_t kEventCap = 500;       // ring 500 (docs/PLAN.md:127)
// Identical consecutive failures repeat into the ring once every N occurrences (decision D-10):
// the ring is ONE shared history, so a single looping failure must not erase every other host's
// past. Now enforced per lane — see FailLane below.
inline constexpr std::uint64_t kFailRepeatEvery = 10;
inline constexpr int kStaleTicks = 3;               // > 3 ticks → gray + age stamp (docs/PLAN.md:320)
inline constexpr int kProbeExecTimeoutMs = 1500;    // probe exec cap (the probe itself sleeps ~0.5 s)
inline constexpr int kServeTimeoutMs = 800;         // GET /metrics deadline (brief; core/http_client.hpp:76)
inline constexpr std::size_t kServeMaxBody = 1024 * 1024;
// P13-B (A0.2 monitor parity) serve-row enrichment caps. N is the config default (docs/PLAN.md
// P13 row: "requests-recent (last N, N from config default 12)") — a single module constant here,
// NOT a per-host TOML key: a per-host knob would mean editing strict-TOML config.{hpp,cpp} and the
// operator-owned config/board.toml, both outside this lane's TU scope. The live X1 feed ships a
// 12-long requests[] window today, so N=12 matches what the serve itself answers with; the cap only
// bites if a future serve ships more. Deviation documented in notes.md §D2.
inline constexpr std::size_t kRecentRequests = 12;
// One sparkline per key, capped at kHistoryCap samples (the feed publishes 60-long history[]
// arrays; the cap is a trust bound on a hostile body, not a shorter window than the serve gives).
inline constexpr std::size_t kHistoryCap = 60;
// The serve-published history keys the parity sparklines draw (design notes §D3). Anything else the
// serve puts in history[] (disk_write_mb, prefill_tok_s_mean, …) is NOT scraped: the web draws the
// six below, and scraping keys nobody renders would ship bytes for no board fact.
inline constexpr const char* const kHistoryKeys[] = {
    "gpu_util", "gpu_temp", "gpu_power", "gpu_clock_mhz", "tok_s", "cpu"};
inline constexpr int kSshConnectTimeoutMs = 1000;   // raw TCP rung of the ladder
inline constexpr int kSshHandTimeoutMs = 2000;      // libssh2 handshake + publickey auth
inline constexpr int kExecTimeoutMs = 5000;         // MCP host_exec bound
inline constexpr int kExecWaitMarginMs = 1000;      // handler-side patience beyond the sshx cap
inline constexpr int kRetryTicks = 3;               // ladder pass cadence when not ready
                                                    // (and the freshness cadence for hosts
                                                    // whose policy forbids exec — see §5)
// LADDER-ONLY STALENESS FLOOR (ruling 2026-12-01, measurement same day). A host whose POLICY
// forbids exec is refreshed only by the ssh ladder pass, and that pass runs every kRetryTicks
// TICKS — not every interval. MEASURED ON THE NUC (notes.md §14, GATE A): with 8 hosts scraped
// serially (ssh dials + HTTP scrapes on one thread) the loop period is 3-5 s of wall time even
// though config/board.toml says interval_s = 2, so 3 ticks is 9-15 s and the 3×interval (6 s)
// cap made perfectly healthy boxes read `stale` roughly half the time — age_s swinging 0→7/8.
// A flag that cries wolf trains the operator to ignore it, so for ladder-only hosts the cap is
// max(kStaleTicks × kRetryTicks × interval_s, kLadderFloorS). Probe-driven hosts keep
// kStaleTicks × interval_s unchanged, because for them the cadence genuinely IS the tick.
// age_s stays the raw gap everywhere: only the interpretation constant changes.
inline constexpr int kLadderFloorS = 30;            // never call a re-proved box stale before 30 s
inline constexpr std::size_t kExecQueueDepth = 8;   // hand-off queue depth (QueueFull beyond it)
// Compiled probe shipped to remote hosts (docs/PLAN.md:115, the fleet-probe row; uploaded by the operator's
// install step — the collector only executes what is already there).
inline constexpr const char* kProbePath = "/home/yonneh/.fleet/fleet-probe";
// The FALLBACK synthetic gpus[] name for a transport=="none" host whose GPU is only visible
// through its serve scrape (rule (e); "serve-gpu" is the name the board shows, nothing on X1
// is called that, so a human sees at once where the number came from). RULING 2: when the
// serve publishes hardware_static.gpu_name the row carries THAT name verbatim, and this
// constant is what is used when it does not. It is no longer the identity of the synthetic
// row — see GpuRow::synth_serve_gpu.
inline constexpr const char* kSynthGpuName = "serve-gpu";
// ---- memoryd probe (the P3 memory slot; docs/PLAN.md:320) -------------
// The ruled memoryd endpoint (PLAN OQ-01 ruling: 10.255.0.9:9121, LAN address with an
// owner). COMPILED constants, following the kProbePath precedent above: a board.toml key
// would require touching the strict config loader (core/config.cpp refuses unknown keys).
// [LEAD-RULED 2026-12-02 — P4-boardpoll-OQ-01]: COMPILED is the ruling — the strict loader
// stays untouched, relocation is deliberately a code change (rare by design). The same
// round of rulings pinned the address gate (OQ-06) and the every-tick cadence (OQ-07).
// Timeout/body cap deliberately REUSE the serve scrape's (800 ms / 1 MiB): a status probe is
// a serve scrape with a different path and a credential.
inline constexpr const char* kMemorydHost = "10.255.0.9";
inline constexpr int kMemorydPort = 9121;
inline constexpr const char* kMemorydPath = "/status";
// THE ONE DEV KNOB, and it is NOT a new key: [memory] memory.host / memory.port already
// exist in the strict loader (core/config.hpp:44-57, parsed and range-checked at
// core/config.cpp:417-447) — the SAME config mechanism every other endpoint here uses (a
// serve dials rt.cfg.host and rt.cfg.serve.port, collector.cpp:1374). The ruled OQ-01
// constants above stay the DEFAULT and the ruling is unchanged by construction: the
// accessors below return them unless the board file actually WROTE a [memory] table, which
// is the only thing that sets config::Memory::configured (core/config.hpp:52-57; set at
// core/config.cpp:447). Absent table = "no opinion" = the ruled LAN address with an owner;
// present table = an explicit choice, so a dev session on X1 relocates the probe by writing
// memory.host = "127.0.0.1" in its own board file. Nothing else in this file reads the bit.

// [D-10 FIX round9, 2026-12-02] The memory-slot lane emits on TRANSITION ONLY: the first
// observation of a state (first-fail included) and every ok<->fail flip emit; a repeat of
// the state already seen is SILENT — no per-tick fail traffic while memoryd stays down,
// whatever code the individual refusals carried. Recovery-ok emits once. This mirrors the
// committed set_state law ("only transitions are events", collector.cpp) and keeps the
// event ring a transition log; the CARD (HostEntry::memory) still carries every tick's
// honest truth, code and message included, so nothing observed is lost — only the repeat
// is silent. (Serve/probe keep their own deduped repeat lanes untouched; this ruling is
// the memory slot's.) Pure so the law is directly testable — the mapper above set that
// precedent.
inline bool memory_lane_emit(bool& have_seen, bool& ok_seen, bool ok) {
  if (!have_seen || ok_seen != ok) {
    have_seen = true;
    ok_seen = ok;
    return true;
  }
  return false;
}

// [FLOOD FIX 2026-12-04, nucops §6] ONE dedupe lane PER (host, lane) — not one per host.
//
// WHY, measured, not guessed: the pre-fix HostRt held a single `last_fail_key`/`last_fail_repeat`
// pair shared by the serve, probe, probe_bad and memory lanes, and its own comment said that slot
// was "Reset by any success or state move". On the live board that was fatal for exactly one host:
// um780's probe merged every tick (a success) while its /metrics answered garbage (a stable
// failure). The probe's success cleared the shared key each tick, so the next serve failure looked
// like a FIRST occurrence, its repeat counter restarted at 0, and the D-10 1-in-10 throttle never
// advanced past 1 — every serve failure travelled. Ring census during the flood: 497 of 500 rows
// were the single key serve|fail|bad_json, consecutive, longest identical-key run 177, 0.40 rows/s
// against a 2 s tick; a working throttle keeps 53 of those 500. The memory lane's own flags
// (have_mem_seen/mem_ok_seen, above) already had the separation this needs; the dedupe half of the
// same struct contradicted them, and the shared half is what ran.
struct FailLane {
  std::string key;       // the last failure signature THIS lane emitted
  std::uint64_t repeat = 0;  // consecutive repeats of that key since the key was set
  bool have = false;     // this lane has emitted at least once (first occurrence always travels)
};

// The lanes sharing one host's runtime. `count` sizes the array; `other` catches any verb not
// listed so a future lane degrades to its own slot rather than colliding with a named one.
enum class FailLaneId { serve = 0, probe, probe_bad, memory, other, count };

inline FailLaneId fail_lane_of(std::string_view verb) {
  if (verb == "serve") return FailLaneId::serve;
  if (verb == "probe") return FailLaneId::probe;
  if (verb == "probe_bad") return FailLaneId::probe_bad;
  if (verb == "memory") return FailLaneId::memory;
  return FailLaneId::other;
}

// true = this failure row travels. First occurrence of a key always emits; an identical repeat
// emits once every kFailRepeatEvery occurrences; a change of key resets THIS lane and only this
// lane. Pure, like memory_lane_emit above, so the law is directly testable — and a lane never
// touches another lane's state, which is the whole point of the fix.
inline bool fail_lane_emit(FailLane& lane, const std::string& key) {
  if (!lane.have || lane.key != key) {
    lane.have = true;
    lane.key = key;
    lane.repeat = 0;
    return true;
  }
  if (++lane.repeat % kFailRepeatEvery != 0u) return false;
  return true;
}

// ---- board data model, mirroring the BINDING /api/board shape -------------
// (docs/PLAN.md:320, quoted verbatim in notes.md §1). std::optional marks "may be
// null"; a present std::optional is always an OBSERVED value.
struct CpuInfo {
  std::optional<std::string> model;   // probe "cpu_model"
  std::optional<uint64_t> cores;      // probe "cpu_cores"
  std::optional<double> load_pct;     // probe "load_pct"
  std::optional<int64_t> clock_mhz;   // probe "clock_mhz"
  std::optional<double> temp_c;       // probe kv_d<1>("temp_c") — ONE-DECIMAL double, measured in
                                      // probe.cpp (kv_d<1>(o, first, "temp_c", temp_c)). GPU temps
                                      // are the integer ones (probe kv_i), and GpuRow::temp_c
                                      // stays int64 to match as-read.
  std::optional<double> power_w;      // probe "power_w"
};

struct MemInfo {
  std::optional<double> used_gib, total_gib, swap_used_gib;
};

struct DiskRow {
  std::string mnt;
  std::optional<double> used_gib, total_gib;
  std::optional<int64_t> pct;
};

struct NetRow {
  std::string iface;                    // schema key is "if"
  std::optional<double> rx_mibs, tx_mibs;
  // The schema carries "link"; the probe does not observe link state, so this stays an
  // honest null and its path lands in the host entry's nulls list.
  std::optional<std::string> link;
};

struct GpuRow {
  std::string name;
  std::optional<int64_t> util_pct, mem_used_mib, mem_total_mib, temp_c, fan_pct;
  std::optional<double> power_w;
  // INTERNAL — not a schema key (docs/PLAN.md:320 for the elided gpus[] key set) and never
  // serialized. Marks the row synthesize_serve_gpu OWNS. Since RULING 2 that row carries the
  // card's real name when the serve publishes one, so kSynthGpuName is only the FALLBACK
  // spelling and can no longer be the key by which the update-in-place / vanish rule finds its
  // own row: ownership, not naming, is what makes "exactly one synthetic row, refreshed every
  // tick, removed when the serve is not ok" hold. A row that does not carry this flag is a
  // measured row and synthesis must never touch it.
  bool synth_serve_gpu = false;
};

// P13-B serve-row enrichment structs (A0.2 monitor parity). All are OPTIONAL on ServeRow: a serve
// that does not publish a block leaves it absent and the schema serializes the honest empty form,
// never an invented row. Every leaf reads through the SAME tolerant readers as RULING 2 (absent /
// null / wrong-kind / out-of-range → unobserved), so none of this can turn a live serve into a dead
// one — the "serve ok" decision is made ONLY by the strict reads in serve_row_from_body.

// One row of the Recent Requests table: a single entry from the serve's requests[] window.
// `time` is the serve's own epoch seconds (float); the web formats it (G17: display only, the
// collector never shortens or reformats it). Every column null-tolerant — a missing figure is a
// gray dash, not a zero.
struct ServeRequestRow {
  std::optional<std::string> id;
  std::optional<double> time;
  std::optional<std::string> finish;
  std::optional<int64_t> prompt_tokens, reused, output_tokens;
  std::optional<double> first_engine_token_s, decode_tok_s, duration_s, hit_rate;
};

// One p50/p95/p99 triple (design §D1: computed COLLECTOR-side from the shipped requests[] window,
// nearest-rank). A metric whose sample set is empty leaves all three null (honest, not 0).
struct ServePctl {
  std::optional<double> p50, p95, p99;
};

// The Conversation cache block, the six facts the parity card draws. Numbers only (no last_* prose
// fields: G15 zero-prose, and they are not board facts). budget_mib is a published number, not the
// "cache MiB in use" the old ctx_used law refused — this is a budget, read verbatim.
struct ServeCache {
  std::optional<bool> enabled;
  std::optional<int64_t> budget_mib, slots, parked, evictions, parks, restores;
};

// A passthrough sparkline series (design §D3): the serve's own history[key], copied value-for-value.
// A non-number / non-finite element is stored as NaN and serializes to a JSON null (json.hpp:62),
// preserving the array's alignment as a sparkline HOLE rather than a fabricated point. `key` is one
// of kHistoryKeys; an absent series is NOT added here at all (the web then falls back to client
// successive-fetch accumulation — the untouched A0 law).
struct ServeHistorySeries {
  std::string key;
  std::vector<double> vals;
};

// One serve scrape of GET http://<host>:<port>/metrics. ctx_used is ALWAYS null: strata
// publishes no used-context figure (docs/serves.md:25-26 lists cache MiB and
// conversation_cache.*, never a token count) — see notes.md §6, honest null by rule.
struct ServeRow {
  int port = 0;
  std::string url;                 // from cfg.serve.url; never synthesized (core/config.hpp:12-17)
  bool ok = false;                 // false = no usable /metrics answer THIS tick
  std::optional<std::string> model, live_state;
  std::optional<int64_t> requests;
  // Declared because the BINDING schema has the key; NOTHING in this module ever assigns it
  // (strata publishes no used-context figure — rationale at the struct comment and in
  // serve_row_from_body). Its path is listed in nulls instead.
  std::optional<int64_t> ctx_used;
  std::optional<int64_t> ctx_size, vram_free_mib, gpu_util_pct, gpu_temp_c;
  std::optional<double> gpu_power_w;
  // RULING 2: strata also publishes hardware_static.gpu_name and hardware.gpu_mem_used /
  // gpu_mem_total IN BYTES. These three fields exist to feed the synthetic gpus[] row (see
  // synthesize_serve_gpu); bytes→MiB is arithmetic on a published number, not a measurement.
  // They are NOT serialized: the serves[] key set is pinned by docs/PLAN.md:320, and the
  // card's name/memory belongs on the gpus[] row, where the board already reads it.
  std::optional<std::string> gpu_name;
  std::optional<int64_t> gpu_mem_used_bytes, gpu_mem_total_bytes;

  // ---- P13-B monitor-parity block (additive; existing keys above UNTOUCHED in order) ----
  // live.prompt_tokens — the Context dial's numerator (the web divides it by ctx_size, the same
  // arithmetic the existing Ctx Fill cell already does via pct(); design §D4, no new collector-side
  // derivation). Distinct from ctx_used, which STAYS null by its standing law.
  std::optional<int64_t> live_prompt_tokens;
  // GPU clocks + PCIe generation for the clocks line (hardware.* published numbers, verbatim).
  std::optional<int64_t> gpu_clock_mhz, gpu_clock_max_mhz, gpu_mem_clock_mhz, gpu_pcie_gen;
  // Percentiles over the requests[] window we also ship (collector-side, §D1). Always serialized as
  // an object; inner nulls listed like the memory slot. Empty window → all nine leaves null.
  ServePctl perf_decode_tok_s, perf_first_token_s, perf_duration_s;
  // Recent Requests table: the newest min(N, size) requests[], feed order (newest-first).
  std::vector<ServeRequestRow> recent;
  // Conversation cache card (absent → serialized as an object of nulls, like the memory slot).
  std::optional<ServeCache> cache;
  // Sparkline source arrays, bounded to kHistoryKeys and kHistoryCap. Empty vector → "history":{}.
  std::vector<ServeHistorySeries> history;
  // Why ok==false ("timeout", "http 404", "not a JSON object", …). Never wire bytes
  // (log-injection policy, same rule as httpsrv/notes). Absent when ok==true.
  std::optional<std::string> fail_detail;
};

// The memory:null slot's payload (docs/PLAN.md:320). The slot is an OBJECT only when
// this host IS the memoryd box: absent (std::nullopt) means "not the memoryd host" and the
// slot serializes as the bare null it is today, byte for byte. On the memoryd host the slot
// is ALWAYS an object once the loop has run — including the credential-missing case, which
// is a DEGRADED slot {ok:false, code:"no_token"} and never a null ([LEAD-RULED 2026-12-02 —
// P4-boardpoll-OQ-04]: a null would assert "no memoryd here", false in that state). A
// PRESENT slot is this tick's observation, ok or not: a failed probe is a DEGRADED CARD,
// never a dropped board (the scrape does not touch host state). Field names below the top
// level mirror the FLAT shape web/app.js already renders (:288-295 t0..t4/queue_depth);
// "fold" is memoryd's fold_check.code and "measured_at" memoryd's own stamp, carried verbatim
// so a reader can tell a stalled answer from a fresh one.
struct MemorySlot {
  bool ok = false;
  std::string code;  // "OK" | fleet::to_string(Code) | "http_<n>" | "bad_json"
  std::string message;  // short refusal for a human; NEVER a token (auth's own law)
  std::optional<int64_t> t0;  // /status tiers.t0_fuel ([LEAD-RULED 2026-12-02 — P4-boardpoll-
                              // OQ-03]: NOT queue.depth; depth is its own displayed fact)
  std::optional<int64_t> t1, t2, t3, t4;
  std::optional<int64_t> queue_depth, queue_max;  // /status queue.*
  std::optional<std::string> fold;                // /status fold_check.code
  std::optional<std::string> measured_at;         // /status measured_at, verbatim
};

// A published host card. `state` is a board state string (see board_state()); it is never
// null because the ladder always answers with something ("down" is an observation too).
struct HostEntry {
  std::string id, name, role, os;
  std::string state = "down";
  bool sshless = false;            // cfg.transport == "none" (no ssh coords, serve only)
  bool stale = true;
  std::optional<uint64_t> age_s;   // age of the last full update; null until the first one
  std::optional<int64_t> up_s;
  CpuInfo cpu;
  MemInfo mem;
  std::vector<DiskRow> disk;
  std::vector<NetRow> net;
  std::vector<GpuRow> gpus;
  std::vector<ServeRow> serves;
  std::optional<MemorySlot> memory;  // the P3 slot; nullopt serializes as today's null
  uint64_t last_full_ms = 0;       // last tick that produced an authoritative observation
  bool have_full = false;          // ...and whether there ever was one
};

// One event row (docs/PLAN.md:320 for the elided Time/Status/Host/Verb/Duration row). `code` is
// fleet::to_string(Code) for transport-level outcomes, a short token ("bad_json",
// "http_404") for parse/status refusals, and "" when nothing failed (a plain transition).
struct EventRow {
  // CONTRACT A (web audit): the cursor is NUMERIC. `seq` is assigned by EventRing::push:
  // seeded ONCE at construction (addendum 3 — boot epoch seconds, so a persisted cursor
  // survives a restart), then +1 per event for the life of the collector. Never re-derived
  // from the clock per row, never reset mid-boot, never reused. ts is display-only.
  uint64_t seq = 0;
  std::string ts;          // "HH:MM:SS" UTC — display only, never compared for ordering
  std::string status;      // "ok" | "fail" | a pinned board state string | "bad"
  std::string host;        // host id; "" for process-level events
  std::string verb;        // "state" | "serve" | "probe" | "probe_bad" | "memory" | "exec" | "start"
                           // ("memory" is the ruled word — P4-boardpoll-OQ-09: it matches the
                           // board.json slot; the card's header label "memoryd" is separate)
  int64_t dur_ms = 0;      // 0 when the action had no measured duration
  std::string code;
};

// The published snapshot: exactly what /api/board serializes (minus events, which the
// caller pulls from the ring so both views can be read independently).
struct BoardState {
  std::string ts;                  // "HH:MM:SS"
  int64_t ts_epoch = 0;            // seconds
  std::string status = "degraded"; // "ok" | "degraded" (board_status())
  std::vector<HostEntry> hosts;
  int interval_s = 2;
};

// ---- pure rules (no I/O; unit-tested) ------------------------------------

// sshx ladder rung -> board state string. The vocabulary is PINNED by docs/PLAN.md:127
// (the web page colors dots off exactly these strings), so this mapping is a contract:
//   ready       -> "ready"      (port open AND authenticated)
//   auth_failed -> "auth"       (daemon answered, credential rejected — never "ready")
//   refused     -> "refused"    (host up, nothing bound)
//   filtered    -> "filtered"   (answers pings, port times out)
//   down        -> "down"
//   error       -> "error"      (unclassifiable rung; the collector still retries next tick)
// HONEST GAP, stated plainly: the pinned vocabulary also contains "listening" (TCP open,
// handshake incomplete). sshx v1 cannot observe that rung — a stalled handshake is
// reported as error after its timeout (core/sshx.hpp:42-45) — so v1 NEVER emits
// "listening". It is never fabricated just to fill the legend.
const char* board_state(sshx::State s);

// POLICY TABLE (hard law, see notes.md §5): true = never exec on this host.
//   * id "r9": operator walled-garden law — read-only by default; no builds, installs,
//     config edits, files, or service actions without an explicit operator instruction for
//     that task (docs/serves.md:13).
//   * os == "windows": no windows probe binary exists yet, so an exec would run a Linux ELF
//     on cmd.exe. The state still comes from the ladder; only the probe exec is skipped.
//   * transport == "none": the host has no ssh coords at all (core/config.hpp:19-26), so an
//     exec is not merely forbidden, it is impossible.
// `why` gets the refusal sentence (honesty.hpp:26-27 wants a next step, and host_exec
// returns it verbatim to the MCP caller).
bool exec_forbidden(const config::HostCfg& h, std::string& why);

// Parse one probe stdout (fleet-probe's single JSON line) into `h`, replacing cpu/mem/disk/
// net/gpus/up_s on success ONLY. Strict parse (fleet::Json::parse); any violation, any
// non-object, any wrong-typed field -> returns false and touches NOTHING (last-good stays),
// with `why` naming the offending field for the caller's "probe_bad" event. Unknown keys are
// ignored, so the probe may grow before the collector does.
// One rule, stated plainly: a successful update sets EVERY mapped field to what that line
// says — a null in the fresh line means "not observed now" and therefore replaces the older
// number. A published number is always from the same tick as its neighbours.
bool merge_probe_json(HostEntry& h, std::string_view stdout_text, std::string& why);

// Map one memoryd /status body onto the memory slot (the P3 payload, measured live:
// {"tiers":{"t0_fuel":N,"t1":N,…},"queue":{"depth":N,"max":N},"fold_check":{"code":…},
// "measured_at":"…","scopes":{…},"last_fold_sha256":{…},"window_manager":{…}}).
// STRICT-ISH ON PURPOSE, in the serve-row shape: a body that is not a JSON object, or whose
// "tiers" is absent/not an object, returns false with `why` naming the violation and leaves
// `slot` as a DEGRADED slot (ok==false, all readings null) — the collector publishes that
// slot anyway, because "the answer was garbage" is itself an observation. A well-formed
// object sets ok==true and reads each leaf through the collector's tolerant get_* family,
// so a missing leaf is null (unobserved), never zero. Deliberately NOT carried: scopes map,
// last_fold_sha256 (two 64-hex blobs per view — nothing on the board consumes them), the
// honesty Result's detail/hint, and store_root — a path the page has no use for
// ([LEAD-RULED 2026-12-02 — P4-boardpoll-OQ-05]: NOT shown; the fold state suffices at a
// glance and the sha lives in /status).
bool memory_slot_from_body(std::string_view body, MemorySlot& slot, std::string& why);

// The credential the memoryd scrape PRESENTS, exposed as a pure selector so the selection law
// is testable without a socket or a token byte ([LEAD-RULED 2026-12-04 — memoryd-401 fix];
// the defect was a wrong-field read, so the field choice is what the case must pin).
// It returns MEMORYD's own credential path — `[memory].token_file`, the same 0600 file memoryd
// reads (config.hpp:44-57, config.cpp:402-406) — NEVER the board's inbound `meta.token_file`:
// a gate only ever accepts its own file's bytes (auth.cpp:61-73 token_ok, :84-92 secret_equal).
// NO FALLBACK BY LAW: an empty return means the hop carries no credential, and quietly using
// the board's own secret would re-conflate the two files R4 split (fresh token per daemon) and
// hide the divergence the red card exists to surface. Empty = DEGRADED slot {code:"no_token"}.
const std::string& probe_token_file(const config::BoardConfig& cfg);

// Build one serves[] row from a scrape. transport_ok==false (httpclient !Ok), a non-2xx
// status, or a body that is not a JSON object -> ok==false with every metric null and
// fail_detail naming the reason. Port and url always come from cfg, never from the body.
// A 2xx object that simply lacks a key is ok==true with that metric null: the endpoint
// answered, the figure does not exist. Recognized keys (docs/serves.md:25-26,
// docs/state.md:27-29): engine.model, live.state, totals.requests, engine.context,
// engine.vram_free_mib (top-level vram_free_mib fallback), hardware.gpu_util,
// hardware.gpu_temp, hardware.gpu_power. RULING 2 adds three OPTIONAL fields for the synthetic
// GPU row — hardware_static.gpu_name, hardware.gpu_mem_used, hardware.gpu_mem_total (bytes);
// absent, null, wrong-typed or negative → null, and they never decide ok.
ServeRow serve_row_from_body(const config::ServeSpec& cfg, bool transport_ok, int http_status,
                             std::string_view body);

// Rule (e): a transport=="none" host has no agent, yet its serve already measures the box's
// GPU. Copy serves[0]'s GPU figures into a synthetic gpus[] entry so the board shows X1
// without changing X1 (the deferred-decision line is now docs/PLAN.md:257
// — "serve rows = GET .../metrics scrape (shows X1 with no agent on X1)"). NO-OP for
// ssh-capable hosts: they report their own gpus[], and synthesizing there would double-count.
// Idempotent: a second call does not append a second row — the row is found by its
// synth_serve_gpu flag, refreshed in place, and REMOVED when this tick's serve is not ok.
// A row is added only if the serve row really measured at least one of util/temp/power.
// RULING 2 fills the two memory figures (bytes ÷ 1048576, integer floor; null when the byte
// field is absent) and names the row with hardware_static.gpu_name verbatim, falling back to
// kSynthGpuName ("serve-gpu") when the serve publishes no name. fan_pct stays null: the serve
// publishes no fan.
void synthesize_serve_gpu(HostEntry& h);

// Rule (f): stale when the last full update is older than the host's cap; sets age_s.
// Cap for a PROBE-DRIVEN host: kStaleTicks × interval_s (unchanged — it is refreshed every tick).
// Cap for a LADDER-ONLY host (policy forbids exec, so the ladder pass every kRetryTicks ticks
// is its only freshness signal): max(kStaleTicks × kRetryTicks × interval_s, kLadderFloorS) —
// see the constant's comment for the measurement that forced this. `ladder_only` is computed
// once per host from its config, never from what happened to arrive this tick.
// Never-updated hosts are stale with age_s null (there is no age to print, honestly).
// A clock that went backwards yields age 0 rather than an underflow.
void apply_staleness(HostEntry& h, uint64_t now_ms, int interval_s, bool ladder_only);

// "ok" only when every published host is "ready" AND fresh; anything else is "degraded"
// (rule f). Read strictly on purpose: a fleet where one box answers "auth" or "refused" is
// not an OK fleet, so the test is `state == "ready" && !stale` for every host rather than
// the literal "no host is down or stale" — the literal reading would call an auth-failed
// board healthy. Documented as decision D-9 in notes.md.
const char* board_status(const std::vector<HostEntry>& hosts);

// "HH:MM:SS" from epoch ms, UTC. WHY UTC: the collector's timezone is whatever the NUC
// carries, and event stamps must not depend on it. Display-only by rule (contract A): the
// ordering/cursor of events is `seq`, never this string — lexicographic comparison of
// "HH:MM:SS" wraps at midnight and would silently drop a day of events.
std::string format_hms(uint64_t epoch_ms);

// Strict cursor parse for /api/events?after=<seq>: non-empty, ASCII digits only, no sign,
// no whitespace, no overflow past uint64. Returns false on anything else — the caller then
// answers BadArgs rather than guessing "0" and re-delivering the whole ring.
bool parse_seq(std::string_view text, uint64_t& out);

// The /api/events cursor extracted from the RAW query text. This uses the CANONICAL parser
// (fleet::http::parse_query, refapi/http.hpp:41, implemented http.cpp:164) — there is no
// second query parser anywhere in this module, by ruling: parsing queries is http's job and
// its percent-decode leniency is unit-tested in http's own suite. What lives here is the
// POLICY on top of it, which is ours:
//   present  — an "after" key appeared at all;
//   refused  — it appeared with a value parse_seq will not accept, so the caller answers 400
//              instead of guessing 0 and re-delivering the whole ring;
//   first wins — parse_query keeps wire order and never dedupes, so the first after= rules
//              (a policy choice, stated because it is not a parser property);
//   "after=" (empty value) is NOT a refusal: it means the whole ring, cursor 0.
struct CursorDecision {
  bool present = false;
  bool refused = false;
  uint64_t cursor = 0;
};
CursorDecision events_cursor(std::string_view raw_query);

// Serialize a snapshot exactly per the BINDING shape, appending every null scalar's path
// ("<host_id>.<field.path>", e.g. "x1.gpus[0].power_w") to that host entry's "nulls".
// `events` is the ring view supplied by the caller, so this function stays pure.
Json board_to_json(const BoardState& b, const std::vector<EventRow>& events);

// ---- event ring ---------------------------------------------------------
// Fixed-capacity ring of event rows, oldest -> newest, capped at kEventCap 500
// (docs/PLAN.md:127). The oldest rows are dropped when full and counted in dropped(), so
// "we lost N rows" is a published fact rather than a silent truncation.
//
// IMPLEMENTATION NOTE (deviation from the brief's "vector<deque>", stated loudly): this is
// ONE deque, not one deque per host. after= must answer over a globally ordered timeline
// ("only events strictly after this ts"), and per-host buckets would force a merge that
// cannot preserve that ordering when two hosts share a second. A total cap of 500 is the
// PLAN's law; the bucket split would add a per-host fairness guarantee nobody asked for
// and take the ordering guarantee away. Host filtering, if ever wanted, is a caller-side
// predicate over the same vector.
class EventRing {
 public:
  static constexpr std::size_t kCap = kEventCap;

  // SEED (addendum 3): the default ctor seeds the counter from the wall clock
  // (epoch seconds), so the first row a boot emits carries seq == that boot's epoch seconds
  // and every later row just increments. Why: a client that persisted after=<big seq> from
  // the previous boot would otherwise get NOTHING back until a fresh boot that started at 1
  // climbed past that number. Seeding from the clock makes the cursor restart-safe on the
  // chrony-synced NUC (a new boot always starts above anything an old boot emitted, because
  // time moves forward).
  // HONEST EDGE: if the clock steps BACKWARD by more than the uptime since the last event
  // (or a boot happens before chrony has synced, where epoch seconds are tiny), new rows can
  // land at or below a persisted cursor and look "already seen". The web side has a
  // self-heal for exactly that; this code does not pretend the clock is monotonic.
  // Tests use the explicit-seed ctor for determinism (seed 1 → the first row carries seq 1,
  // so a cursor of 0 still means "everything").
  EventRing();
  explicit EventRing(uint64_t seq_seed);

  // Push one row, assigning e.seq = next_seq_++ (monotonic within a boot; the value the
  // caller put in is overwritten, so no caller can duplicate or skip a number). Drops the
  // oldest row when at capacity, counted in dropped().
  void push(EventRow e);

  // Oldest -> newest, at most kCap rows.
  std::vector<EventRow> snapshot() const;

  // Contract A: rows with seq STRICTLY GREATER than `cursor`, in seq order. cursor 0 means
  // "everything still in the ring". No string comparison is involved anywhere — the audit
  // showed an HH:MM:SS cursor silently drops a day of events at the midnight wrap.
  // HONEST LIMITATION that remains: rows dropped by the 500-cap are unrecoverable through
  // this call; dropped() publishes how many were lost, and the first seq still present in
  // snapshot() shows where the hole starts.
  std::vector<EventRow> after_seq(uint64_t cursor) const;

  // Next seq that push() will assign (0-seq rows in a snapshot mean "never pushed").
  uint64_t next_seq() const { return next_seq_; }

  std::size_t size() const { return rows_.size(); }
  uint64_t dropped() const { return dropped_; }
  void clear();  // empties the rows; seq is NEVER reset (contract A)

 private:
  std::deque<EventRow> rows_;
  uint64_t dropped_ = 0;
  uint64_t next_seq_;  // always set by a ctor (clock-seeded by default; explicit in tests)
};

// ---- the collector (I/O shell; one thread) ------------------------------
class Collector {
 public:
  explicit Collector(config::BoardConfig cfg, NowFn now = &system_now_ms);
  ~Collector();  // stop()

  Collector(const Collector&) = delete;
  Collector& operator=(const Collector&) = delete;
  Collector(Collector&&) = delete;
  Collector& operator=(Collector&&) = delete;

  // Spawn the collector thread. A failure to spawn is reported, never swallowed.
  Result start();
  // Idempotent: sets the stop flag, wakes the loop, joins. After stop() the cache stays
  // readable (last-good), which is what a shutting-down process should serve.
  void stop();
  bool running() const { return running_.load(); }

  // One full scrape pass (network). Public for the live integration drill and the smoke
  // script; the unit suite does NOT call it (it performs I/O).
  void tick();

  // Reader side — the ONLY two calls an httpsrv handler may make.
  BoardState snapshot() const;
  // Numeric cursor (contract A): events with seq > cursor. cursor 0 = whole ring.
  std::vector<EventRow> events_after(uint64_t cursor) const;
  uint64_t events_dropped() const;

  // Ops surface (P12/A1): append one operator-action row from a handler thread. The ring
  // is mutex-guarded and EventRing::push owns the seq law (assign under ring_mu_, monotonic
  // within a boot), so a handler-thread row is as legal as a collector-thread row — this
  // is the SAME emitter, now callable by both, not a second ring. `e.seq` is overwritten
  // by push like always; ts fills itself when empty.
  void push_event(EventRow e);

  // Ops surface: in-process nudge to run a scrape tick early ("Rescan now"). Sets a flag
  // the run loop consumes and wakes it; returns false only when the loop is not running
  // (nothing queued). Worst case on a running loop is a one-interval delay if the notify
  // races the wait — the flag is checked by the predicate either way, so the request is
  // never lost, only possibly late. Honest cost: a tick is the same pass the loop runs by
  // itself; nothing remote is forced beyond a normal tick.
  bool request_tick();

  // MCP host_exec hand-off. Queued for the collector thread (which owns sshx), executed
  // with a kExecTimeoutMs cap on the sshx call, and the caller waits up to that plus
  // kExecWaitMarginMs. Refusals, in order: unknown id → BadArgs naming the known ids
  // (docs/PLAN.md:131 "no defaultHost"); policy table → CapabilityUnavailable carrying the
  // operator rule; empty command → BadArgs; queue full → QueueFull; wait deadline →
  // Timeout saying the remote may still be running. timeout_ms is honored but CLAMPED to
  // kExecTimeoutMs, because "bounded 5 s" is the contract, not a default.
  // stdout_out is cleared on entry and filled only on Ok.
  Result request_exec(const std::string& id, std::string_view cmd, int timeout_ms,
                      std::string& stdout_out);

  // The config in force (meta.interval_s feeds /api/board's meta).
  int interval_s() const { return cfg_.meta.interval_s; }

  // The memoryd PROBE target in force: the ruled compiled default (kMemorydHost/kMemorydPort,
  // collector.hpp:116-140) unless the board file wrote a [memory] table. Public for the same
  // reason interval_s() is — it reports the configuration in force, and an operator deciding
  // "why is the memory slot empty" has to be able to see which endpoint was dialed. Read-only,
  // derived from cfg_ only; scrape_memory and the host gate both call these two, so there is
  // exactly one answer to "what did we dial" everywhere in this class.
  std::string memoryd_host() const;
  int memoryd_port() const;

 private:
  struct ExecRequest {  // shared_ptr so a caller that gave up cannot dangle
    std::string id, cmd;
    int sshx_timeout_ms = kExecTimeoutMs;
    std::string stdout_out;
    Result result{Result::fail(Code::Internal, "exec never ran",
                               "collector thread did not pick the request up")};
    bool done = false;
    bool abandoned = false;  // caller's wait expired: do not spend a tick on it
  };

  // Per-host runtime state, MUTABLE BY THE COLLECTOR THREAD ONLY (no locks: no other
  // thread ever touches it).
  struct HostRt {
    config::HostCfg cfg;
    sshx::Session session;        // persistent across ticks; re-dialed per the cadence rules
    bool have_connect = false;    // connect() has been attempted at least once
    int ticks_since_try = 0;      // ticks since the last ladder pass
    bool serve_ok_seen = false;   // for serve ok/fail flip detection
    bool have_serve_seen = false;
    // The memoryd probe's own lane (never shared with the serve lane: one box may have a
    // healthy serve and a dead memoryd, and the flips must not mask each other).
    bool have_mem_seen = false;
    bool mem_ok_seen = false;
    // Loaded ONCE on the first memory scrape of this host's life — the ctor and the
    // scrape loop stay I/O-light for every host that is not the memoryd box, and a
    // missing/unreadable token file is decided by auth::load_token (fail-closed, message
    // names the PATH only) exactly once instead of every 2 s tick.
    bool mem_token_tried = false;
    std::string mem_token;        // the secret lives ONLY here; never copied to an event
    // Set ONCE from config in the ctor: this host's POLICY forbids exec, so a ladder pass is
    // the best full update it can ever get and it gets the ladder-only staleness cap
    // (kLadderFloorS, see the constant). Transport=="none" hosts are NOT ladder-only — their
    // serve scrape runs every tick, so they keep the probe-side cap.
    bool ladder_only = false;
    // Identical-failure dedupe (decision D-10), ONE SLOT PER LANE: the last failure signature
    // this lane emitted and how many times in a row it repeated. A success clears only the lane
    // that succeeded (see the sites in collector.cpp); only a state move resets all of them,
    // because a state move invalidates what every lane was comparing against. The pre-fix single
    // shared pair is what let a healthy probe lane erase a failing serve lane's throttle —
    // FailLane's comment carries the measured flood.
    FailLane fail_lanes[static_cast<std::size_t>(FailLaneId::count)];
    FailLane& lane(FailLaneId id) { return fail_lanes[static_cast<std::size_t>(id)]; }
    void reset_lane(FailLaneId id) { fail_lanes[static_cast<std::size_t>(id)] = FailLane{}; }
    void reset_all_lanes() {
      for (FailLane& f : fail_lanes) f = FailLane{};
    }
  };

  void run_loop();
  void drain_exec();  // service queued exec requests (collector thread only)
  void scrape_host(HostRt& rt, HostEntry& e, uint64_t now_ms);
  void scrape_serve(HostRt& rt, HostEntry& e);
  // The memoryd probe, run from scrape_host BEFORE the transport branches: it is a plain
  // LAN HTTP GET and has nothing to do with ssh, so a transport=="none" memoryd box would
  // still be polled. It NEVER calls set_state (honest-partial: a dead memoryd degrades the
  // card, it does not drop the host, and board_status cannot flip because of it).
  void scrape_memory(HostRt& rt, HostEntry& e);
  void publish(BoardState snap);
  void event(EventRow e);  // ring append under ring_mu_; collector thread only
  void set_state(HostRt& rt, HostEntry& e, std::string st, int64_t dur_ms,
                 const std::string& code);
  // Failure event with the identical-repeat dedupe lane (D-10): first occurrence always
  // travels, an identical repeat only every 10th time, any change of verb/status/code
  // resets the lane. Keeps one broken box from erasing 500 rows of shared history.
  void fail_event(HostRt& rt, const HostEntry& e, const char* verb, const char* status,
                  const std::string& code, int64_t dur_ms);
  void touch_full(HostEntry& e, uint64_t now_ms);
  size_t index_of(const std::string& id) const;
  std::string ids_csv() const;

  config::BoardConfig cfg_;
  NowFn now_;

  std::vector<HostRt> rt_;      // index-aligned with cfg_.hosts; collector-thread only
  std::vector<HostEntry> live_; // published-by-copy entries; collector-thread only

  mutable std::mutex cache_mu_;
  BoardState cache_;

  mutable std::mutex ring_mu_;
  EventRing ring_;

  // Exec hand-off. ONE mutex (q_mu_) guards exec_q_ and each ExecRequest's done/abandoned
  // flags; two CVs because two different parties wait on that one lock. No other lock is
  // ever taken while q_mu_ is held (event()/publish() run outside it), so the lock order
  // cache_mu_ / ring_mu_ / q_mu_ can never cycle.
  std::mutex q_mu_;
  std::condition_variable loop_cv_;  // wakes the collector loop: stop_ or a new request
  std::condition_variable done_cv_;  // wakes a waiting request_exec caller
  std::deque<std::shared_ptr<ExecRequest>> exec_q_;

  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> running_{false};
  // "Rescan now" flag (ops): set by request_tick() from any thread, consumed by the run
  // loop right before it settles into the interval wait. Never reset by request_tick.
  std::atomic<bool> tick_req_{false};
};

}  // namespace fleet::collector
