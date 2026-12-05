// MODULE 4 — fleet-control: the control-server process (PLAN §6 A0, ships first).
// Linux/POSIX only. One process, one port:
//   GET  /api/board          board snapshot, mutex-guarded cache -> fleet::Json
//   GET  /api/events?after=  ring rows with seq > <seq>   (numeric cursor, contract A)
//   GET  /api/op             ops descriptors (name/host/destructive/state) for the page
//   POST /api/op             {name,args}: named op through the collector exec path (P12/A1)
//   GET  /api/memory/claims  P14-3 same-origin proxy -> memoryd GET  /api/claims (query verbatim)
//   GET  /api/memory/trace   P14-3 same-origin proxy -> memoryd GET  /api/trace
//   POST /api/memory/op      P14-3 same-origin proxy -> memoryd POST /api/lifecycle (+ one ring row)
//   POST /mcp                JSON-RPC 2.0 subset: initialize | tools/list | tools/call
//   GET  /*                  static web/ (the one-page board, G15 law lives in that page)
//
// WHAT THIS PROCESS DOES NOT DO: it never touches sshx or httpclient itself. Every network
// fact comes from the collector thread (servers/collector.hpp §"THREAD CONTRACT"), and every
// handler below only reads mutex-guarded state or hands a request to the collector. That is
// why /api/board stays fast when a box is refusing connections.
//
// ONE DELIBERATE EXCEPTION (P14-3 — LOUD, and the round-10 executor must understand this
// paragraph before it approves the pack): the memory proxy adds ONE bounded, SYNCHRONOUS,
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
// SECURITY STATE, STATED PLAINLY (docs/PLAN.md:131 requires LAN-only bind + Bearer token
// from a 0600 config): [meta] token_file turns auth ON (wave-4a). When it is set the
// process stats that file BEFORE it binds anything and refuses to start (exit 1) if the
// file is missing, unreadable, not a regular file, has any group/world permission bit
// (mode & 0077), or yields an empty token — then every /api/* and /mcp request must carry
// "Authorization: Bearer <token>" or ?token=<token>, compared exactly and timing-safe, the
// token never echoed. Statics (GET /, /app.js, /index.html, /style.css, the rest of web/)
// stay open, because the browser has to load the page before it can ask. With NO token_file
// the behavior is the pre-token behavior and the startup line says so out loud. The DEFAULT
// BIND IS STILL 127.0.0.1 either way and a wider bind still prints a loud warning: a token
// makes an exposure survivable, it never makes it invisible. Read notes.md §8 before
// binding wider.
//
// Build: `make control`. The link is the core objects MINUS src/core/test.cpp (the fleet-test
// harness owns a main() and sits in the same src/core/ wildcard - "multiple definition of
// main" if it is left in), PLUS src/servers/collector.cpp, plus -lssh2 -lssl -lcrypto
// -pthread. Measured shape, on one logical line:
//   g++ -std=c++23 -O2 -Wall -Wextra -pthread -Isrc src/servers/control_server.cpp
//       src/servers/collector.cpp src/core/[every .cpp except test.cpp] -lssh2 -lssl -lcrypto
//       -o build/fleet-control

#include <cerrno>
#include <cstddef>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/honesty.hpp"    // fleet::Result, fleet::Code, to_string(Code)  (refapi copy :1-41)
#include "core/http.hpp"       // fleet::http::{Response}                     (refapi :43-53)
#include "core/http_server.hpp"  // fleet::httpsrv::Server                    (w3 :37-92)
#include "core/auth.hpp"  // fleet::auth — wave-4a token policy (drift law §7: one implementation)
#include "core/json.hpp"       // fleet::Json                                 (p0 :14-70)
#include "core/jsonrpc.hpp"    // fleet::rpc::{Request,parse_request,result,error,rpc_code}
#include "core/ops.hpp"        // fleet::ops — named-op law (P12/A1); all logic lives there
#include "core/http_client.hpp"  // fleet::httpclient::get — the P14-3 GET leg (bounded hop, LAN)
#include "core/memory_proxy.hpp"  // fleet::memproxy — P14-3 proxy law; decisions live THERE (tested offline)
#include "servers/collector.hpp"

