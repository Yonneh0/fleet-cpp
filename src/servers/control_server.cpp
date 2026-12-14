// MODULE 4 — fleet-control: the control-server process (ships first).
// Linux/POSIX only. One process, one port:
//   GET  /api/board          board snapshot, mutex-guarded cache -> fleet::Json
//   GET  /api/events?after=  ring rows with seq > <seq>   (numeric cursor, contract A)
//   (N3 2026-12-11: the /api/op named-ops surface is RETIRED — host control belongs to
//    control-mcp and this board stays a viewer; a config that still declares [[ops]] is
//    refused at boot by the loader's unknown-key law)
//   GET  /api/memory/claims  P14-3 same-origin proxy -> memoryd GET  /api/claims (query verbatim)
//   GET  /api/memory/trace   P14-3 same-origin proxy -> memoryd GET  /api/trace
//   POST /api/memory/op      P14-3 same-origin proxy -> memoryd POST /api/lifecycle (+ one ring
//   row) GET  /*
//   static web/ (the one-page board, G15 law lives in that page)
//
// WHAT THIS PROCESS DOES NOT DO: it never touches sshx or httpclient itself. Every network
// fact comes from the collector thread (servers/collector.hpp §"THREAD CONTRACT"), and every
// handler below only reads mutex-guarded state or hands a request to the collector. That is
// why /api/board stays fast when a box is refusing connections.
//
// ONE DELIBERATE EXCEPTION (P14-3 — LOUD, and the executor of this pack must understand
// this paragraph before it approves it): the memory proxy adds ONE bounded, SYNCHRONOUS,
// http_client hop to memoryd. Correcting the stale wording here, because it misled me in
// practice: the target is NOT hard-coded to loopback and is NOT "the same box the board
// calls nuc". It is config-driven — [memory] host/port in the board TOML — so the SAME
// binary hops to 127.0.0.1:9121 in a dev session and to the NUC's address in production.
// Measured on X1: pointed at 10.255.0.9 it returned 504 TIMEOUT (NUC offline), and pointed
// at 127.0.0.1 it returned 200 with real claims. The bounded part is the payload surface
// and the localhost-only CREDENTIAL handling rule, not the destination address.
// (the next line keeps the original law text for citation stability)
// It is the ONLY intentional widening of the "control owns no network" law in the
// whole P14 design, and it exists for exactly two stated reasons: (a) file-disjointness —
// p13bc owns servers/collector.cpp as a LIVE file, so the proxy may not ride the collector
// thread; (b) an interactive lifecycle/browse click must never queue behind the 2 s scrape
// tick. LAN-only + Bearer as everywhere else; the upstream credential is read at startup
// from a token-FILE PATH ([memory] token_file — the SAME 0600 file memoryd reads for its
// own gate) through fleet::auth::load_token: the token's BYTES never appear in this code,
// in the config text, in any log, or in any Result message (paths and header NAMES only —
// auth.cpp + http_client.cpp:281-284 law). The store's single chokepoint is UNCHANGED:
// memoryd owns the store, the browse index and the lifecycle fold-path; control only
// forwards. Everything else here still reads mutex-guarded state or hands work to the
// collector, and /api/board's speed still does not depend on memoryd.
//
// SECURITY STATE, STATED PLAINLY (the fleet law requires LAN-only bind + Bearer token
// from a 0600 config): [meta] token_file turns auth ON (wave-4a). When it is set the
// process stats that file BEFORE it binds anything and refuses to start (exit 1) if the
// file is missing, unreadable, not a regular file, has any group/world permission bit
// (mode & 0077), or yields an empty token — then every /api/* request must carry
// "Authorization: Bearer <token>" or ?token=<token>, compared exactly and timing-safe, the
// token never echoed. Statics (GET /, /app.js, /index.html, /style.css, the rest of web/)
// stay open, because the browser has to load the page before it can ask. With NO token_file
// the behavior is the pre-token behavior and the startup line says so out loud. The DEFAULT
// BIND IS STILL 127.0.0.1 either way and a wider bind still prints a loud warning: a token
// makes an exposure survivable, it never makes it invisible. Re-read the wide-bind warning
// this process prints at startup before binding wider.
//
// Build: `make control`. The link is the core objects MINUS src/core/test.cpp (the fleet-test
// harness owns a main() and sits in the same src/core/ wildcard - "multiple definition of
// main" if it is left in), PLUS src/servers/collector.cpp, plus -lssh2 -lssl -lcrypto
// -pthread. Measured shape, on one logical line:
//   g++ -std=c++23 -O2 -Wall -Wextra -pthread -Isrc src/servers/control_server.cpp
//       src/servers/collector.cpp src/core/[every .cpp except test.cpp] -lssh2 -lssl -lcrypto
//       -o build/fleet-control

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "core/auth.hpp" // fleet::auth — wave-4a token policy (drift law §7: one implementation)
#include "core/compat/win_posix.hpp" // gmtime_r and the signal primitives exist on Windows inside this guard
#include "core/honesty.hpp"     // fleet::Result, fleet::Code, to_string(Code)  (refapi copy :1-41)
#include "core/http.hpp"        // fleet::http::{Response}                     (refapi :43-53)
#include "core/http_client.hpp" // fleet::httpclient::get — the P14-3 GET leg (bounded hop, LAN)
#include "core/http_server.hpp" // fleet::httpsrv::Server                    (w3 :37-92)
#include "core/json.hpp"        // fleet::Json                                 (p0 :14-70)
#include "core/memory_proxy.hpp" // fleet::memproxy — P14-3 proxy law; decisions live THERE (tested offline)
#include "core/version.hpp"      // fleet::version — the version law (src/core/version.hpp)
#include "gitcore/serve.h" // studio mount (phase G slice 1): smart-HTTP read doors
#include "servers/collector.hpp"
#include "servers/configsvc.hpp"  // settings doors the restored chrome's config panel asks
#include "servers/imagesvc.hpp"   // studio mount (phase C): image doors, Store, Engine seam
#include "servers/voicesvc.hpp"   // voice studio mount: /voice/* doors over the TTS seam
#include "servers/projectsvc.hpp" // studio mount (phase C): project doors, Store
#include "servers/statussvc.hpp"  // the three status doors the board page reads

