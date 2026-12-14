// memoryd — the P3 memory server process (PLAN §2 L43: "memoryd | NUC,
// systemd user | streamable-http `:PORT/mcp` + JSON API | memory server;
// **only writer** of `~/memory`; ingest queue; BM25; window manager").
// Linux/POSIX only. One process, one port:
//   POST /mcp      JSON-RPC 2.0 subset: initialize | tools/list | tools/call | ping
//   GET  /status   JSON — the board's Memory card source (§6 L145-146; §4 L109)
//   POST /ingest   JSON — append ONE {kind,actor,payload} envelope to the ingest
//                  queue (§2 L43; [LEAD-RULED 2026-12-02 — P4-prep + P8-FORWARD])
//   GET  /api/claims     JSON — browse EVERY lifecycle state, paged; ?q= searches
//                        the SEPARATE browse-only index, never the recall corpus
//                        (P14-2 §2a)
//   GET  /api/trace      JSON — SOURCE/TRACE for one claim: evidence (with the
//                        quote), lineage, and the reserved provenance slot that
//                        renders honest nulls (P14-2 §4c)
//   POST /api/lifecycle  JSON — {claim_id, action, reason}, applied IMMEDIATELY
//                        as an operator-keyed event (P14-2 §2b; [LEAD-RULED
//                        2026-12-02 — §8-1/§8-2: models propose, the operator applies])
//   GET  /api/sessions   JSON — [SF-2 2026-12-06] the sessions table: one row
//                        per pushed session (chunks, bytes, first/last stamp),
//                        paged (?page=&size=)
//   GET  /api/sessions/search  JSON — bounded text search over the table
//                        (?q=; scan and hit caps named in the answer)
//   GET  /api/sessions/<id>    JSON — one session's chunks (text or manifest
//                        via ?text=0|1, paged); <id> is the session label,
//                        percent-encoded — a raw '/' inside it is not parsed
//   GET  /api/sessions/<id>/files  JSON — the same session's chunk manifest
//                        (seq/sha/bytes/stamps, never text)
//   POST /api/sessions/export  JSON — {session} → reassembled chunk text at a
//                        named cap; truncation is flagged, never silent
//   GET  /api/sessions/coverage JSON — [ATT 2026-12-13] what each pushed session
//                        FILE declared (decoded length + sha256, chunk count, the
//                        attachmentIds it references) against what this store
//                        HOLDS; a session with no declaration is reported with
//                        completeness UNKNOWN, and every missing attachment is
//                        named with the reason (?page=&size=&session=&attachment=)
//                        (the <id> doors ride route_prefix; the exact routes
//                        above are checked first, so "search"/"export" as
//                        session labels are unreachable by their detail doors
//                        — disclosed, not papered over)
//
// Everything with testable logic lives in servers/memoryd_svc.{hpp,cpp} —
// THIS TU is wiring only: argv, config, token, signals, routes. main() lives
// here, and this TU is NEVER a fleet-test input (Makefile:14-15 law, same
// class as control_server.cpp; the executor adds: MEMORYD_SVC_SRC joins the fleet-test rule,
// MEMORYD_SRC the new memoryd rule — both named explicitly because
// src/servers/ is outside the wildcards, Makefile:10-13).
//
// The five names, OQ-16 RULED at kickoff: binary `memoryd` / unit
// `memoryd.service` / MCP serverName `memory` / kServerName `memory` (below)
// / tool prefix `mcp__memory__`. Port + bind: OQ-01 RULED — compiled default
// 127.0.0.1:9121 (control's :9120 precedent, same token model); flags below
// override exactly like control.
//
// SECURITY STATE, STATED PLAINLY (§7 L201: "All servers bind LAN-only,
// Bearer-token auth from 0600 config. Logging to stderr only."): the config's
// token_file turns auth ON. The process stats that file BEFORE it binds
// anything and refuses to start (exit 1) on any load_token refusal (the
// fail-closed policy lives in fleet::auth — REUSE, never fork, OQ-17 RULED).
// With NO token_file the pre-token behavior is announced, never assumed. The
// DEFAULT BIND IS STILL 127.0.0.1 either way and a wider bind prints a loud
// warning — same law as control_server.cpp:21-24.
//
// memoryd "has no page" (G15; brief §1). The static-file fallback is pointed
// at a directory that deliberately does not exist (kNoPageStaticDir), so a
// GET of any non-route path 404s and the board's page origin stays control's.
//
// Build (the executor's rule; single-line compile style, LIBS whole like
// every fleet link today):
//   g++ -std=c++23 -O2 -Wall -Wextra -pthread -Isrc src/servers/memoryd.cpp
//       src/servers/memoryd_svc.cpp src/core/[every .cpp except test.cpp]
//       -lssh2 -lssl -lcrypto -o build/memoryd

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#include "core/auth.hpp"           // fleet::auth — the one token policy (OQ-17 RULED: REUSE)
#include "core/honesty.hpp"        // fleet::Result, fleet::Code
#include "core/http.hpp"           // fleet::http::{Request, Response}
#include "core/http_server.hpp"    // fleet::httpsrv::Server
#include "core/json.hpp"           // fleet::Json (status_json dump)
#include "core/private_fs.hpp"     // fleet::private_fs — D-10 pack 2 umask belt
#include "core/version.hpp"        // fleet::version — the version law (src/core/version.hpp)
#include "servers/memoryd_svc.hpp" // fleet::memd::Service — all the logic

