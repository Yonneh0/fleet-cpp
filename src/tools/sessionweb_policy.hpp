#pragma once
// src/tools/sessionweb_policy.hpp — the sessionweb tool's static-serving policy (F0).
//
// The tool serves exactly one page: the forensics page at /sessions.html. Its static
// directory is the whole web/ tree (sessionweb.cpp's set_static_dir), which without
// this policy would serve every page and asset of the fleet's web surfaces from the
// tool's port — pages whose doors this host does not register.
//
// The gate is the Server's optional static allowlist (http_server.hpp's
// set_static_allowlist): this header holds the literal path list — the single source
// of truth — and the installer hands it to the Server. The check lives inside
// serve_static, after the traversal refusals and before the file open. A refused
// path answers through the same builder every other static miss on this host uses:
// status 404, Content-Type application/json, and the four-key body
// {"code":"NOT_FOUND","message":"no door stands at this path","detail":"","hint":
// "the page's own door table names the paths that answer"} — http_server.cpp:627-633
// is that builder, and http_server.cpp:660-663 is this gate calling it. The bare
// text/plain body of "404 Not Found\n" this window once described is not what ships:
// it was superseded by the four-key honesty ruling of 2026-12-11, and the JSON shape
// is what the pin demands at test_http_server.cpp:947-960. Live witness, measured
// 2026-12-12 on the NUC: a refused GET on 127.0.0.1:9333 returns
// `Content-Type: application/json` with that 135-byte body. serve_static's traversal
// guard stays the first gate; this one sits between it and the open — defense in
// depth, never a replacement.
//
// Why not a pre-dispatch hook: the hook runs BEFORE the route table, so a hook that
// 404s everything but the page would also kill the tool's own doors — and declining
// them would require the caller to mirror the door set, a second copy of a fact
// whose drift is invisible to any test that stubs its own doors. The allowlist sits
// downstream of routing instead: routes win, so a registered door can never be
// touched, and there is no door list here to go stale.
//
// Exact match only: the forensics page, the auth script its gate loads, the
// shared stylesheet the page links, and the shared chrome script every fleet
// page carries its header from (common.js mounts the topbar and nav; the
// sessions page wears the same header as the rest, so it loads the same
// chrome) — nothing else; no prefix, no suffix, no case variant; every
// traversal form is refused by the guards before the allowlist is ever
// consulted. "/" is not on the list, so it answers 404 on this host (ruled,
// F0): the tool advertises /sessions.html, no slash rewrite.
#include "core/http_server.hpp"

#include <set>
#include <string>
#include <string_view>

namespace sessionweb_policy {

// The tool's static allowlist: exact paths, nothing else. Single source of truth —
// the installer hands this to the Server, and the Server's allowlist check in
// serve_static is the only matcher.
inline std::set<std::string> sessionweb_static_allowlist() {
  return {"/sessions.html", "/auth.js", "/style.css", "/common.js"};
}

// True only for a path on the allowlist. Derived from the list above, so there is
// never a second copy of the fact.
inline bool sessionweb_static_allowed(std::string_view path) {
  for (const auto& p : sessionweb_static_allowlist())
    if (p == path)
      return true;
  return false;
}

// Installs the tool's static restriction: the one setter call, no door literals.
// Call before start(), as with any configuration.
inline void install_sessionweb_static_policy(fleet::httpsrv::Server& srv) {
  srv.set_static_allowlist(sessionweb_static_allowlist());
}

} // namespace sessionweb_policy