namespace {

using fleet::Json;
using fleet::Result;

constexpr const char* kDefaultConfig = "config/board.toml";
constexpr int kDefaultPort = 9120;
constexpr const char* kDefaultBind = "127.0.0.1"; // NOT "0.0.0.0" — see the header block
constexpr const char* kStaticDir = "web";

// ---- argv ---------------------------------------------------------------
struct Options {
  std::string config = kDefaultConfig;
  std::string log; // optional: append every diagnostic here (see main step 0)
  int port = kDefaultPort;
  std::string bind = kDefaultBind;
  bool help = false;
  std::string err; // non-empty = refusal; main prints it to stderr and exits 1
};

bool parse_port(const std::string& text, int& out) {
  if (text.empty() || text.size() > 5)
    return false;
  int v = 0;
  for (const char c : text) {
    if (c < '0' || c > '9')
      return false;
    v = v * 10 + (c - '0');
  }
  if (v < 1 || v > 65535)
    return false;
  out = v;
  return true;
}

// --config <path> | --config=<path>, same for --port/--bind. Unknown flag = refusal: a
// typo must not silently run with defaults (honesty: no unobserved result is reported, and
// a silently-ignored flag is exactly that).
Options parse_args(int argc, char** argv) {
  Options o;
  // argv/argc are captured so the loop index can swallow the next word. They are NOT taken
  // as parameters: a `const char**` parameter cannot bind to `char**` (the classic
  // const-qualification trap), and `char* const*` reads worse than the capture.
  auto need_value = [&o, argc, argv](const char* flag, const char* inline_val, int& i,
                                     std::string& dst) {
    if (inline_val != nullptr) {
      dst = inline_val;
      return true;
    }
    if (i + 1 >= argc) {
      o.err = std::string(flag) + " needs a value";
      return false;
    }
    dst = argv[++i];
    return true;
  };

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* inline_val = nullptr;
    const std::size_t eq = a.find('=');
    std::string name = a;
    if (eq != std::string::npos) {
      name = a.substr(0, eq);
      inline_val = a.c_str() + eq + 1;
    }
    if (name == "--help" || name == "-h") {
      o.help = true;
      continue;
    }
    if (name == "--log") {
      if (!need_value("--log", inline_val, i, o.log))
        return o;
      continue;
    }
    if (name == "--config") {
      if (!need_value("--config", inline_val, i, o.config))
        return o;
      continue;
    }
    if (name == "--bind") {
      if (!need_value("--bind", inline_val, i, o.bind))
        return o;
      continue;
    }
    if (name == "--port") {
      std::string v;
      if (!need_value("--port", inline_val, i, v))
        return o;
      if (!parse_port(v, o.port)) {
        o.err = "--port \"" + v + "\" is not a TCP port in 1..65535";
        return o;
      }
      continue;
    }
    o.err = "unknown argument \"" + a + "\"";
    return o;
  }
  return o;
}

void print_usage(std::FILE* to) {
  std::fprintf(to,
               "usage: fleet-control [--config <toml>] [--port <int>] [--bind <ip>]\n"
               "  --config  board config TOML (default %s)\n"
               "  --port    listen port        (default %d)\n"
               "  --bind    listen address     (default %s; wider ONLY with a token in place)\n",
               kDefaultConfig, kDefaultPort, kDefaultBind);
}

// ---- file read ----------------------------------------------------------
std::string read_file(const std::string& path, std::string& err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    err = "cannot open \"" + path + "\": " + std::strerror(errno);
    return {};
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) {
    err = "cannot read \"" + path + "\"";
    return {};
  }
  return std::move(ss).str();
}

// ---- response helpers ---------------------------------------------------
void json_reply(fleet::http::Response& res, const Json& j, int status = 200) {
  res.status = status;
  res.set_header("Content-Type", "application/json"); // http.hpp:49 (replaces case-insensitively)
  res.set_header("Cache-Control", "no-store");        // the board is a live view; never cache it
  res.body = j.dump();                                // http.hpp:59
}

void method_not_allowed(fleet::http::Response& res, const char* allow) {
  res.status = 405;
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body = "{\"error\":\"method not allowed\"}";
}

// ---- Bearer-token policy (wave-4a) — IMPLEMENTATION MOVED to core/auth.hpp (fleet::auth).
// Policy restated there; drift law §7 forbids re-forking it. This file only WIRES it (main 1b +
// pre_hook install).

Json obj(std::vector<Json::Pair> members) { return Json::make_object(std::move(members)); }
Json arr(std::vector<Json> items) { return Json::make_array(std::move(items)); }
Json str(std::string s) { return Json::make_string(std::move(s)); }

// The honesty quartet as structuredContent (the law: honesty types are mirrored into
// structuredContent). code is to_string(Code) so a machine can key off it.
Json honesty_json(const Result& r) {
  return obj({{"code", str(fleet::to_string(r.code))},
              {"message", str(r.message)},
              {"detail", str(r.detail)},
              {"hint", str(r.hint)}});
}