namespace {

using fleet::Json;
using fleet::Result;

constexpr const char* kDefaultConfig = "config/board.toml";
constexpr int kDefaultPort = 9120;
constexpr const char* kDefaultBind = "127.0.0.1";  // NOT "0.0.0.0" — see the header block
constexpr const char* kStaticDir = "web";
// MCP protocol version the brief pins.
constexpr const char* kMcpProtocol = "2024-11-05";
constexpr const char* kServerName = "fleet-control";
constexpr const char* kServerVersion = "0.1.0";

// ---- argv ---------------------------------------------------------------
struct Options {
  std::string config = kDefaultConfig;
  std::string log;  // optional: append every diagnostic here (see main step 0)
  int port = kDefaultPort;
  std::string bind = kDefaultBind;
  bool help = false;
  std::string err;  // non-empty = refusal; main prints it to stderr and exits 1
};

bool parse_port(const std::string& text, int& out) {
  if (text.empty() || text.size() > 5) return false;
  int v = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  if (v < 1 || v > 65535) return false;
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
      if (!need_value("--log", inline_val, i, o.log)) return o;
      continue;
    }
    if (name == "--config") {
      if (!need_value("--config", inline_val, i, o.config)) return o;
      continue;
    }
    if (name == "--bind") {
      if (!need_value("--bind", inline_val, i, o.bind)) return o;
      continue;
    }
    if (name == "--port") {
      std::string v;
      if (!need_value("--port", inline_val, i, v)) return o;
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
  res.set_header("Content-Type", "application/json");  // http.hpp:49 (replaces case-insensitively)
  res.set_header("Cache-Control", "no-store");         // the board is a live view; never cache it
  res.body = j.dump();                                 // http.hpp:59
}

void method_not_allowed(fleet::http::Response& res, const char* allow) {
  res.status = 405;
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body = "{\"error\":\"method not allowed\"}";
}

// ---- Bearer-token policy (wave-4a) — IMPLEMENTATION MOVED to core/auth.hpp (fleet::auth).
// Policy restated there; drift law §7 forbids re-forking it. This file only WIRES it (main 1b + pre_hook install).






Json obj(std::vector<Json::Pair> members) { return Json::make_object(std::move(members)); }
Json arr(std::vector<Json> items) { return Json::make_array(std::move(items)); }
Json str(std::string s) { return Json::make_string(std::move(s)); }

// The honesty quartet as structuredContent (docs/PLAN.md:131: "Honesty types ... mirrored
// into structuredContent"). code is to_string(Code) so a machine can key off it.
Json honesty_json(const Result& r) {
  return obj({{"code", str(fleet::to_string(r.code))},
              {"message", str(r.message)},
              {"detail", str(r.detail)},
              {"hint", str(r.hint)}});
}

// A tools/call result carrying one text block, plus structuredContent when it adds
// something (MCP result shape: {content:[{type:"text",text:…}], isError}).
Json tool_text(const std::string& text, bool is_error, const Json& structured) {
  std::vector<Json::Pair> block{{"type", str("text")}, {"text", str(text)}};
  std::vector<Json::Pair> members{
      {"content", arr({obj(std::move(block))})},
      {"isError", Json::make_bool(is_error)},
  };
  if (!structured.is_null()) members.push_back({"structuredContent", structured});
  return obj(std::move(members));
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
  if (::gmtime_r(&s, &p) == nullptr) return {};
  char buf[24];
  const int n = std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ",
                              p.tm_year + 1900, p.tm_mon + 1, p.tm_mday, p.tm_hour,
                              p.tm_min, p.tm_sec);
  if (n != 20) return {};  // the shape is twenty characters by contract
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
  if (ts.size() != 8u || ts[2] != ':' || ts[5] != ':' || !digit(ts[0]) ||
      !digit(ts[1]) || !digit(ts[3]) || !digit(ts[4]) || !digit(ts[6]) ||
      !digit(ts[7])) {
    return std::string(ts);  // not the shape control owns: verbatim
  }
  const int h = (ts[0] - '0') * 10 + (ts[1] - '0');
  const int m = (ts[3] - '0') * 10 + (ts[4] - '0');
  const int sec = (ts[6] - '0') * 10 + (ts[7] - '0');
  if (h > 23 || m > 59 || sec > 59) return std::string(ts);
  int64_t anchor = anchor_epoch;
  if (anchor <= 0) {
    // A collector that never published a snapshot still has a clock, and it is the
    // SAME clock the stamps come from (collector.hpp:63 system_now_ms) — the
    // fallback is that clock, never a guessed date.
    anchor = static_cast<int64_t>(fleet::collector::system_now_ms() / 1000ull);
    if (anchor <= 0) return std::string(ts);
  }
  constexpr int64_t kDay = 86400;  // the UTC day; gmtime_r keeps the epoch UTC-fixed
  const int64_t sod = static_cast<int64_t>(h) * 3600 + static_cast<int64_t>(m) * 60 + sec;
  int64_t cand = (anchor - (anchor % kDay)) + sod;  // the anchor's own UTC day…
  if (cand > anchor) cand -= kDay;                  // …then the most recent such moment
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
  // The schema puts the ring tail inside /api/board (docs/PLAN.md:127). cursor 0 = the
  // whole ring (≤ 500 rows, roughly tens of KB — the page re-fetches it every tick).
  std::vector<fleet::collector::EventRow> events = coll.events_after(0);
  // ONE anchor for the whole payload: the ring tail and the board's own stamp share
  // one day boundary, so a row can never be dated after the board it travelled with.
  for (fleet::collector::EventRow& e : events) e.ts = iso_ts(e.ts, anchor);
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
  // it calls the CANONICAL fleet::http::parse_query (refapi/http.hpp:41, http.cpp:164) and
  // applies our after= rules on top — first wins, "after=" means the whole ring, and a
  // value parse_seq rejects is refused. Refusing beats guessing 0, which would silently
  // re-deliver 500 rows and look like a bug in the page.
  const fleet::collector::CursorDecision cd = fleet::collector::events_cursor(req.raw_query);
  if (cd.refused) {
    res.status = 400;
    res.set_header("Content-Type", "application/json");
    res.body = "{\"error\":\"after must be a plain decimal seq number\"}";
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
  std::vector<Json> evs;
  evs.reserve(rows.size());
  for (const fleet::collector::EventRow& e : rows) {
    evs.push_back(obj({{"seq", Json::make_uint(e.seq)},
                       {"ts", str(iso_ts(e.ts, anchor))},  // full ISO: seq below stays the cursor
                       {"status", str(e.status)},
                       {"host", str(e.host)},
                       {"verb", str(e.verb)},
                       {"dur_ms", Json::make_int(e.dur_ms)},
                       {"code", str(e.code)}}));
  }
  json_reply(res, obj({{"events", arr(std::move(evs))},
                       {"cursor", Json::make_uint(cd.cursor)},
                       {"dropped", Json::make_uint(coll.events_dropped())}}));
}

// /api/op — the named-ops surface (P12/A1). Every decision (404 / 501 inert / substitution
// law / body law / status map) is fleet::ops answering; this function only wires it to the
// transport and to the collector's ONE exec path (request_exec, same 5 s cap, same policy
// table, same 'exec' ring row — untouched law) and emits the op's own ring row.
// GET  → the descriptor list the page renders buttons from (statics stay open; the gate
//        needs_token() already covers every /api/ path — no new auth code here, by design).
// POST → {name,args}: classify, render, execute, ring-row, honesty-shaped body.
void route_op_surface(const std::vector<fleet::ops::OpSpec>& allow,
                      fleet::collector::Collector& coll, const fleet::http::Request& req,
                      fleet::http::Response& res) {
  if (req.method == "GET") {
    json_reply(res, fleet::ops::descriptors_body(allow));
    return;
  }
  if (req.method != "POST") {
    method_not_allowed(res, "GET, POST");
    return;
  }
  // LIFETIME RULE (core/http_server.hpp:8-11): copy req.body out before anything else.
  const std::string body(req.body);
  const fleet::ops::Parsed pr = fleet::ops::parse_body(body);
  if (!pr.outcome.ok()) {
    json_reply(res, fleet::ops::fail_body(pr.name, pr.outcome), 400);
    return;
  }
  const fleet::ops::Decision d = fleet::ops::classify(allow, pr.name);
  if (d.kind == fleet::ops::Kind::Unknown) {
    json_reply(res, fleet::ops::unknown_body(pr.name), 404);
    return;
  }
  if (d.kind == fleet::ops::Kind::Stub) {
    // Known name, no backend yet: say so (501 "ops inert" / "backend P10"), and say it
    // the same way every day until P10 lands the real thing. No ring row — nothing ran.
    json_reply(res, fleet::ops::inert_body(pr.name), 501);
    return;
  }
  if (d.kind == fleet::ops::Kind::Rescan) {
    // The one built-in: an in-process nudge of the collector loop. No command text, no
    // host, no exec — the op row is still honest (it records the attempt and its outcome).
    const uint64_t t0 = fleet::collector::system_now_ms();
    const bool queued = coll.request_tick();
    const Result r =
        queued
            ? Result::success()
            : Result::fail(fleet::Code::CapabilityUnavailable, "rescan refused: collector not running",
                           "the scrape loop owns the nudge; start the service first");
    const int64_t dur = static_cast<int64_t>(fleet::collector::system_now_ms() - t0);
    const fleet::ops::Outcome oc = fleet::ops::finish(pr.name, "", r);
    fleet::collector::EventRow ev;
    ev.status = oc.row_status;
    ev.verb = oc.verb;
    ev.dur_ms = dur;
    ev.code = oc.row_code;
    coll.push_event(std::move(ev));
    json_reply(res, oc.body, oc.http_status);
    return;
  }

  // Kind::Live: substitute args into the declared template (substitution law is ops::render),
  // then hand the rendered command to the collector's existing exec path. timeout_ms 0 →
  // request_exec's own contract default (5 s). stdout is deliberately dropped: the ring row
  // carries the outcome; stdout of an op is not a board fact (and never a token carrier).
  const fleet::ops::Sub sub = fleet::ops::render(d.entry->command, pr.args);
  if (!sub.outcome.ok()) {
    json_reply(res, fleet::ops::fail_body(pr.name, sub.outcome), 400);
    return;
  }
  const uint64_t t0 = fleet::collector::system_now_ms();
  std::string out;
  const Result r = coll.request_exec(d.entry->host, sub.cmd, 0, out);
  const int64_t dur = static_cast<int64_t>(fleet::collector::system_now_ms() - t0);
  // One row per attempted live op (brief law): verb op-<name>, the op's host, the handler-
  // observed duration (queue + exec — what the operator waited for), code "" on Ok. The
  // transport's own 'exec' row from drain_exec still travels unchanged; this row is the
  // operator-action view and also covers refusals that never reached an exec at all.
  // Duplicate in-flight same-op (amendment 8): no dedupe by design — the queue serializes
  // them and each gets its own row; v1's ops are idempotent-safe (fold --check twice,
  // systemctl restart twice), and a full queue answers QueueFull/503, never a wedge.
  const fleet::ops::Outcome oc = fleet::ops::finish(pr.name, d.entry->host, r);
  fleet::collector::EventRow ev;
  ev.status = oc.row_status;
  ev.host = oc.row_host;
  ev.verb = oc.verb;
  ev.dur_ms = dur;
  ev.code = oc.row_code;
  coll.push_event(std::move(ev));
  json_reply(res, oc.body, oc.http_status);
}

// /api/memory/* — the P14-3 same-origin proxy (the LOUD exception above: bounded,
// synchronous, localhost-only; memoryd owns the store and every rule over it —
// this route only forwards). The DECISIONS live in core/memory_proxy (pure,
// offline-tested by src/tests/test_memory_proxy.cpp); this file only wires them:
// GET legs ride fleet::httpclient::get (the LANDED transport), the POST leg rides
// memproxy::post (http_client's discipline, widened to POST because v1 is GET-only
// — http_client.cpp:429 builds "GET " and nothing in this pack may edit that file).
// The ring row uses the EXISTING machinery (EventRow shape :267-273, push_event
// :333/:365 law): one row per ATTEMPTED lifecycle action, verb mem-<action>,
// host "nuc" = the store's box (design §2e), code carrying the class WORD on
// fail and "" on ok — the same row vocabulary as op- rows, a different namespace
// prefix so the events table can tell "board op" from "memory action" at a glance.
// Refusals that never left control (shape/cap at the edge) get NO row — nothing
// ran (:301-315 law).
void proxy_get_reply(const fleet::memproxy::Endpoint& ep, const std::string& token,
                     const fleet::memproxy::Forward& f, fleet::http::Response& res) {
  fleet::httpclient::ClientResponse up;
  const fleet::Result r = fleet::httpclient::get(ep.host, ep.port, f.path, up,
                                                 ep.timeout_ms, ep.max_body,
                                                 fleet::memproxy::bearer_header(token));
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, up);
  if (d.answered) {
    // VERBATIM passthrough: memoryd's bytes ARE the answer; its status stays its
    // status (a 401 from memoryd's own gate stays 401 — no softer code, §6-4).
    res.status = d.http_status;
    res.set_header("Content-Type", "application/json");
    res.set_header("Cache-Control", "no-store");  // browsing never caches
    res.body = d.passthrough_body;
    return;
  }
  json_reply(res, honesty_json(d.transport), d.http_status);  // honest quartet, never a fake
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
    json_reply(res, honesty_json(ob.outcome), 400);  // shape/cap refusal: NO row (nothing ran)
    return;
  }
  const uint64_t t0 = fleet::collector::system_now_ms();
  fleet::httpclient::ClientResponse up;
  const fleet::Result r = fleet::memproxy::post(ep, ob.req, up, fleet::memproxy::bearer_header(token));
  const int64_t dur = static_cast<int64_t>(fleet::collector::system_now_ms() - t0);
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, up);
  fleet::collector::EventRow ev;
  ev.status = d.row_status;
  ev.host = "nuc";  // the store's box (design §2e host:"nuc" law)
  ev.verb = ob.verb;
  ev.dur_ms = dur;  // handler-observed wait — the same law as the op rows (:350-352)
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

