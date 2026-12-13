// fleetcore token auth — implementation. EVERY body here was MOVED from
// src/servers/control_server.cpp, not rewritten; the moved-from marker there is
// :228-229. Message strings are byte-identical
// (they are asserted substring-by-substring in src/tests/test_auth.cpp). No exit(), no
// printing, no throwing across the module boundary — the base threw nothing (plain bool /
// out-params), and LoadResult keeps that shape honest.

#include "core/auth.hpp"

#include <sys/stat.h> // stat, S_ISREG, mode bits (token-file policy)
#if defined(_WIN32)
#include "core/compat/win_posix.hpp" // fleet::win::acl_private_to_owner below (:129)
#endif

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace fleet::auth {
namespace {

// ---- file read (dependency of load_token) --------------------------------
// MOVED from control_server.cpp:197-211 (a copy, not a move-out: the server keeps its own
// read_file — it also loads the TOML config with it at :805). Both copies have internal
// linkage (anonymous namespaces on each side), so there is no ODR issue; body is byte-
// faithful because load_token's "token_file " + read_err composition below relies on
// read_err ALREADY quoting the path.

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

// ---- the credential check -------------------------------------------------
// MOVED verbatim from control_server.cpp (marker :228-229). Kept FILE-LOCAL: the
// gate is honest only through pre_hook(); a half-used token_ok (e.g. header check without
// the empty-secret line) is exactly the fork the drift law forbids.
//
// The credential itself: header "Authorization: Bearer <token>" (EXACT scheme, exact bytes,
// nothing after the token) OR query param token=<token> — the latter exists so a plain
// browser page / curl one-liner can reach the API. Both compared with secret_equal.
// parse_query percent-decodes, so a token with reserved characters works URL-encoded.
// An unset secret satisfies NOTHING: without this first line secret_equal("", "") would be
// true and a bare "?token=" would authenticate, which is the opposite of fail-closed.
bool token_ok(const std::string& token, const fleet::http::Request& req) {
  if (token.empty())
    return false;
  constexpr std::string_view kPrefix = "Bearer ";
  if (const std::string* h = req.header("authorization"); h != nullptr) { // http.hpp:29
    if (h->size() > kPrefix.size() && h->compare(0, kPrefix.size(), kPrefix) == 0) {
      if (secret_equal(std::string_view(*h).substr(kPrefix.size()), token))
        return true;
    }
  }
  for (const auto& kv : fleet::http::parse_query(req.raw_query)) { // http.hpp:41
    if (kv.first == "token" && secret_equal(kv.second, token))
      return true;
  }
  return false;
}

} // namespace

// ---- timing-safe compare --------------------------------------------------
// MOVED verbatim from control_server.cpp (marker :228-229).

// Timing-safe secret compare. Lengths first (a length mismatch is not the secret, and the
// loop below would not reveal one either way), then XOR-accumulate over every byte pair so
// neither the duration nor the branch pattern depends on WHERE the two differ: the loop has
// no early exit, and the OR of the XORs is zero only when every byte pair was equal.
bool secret_equal(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const int x = static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    diff = static_cast<unsigned char>(diff | x);
  }
  return diff == 0;
}

// ---- token file loader ----------------------------------------------------
// MOVED from control_server.cpp (marker :228-229). The ONLY textual change: the two out-params
// (token, err) became LoadResult fields (err -> res.message, token -> res.token); every
// check, in order, and every message string is byte-faithful. exit() lives nowhere in
// this file — the server that loads decides whether to die (honesty law, auth.hpp).

// Read + validate the token file. FAIL-CLOSED by ruling: every unexpected condition is a
// refusal to start, and the message names the PATH (never the contents).
LoadResult load_token(const std::string& path) {
  LoadResult res;
  struct stat st;
  if (::stat(path.c_str(), &st) != 0) {
    res.message = "token_file \"" + path + "\": " + std::strerror(errno);
    return res;
  }
  // Flagged addition beyond the letter of the ruling, same fail-closed direction: the thing
  // behind the path must be a regular file. (A directory opens for reading and then fails
  // mid-read; pretending otherwise would report a security check we did not perform.)
#if defined(_WIN32)
  // UCRT spells the mode bits _S_IF*, the same bits under the same names.
  const bool regular = (st.st_mode & _S_IFREG) != 0;
#else
  const bool regular = S_ISREG(st.st_mode) != 0;
#endif
  if (!regular) {
    res.message = "token_file \"" + path + "\" is not a regular file";
    return res;
  }
  // The point of the 0600 requirement (the token-file law): with a group or world bit set the
  // secret is not private, so do not start. Checked before the contents — the mode is the
  // contract, the bytes are not.
#if defined(_WIN32)
  // Windows stat() answers 0444/0666 from the read-only attribute, so the group/world bits
  // cannot answer this question here — and because they are always set, testing them would
  // mean the daemon never starts on X1. The law is put to the DACL instead: an allow-ACE
  // naming a principal this logon is not is exposure, and so is a DACL we cannot read.
  std::string acl_why;
  if (!fleet::win::acl_private_to_owner(path, &acl_why)) {
    res.message = "token_file \"" + path + "\" is not private (" + acl_why +
                  "); grant it read access to this user only";
    return res;
  }
#else
  if ((st.st_mode & 0077) != 0) {
    char mode[8];
    std::snprintf(mode, sizeof mode, "%04o", static_cast<unsigned>(st.st_mode & 07777));
    res.message = "token_file \"" + path + "\" has group/world permission bits (mode " + mode +
                  "); chmod 600 it";
    return res;
  }
#endif
  // Flagged belt, same fail-closed direction: a path typo must not turn startup into a
  // multi-gigabyte slurp.
  constexpr long long kMaxTokenBytes = 4096;
  if (static_cast<long long>(st.st_size) > kMaxTokenBytes) {
    res.message = "token_file \"" + path + "\" is " + std::to_string(st.st_size) +
                  " bytes — far beyond a token; refusing to read it";
    return res;
  }
  std::string read_err;
  std::string raw = read_file(path, read_err);
  if (!read_err.empty()) {
    res.message = "token_file " + read_err; // read_file already quotes the path
    return res;
  }
  // Trim the trailing newline (and any trailing blank lines) — that is the whole transform.
  // Deliberately NOT trimmed: leading spaces, trailing '\r'. The repo is LF-only, and a
  // CRLF token file failing to match is a stricter, honest failure than silently eating the
  // '\r' and authenticating something that never equals the file's bytes.
  while (!raw.empty() && raw.back() == '\n')
    raw.pop_back();
  if (raw.empty()) {
    // Flagged but necessary: an empty token would accept a bare "Authorization: Bearer ",
    // i.e. an open door with extra steps. Empty after trim is a refusal, not a policy.
    res.message = "token_file \"" + path + "\" is empty after trimming the trailing newline";
    return res;
  }
  res.token = std::move(raw);
  res.ok = true;
  return res;
}