// ---- the ts family at the data edge (G17) --------------------------------
// /api/board and /api/events are a DATA contract, so the "ts" they carry is the
// live store form: ISO-8601 UTC at second precision — the shape store.hpp:45 names
// and store.cpp:621 rejects anything else ("want YYYY-MM-DDTHH:MM:SSZ"), and the
// form memoryd has always stamped (memoryd_svc.cpp:93). The collector keeps its own
// "HH:MM:SS": that field is display-only by ITS rule (collector.hpp:333/450), and
// collector.cpp is the p13bc live-file owner this lane may not fork. So the
// widening happens HERE — the narrowest change that makes the contract honest, at
// the edge control owns, never inside the module that measured the clock.
// Nothing in this file compares a ts: the ordering key and the /api/events cursor
// are `seq` (contract A — events_cursor/parse_seq stay untouched), which is also
// why the date CANNOT come from the row's own bytes and has to be anchored below.

// Full ISO-8601 UTC, second precision, from epoch SECONDS. Same clock discipline as
// the landed collector::format_hms (collector.cpp:1037: ::gmtime_r, so neither the
// NUC's timezone nor a locale can move it) — widened with the date that field never
// carried. Empty when libc cannot render the moment: never an invented date.
std::string iso_utc(int64_t epoch_seconds) {
  const std::time_t s = static_cast<std::time_t>(epoch_seconds);
  std::tm p{};
  if (::gmtime_r(&s, &p) == nullptr)
    return {};
  char buf[24];
  const int n = std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", p.tm_year + 1900,
                              p.tm_mon + 1, p.tm_mday, p.tm_hour, p.tm_min, p.tm_sec);
  if (n != 20)
    return {}; // the shape is twenty characters by contract
  return std::string(buf);
}

// An event row's ts is TIME-OF-DAY ONLY ("HH:MM:SS"), so its date is anchored, not
// guessed: take the MOST RECENT UTC moment that carries exactly that time-of-day and
// is not in the future of the snapshot's epoch seconds. Exact while the ring is read
// within one day of a snapshot — the ring is capped at kEventCap 500 rows and read
// with the snapshot that carries them — and past that bound the stamp is still a
// well-formed ISO value with an exact time-of-day whose date is off by whole days.
// The bound is stated here rather than hidden. A value whose shape control does not
// own (the clock helper's own "--:--:--", something already widened, garbage) travels
// VERBATIM: no format is invented for a field control does not own.
std::string iso_ts(std::string_view ts, int64_t anchor_epoch) {
  auto digit = [](char c) { return c >= '0' && c <= '9'; };
  if (ts.size() != 8u || ts[2] != ':' || ts[5] != ':' || !digit(ts[0]) || !digit(ts[1]) ||
      !digit(ts[3]) || !digit(ts[4]) || !digit(ts[6]) || !digit(ts[7])) {
    return std::string(ts); // not the shape control owns: verbatim
  }
  const int h = (ts[0] - '0') * 10 + (ts[1] - '0');
  const int m = (ts[3] - '0') * 10 + (ts[4] - '0');
  const int sec = (ts[6] - '0') * 10 + (ts[7] - '0');
  if (h > 23 || m > 59 || sec > 59)
    return std::string(ts);
  int64_t anchor = anchor_epoch;
  if (anchor <= 0) {
    // A collector that never published a snapshot still has a clock, and it is the
    // SAME clock the stamps come from (collector.hpp:63 system_now_ms) — the
    // fallback is that clock, never a guessed date.
    anchor = static_cast<int64_t>(fleet::collector::system_now_ms() / 1000ull);
    if (anchor <= 0)
      return std::string(ts);
  }
  constexpr int64_t kDay = 86400; // the UTC day; gmtime_r keeps the epoch UTC-fixed
  const int64_t sod = static_cast<int64_t>(h) * 3600 + static_cast<int64_t>(m) * 60 + sec;
  int64_t cand = (anchor - (anchor % kDay)) + sod; // the anchor's own UTC day…
  if (cand > anchor)
    cand -= kDay; // …then the most recent such moment
  return iso_utc(cand);
}

// ---- the three routes ---------------------------------------------------
// /api/board — read the cache, read the ring, serialize. NO network, NO sshx, NO waiting.
void route_board(fleet::collector::Collector& coll, const fleet::http::Request& req,
                 fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  // NOT const: the snapshot's own ts leaves this process in the store form (see the
  // data-edge section above). Nothing the collector measured is re-decided — the
  // epoch seconds travel unchanged, and ts is display-only by its own rule.
  fleet::collector::BoardState snap = coll.snapshot();
  const int64_t anchor = snap.ts_epoch;
  snap.ts = iso_ts(snap.ts, anchor);
  // The schema puts the ring tail inside /api/board. cursor 0 = the
  // whole ring (≤ 500 rows, roughly tens of KB — the page re-fetches it every tick).
  std::vector<fleet::collector::EventRow> events = coll.events_after(0);
  // ONE anchor for the whole payload: the ring tail and the board's own stamp share
  // one day boundary, so a row can never be dated after the board it travelled with.
  for (fleet::collector::EventRow& e : events)
    e.ts = iso_ts(e.ts, anchor);
  json_reply(res, fleet::collector::board_to_json(snap, events));
}