Json tool_list() {
  // Built inside-out with named locals. The staging version expressed the host_exec schema as
  // one nested brace maze and did NOT compile - a mis-closed obj() in the properties block
  // ("expected ')' before '}' at 277:92") that reading never caught. Flat form is the style
  // for anything schema-shaped in this file from now on.
  Json board_schema = obj({{"type", str("object")},
                           {"properties", obj({})},
                           {"additionalProperties", Json::make_bool(false)}});

  Json id_prop = obj({{"type", str("string")},
                      {"description", str("host id from the board")}});
  Json cmd_prop = obj({{"type", str("string")},
                       {"description", str("command to exec")}});
  Json timeout_prop = obj({{"type", str("integer")},
                           {"description", str("cap, clamped to 5000")}});
  Json exec_props = obj({{"id", std::move(id_prop)},
                         {"cmd", std::move(cmd_prop)},
                         {"timeout_ms", std::move(timeout_prop)}});
  Json exec_schema = obj({{"type", str("object")},
                          {"properties", std::move(exec_props)},
                          {"required", arr({str("id"), str("cmd")})},
                          {"additionalProperties", Json::make_bool(false)}});

  Json board_tool = obj({{"name", str("board_get")},
                         {"description",
                          str("Whole fleet board: hosts with cpu/mem/disk/net/gpus/serves, "
                              "nulls paths, event tail and meta. Read-only, no network.")},
                         {"inputSchema", std::move(board_schema)}});
  Json exec_tool = obj({{"name", str("host_exec")},
                        {"description",
                         str("Run one command on a host through the collector's persistent "
                             "ssh channel (5 s cap). Refused for r9 (walled garden), any "
                             "os=windows host, and transport=none hosts.")},
                         {"inputSchema", std::move(exec_schema)}});
  return obj({{"tools", arr({std::move(board_tool), std::move(exec_tool)})}});
}

