#pragma once
// MODULE — memory proxy (P14-3): control's same-origin forwarding hop to memoryd.
//
// WHY THIS EXISTS (the LOUD law — this is the ONE intentional widening of the
// "control owns no network" rule in the whole P14 design, and the round-10
// executor must read this before approving it):
//   fleet-control normally owns NO network of its own — every board fact comes
//   from the collector thread (servers/collector.hpp "THREAD CONTRACT"; the rule
//   is stated at control_server.cpp:10-13 and restated per-route in the
//   handlers). This surface adds exactly ONE bounded, SYNCHRONOUS, localhost-only
//   call (memoryd answers at 127.0.0.1:9121, the same box the board calls
//   "nuc") and deliberately does NOT route it through the collector. Two stated
//   reasons (docs/PLAN.md P14 row via p14design §2d, binding ruling 5):
//   (a) file-disjointness — collector.cpp is p13bc's LIVE file, so P14-3 cannot
//   touch it; (b) an interactive click must never queue behind the 2 s scrape
//   tick. LAN-only + Bearer token as everywhere else; the credential is a token-
//   FILE PATH per the landed secret law (meta.token_file law: auth.hpp +
//   config.cpp:388-391) — the token's BYTES never appear in this code, in the
//   config text, or in any log or Result message (header names only, the
//   http_client discipline, http_client.hpp:66-78).
//
// The pure half is the TESTABLE heart of this module and lives HERE: request
// construction for memoryd's /api/ surface (verbatim query passthrough — this
// proxy rewrites nothing), the lifecycle-action gate that names the audit-ring
// row (verb "mem-<action>", the existing row shape at control_server.cpp:267-273,
// pushed through the existing coll.push_event machinery), and the honest outcome
// map: a refusal is never reported as a softer thing ("never fake success"; the
// class words are fleet::to_string(Code), the honesty quartet at
// control_server.cpp:206-214; the status map is the LANDED ops::status_for —
// no new Codes, no new mappings, ever, without a ruling, core/ops.hpp:21-23).
//
// The one I/O function (post) mirrors src/core/http_client.cpp's discipline —
// non-blocking connect + poll + recv under ONE deadline, Connection: close
// framing, MSG_NOSIGNAL — because that v1 client is GET-only (http_client.cpp:429
// builds "GET " only). Result vocabulary follows sshx + http_client:
// a peer that cannot be resolved or REFUSES the connect is Code::HostUnreachable
// — the answer control's landed peer-reach path already gives (sshx.cpp:207/224,
// pinned by test_ops.cpp:561 to 502) — NOT the v1 serve-scrape Timeout collapse
// (http_client.cpp:321-323), which is a collector retry-policy detail, not a
// "peer down" word. A deadline that expires is Timeout (504); protocol garbage
// is RemoteError (502); argument shape is BadArgs (400). Ok = a COMPLETED
// exchange, any status: the caller inspects out.status (an observed 404/401 is
// an honest success of the transport, http_client.hpp:10-13 law).

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "core/honesty.hpp"        // fleet::{Result, Code, to_string}
#include "core/http.hpp"           // fleet::http::Request (the route shape in)
#include "core/http_client.hpp"    // fleet::httpclient::ClientResponse (the shared answer shape)