// /api/events?after=<seq> — numeric cursor (contract A). `after` absent or empty means the
// whole ring; a present-but-broken value is a 400 rather than a silent "from the beginning"
// (a wrong cursor that re-delivers 500 rows looks like a bug in the page, not in us).
void route_events(fleet::collector::Collector& coll, const fleet::http::Request& req,
                  fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  // Cursor policy lives in collector::events_cursor (unit-tested in test_collector.cpp):
  // it calls the CANONICAL fleet::http::parse_query (core/http.hpp, http.cpp:164) and
  // applies our after= rules on top — first wins, "after=" means the whole ring, and a
  // value parse_seq rejects is refused. Refusing beats guessing 0, which would silently
  // re-deliver 500 rows and look like a bug in the page.
  const fleet::collector::CursorDecision cd = fleet::collector::events_cursor(req.raw_query);
  if (cd.refused) {
    res.status = 400;
    res.set_header("Content-Type", "application/json");
    res.body = fleet::collector::events_after_refusal_json().dump();
    return;
  }
  // The rows' ts leave in the store form, anchored on the published snapshot epoch:
  // a mutex-guarded cache read (a legal handler call — the thread contract names
  // snapshot()/events_after as exactly what handler threads may do), NO network, NO
  // waiting. The date of a ring row is not in its own bytes, so the anchor must come
  // from the same clock that minted it; with no published snapshot the helper falls
  // back to that clock (system_now_ms), never to a guessed date.
  const fleet::collector::BoardState snap = coll.snapshot();
  const int64_t anchor = snap.ts_epoch;
  const auto rows = coll.events_after(cd.cursor);
  // D-11(c): the echoed cursor is clamped to the last seq that exists, so a
  // future ask never hands back a position the ring has never reached.
  const uint64_t head = coll.events_head_last();
  std::vector<Json> evs;
  evs.reserve(rows.size());
  for (const fleet::collector::EventRow& e : rows) {
    evs.push_back(obj({{"seq", Json::make_uint(e.seq)},
                       {"ts", str(iso_ts(e.ts, anchor))}, // full ISO: seq below stays the cursor
                       {"status", str(e.status)},
                       {"host", str(e.host)},
                       {"verb", str(e.verb)},
                       {"dur_ms", Json::make_int(e.dur_ms)},
                       {"code", str(e.code)}}));
  }
  json_reply(res, obj({{"events", arr(std::move(evs))},
                       {"cursor",
                        Json::make_uint(fleet::collector::clamp_cursor_to_head(cd.cursor, head))},
                       {"dropped", Json::make_uint(coll.events_dropped())}}));
}

// /api/memory/* — the P14-3 same-origin proxy (the LOUD exception above: bounded,
// synchronous, localhost-only; memoryd owns the store and every rule over it —
// this route only forwards). The DECISIONS live in core/memory_proxy (pure,
// offline-tested by src/tests/test_memory_proxy.cpp); this file only wires them:
// GET legs ride fleet::httpclient::get (the LANDED transport), the POST leg rides
// memproxy::post (http_client's discipline, widened to POST because v1 is GET-only
// — http_client.cpp:429 builds "GET " and nothing in this pack may edit that file).
// The ring row uses the EXISTING machinery (EventRow shape collector.hpp:390,
// push_event collector.hpp:665): one row per ATTEMPTED lifecycle action, verb mem-<action>,
// host "nuc" = the store's box (design §2e), code carrying the class WORD on
// fail and "" on ok — the same row vocabulary as op- rows, a different namespace
// prefix so the events table can tell "board op" from "memory action" at a glance.
// Refusals that never left control (shape/cap at the edge) get NO row — nothing
// ran.
void proxy_get_reply(const fleet::memproxy::Endpoint& ep, const std::string& token,
                     const fleet::memproxy::Forward& f, fleet::http::Response& res) {
  fleet::httpclient::ClientResponse up;
  const fleet::Result r =
      fleet::httpclient::get(ep.host, ep.port, f.path, up, ep.timeout_ms, ep.max_body,
                             fleet::memproxy::bearer_header(token));
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, up);
  if (d.answered) {
    // VERBATIM passthrough: memoryd's bytes ARE the answer; its status stays its
    // status (a 401 from memoryd's own gate stays 401 — no softer code, §6-4).
    res.status = d.http_status;
    res.set_header("Content-Type", "application/json");
    res.set_header("Cache-Control", "no-store"); // browsing never caches
    res.body = d.passthrough_body;
    return;
  }
  json_reply(res, honesty_json(d.transport), d.http_status); // honest quartet, never a fake
}

void route_memory_claims(const fleet::memproxy::Endpoint& ep, const std::string& token,
                         const fleet::http::Request& req, fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  const fleet::memproxy::Forward f = fleet::memproxy::claims_query(req);
  proxy_get_reply(ep, token, f, res);
}

void route_memory_trace(const fleet::memproxy::Endpoint& ep, const std::string& token,
                        const fleet::http::Request& req, fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  const fleet::memproxy::Forward f = fleet::memproxy::trace_query(req);
  proxy_get_reply(ep, token, f, res);
}