// ---- path gate ------------------------------------------------------------
// MOVED from control_server.cpp (marker :228-229). Signature adapted Request ->
// std::string_view path (pure over the path, per the design ruling); the two comparisons
// that moved here are byte-faithful (rfind is the same call on the same string the Request
// carried); the third comparison, the /git/ prefix added for P16-D, is the same rfind shape.

// Does this request need the token? /api/* as a PREFIX (so a stray /api/board/ is gated
// too, even though it would 404 later) and /mcp exactly. Everything else is ALWAYS exempt:
// GET /, /index.html, /app.js, /style.css and the rest of web/ — the browser cannot fetch
// a credential prompt from a page that answers 401.
//
// ADDED (P16-D prep, before the route exists): a /git/ PREFIX is gated as well. The law is
// that content-bearing doors carry the token — /git/<slug>/… answers with repository
// content (the advertisement at "<url>/info/refs?service=git-upload-pack" and the pack at
// "<url>/git-upload-pack", the two URLs built at gitcore/fetch.cpp:50 and :54), so it is
// the same class of door as /api/* and not the static-page class. The trailing slash is
// part of the compared prefix on its own: "/git" alone names no repository and stays exempt,
// and "/gitx" is not a prefix match because the comparison is on "/git/", not on "/git".
bool needs_token(std::string_view path) {
  if (path == "/mcp")
    return true;
  if (path.rfind("/api/", 0) == 0)
    return true;
  if (path.rfind("/git/", 0) == 0)
    return true;
  // The voice studio rides the same gate: its doors answer with the studio's
  // documents, and a page that arrived without the token answers nothing.
  return path.rfind("/voice/", 0) == 0;
}

// ---- the rejection ---------------------------------------------------------
// MOVED verbatim from control_server.cpp (marker :228-229).

// The rejection: 401 + the four-key honesty body (R-3a, lead ruling 2026-12-11 —
// it supersedes the wave-4a fixed body). No echo of the credential, no hint about
// which check failed, no WWW-Authenticate; the hint names the way in, not the
// failure. Cache-Control matches every other JSON reply in this file.
fleet::http::Response unauthorized_response() {
  fleet::http::Response r;
  r.status = 401;
  r.set_header("Content-Type", "application/json");
  r.set_header("Cache-Control", "no-store");
  r.body = "{\"code\":\"AUTH_FAILED\",\"message\":\"this door answers only "
           "with a fleet credential\",\"detail\":\"\",\"hint\":\"the board's "
           "key card mints one; pages read it through fleet-auth\"}";
  return r;
}

// ---- the gate (pre-dispatch hook) ------------------------------------------
// MOVED from the lambda main() installed in control_server.cpp; that site now installs this
// hook (:935-937). Body: the same three steps in the same order; the two differences are
// the capture (by value — see
// auth.hpp for why a module must not capture the caller's string by reference) and
// rq.path replacing rq (needs_token is now path-pure).
//
// The install-side rule does NOT move here: control_server still installs this hook only
// when the token is non-empty (control_server.cpp:794-799), so "no token" is literally the
// pre-wave-4a request path; the empty-token belt below just keeps the module honest if a
// different service installs it differently.

std::function<std::optional<fleet::http::Response>(const fleet::http::Request&)>
pre_hook(std::string token) {
  return [token](const fleet::http::Request& rq) -> std::optional<fleet::http::Response> {
    if (token.empty())
      return std::nullopt; // belt: an unset secret gates nothing
    // Statics never reach the comparison: needs_token() answers true only for the /api/
    // prefix, the /git/ prefix and exact /mcp, so GET /, /index.html, /app.js and
    // /style.css always load and can ask.
    if (needs_token(rq.path) && !token_ok(token, rq))
      return unauthorized_response();
    return std::nullopt;
  };
}

} // namespace fleet::auth