// tools/call dispatch. An unknown tool name is answered as a TOOL error (isError:true +
// the live list), not as JSON-RPC -32602: the request itself was well-formed, the name was
// not — and a client that shows the operator "invalid params" learns nothing. A malformed
// params object, by contrast, IS -32602 at the envelope level (see route_mcp).
Json tools_call(fleet::collector::Collector& coll, const Json& params) {
  const Json* name = params.find("name");
  if (name == nullptr || !name->is_string()) {
    return obj({{"content", arr({obj({{"type", str("text")}, {"text", str("tools/call needs a string \"name\"")}})})},
                {"isError", Json::make_bool(true)}});
  }
  const std::string tool = name->as_string();
  const Json* args = params.find("arguments");

  if (tool == "board_get") {
    // The SAME board shape the page fetches, so the SAME data-edge rule applies: an
    // operator reading board_get sees the store form, not a second format invented for
    // the tool. Not a ticket route, but the ticket's law covers every ts this file
    // emits — one contract, one form.
    fleet::collector::BoardState snap = coll.snapshot();
    const int64_t anchor = snap.ts_epoch;
    snap.ts = iso_ts(snap.ts, anchor);
    std::vector<fleet::collector::EventRow> events = coll.events_after(0);
    for (fleet::collector::EventRow& e : events) e.ts = iso_ts(e.ts, anchor);
    Json board = fleet::collector::board_to_json(snap, events);
    return tool_text(board.dump(), false, board);
  }

  if (tool == "host_exec") {
    std::string id, cmd;
    int timeout_ms = 0;
    if (args != nullptr && args->is_object()) {
      const Json* jid = args->find("id");
      const Json* jcmd = args->find("cmd");
      const Json* jto = args->find("timeout_ms");
      if (jid != nullptr && jid->is_string()) id = jid->as_string();
      if (jcmd != nullptr && jcmd->is_string()) cmd = jcmd->as_string();
      if (jto != nullptr && jto->is_number()) {
        const double d = jto->as_double();
        timeout_ms = d > 0.0 ? static_cast<int>(d) : 0;
      }
    }
    std::string out;
    // request_exec owns every refusal: unknown id (BadArgs + known list), policy table
    // (CapabilityUnavailable carrying the operator rule), empty cmd, full queue, and the
    // 5 s cap. The collector thread, not this thread, performs the sshx exec.
    const Result r = coll.request_exec(id, cmd, timeout_ms, out);
    if (r.ok()) {
      std::string text = out;
      if (text.empty()) text = "(no stdout)";
      return tool_text(text, false, honesty_json(r));
    }
    // A refusal ships message + next step (honesty.hpp:26-27), never a fake result.
    std::string text = r.message;
    if (!r.detail.empty()) text += "\ndetail: " + r.detail;
    if (!r.hint.empty()) text += "\nhint: " + r.hint;
    return tool_text(text, true, honesty_json(r));
  }

  return obj({{"content", arr({obj({{"type", str("text")},
                                    {"text", str("unknown tool \"" + tool + "\"; tools/list "
                                                                            "has the live set")}})})},
              {"isError", Json::make_bool(true)}});
}