void route_memory_op(const fleet::memproxy::Endpoint& ep, const std::string& token,
                     fleet::collector::Collector& coll, const fleet::http::Request& req,
                     fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // LIFETIME RULE (core/http_server.hpp:8-11): copy req.body out before anything else.
  const std::string body(req.body);
  const fleet::memproxy::OpBuild ob = fleet::memproxy::op_request(body, ep.max_body);
  if (!ob.outcome.ok()) {
    json_reply(res, honesty_json(ob.outcome), 400); // shape/cap refusal: NO row (nothing ran)
    return;
  }
  const uint64_t t0 = fleet::collector::system_now_ms();
  fleet::httpclient::ClientResponse up;
  const fleet::Result r =
      fleet::memproxy::post(ep, ob.req, up, fleet::memproxy::bearer_header(token));
  const int64_t dur = static_cast<int64_t>(fleet::collector::system_now_ms() - t0);
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, up);
  fleet::collector::EventRow ev;
  ev.status = d.row_status;
  ev.host = "nuc"; // the store's box (design §2e host:"nuc" law)
  ev.verb = ob.verb;
  ev.dur_ms = dur; // handler-observed wait — the same law as the op rows (:350-352)
  ev.code = d.row_code;
  coll.push_event(std::move(ev));
  if (d.answered) {
    res.status = d.http_status;
    res.set_header("Content-Type", "application/json");
    res.set_header("Cache-Control", "no-store");
    res.body = d.passthrough_body;
  } else {
    json_reply(res, honesty_json(d.transport), d.http_status);
  }
}

} // namespace