namespace fleet::memproxy {

// ---- the upstream endpoint: paths and ports ONLY, never token bytes -----------
struct Endpoint {
  std::string host = "127.0.0.1";  // LAN-only: memoryd runs on the same box
  int port = 9121;                 // memoryd's listen port (design §2d; config-widened)
  std::string token_file;          // token-file PATH per the landed secret law
  int timeout_ms = 1500;           // ONE deadline over connect+send+recv — bounded
                                   // small so a dead memoryd answers the click
                                   // instead of hanging it; NOT the collector's 5 s
  std::size_t max_body = 1024 * 1024;  // body cap BEFORE the forward: the same
                                       // existing number as http.hpp:44's default
                                       // max_body_bytes and http_client's default —
                                       // no new tunable
};

// ---- what control asks upstream (pure data; testable without sockets) --------
struct Forward {
  std::string method;  // "GET" | "POST"
  std::string path;    // memoryd's origin-form target; query carried VERBATIM
  std::string body;    // POST: byte-verbatim passthrough; GETs leave it empty
  std::string action;  // lifecycle action (POST only; "" for GETs)
};

// GET /api/memory/claims -> memoryd GET /api/claims. The browser's query is
// copied through BYTE-FOR-BYTE (tier/state/scope/q/page/size are memoryd's to
// interpret — P14-2 owns that grammar; rewriting here would fork it).
Forward claims_query(const fleet::http::Request& req);

// GET /api/memory/trace -> memoryd GET /api/trace. Same verbatim rule.
Forward trace_query(const fleet::http::Request& req);

// POST /api/memory/op -> memoryd POST /api/lifecycle. The shape gate here is the
// MINIMUM the control edge owns: a strict JSON object, the action verb in the
// five-set (the ring row is named from it — a request whose class we cannot
// name must not reach the ring), claim_id present + non-empty (its FULL
// validation — c-<10hex>, live-state legality, reason length — is memoryd's,
// design §2b), reason optional, body under the cap BEFORE any socket. The body
// travels VERBATIM; memoryd re-validates and stays the single store-side
// chokepoint. Refusals here ship the honesty quartet and NO ring row —
// "nothing ran" is the row law of route_op_surface (control_server.cpp:311-312).
struct OpBuild {
  fleet::Result outcome = fleet::Result::success();
  Forward req;              // set only when outcome.ok()
  std::string verb;         // "mem-" + action — set only when outcome.ok()
};
OpBuild op_request(const std::string& body, std::size_t cap_bytes);

// The lifecycle five-set — the ring-row vocabulary ALONE. "mem-drop" is the
// control-side word; the event op behind it is memoryd's "retire" (design §1b:
// DROP rides retire, terminal). Returns "" for anything outside the five.
std::string ring_verb(const std::string& action);

// The forwarded credential header. Empty token => NO header (the upstream
// answers its own honest 401 through its own gate — passthrough, never a
// control-side fake). The value is the ONE place token bytes exist at runtime;
// no Result message from this module ever carries a header VALUE (names only,
// http_client.cpp:281-284 law), so nothing here can leak the secret into a log.
std::vector<std::pair<std::string, std::string>> bearer_header(const std::string& token);

// The ONE transport here (POSTs; GET routes call fleet::httpclient::get
// directly — the landed GET client). `out` is cleared on entry and carries data
// ONLY when Ok returns (http_client.hpp:13 law). The bearer header comes in via
// `headers` (built by bearer_header) so this function never opens a file.
fleet::Result post(const Endpoint& ep, const Forward& req,
                   fleet::httpclient::ClientResponse& out,
                   const std::vector<std::pair<std::string, std::string>>& headers);

// The honest outcome map (pure; no I/O). Given the transport's Result and — when
// Ok — the upstream ClientResponse, it says what the browser gets and what the
// audit ring records. Laws, in force order:
//   * transport refusal: http = ops::status_for(code) — the LANDED map, nothing
//     softer; body = the caller's honesty quartet (Decision.transport IS the
//     Result to render); row "fail" + the class word. NEVER a fake success.
//   * upstream answered: status and body pass through VERBATIM — a memoryd 401
//     stays 401 ("no softer code", §6-4); the row is "ok" only for a 200; any
//     other upstream status names its class word on the row (401 -> AUTH_FAILED,
//     else REMOTE_ERROR) so the events table shows WHICH refusal happened.
// Row fields feed the EXISTING EventRow shape (status/host/verb/dur_ms/code)
// through coll.push_event — no new row shape, ever (§2e).
struct Decision {
  bool answered = false;         // true = the upstream answered (transport Ok)
  int http_status = 500;         // verbatim upstream status, else status_for()
  std::string passthrough_body;  // answered ONLY: the upstream body, byte-for-byte
  fleet::Result transport;       // !answered ONLY: the quartet the caller renders
  std::string row_status;        // ring vocabulary: "ok" | "fail"
  std::string row_code;          // class word to_string(Code), "" when row "ok"
};
Decision decide(const fleet::Result& transport, const fleet::httpclient::ClientResponse& answered);

}  // namespace fleet::memproxy
