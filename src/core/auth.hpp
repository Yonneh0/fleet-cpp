#pragma once
// fleetcore token auth — the wave-4a Bearer-token policy, EXTRACTED VERBATIM from
// src/servers/control_server.cpp (base sha f8eaa592cfa6, 706 L; blocks moved, not
// rewritten — see the old->new map in rewire-notes.md). Plan ruling: this is THE ONE
// implementation of the token policy for the fleet (drift law §7); memoryd and
// websearch-server must consume this module, they must not fork the gate.
//
// Policy (restated so the module is self-contained; behavior is wave-4a's, unchanged):
//   * A 0600 token file turns auth ON. load_token() refuses fail-closed on: missing
//     path, non-regular file, ANY group/world mode bit, > 4096 bytes, read error,
//     empty-after-trimming-trailing-newlines. Every message names the PATH, never a
//     secret. Trailing newlines are the ONLY trim — leading spaces and '\r' survive,
//     which makes a CRLF file fail to match (stricter, honest).
//   * /api/* as a PREFIX, /mcp EXACTLY, and /git/ as a PREFIX require the credential. The
//     /git/ clause is new (P16-D prep): the law is that content-bearing doors carry the
//     token, and /git/<slug>/… answers with repository content, so it is an /api/-class
//     door; "/git" with no trailing slash and "/gitx" are NOT matched (the compared prefix
//     is "/git/", see the implementation comment and test_auth.cpp's git case).
//     Header "Authorization: Bearer <token>" (EXACT scheme, case-sensitive, exact bytes,
//     nothing after the token) OR query param ?token=<token> (percent-decoded by
//     parse_query). Both compared with secret_equal — timing-safe.
//   * Rejection is ALWAYS 401 + the fixed strict-JSON body, no-store, no
//     WWW-Authenticate, no token echo, no hint about which check failed.
//   * Statics (GET /, /index.html, /app.js, /style.css, the rest of web/) are ALWAYS
//     exempt — the browser has to load the page before it can ask for a credential.
//
// Honesty law (why NOTHING in here calls exit()):
//   A core module REFUSES; the process that owns the endpoints DECIDES to die.
//   load_token() returns an honest LoadResult {ok, token, message} — it never prints,
//   never aborts, never exits. control_server keeps its fail-closed startup policy
//   verbatim (control_server.cpp:586-591): print the refusal to stderr and exit(1)
//   BEFORE binding a port. That policy stays server-side and this module makes it
//   possible — not optional.
//
// Ordering knowledge (proven on-box; keep this in mind when wiring):
//   httpsrv runs the PreHook on EVERY parsed request, BEFORE the route table and
//   BEFORE the static-file fallback (http_server.cpp:348-365); a returned Response is
//   sent verbatim and dispatch stops — no route ran, no static file opened, no handler
//   parsed the body. Statics stay open NOT because the hook skips them but because
//   needs_token() answers false for them; the hook still sees them first.
//
// Link: src/core/auth.cpp falls inside the Makefile's CORE_SRCS wildcard — fleet-test
// AND fleet-control both compile it with zero Makefile edits (see rewire-notes.md).

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "core/http.hpp"  // fleet::http::{Request, Response, parse_query}

namespace fleet::auth {

// Minimal config holder, reserved by the plan ruling. Today the module needs exactly one
// knob — the loaded secret — and pre_hook() takes it directly; services keep their own
// config parsing (config.hpp owns token_file) and hand the loaded token over. Kept honest:
// nothing pretends to consume this yet.
struct Config {
  std::string token;
};

// The variant-ish honest answer of load_token(). ok == true  => token is set, message is
// empty. ok == false => message is the refusal (names the PATH only), token is empty.
struct LoadResult {
  bool ok = false;
  std::string token;
  std::string message;
};

// Read + validate the token file. FAIL-CLOSED by ruling: every unexpected condition is a
// refusal, and the message names the PATH (never the contents). The caller decides what a
// refusal costs — control_server's answer stays: stderr + exit(1) before bind.
LoadResult load_token(const std::string& path);

// Pure path gate: "/mcp" EXACTLY, "/api/" as a PREFIX (a stray /api/board/ is gated even
// though it would 404 later). Everything else NEVER needs the token.
bool needs_token(std::string_view path);

// Length precheck (a length mismatch is not the secret), then XOR-accumulate over every
// byte pair: neither the duration nor the branch pattern depends on WHERE the two differ.
// Public because sibling services (memoryd, websearch-server) need the same compare.
bool secret_equal(std::string_view a, std::string_view b);

// The rejection: 401 + fixed strict-JSON body + Cache-Control: no-store. No WWW-
// Authenticate (the ruling fixed the response to status + this body), no echo, no hints.
fleet::http::Response unauthorized_response();

// The full per-request gate, ready for httpsrv::Server::set_pre_hook. The return type is
// structurally EXACTLY fleet::httpsrv::PreHook (http_server.hpp:51-52) — spelled out here
// so auth.hpp does not drag http_server.hpp (sockets/threads) into every consumer.
//   nullopt  -> proceed to dispatch;  Response -> sent verbatim, dispatch skipped.
// Empty token => the hook gates NOTHING (belt, moved with the lambda); the wiring rule is
// unchanged: no token, no hook installed at all (control_server.cpp:647).
// The token is captured BY VALUE into the closure. The original captured [&token] — safe
// there ONLY because main's `token` outlives the server via srv.stop() joining every
// worker; a reusable module cannot assume its caller's stack lives that long, and one
// copy at install time costs nothing per request.
std::function<std::optional<fleet::http::Response>(const fleet::http::Request&)>
pre_hook(std::string token);

}  // namespace fleet::auth