#ifdef _WIN32
// See memoryd.cpp: a console attached to a daemon launched by WmiPrvSE/Task
// Scheduler is both a visible window (operator law: hidden/background) and a leash -
// console teardown delivers CTRL_CLOSE_EVENT and the daemon shuts down on purpose.
// File scope because a linkage specification is illegal inside a function body.
extern "C" __declspec(dllimport) int FreeConsole(void);
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  FreeConsole();
#endif
  Options o = parse_args(argc, argv);
  if (!o.err.empty()) {
    std::fprintf(stderr, "fleet-control: %s\n", o.err.c_str());
    print_usage(stderr);
    return 1;
  }
  if (o.help) {
    print_usage(stderr); // stderr on purpose: "zero non-JSON stdout"
    return 0;
  }

  // 0. Optional log file, opened BEFORE any diagnostic so a refusal is captured too.
  // Same measured need as memoryd: the daemons run hidden with no stream redirection,
  // and this session two startup refusals left nothing readable to debug from.
  // Unbuffered; fail-closed if the file cannot be opened.
  if (!o.log.empty()) {
    // ONE handle, and only stderr. Two stdio FILE* on the same file each keep their
    // OWN tracked position, so a write through the second lands at a stale offset and
    // overwrites the first, measured as the doubled prefixes in the startup
    // "ffleet-control: listening" and "fleet-control: signafleet-control: listening".
    // The server owns zero stdout (the "zero non-JSON stdout" law), so
    // stdout is not redirected at all.
    if (std::freopen(o.log.c_str(), "a", stderr) == nullptr) {
      std::fprintf(stderr,
                   "fleet-control: cannot open --log \"%s\"; refusing to start with "
                   "output going nowhere\n",
                   o.log.c_str());
      return 1;
    }
    setvbuf(stderr, nullptr, _IONBF, 0);
  }

  // The version law (src/core/version.hpp): the daemon states the commit it
  // stands on and the moment of its build. First diagnostic, after the log is
  // opened, so a run refused later still says which build it was.
  std::fprintf(stderr, "fleet-control: version %s\n", fleet::version::version_string().c_str());

  // 1. Config: read the text, hand it to the strict loader. A refusal names the offending
  // host key and prints the loader's hint verbatim, then exit 1 (brief; honesty.hpp:26-27).
  std::string err;
  const std::string text = read_file(o.config, err);
  if (!err.empty()) {
    std::fprintf(stderr, "fleet-control: %s\n", err.c_str());
    return 1;
  }
  fleet::config::BoardConfig cfg;
  std::string human_err;
  if (const Result r = fleet::config::load_board(text, cfg, human_err); !r.ok()) {
    std::fprintf(stderr, "fleet-control: %s\n", human_err.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, "fleet-control: hint: %s\n", r.hint.c_str());
    return 1;
  }

  // 1b. Bearer-token policy (wave-4a), BEFORE the signals, the collector and the listener:
  // a process that cannot honor its own security contract must not bind a port at all, not
  // even for a moment. Cheapest failure first, and nothing needs unwinding.
  // meta.token_file empty (absent, or the explicit `token_file = ""`) = no token, which is
  // the pre-wave-4a behavior — announced, not assumed.
  const std::string token_file = cfg.meta.token_file;
  std::string token; // outlives the server: declared before it, and srv.stop() joins every
                     // worker before main's locals unwind
  if (!token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "fleet-control: %s\n", lr.message.c_str());
      return 1; // fail-closed BEFORE bind — core refused, server decides to die
    }
    token = std::move(lr.token);
  } else {
    std::fprintf(stderr,
                 "fleet-control: NO TOKEN - api/* unauthenticated (set [meta] token_file)\n");
  }

  // 1c. The P14-3 upstream hop (the LOUD exception — see the block at the top of this
  // file). Endpoint from the config ([memory]); memoryd's credential from memoryd's OWN
  // 0600 token FILE, by PATH — read ONCE at startup through the same fail-closed
  // auth::load_token law as 1b: a proxy that cannot honor its own contract must not
  // bind at all. Empty [memory] token_file = the hop carries NO credential: announced,
  // never assumed — memoryd's own gate then answers its honest 401 and the proxy passes
  // it through (§6-4: no softer code, no fake success). The BYTES below never print.
  fleet::memproxy::Endpoint mem_ep; // timeout_ms / max_body stay at memproxy's bounded
                                    // defaults — existing numbers, not new knobs
  mem_ep.host = cfg.memory.host;
  mem_ep.port = cfg.memory.port;
  const std::string mem_token_file = cfg.memory.token_file;
  std::string mem_token; // outlives the server: declared before it, like `token` above
  if (!mem_token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(mem_token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "fleet-control: %s\n", lr.message.c_str());
      return 1; // fail-closed BEFORE bind, same law as 1b
    }
    mem_token = std::move(lr.token);
  } else {
    std::fprintf(stderr,
                 "fleet-control: NO memoryd token - /api/memory/* carries no upstream credential "
                 "(set [memory] token_file)\n");
  }

  // 1d. The studio mount (PLAN §6 ruling; studio plan phase C): BOTH studios' doors go on
  // THIS daemon — one deployed web daemon, one token, one origin with the board. The
  // gate needs no new code: every studio path carries the gate's own "/api/"
  // prefix, so the wave-4a hook installed below covers them exactly like /api/memory/*. Absent
  // [studio] = the doors stay unregistered and the boot line says so (G15 honest absence).
  struct Studio {
    fleet::imgsvc::Engine engine; // declared FIRST: the Store holds Engine& and must not
                                  // outlive it (imagesvc.hpp:252-257 residency law)
    std::unique_ptr<fleet::imgsvc::Store> images;
    std::unique_ptr<fleet::voicesvc::Store> voices;
    std::unique_ptr<fleet::projsvc::Store> projects;
    // The smart-HTTP git doors (phase G slices 1-2): /git/<slug>/info/refs,
    // /git/<slug>/git-upload-pack and /git/<slug>/git-receive-pack. It carries only the registry
    // path and holds no repository; the slug resolves against the studio registry fresh per ask,
    // the same table projectsvc reads. Declared so it outlives srv (mount() captures it).
    std::unique_ptr<ols::gitcore::Doors> git;
    std::thread worker; // Store::run(); started only after srv.start() wins, joined before
                        // main returns. ~Studio joins as the belt: an early return between
                        // construction and the join must never std::terminate.
    ~Studio() {
      if (worker.joinable())
        worker.join();
    }
  };
  std::optional<Studio> studio;
  if (cfg.studio.configured) {
    studio.emplace();
    const std::filesystem::path root = cfg.studio.data_root;
    // Option A derivation: every studio path hangs off data_root; there is no second knob.
    studio->projects = std::make_unique<fleet::projsvc::Store>(
        fleet::projsvc::Store::Paths{
            root / "projects" / "registry.json",
            // The same derivation the config doors use: the secrets file hangs
            // off the studio root when there is one, and off the working
            // directory when there is not.
            cfg.studio.configured ? std::filesystem::path(cfg.studio.data_root) / "fleet.env"
                                  : std::filesystem::current_path() / "fleet.env"});
    // The smart-HTTP READ doors resolve slugs against the SAME registry table the
    // project doors read — one file, read fresh per ask, never cached stale
    // (projectsvc's own law). The Doors carry the path only; the repository dirs
    // are resolved per request against the registry as it stands then.
    studio->git =
        std::make_unique<ols::gitcore::Doors>((root / "projects" / "registry.json").string());
    fleet::imgsvc::Store::Paths ipaths;
    ipaths.weights = root / "images" / "weights";
    ipaths.outputs = root / "images" / "outputs";
    ipaths.refs = root / "images" / "refs";
    ipaths.prefs = root / "images" / "prefs.json";
    studio->images = std::make_unique<fleet::imgsvc::Store>(ipaths, studio->engine);
    // The voice studio's three directories hang off the SAME Option A root: models
    // (one subdirectory per installed voice model), library (the renders), presets
    // (saved voice references). The seam is dlopen'd from voice_lib, empty falling
    // back to the repo-relative default the suite's own seam test lives by.
    fleet::voicesvc::Store::Paths vpaths;
    vpaths.models = root / "voices" / "models";
    vpaths.library = root / "voices" / "library";
    vpaths.presets = root / "voices" / "presets";
    studio->voices = std::make_unique<fleet::voicesvc::Store>(vpaths, cfg.studio.voice_lib);
    // The engine library is LOADED, never linked (imagesvc.hpp:161-167): absence is a
    // normal, REPORTED state — open() succeeds either way and carries the sentence, and
    // why_not() is never empty when nothing stands (pinned by test_imagesvc.cpp:252), so
    // this runs even with an empty engine_lib: the doors then say why on every card.
    std::string engine_why;
    (void)studio->engine.open(cfg.studio.engine_lib, engine_why);
    if (!studio->engine.stands()) {
      std::fprintf(stderr, "fleet-control: image engine: %s\n", engine_why.c_str());
    }
  }

  // 2. Signals, BEFORE any thread exists so the collector thread and every httpsrv worker
  // inherits both decisions:
  //   * SIGPIPE ignored — sshx and httpclient send with MSG_NOSIGNAL (their notes say why),
  //     and httpsrv sends with MSG_NOSIGNAL too; this is the belt on those braces, because
  //     a stray write to a vanished peer would otherwise kill the whole service.
  //   * SIGINT/SIGTERM blocked everywhere, so sigwait() in main is the ONLY place they can
  //     land. Side benefit: no spurious EINTR inside the collector's recv() or accept().
  std::signal(SIGPIPE, SIG_IGN);
  sigset_t blocked;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGINT);
  sigaddset(&blocked, SIGTERM);
  if (pthread_sigmask(SIG_BLOCK, &blocked, nullptr) != 0) {
    std::fprintf(stderr, "fleet-control: cannot block SIGINT/SIGTERM: %s\n", std::strerror(errno));
    return 1;
  }

  // 3. Collector. Declared before the server so its destruction order is safe: the server
  // is stopped (workers joined) first, then the collector thread is joined, and handlers
  // holding a reference to `coll` can no longer be running.
  fleet::collector::Collector coll(cfg);
  if (const Result r = coll.start(); !r.ok()) {
    std::fprintf(stderr, "fleet-control: %s", r.message.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    return 1;
  }

  // The settings doors' store is declared BEFORE srv so it really does outlive
  // it — the same law the studio Stores live by, and the one register_doors'
  // by-reference capture needs.
  std::optional<fleet::configsvc::Store> configsvc;
  fleet::httpsrv::Server srv;
  srv.route("/api/board", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_board(coll, rq, rs);
  });
  // The three status doors the board page reads (servers/statussvc.hpp): the
  // binary/page-file stamps, the peer table this box keeps, and the job ledger
  // the header clock and totals line draw from. The ledger counts come from the
  // same Store the image doors answer from, so the page cannot disagree with
  // /api/image/jobs about what is standing or moving.
  auto status_counts = [&studio]() {
    fleet::statussvc::counts c;
    if (studio && studio->images) {
      const Json jobs = studio->images->jobs_json();
      if (jobs.is_array()) {
        c.retained = jobs.size();
        for (const Json& row : jobs.as_array()) {
          const Json* st = row.find("state");
          if (st && st->is_string()) {
            const std::string& s = st->as_string();
            if (s == "queued")
              ++c.queued;
            if (s == "queued" || s == "running" || s == "cancelling")
              ++c.active;
          }
        }
      }
    }
    // The engine's absence is the machine's statement, not the page's: when no
    // engine stands, the monitor door carries the seam's own why_not words, so
    // a reader can tell "no engine stands" from "an engine stands with nothing
    // open" (matrix §C open-models row). When one stands, the field stays
    // empty and the door adds nothing.
    if (studio && !studio->engine.stands())
      c.engine_absence = studio->engine.why_not();
    return c;
  };
  srv.route("/api/system", [&](const fleet::http::Request&, fleet::http::Response& rs) {
    rs.status = 200;
    rs.set_header("Content-Type", "application/json");
    rs.set_header("Cache-Control", "no-store");
    rs.body = fleet::statussvc::system_json(kStaticDir);
  });
  srv.route("/api/peers", [&](const fleet::http::Request&, fleet::http::Response& rs) {
    rs.status = 200;
    rs.set_header("Content-Type", "application/json");
    rs.set_header("Cache-Control", "no-store");
    rs.body = fleet::statussvc::peers_json();
  });
  srv.route("/api/monitor", [&](const fleet::http::Request&, fleet::http::Response& rs) {
    rs.status = 200;
    rs.set_header("Content-Type", "application/json");
    rs.set_header("Cache-Control", "no-store");
    rs.body = fleet::statussvc::monitor_json(status_counts());
  });
  srv.route("/api/events", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_events(coll, rq, rs);
  });
  // The P14-3 same-origin memory proxy. The gate needs NOTHING new: auth.cpp's needs_token
  // answers true for the /api/ PREFIX (core/auth.cpp:201-211 — the /api/ prefix, the /git/
  // prefix added for P16-D, and the /voice/ prefix), so /api/memory/* is covered by
  // the wave-4a hook exactly like every other /api/ route — verified by reading, not
  // asserted. /mcp remains in the shared needs_token predicate to gate memoryd's memory
  // MCP; fleet-control no longer registers that route (401 unauth / 404 auth there).
  // The lambda borrows mem_ep/mem_token: same lifetime rule as token/coll —
  // srv.stop() joins every worker before these locals unwind.
  srv.route("/api/memory/claims", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_memory_claims(mem_ep, mem_token, rq, rs);
  });
  srv.route("/api/memory/trace", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_memory_trace(mem_ep, mem_token, rq, rs);
  });
  srv.route("/api/memory/op", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_memory_op(mem_ep, mem_token, coll, rq, rs);
  });
  // The studio doors (phase C). register_doors captures the Stores BY REFERENCE (the
  // projectsvc.cpp:10666 law, imagesvc's own note), so both Stores must outlive srv —
  // they do: `studio` is declared before `srv` and is destroyed after it.
  if (studio) {
    fleet::projsvc::register_doors(srv, *studio->projects);
    fleet::imgsvc::register_doors(srv, *studio->images);
    fleet::voicesvc::register_doors(srv, *studio->voices);
    // The smart-HTTP git doors (phase G slices 1-2): /git/<slug>/info/refs,
    // /git/<slug>/git-upload-pack and /git/<slug>/git-receive-pack. The Doors object is constructed
    // above and outlives srv (it lives in `studio`), so the prefix handler's capture is sound. The
    // write path rides the same prefix: Doors::mount registers one "/git/"
    // route_prefix (serve.cpp:967-982) and its handler answers git-receive-pack
    // too (serve.cpp:928), pinned by test_gitcore_serve_http.cpp:903 and
    // announced at the boot line below.
    studio->git->mount(srv);
  }
  // The settings doors ride every boot, studio or not: the chrome's config panel
  // asks them on every page. Its env file hangs off the studio root when there
  // is one, and off the working directory when there is not.
  {
    fleet::configsvc::Store::Defaults cd;
    cd.env_file = cfg.studio.configured ? std::filesystem::path(cfg.studio.data_root) / "fleet.env"
                                        : std::filesystem::current_path() / "fleet.env";
    cd.bind = o.bind;
    cd.port = std::to_string(o.port);
    cd.config = o.config;
    cd.token_file = cfg.meta.token_file;
    cd.webui_dir = "web";
    configsvc.emplace(std::move(cd));
    fleet::configsvc::register_doors(srv, *configsvc);
  }
  srv.set_static_dir(kStaticDir); // the one-page board

  // The gate (S3), installed as the transport's pre-dispatch hook (S2): httpsrv runs it on
  // every parsed request, before the route table and before the static fallback, and a
  // returned Response is sent verbatim with dispatch skipped. That ordering is what S4 asks
  // for: for a rejected request the route handler is never called, so its body is never
  // parsed and nothing behind the gate is reachable without the credential.
  // NO token → NO hook installed: unauthenticated mode is then literally the pre-wave-4a
  // request path (httpsrv tested that absent hook == old behavior), plus the announced
  // startup line above. `token` outlives the server: declared before it, and every worker is
  // joined by srv.stop() / ~Server before main's locals unwind.
  if (!token.empty()) {
    srv.set_pre_hook(fleet::auth::pre_hook(token)); // token copied into the hook; main's
  } // `token` still feeds the ACTIVE / wide-bind startup lines below

  if (const Result r = srv.start(o.port, o.bind); !r.ok()) {
    std::fprintf(stderr, "fleet-control: %s", r.message.c_str());
    if (!r.detail.empty())
      std::fprintf(stderr, ": %s", r.detail.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    coll.stop();
    return 1;
  }

  // The image worker starts ONLY after the port is won: a start failure returns above and
  // ~Studio finds no thread to join (the belt in ~Studio covers the paths that did start).
  if (studio) {
    fleet::imgsvc::Store* img = studio->images.get();
    studio->worker = std::thread([img] { img->run(); });
  }

  std::fprintf(stderr, "fleet-control: listening on %s:%d (config=%s hosts=%zu interval_s=%d)\n",
               o.bind.c_str(), srv.chosen_port(), o.config.c_str(), cfg.hosts.size(),
               cfg.meta.interval_s);
  // The studio census, printed FROM THE TABLES (the webd.cpp:421-425 law): the line the
  // operator reads cannot drift from what the daemon actually registered.
  if (studio) {
    std::size_t pgets = 0, pposts = 0, igets = 0, iposts = 0;
    for (const auto& d : fleet::projsvc::doors()) {
      if (std::string_view(d.method) == "GET")
        ++pgets;
      else
        ++pposts;
    }
    for (const auto& d : fleet::imgsvc::doors()) {
      if (std::string_view(d.method) == "GET")
        ++igets;
      else
        ++iposts;
    }
    std::fprintf(stderr,
                 "fleet-control: studio mounted on this origin - %zu project doors "
                 "(%zu GET / %zu POST), %zu image doors (%zu GET / %zu POST), data root %s\n",
                 fleet::projsvc::doors().size(), pgets, pposts, fleet::imgsvc::doors().size(),
                 igets, iposts, cfg.studio.data_root.c_str());
    std::fprintf(stderr, "fleet-control: smart-HTTP git doors mounted - /git/<slug>/info/refs, "
                         "/git/<slug>/git-upload-pack and /git/<slug>/git-receive-pack (clone, "
                         "fetch and push)\n");
  } else {
    std::fprintf(stderr,
                 "fleet-control: STUDIO DOORS NOT REGISTERED - /api/project/* and /api/image/* "
                 "answer 404; write a [studio] data_root in the config to mount them (the PLAN "
                 "section 6 ruling ranks them on this daemon)\n");
  }
  if (!token.empty()) {
    // Path, not token: the file location is operator context, the secret is never printed.
    std::fprintf(stderr, "fleet-control: token auth ACTIVE for /api/* (token_file=%s)\n",
                 token_file.c_str());
  }
  // Wide-bind warnings: NOT weakened by the token — reachable means reachable, said out
  // loud in both branches as before. With a token in place the line also names what is
  // now guarding that exposure.
  const char* const auth_state =
      token.empty() ? "NO TOKEN - api/* unauthenticated" : "Bearer token in force for /api/*";
  if (o.bind != "127.0.0.1" && o.bind != "0.0.0.0") {
    std::fprintf(stderr, "fleet-control: bound to %s — reachable from that segment, %s\n",
                 o.bind.c_str(), auth_state);
  } else if (o.bind == "0.0.0.0") {
    std::fprintf(stderr, "fleet-control: bound to every interface, %s (see notes §8)\n",
                 auth_state);
  }

  // 4. Wait for a signal, then stop the server (joins its workers) and join the collector.
  // Order matters: stopping the server first guarantees no handler is still touching the
  // collector when its thread exits. (Since N3 there is no op surface at all — no handler
  // can exec through the collector, and none can ask for a tick either.)
  // sigwait returns the error number itself (POSIX: it does NOT set errno), so the value it
  // hands back is what gets formatted. A failed wait still shuts down cleanly, exit 0 —
  // nothing here may claim a result it did not observe, including about its own signal.
  int sig = 0;
  const int sw = sigwait(&blocked, &sig);
  if (sw != 0) {
    std::fprintf(stderr, "fleet-control: sigwait failed: %s\n", std::strerror(sw));
  } else {
    std::fprintf(stderr, "fleet-control: signal %d received, shutting down\n", sig);
  }
  // The image worker first: stop() sets the flag its loop reads at the top of the next
  // pass (<= 60 ms), join() waits it out; srv.stop() then joins the HTTP workers, and the
  // Stores outlive all of it (declared before srv, destroyed after coll).
  if (studio && studio->worker.joinable()) {
    studio->images->stop();
    studio->worker.join();
  }
  srv.stop();
  coll.stop();
  std::fprintf(stderr, "fleet-control: stopped\n");
  return 0;
}