namespace {

using fleet::Json;
using fleet::Result;

constexpr const char* kDefaultConfig = "config/memoryd.toml";
constexpr int kDefaultPort = 9121;                // OQ-01 RULED: memoryd = 127.0.0.1:9121
constexpr const char* kDefaultBind = "127.0.0.1"; // NOT "0.0.0.0" — see header block
constexpr const char* kNoPageStaticDir = "web-memoryd-no-page"; // "has no page" law — see header

// ---- argv -----------------------------------------------------------------
struct Options {
  std::string config = kDefaultConfig;
  int port = kDefaultPort;
  std::string bind = kDefaultBind;
  std::string log; // optional: append every diagnostic here (see main step 0)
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

// --config <path> | --config=<path>, same for --port/--bind. Unknown flag =
// refusal: a typo must not silently run with defaults (control precedent
// :93-95, same law).
Options parse_args(int argc, char** argv) {
  Options o;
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
    if (name == "--config") {
      if (!need_value("--config", inline_val, i, o.config))
        return o;
      continue;
    }
    if (name == "--log") {
      if (!need_value("--log", inline_val, i, o.log))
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
               "usage: memoryd [--config <toml>] [--port <int>] [--bind <ip>]\n"
               "  --config  memoryd config TOML (default %s)\n"
               "  --port    listen port        (default %d)\n"
               "  --bind    listen address     (default %s; wider ONLY with a token in place)\n",
               kDefaultConfig, kDefaultPort, kDefaultBind);
}

// ---- file read (control precedent :161-174, internal-linkage duplication
// ratified by the wauth audit: byte-identical, ODR-safe) --------------------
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

// ---- response helpers (control precedent :177-189) ------------------------
void json_body(fleet::http::Response& res, const std::string& json, int status = 200) {
  res.status = status;
  res.set_header("Content-Type", "application/json");
  res.set_header("Cache-Control", "no-store"); // status is a live view; never cache it
  res.body = json;
}

void method_not_allowed(fleet::http::Response& res, const char* allow) {
  res.status = 405;
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body = "{\"error\":\"method not allowed\"}";
}

// ---- the routes (three P3 + three P14-2) ----------------------------------
void route_mcp(fleet::memd::Service& svc, const fleet::http::Request& req,
               fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // LIFETIME RULE (core/http_server.hpp:8-11): req.body is a borrowed view.
  // Copy out first thing; everything below works on the copy.
  const std::string body(req.body);
  std::string out_body;
  bool is_notification = false;
  if (!svc.handle_rpc(body, out_body, is_notification)) {
    // handle_rpc answers every envelope it is given; false would be a bug
    // class. Refuse honestly rather than send an empty 200.
    json_body(res,
              "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32603,"
              "\"message\":\"internal error\"}}",
              200);
    return;
  }
  if (is_notification) {
    // A notification gets no payload: 204, and Response::dump() omits
    // Content-Length for it (control precedent :404-407).
    res.status = 204;
    return;
  }
  json_body(res, out_body);
}

void route_status(fleet::memd::Service& svc, const fleet::http::Request& req,
                  fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  json_body(res, svc.status_json().dump());
}

// POST /ingest — [LEAD-RULED 2026-12-02 — P4-prep + P8-FORWARD]. THE ONLY
// WRITER-SIDE ENTRY POINT FOR OUTSIDE FACTS: {kind, actor, payload} appended to
// the ingest queue as one envelope (kinds: claim | research_note |
// session_delta). All the law lives in servers/memoryd_svc.cpp Service::ingest;
// THIS TU only turns a body into a Response. HTTP status stays 200 for every
// PARSED request and the honesty quartet carries the verdict — the /mcp route
// does exactly the same with its JSON-RPC errors above (:198-211), and §7 L191
// makes {code,message,detail,hint} the machine contract. The one exception is
// the transport's own over-cap answer: 413 from http_server.cpp:494-501 (measured
// bound 1 MiB, http_server.cpp:40), which is answered before any route runs, so no /ingest
// handler code sees a body past it (the service repeats the number as
// BAD_ARGS for callers that bypass the transport).
void route_ingest(fleet::memd::Service& svc, const fleet::http::Request& req,
                  fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // Same LIFETIME RULE as route_mcp: req.body is a borrowed view.
  const std::string body(req.body);
  Json out;
  const Result r = svc.ingest(body, out);
  if (!out.is_null()) {
    // The verdict rides in the quartet (code/message/detail/hint); the status
    // line stays 200 for anything PARSED — /mcp's in-body-error precedent above
    // (:198-211), and §7 L193 gives the machine its vocabulary without a second
    // channel (no status-code second truth to drift against).
    json_body(res, out.dump());
    return;
  }
  // ingest always fills the quartet; a null out is a bug class. Report the code
  // the service ACTUALLY returned together with the missing-body fact rather
  // than invent a quartet (route_mcp's empty-200 precedent, :198-204). If the
  // two contradict each other, that contradiction is the bug report.
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"ingest produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

// ---- P14-2 routes: browse / trace / lifecycle -------------------------------
// All three paths start "/api/", so fleet::auth's gate (auth.cpp:201-211: exact "/mcp" OR
// the "/api/" PREFIX OR the "/git/" PREFIX now added for the P16-D smart-HTTP door) already
// ran on them BEFORE this
// route table — the pre_hook below needs no map entry for them and this TU
// adds ZERO policy bytes (the OQ-17 REUSE law, unchanged by P14). Status-line
// law matches /mcp and /ingest above: a PARSED request answers 200 and the
// honesty quartet carries the verdict (§7 machine contract — no second truth
// to drift against); the transport still owns 413/400 ahead of every route.

// GET /api/claims?tier=&state=&scope=&q=&page=&size= — the operator's browse
// over EVERY lifecycle state (P14-2 §2a). Query parsing lives in the service.
void route_claims(fleet::memd::Service& svc, const fleet::http::Request& req,
                  fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  Json out;
  const Result r = svc.browse_claims(req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"browse produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

// GET /api/trace?claim_id=c-<10hex> — evidence + lineage for ONE claim
// (P14-2 §4). One claim per call; the id grammar is validated in the service.
void route_trace(fleet::memd::Service& svc, const fleet::http::Request& req,
                 fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  Json out;
  const Result r = svc.browse_trace(req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"trace produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

// POST /api/lifecycle {claim_id, action, reason} — the operator-APPLIED path
// (P14-2 §2b). The durable stamp is on the event (actor=operator, the store's
// commit→fold→views→git duty); the board ring row that mirrors the click is
// P14-3's proxy duty (control_server), not this process's.
void route_lifecycle(fleet::memd::Service& svc, const fleet::http::Request& req,
                     fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // Same LIFETIME RULE as route_mcp/route_ingest: req.body is a borrowed view.
  const std::string body(req.body);
  Json out;
  const Result r = svc.lifecycle_op(body, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"lifecycle produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

// ---- SF-2 routes: the sessions surface ---------------------------------------
// Same status-line law as the routes above: a PARSED request answers 200 and
// the honesty quartet carries the verdict. The <id> doors ride route_prefix
// (landed with SF-2 wave 1): the dispatcher checks exact routes first, so
// /api/sessions, /api/sessions/search and /api/sessions/export keep their
// exact semantics under the "/api/sessions/" prefix.
void route_sessions_list(fleet::memd::Service& svc, const fleet::http::Request& req,
                         fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
Json out;
  const Result r = svc.sessions_list(req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"sessions list produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

void route_sessions_coverage(fleet::memd::Service& svc, const fleet::http::Request& req,
                             fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  Json out;
  const Result r = svc.sessions_coverage(req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"sessions coverage produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

void route_sessions_search(fleet::memd::Service& svc, const fleet::http::Request& req,
                           fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  Json out;
  const Result r = svc.sessions_search(req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"session search produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

void route_sessions_export(fleet::memd::Service& svc, const fleet::http::Request& req,
                           fleet::http::Response& res) {
  if (req.method != "POST") {
    method_not_allowed(res, "POST");
    return;
  }
  // Same LIFETIME RULE as route_mcp/route_ingest: req.body is a borrowed view.
  const std::string body(req.body);
  Json out;
  const Result r = svc.sessions_export(body, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"session export produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

// The <id> prefix handler: /api/sessions/<id-encoded> (detail) and
// /api/sessions/<id-encoded>/files (manifest). The remainder is split at its
// LAST '/': labels may not contain a raw '/' (they are percent-encoded by the
// pusher's law), so a trailing "files" segment is the only legal suffix and
// anything else is named, not guessed.
void route_sessions_item(fleet::memd::Service& svc, const fleet::http::Request& req,
                         fleet::http::Response& res) {
  if (req.method != "GET") {
    method_not_allowed(res, "GET");
    return;
  }
  const std::string kPre = "/api/sessions/";
  const std::string rem(req.path.substr(kPre.size()));
  if (rem.empty()) {
    json_body(res,
              "{\"code\":\"BAD_ARGS\",\"message\":\"empty session id\","
              "\"detail\":\"\",\"hint\":\"shapes: /api/sessions/<id-encoded> and "
              "/api/sessions/<id-encoded>/files; the id is the percent-encoded session label\"}");
    return;
  }
  std::string id_enc = rem, tail;
  if (const auto sl = rem.rfind('/'); sl != std::string::npos) {
    id_enc = rem.substr(0, sl);
    tail = rem.substr(sl + 1);
  }
  if (!tail.empty() && tail != "files") {
    json_body(res,
              std::string("{\"code\":\"BAD_ARGS\",\"message\":\"unknown subpath \\\"") + tail +
                  "\\\"\",\"detail\":\"\",\"hint\":\"accepted: /api/sessions/<id-encoded> and "
                  "/api/sessions/<id-encoded>/files; the id must be percent-encoded — a raw '/' "
                  "inside it is not parsed\"}");
    return;
  }
  if (id_enc.empty()) {
    json_body(res,
              "{\"code\":\"BAD_ARGS\",\"message\":\"empty session id\","
              "\"detail\":\"\",\"hint\":\"shapes: /api/sessions/<id-encoded> and "
              "/api/sessions/<id-encoded>/files; the id is the percent-encoded session label\"}");
    return;
  }
  Json out;
  const Result r = (tail == "files") ? svc.sessions_files(id_enc, req.raw_query, out)
                                     : svc.sessions_detail(id_enc, req.raw_query, out);
  if (!out.is_null()) {
    json_body(res, out.dump());
    return;
  }
  json_body(res, std::string("{\"code\":\"") + fleet::to_string(r.code) +
                     "\",\"message\":\"session door produced no response body\","
                     "\"detail\":\"\",\"hint\":\"retry; if it repeats, check the memoryd log\"}");
}

} // namespace

#ifdef _WIN32
// NO CONSOLE, ON PURPOSE, AND NOT FOR TIDINESS. A console-subsystem process
// launched outside a shell (WmiPrvSE, Task Scheduler) is given a NEW console: a
// window appears on the operator's desktop, and the daemon is attached to that
// console's life. When the console goes away the process gets CTRL_CLOSE_EVENT, our
// handler runs, and the daemon shuts down cleanly on purpose - which is what those
// logs recorded ("...signa" cut off mid-phrase of the shutdown banner) and what I
// misread for rounds as an outside killer. Operator law is hidden/background; a
// window is also a leash. Declared at file scope because a linkage specification is
// illegal inside a function body; the daemon's output channel is --log either way.
extern "C" __declspec(dllimport) int FreeConsole(void);
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  FreeConsole();
#endif
  // D-10 pack 2: the daemon states umask 0077 for its whole life, before any
  // file can be created. The private-by-creation seams already state every mode
  // they need; this belt covers anything that forgets, so a missed seam lands
  // owner-only instead of at the inherited umask. Windows has no umask; the
  // call is a no-op there and privacy there is the DACL law.
  fleet::private_fs::tighten_umask();
  Options o = parse_args(argc, argv);
  if (!o.err.empty()) {
    std::fprintf(stderr, "memoryd: %s\n", o.err.c_str());
    print_usage(stderr);
    return 1;
  }
  if (o.help) {
    print_usage(stderr); // stderr on purpose: "zero non-JSON stdout" (§8 L205)
    return 0;
  }

  // 0. Optional log file, opened BEFORE any diagnostic so that a refusal - a bad
  // config key, an unprivate token_file, a bind failure - is captured too. The need
  // is measured, not theoretical: the daemons run hidden (CreateNoWindow, no stream
  // redirection) and this session two startup refusals were completely unreadable,
  // leaving only "it is not listening" to debug from. Unbuffered, so the last words
  // are actually on disk when the process dies. Fail-closed on open failure: starting
  // anyway with output going nowhere is the exact defect this flag removes.
  if (!o.log.empty()) {
    // ONE handle, and only stderr. Two stdio FILE* on the same file each keep their
    // OWN tracked position, so a write through the second one lands at a stale
    // offset and overwrites what the first wrote: measured in build-x1/memoryd.log
    // as "memormemoryd: listening" and "memoryd: sigmemoryd: listening" - a log
    // that reads like a clean boot is not a clean boot. The daemons own zero
    // stdout ("zero non-JSON stdout", §8 L205), so stdout is not redirected at all.
    if (std::freopen(o.log.c_str(), "a", stderr) == nullptr) {
      std::fprintf(stderr,
                   "memoryd: cannot open --log \"%s\"; refusing to start with output "
                   "going nowhere\n",
                   o.log.c_str());
      return 1;
    }
    setvbuf(stderr, nullptr, _IONBF, 0);
  }

  // The version law (src/core/version.hpp): the daemon states the commit it
  // stands on and the moment of its build. First diagnostic, after the log is
  // opened, so a run refused later still says which build it was.
  std::fprintf(stderr, "memoryd: version %s\n", fleet::version::version_string().c_str());

  // 1. Config: read the text, hand it to the strict loader ([LEAD-RULED
  // 2026-12-02 — P3-OQ-01/P3-OQ-12]: argv --config only, zero getenv; mode (a)
  // fail-closed absolute): one unknown key refuses startup, nothing served —
  // systemd's StartLimitBurst makes a typo loud, not silent).
  std::string err;
  const std::string text = read_file(o.config, err);
  if (!err.empty()) {
    std::fprintf(stderr, "memoryd: %s\n", err.c_str());
    return 1;
  }
  fleet::memd::SvcConfig cfg;
  std::string human_err;
  if (const Result r = fleet::memd::load_config(text, cfg, human_err); !r.ok()) {
    std::fprintf(stderr, "memoryd: %s\n", human_err.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, "memoryd: hint: %s\n", r.hint.c_str());
    return 1;
  }

  // 1b. Bearer-token policy BEFORE anything binds (control precedent :468-486,
  // fleet::auth::load_token fail-closed law): cheapest failure first, nothing
  // needs unwinding. Empty token_file = announced unauthenticated mode.
  std::string token; // outlives the server: declared before it; srv.stop()
                     // joins every worker before main's locals unwind
  if (!cfg.token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(cfg.token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "memoryd: %s\n", lr.message.c_str());
      return 1; // core refused; the server decides to die (auth.hpp honesty law)
    }
    token = std::move(lr.token);
  } else {
    std::fprintf(stderr, "memoryd: NO TOKEN - mcp/status/ingest and /api/* unauthenticated "
                         "(set token_file in the config)\n");
  }

  // 2. Signals, BEFORE any thread exists so every httpsrv worker inherits both
  // decisions (control precedent :488-504, verbatim policy): SIGPIPE ignored
  // (httpsrv sends with MSG_NOSIGNAL; this is the belt), SIGINT/SIGTERM
  // blocked so sigwait() in main is the ONLY place they can land.
  std::signal(SIGPIPE, SIG_IGN);
  sigset_t blocked;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGINT);
  sigaddset(&blocked, SIGTERM);
  if (pthread_sigmask(SIG_BLOCK, &blocked, nullptr) != 0) {
    std::fprintf(stderr, "memoryd: cannot block SIGINT/SIGTERM: %s\n", std::strerror(errno));
    return 1;
  }

  // 3. The service. It owns no thread of its own (queue + index are passive
  // state under its mutex), so destruction order is trivially safe: stop the
  // server (join workers) before main's locals unwind.
  fleet::memd::Service svc(cfg);
  if (const Result r = svc.init(); !r.ok()) {
    std::fprintf(stderr, "memoryd: %s", r.message.c_str());
    if (!r.detail.empty())
      std::fprintf(stderr, ": %s", r.detail.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    return 1;
  }

  fleet::httpsrv::Server srv;
  srv.route("/mcp", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_mcp(svc, rq, rs);
  });
  srv.route("/status", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_status(svc, rq, rs);
  });
  srv.route("/ingest", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_ingest(svc, rq, rs);
  });
  // [P14-2] The operator surface. "/api/" is the gate's own prefix law, so
  // these three join the token set with NO policy code added anywhere.
  srv.route("/api/claims", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_claims(svc, rq, rs);
  });
  srv.route("/api/trace", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_trace(svc, rq, rs);
  });
  srv.route("/api/lifecycle", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_lifecycle(svc, rq, rs);
  });
  // [SF-2 2026-12-06] The sessions surface — five doors under the SAME "/api/"
  // gate law (auth.cpp:187-191 covers the prefix; zero policy bytes added).
  // Exact routes first (dispatcher order), then the <id> prefix route.
  srv.route("/api/sessions", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_sessions_list(svc, rq, rs);
  });
  srv.route("/api/sessions/search", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_sessions_search(svc, rq, rs);
  });
  srv.route("/api/sessions/export", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_sessions_export(svc, rq, rs);
  });
  // Exact route, registered like search/export: the dispatcher checks exact routes
  // before route_prefix, so "coverage" is never read as a session label.
  srv.route("/api/sessions/coverage", [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
    route_sessions_coverage(svc, rq, rs);
  });
  srv.route_prefix("/api/sessions/",
                   [&](const fleet::http::Request& rq, fleet::http::Response& rs) {
                     route_sessions_item(svc, rq, rs);
                   });
  srv.set_static_dir(kNoPageStaticDir); // memoryd "has no page" (G15) — see header

  // The gate (control precedent :529-540): fleet::auth's pre_hook installed
  // verbatim — REUSE, not a fork (OQ-17 RULED). The one memoryd addition is a
  // PATH MAP, not policy: §4 L109 names the endpoint `GET /status` while the
  // landed gate covers "/api/*" + exact "/mcp" AND the "/git/" PREFIX
  // (core/auth.cpp:187-191, the /git/ clause landed 2026-12-03 for the P16-D smart-HTTP door)
  // (auth.hpp needs_token law), so a request to /status is handed to the SAME module gate
  // as a copy whose path reads "/api/status". Zero policy bytes re-implemented; the header comment
  // below is the audit trail, carried as P3-OQ-02 for the lead's canonical-path
  // ruling. NO token → NO hook installed. [LEAD-RULED 2026-12-02 — P4-prep]: POST /ingest joins
  // the SAME map
  // ("/api/ingest") — the same module, the same 401-before-parse behavior
  // (auth.hpp: the PreHook runs on EVERY parsed request, before the route table
  // and before any handler sees a body), and the same NO TOKEN → NO HOOK rule.
  // [P14-2]: GET /api/claims, GET /api/trace and POST /api/lifecycle need NO
  // map entry at all — their paths already carry the gate's own "/api/" prefix
  // (core/auth.cpp:189, "path.rfind(\"/api/\", 0) == 0" — the whole predicate is
  // core/auth.cpp:187-191, which now gates the /api/ PREFIX, the /git/ PREFIX added for
  // the P16-D smart-HTTP door, and exact /mcp), so they fall through
  // to gate(req) below and get the SAME 401-before-parse answer. Read and
  // verified at core/auth.cpp:187-191; zero policy bytes added here or anywhere.
  if (!token.empty()) {
    auto gate = fleet::auth::pre_hook(token); // token copied into the closure
    srv.set_pre_hook(
        [gate](const fleet::http::Request& req) -> std::optional<fleet::http::Response> {
          if (req.path == "/status" || req.path == "/ingest") {
            fleet::http::Request mapped = req;
            // same gate, memoryd's endpoint names (§4 L109 + the P4-prep ruling)
            mapped.path = (req.path == "/status") ? "/api/status" : "/api/ingest";
            return gate(mapped);
          }
          return gate(req);
        });
  }

  if (const Result r = srv.start(o.port, o.bind); !r.ok()) {
    std::fprintf(stderr, "memoryd: %s", r.message.c_str());
    if (!r.detail.empty())
      std::fprintf(stderr, ": %s", r.detail.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, " — hint: %s", r.hint.c_str());
    std::fprintf(stderr, "\n");
    return 1;
  }

  std::fprintf(
      stderr,
      "memoryd: listening on %s:%d as MCP server \"%s\" v%s (config=%s store=%s queue=%s)\n",
      o.bind.c_str(), srv.chosen_port(), fleet::memd::kServerName, fleet::memd::kServerVersion,
      o.config.c_str(), cfg.store_root.c_str(), cfg.queue_dir.c_str());
  if (!token.empty()) {
    // Path, not token: the file location is operator context, the secret is
    // never printed (control precedent :554-558).
    std::fprintf(stderr,
                 "memoryd: token auth ACTIVE for /mcp, /status, /ingest and the /api/ prefix "
                 "(claims, trace, lifecycle, sessions) (token_file=%s)\n",
                 cfg.token_file.c_str());
  }
  const char* const auth_state =
      token.empty() ? "NO TOKEN - mcp/status/ingest and /api/* unauthenticated"
                    : "Bearer token in force for /mcp, /status, /ingest and the /api/ prefix";
  if (o.bind != "127.0.0.1" && o.bind != "0.0.0.0") {
    std::fprintf(stderr, "memoryd: bound to %s — reachable from that segment, %s\n", o.bind.c_str(),
                 auth_state);
  } else if (o.bind == "0.0.0.0") {
    std::fprintf(stderr, "memoryd: bound to every interface, %s\n", auth_state);
  }

  // 3b. D1 — THE QUEUE HAS A CONSUMER NOW. [RQ-5 RULED by the operator 2026-12-03:
  // "queued items need to be ingested".] Before this, nothing in the daemon ever
  // called drain: /ingest accepted envelopes, grew pending.jsonl, and the spine was
  // write-only (PLAN §5b). Drain once at startup to apply whatever was pending before
  // this process existed, then tick every 5 s. drain_pending removes only entries it
  // applied, so a restart can never lose a queued item. The 64/5s cadence is now the
  // CONFIG DEFAULT (drain_batch / drain_interval_ms), not a literal: measured at
  // ≤768 entries/min it is the binding limit on any bulk consolidation, and a daemon
  // that cannot be told to drain faster is a daemon that cannot be restored to.
  std::atomic<bool> drain_stop{false};
  {
    fleet::Json drained_out;
    const fleet::Result r = svc.drain_pending(cfg.drain_batch, drained_out);
    if (!r.ok()) {
      std::fprintf(stderr, "memoryd: startup drain refused: %s\n", r.message.c_str());
    } else {
      std::fprintf(stderr, "memoryd: startup drain %s\n", drained_out.dump().c_str());
    }
  }
  std::thread drainer([&svc, &drain_stop, batch = cfg.drain_batch,
                       every_ms = cfg.drain_interval_ms] {
    while (!drain_stop.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(every_ms));
      if (drain_stop.load())
        break;
      fleet::Json out;
      const fleet::Result r = svc.drain_pending(batch, out);
      // A drain that refused or stopped at a head it cannot consume is the one
      // state the queue can be in FOREVER (claim and session_delta have consumers
      // — SF-2 2026-12-06; research_note/fuel ahead of them still hold the head).
      // Discarding the result -
      // as this did - made the stall invisible: the queue looked fine and never
      // drained. The empty-queue tick stays silent, so this costs nothing at rest.
      if (!r.ok()) {
        std::fprintf(stderr, "memoryd: drain tick refused: %s\n", r.message.c_str());
      } else if (const fleet::Json* stop = out.find("stopped_at");
                 stop != nullptr && !stop->is_null()) {
        std::fprintf(stderr, "memoryd: drain stalled (queue is not draining): %s\n",
                     out.dump().c_str());
      }
    }
  });

  // 4. Wait for a signal, then stop the server (joins its workers). A failed
  // wait still shuts down cleanly, exit 0 — nothing here may claim a result
  // it did not observe (control precedent :573-589).
  int sig = 0;
  const int sw = sigwait(&blocked, &sig);
  if (sw != 0) {
    std::fprintf(stderr, "memoryd: sigwait failed: %s\n", std::strerror(sw));
  } else {
    std::fprintf(stderr, "memoryd: signal %d received, shutting down\n", sig);
  }
  drain_stop.store(true); // stop the drain tick before teardown, then join it
  drainer.join();
  srv.stop(); // idempotent, ≤~5 s documented worst case (http_server.hpp:94-99)
  std::fprintf(stderr, "memoryd: stopped\n");
  return 0;
}