// POST /mcp — stateless single-response JSON-RPC 2.0 (docs/PLAN.md:131). Batch is refused
// by design (core/jsonrpc.hpp:9), which fleet::rpc::parse_request already implements.
void route_mcp(fleet::collector::Collector& coll, const fleet::http::Request& req,
               fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // LIFETIME RULE (core/http_server.hpp:8-11, refapi/http.hpp:27-28): req.body is a
  // borrowed view into the connection buffer. Copy out first thing; everything below works
  // on the copy.
  const std::string body(req.body);

  // Same request-encoding boundary as memoryd's handle_rpc (core/json.hpp:
  // requestEncoding) - the two servers own separate JSON-RPC handlers, so the
  // RULE is one helper and each calls it. A UTF-8 BOM is a marker, not content,
  // and is dropped before the strict parse; a UTF-16 mark names the expected
  // charset instead of being transcoded.
  std::string_view text = body;
  switch (fleet::requestEncoding(body)) {
    case fleet::RequestEncoding::kStripUtf8Bom:
      text = std::string_view(body.data() + fleet::kUtf8BomBytes,
                              body.size() - fleet::kUtf8BomBytes);
      break;
    case fleet::RequestEncoding::kUtf16Mark:
      json_reply(res, fleet::rpc::error(Json(), -32700,
                                        "parse error: expected UTF-8 without BOM; the body "
                                        "opens with a UTF-16 byte-order mark"));
      return;
    case fleet::RequestEncoding::kNone: break;
  }
  Json::ParseErr perr;
  const auto doc = Json::parse(text, &perr);
  if (!doc.has_value()) {
    json_reply(res, fleet::rpc::error(Json(), -32700, "parse error: " + perr.message));
    return;
  }

  Json err_response;
  const auto preq = fleet::rpc::parse_request(*doc, &err_response);
  if (!preq.has_value()) {
    if (!err_response.is_null()) {
      json_reply(res, err_response);
      return;
    }
    json_reply(res, fleet::rpc::error(Json(), -32600, "invalid request"));
    return;
  }

  // A notification gets no payload: 204, and Response::dump() omits Content-Length for it
  // (refapi/http.hpp:50).
  if (preq->is_notification()) {
    res.status = 204;
    return;
  }

  const Json& id = preq->id;
  if (preq->method == "initialize") {
    json_reply(res, fleet::rpc::result(id,
                                       obj({{"protocolVersion", str(kMcpProtocol)},
                                            {"capabilities", obj({{"tools", obj({})}})},
                                            {"serverInfo",
                                             obj({{"name", str(kServerName)},
                                                  {"version", str(kServerVersion)}})}})));
    return;
  }
  if (preq->method == "tools/list") {
    json_reply(res, fleet::rpc::result(id, tool_list()));
    return;
  }
  if (preq->method == "tools/call") {
    if (!preq->params.is_object()) {
      json_reply(res, fleet::rpc::error(id, -32602, "tools/call params must be an object"));
      return;
    }
    json_reply(res, fleet::rpc::result(id, tools_call(coll, preq->params)));
    return;
  }
  if (preq->method == "ping") {
    json_reply(res, fleet::rpc::result(id, obj({{"pong", Json::make_bool(true)}})));
    return;
  }
  json_reply(res, fleet::rpc::error(id, -32601, "method not found: " + preq->method));
}

}  // namespace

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
    print_usage(stderr);  // stderr on purpose: "zero non-JSON stdout" (docs/PLAN.md:133)
    return 0;
  }

  // 0. Optional log file, opened BEFORE any diagnostic so a refusal is captured too.
  // Same measured need as memoryd: the daemons run hidden with no stream redirection,
  // and this session two startup refusals left nothing readable to debug from.
  // Unbuffered; fail-closed if the file cannot be opened.
  if (!o.log.empty()) {
    // ONE handle, and only stderr. Two stdio FILE* on the same file each keep their
    // OWN tracked position, so a write through the second lands at a stale offset and
    // overwrites the first: measured in build-x1/control-server.log as
    // "ffleet-control: listening" and "fleet-control: signafleet-control: listening".
    // The server owns zero stdout ("zero non-JSON stdout", docs/PLAN.md:133), so
    // stdout is not redirected at all.
    if (std::freopen(o.log.c_str(), "a", stderr) == nullptr) {
      std::fprintf(stderr, "fleet-control: cannot open --log \"%s\"; refusing to start with "
                           "output going nowhere\n", o.log.c_str());
      return 1;
    }
    setvbuf(stderr, nullptr, _IONBF, 0);
  }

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
    if (!r.hint.empty()) std::fprintf(stderr, "fleet-control: hint: %s\n", r.hint.c_str());
    return 1;
  }

  // 1b. Bearer-token policy (wave-4a), BEFORE the signals, the collector and the listener:
  // a process that cannot honor its own security contract must not bind a port at all, not
  // even for a moment. Cheapest failure first, and nothing needs unwinding.
  // meta.token_file empty (absent, or the explicit `token_file = ""`) = no token, which is
  // the pre-wave-4a behavior — announced, not assumed.
  const std::string token_file = cfg.meta.token_file;
  std::string token;  // outlives the server: declared before it, and srv.stop() joins every
                      // worker before main's locals unwind
  if (!token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "fleet-control: %s\n", lr.message.c_str());
      return 1;  // fail-closed BEFORE bind — core refused, server decides to die
    }
    token = std::move(lr.token);
  } else {
    std::fprintf(stderr,
                 "fleet-control: NO TOKEN - api/mcp unauthenticated (set [meta] token_file)\n");
  }

  // 1c. The P14-3 upstream hop (the LOUD exception — see the block at the top of this
  // file). Endpoint from the config ([memory]); memoryd's credential from memoryd's OWN
  // 0600 token FILE, by PATH — read ONCE at startup through the same fail-closed
  // auth::load_token law as 1b: a proxy that cannot honor its own contract must not
  // bind at all. Empty [memory] token_file = the hop carries NO credential: announced,
  // never assumed — memoryd's own gate then answers its honest 401 and the proxy passes
  // it through (§6-4: no softer code, no fake success). The BYTES below never print.
  fleet::memproxy::Endpoint mem_ep;  // timeout_ms / max_body stay at memproxy's bounded
                                     // defaults — existing numbers, not new knobs
  mem_ep.host = cfg.memory.host;
  mem_ep.port = cfg.memory.port;
  const std::string mem_token_file = cfg.memory.token_file;
  std::string mem_token;  // outlives the server: declared before it, like `token` above
  if (!mem_token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(mem_token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "fleet-control: %s\n", lr.message.c_str());
      return 1;  // fail-closed BEFORE bind, same law as 1b
    }
    mem_token = std::move(lr.token);
  } else {
    std::fprintf(stderr,
                 "fleet-control: NO memoryd token - /api/memory/* carries no upstream credential "
                 "(set [memory] token_file)\n");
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
    std::fprintf(stderr, "fleet-control: cannot block SIGINT/SIGTERM: %s\n",
                 std::strerror(errno));
    return 1;
  }

  // 3. Collector. Declared before the server so its destruction order is safe: the server
  // is stopped (workers joined) first, then the collector thread is joined, and handlers
  // holding a reference to `coll` can no longer be running.
  fleet::collector::Collector coll(cfg);
  if (const Result r = coll.start(); !r.ok()) {
    std::fprintf(stderr, "fleet-control: %s", r.message.c_str());
    if (!r.hint.empty()) std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    return 1;
  }

  fleet::httpsrv::Server srv;
  srv.route("/api/board", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_board(coll, rq, rs);
  });
  srv.route("/api/events", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_events(coll, rq, rs);
  });
  // The ops allowlist is the parsed config — frozen at boot (restart to change it, same
  // law as the host table). The lambda borrows cfg.ops; the lifetime rule is the token's
  // and coll's: srv.stop() joins every worker before main's locals unwind.
  srv.route("/api/op", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_op_surface(cfg.ops, coll, rq, rs);
  });
  // The P14-3 same-origin memory proxy. The gate needs NOTHING new: auth.cpp's needs_token
  // answers true for the /api/ PREFIX (core/auth.cpp:187-191 — the /api/ prefix, the /git/
  // prefix added for P16-D, and exact /mcp), so /api/memory/* is covered by
  // the wave-4a hook exactly like every other /api/ route — verified by reading, not
  // asserted. The lambda borrows mem_ep/mem_token: same lifetime rule as token/coll —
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
  srv.route("/mcp", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_mcp(coll, rq, rs);
  });
  srv.set_static_dir(kStaticDir);  // the one-page board (docs/PLAN.md:127)

  // The gate (S3), installed as the transport's pre-dispatch hook (S2): httpsrv runs it on
  // every parsed request, before the route table and before the static fallback, and a
  // returned Response is sent verbatim with dispatch skipped. That ordering is what S4 asks
  // for: for a rejected /mcp request route_mcp() is never called, so the JSON body is never
  // parsed and no tool can be reached.
  // NO token → NO hook installed: unauthenticated mode is then literally the pre-wave-4a
  // request path (httpsrv tested that absent hook == old behavior), plus the announced
  // startup line above. `token` outlives the server: declared before it, and every worker is
  // joined by srv.stop() / ~Server before main's locals unwind.
  if (!token.empty()) {
    srv.set_pre_hook(fleet::auth::pre_hook(token));  // token copied into the hook; main's
  }  // `token` still feeds the ACTIVE / wide-bind startup lines below

  if (const Result r = srv.start(o.port, o.bind); !r.ok()) {
    std::fprintf(stderr, "fleet-control: %s", r.message.c_str());
    if (!r.detail.empty()) std::fprintf(stderr, ": %s", r.detail.c_str());
    if (!r.hint.empty()) std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    coll.stop();
    return 1;
  }

  std::fprintf(stderr,
               "fleet-control: listening on %s:%d (config=%s hosts=%zu interval_s=%d ops=%zu)\n",
               o.bind.c_str(), srv.chosen_port(), o.config.c_str(), cfg.hosts.size(),
               cfg.meta.interval_s, cfg.ops.size());
  if (!token.empty()) {
    // Path, not token: the file location is operator context, the secret is never printed.
    std::fprintf(stderr, "fleet-control: token auth ACTIVE for /api/* and /mcp (token_file=%s)\n",
                 token_file.c_str());
  }
  // Wide-bind warnings: NOT weakened by the token — reachable means reachable, said out
  // loud in both branches as before. With a token in place the line also names what is
  // now guarding that exposure.
  const char* const auth_state = token.empty()
                                     ? "NO TOKEN - api/mcp unauthenticated"
                                     : "Bearer token in force for /api/* and /mcp";
  if (o.bind != "127.0.0.1" && o.bind != "0.0.0.0") {
    std::fprintf(stderr, "fleet-control: bound to %s — reachable from that segment, %s\n",
                 o.bind.c_str(), auth_state);
  } else if (o.bind == "0.0.0.0") {
    std::fprintf(stderr, "fleet-control: bound to every interface, %s (see notes §8)\n",
                 auth_state);
  }

  // 4. Wait for a signal, then stop the server (joins its workers) and join the collector.
  // Order matters: stopping the server first guarantees no handler can be inside
  // coll.request_exec() when the collector thread exits.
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
  srv.stop();
  coll.stop();
  std::fprintf(stderr, "fleet-control: stopped\n");
  return 0;
}
