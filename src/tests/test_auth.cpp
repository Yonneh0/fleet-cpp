// Token-auth module tests — fleet::auth (core/auth.hpp). Linux/POSIX only, like the
// module itself (stat/mode bits, mkstemp). Harness: FLEET_CASE / FLEET_CHECK /
// FLEET_CHECK_EQ (test.hpp:35-58); picked up by the Makefile's TEST_SRCS wildcard
// ($(wildcard src/tests/*.cpp)) with zero Makefile edits.
//
// Anchored case count: 21 FLEET_CASE blocks — 7 load_token, 2 needs_token (the matrix, and
// the /git/ door added for P16-D smart-HTTP), 1 secret_equal,
// 1 unauthorized_response, 6 pre_hook, plus 4 from the 2026-12-03 auth audit (the four
// uncredentialed shapes, whitespace/BOM as part of the secret, the enumerated route
// gate, and the ungated neighbourhood). Every refusal message pinned here is
// asserted as a SUBSTRING of LoadResult::message (the prefix "fleet-control: " is added server-side
// and is NOT the module's), and the needles are pairwise DISTINCT so a wrong refusal cannot
// impersonate the right one. This mirrors the live drill matrix proven on-box in wave-4a.
//
// Request objects are built in PARSED shape: header names lowercase, query already split
// from the path — exactly what parse_request hands a handler (http.hpp:20-30).

#include "core/compat/win_posix.hpp"
#include <sys/stat.h> // chmod mode bits, fchmod

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h> // mkstemp, write, close, unlink
#endif

#include "core/auth.hpp"
#include "core/http.hpp"
#include "core/test.hpp"

namespace {

// Unique temp file with `content` and mode `mode`; unlinked on destruction.
struct TmpTokenFile {
  std::string path;
  TmpTokenFile(const std::string& content, mode_t mode) {
    std::string t = fleet::tmp_dir() + "/fleet_auth_test_XXXXXX";
    std::vector<char> tmpl(t.begin(), t.end());
    tmpl.push_back('\0');
    const int fd = ::mkstemp(tmpl.data());
    FLEET_CHECK(fd != -1);
    path = tmpl.data(); // NUL-terminated above; mkstemp rewrote the X's in place
    const ssize_t n = fleet::net::write_fd(fd, content.data(), content.size());
    FLEET_CHECK(n == static_cast<ssize_t>(content.size()));
    FLEET_CHECK(::fchmod(fd, mode) == 0); // mkstemp gives 0600; be explicit anyway
    FLEET_CHECK(fleet::net::close(fd) == 0);
  }
  ~TmpTokenFile() {
    if (!path.empty())
      ::unlink(path.c_str());
  }
};

// A parsed-shape request: origin-form path, raw query, optional lowercase-named
// "authorization" header (http.hpp:26 — parse lowercases names).
fleet::http::Request make_req(const std::string& method, const std::string& path,
                              const std::string& raw_query = "", const std::string& auth = "") {
  fleet::http::Request rq;
  rq.method = method;
  rq.path = path;
  rq.raw_query = raw_query;
  rq.version = "HTTP/1.1";
  if (!auth.empty())
    rq.headers.emplace_back("authorization", auth);
  return rq;
}

bool has_header(const fleet::http::Response& r, const std::string& name) {
  for (const auto& kv : r.headers) {
    if (kv.first == name)
      return true;
  }
  return false;
}

// Assert a Rejection is exactly the 401: the R-3a four-key shape (lead ruling
// 2026-12-11, superseding the wave-4a fixed body), no WWW-Authenticate, no echo.
void check_rejection(const std::optional<fleet::http::Response>& out) {
  FLEET_CHECK(out.has_value());
  FLEET_CHECK_EQ(out->status, 401);
  FLEET_CHECK_EQ(out->body,
                 std::string("{\"code\":\"AUTH_FAILED\",\"message\":\"this door answers only "
                             "with a fleet credential\",\"detail\":\"\",\"hint\":\"the board's "
                             "key card mints one; pages read it through fleet-auth\"}"));
  FLEET_CHECK(!has_header(*out, "WWW-Authenticate"));
}

} // namespace

// ---- load_token -------------------------------------------------------------

FLEET_CASE(auth, load_token_accepts_0600_file) {
  const TmpTokenFile f("s3cr3t\n", 0600);
  const fleet::auth::LoadResult r = fleet::auth::load_token(f.path);
  FLEET_CHECK(r.ok);
  FLEET_CHECK_EQ(r.token, "s3cr3t");
  FLEET_CHECK(r.message.empty());
}

FLEET_CASE(auth, load_token_trims_trailing_newlines_only) {
  const TmpTokenFile plain("abc\n\n\n", 0600); // every trailing '\n' goes
  const fleet::auth::LoadResult a = fleet::auth::load_token(plain.path);
  FLEET_CHECK(a.ok);
  FLEET_CHECK_EQ(a.token, "abc");
  // Leading spaces and a trailing '\r' are deliberately NOT trimmed: a CRLF file must
  // fail to match (stricter, honest), and " secret" is a different secret than "secret".
  const TmpTokenFile crlf(" padded\r\n", 0600);
  const fleet::auth::LoadResult b = fleet::auth::load_token(crlf.path);
  FLEET_CHECK(b.ok);
  FLEET_CHECK_EQ(b.token, " padded\r");
  // Boundary: exactly 4096 bytes is within the cap (4097 is tested in oversized).
  const TmpTokenFile edge(std::string(4096, 'x'), 0600);
  const fleet::auth::LoadResult c = fleet::auth::load_token(edge.path);
  FLEET_CHECK(c.ok);
  FLEET_CHECK_EQ(c.token.size(), std::size_t{4096});
}

FLEET_CASE(auth, load_token_refuses_missing_file) {
  const fleet::auth::LoadResult r =
      fleet::auth::load_token(fleet::tmp_dir() + "/fleet_auth_definitely_not_here_42");
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.token.empty());
  FLEET_CHECK(r.message.find("token_file") != std::string::npos);
  FLEET_CHECK(r.message.find("No such file or directory") != std::string::npos);
}

FLEET_CASE(auth, load_token_refuses_directory) {
  const fleet::auth::LoadResult r = fleet::auth::load_token(fleet::tmp_dir());
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.token.empty());
  FLEET_CHECK(r.message.find("is not a regular file") != std::string::npos);
}

FLEET_CASE(auth, load_token_refuses_oversized) {
  const TmpTokenFile f(std::string(4097, 'a'), 0600); // cap is 4096; 4097 > cap
  const fleet::auth::LoadResult r = fleet::auth::load_token(f.path);
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.token.empty());
  FLEET_CHECK(r.message.find("4097 bytes") != std::string::npos);
  FLEET_CHECK(r.message.find("far beyond a token") != std::string::npos);
}

FLEET_CASE(auth, load_token_refuses_empty_after_trim) {
  const TmpTokenFile zero_bytes("", 0600);
  const fleet::auth::LoadResult a = fleet::auth::load_token(zero_bytes.path);
  FLEET_CHECK(!a.ok);
  FLEET_CHECK(a.token.empty());
  FLEET_CHECK(a.message.find("empty after trimming the trailing newline") != std::string::npos);
  const TmpTokenFile newlines("\n\n", 0600);
  const fleet::auth::LoadResult b = fleet::auth::load_token(newlines.path);
  FLEET_CHECK(!b.ok);
  FLEET_CHECK(b.token.empty());
  FLEET_CHECK(b.message.find("empty after trimming the trailing newline") != std::string::npos);
}

#if defined(_WIN32)
#include <aclapi.h> // SetFileSecurityA / ConvertStringSecurityDescriptorToSecurityDescriptorA
// The Windows form of "world-readable" is a DACL entry granting read to a well-known
// group; POSIX mode bits cannot express it. This case matters precisely because it has
// only ever exercised the mode-bit path, leaving the DACL rule I-32 depends on with ZERO
// coverage - how the fail-open ACL check in PLAN §8l passed hundreds of green cases.
// SDDL instead of hand-built ACLs: one conversion call, no GetFileSecurity round trip,
// no vector-sized security descriptor - my first attempt did that plumbing and crashed
// the whole suite with 0xC0000005, so the smaller surface is the point.
inline bool set_dacl_from_sddl(const std::string& path, const char* sddl) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (::ConvertStringSecurityDescriptorToSecurityDescriptorA(sddl, SDDL_REVISION_1, &sd, nullptr) ==
      FALSE) {
    return false;
  }
  const BOOL ok = ::SetFileSecurityA(path.c_str(), DACL_SECURITY_INFORMATION, sd);
  ::LocalFree(sd);
  return ok != FALSE;
}
#endif

FLEET_CASE(auth, load_token_refuses_world_readable) {
#if defined(_WIN32)
  const TmpTokenFile f("x\n", 0600);
  // D:(A;;GR;;;WD) = DACL, grant GENERIC_READ to World (Everyone, S-1-1-0).
  FLEET_CHECK(set_dacl_from_sddl(f.path, "D:(A;;GR;;;WD)"));
  const fleet::auth::LoadResult r = fleet::auth::load_token(f.path);
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.token.empty());
  FLEET_CHECK(r.message.find("is not private") != std::string::npos);
  FLEET_CHECK(r.message.find("S-1-1-0") != std::string::npos);
#else
  const TmpTokenFile f("x\n", 0644); // world-readable secret: never start
  const fleet::auth::LoadResult r = fleet::auth::load_token(f.path);
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.token.empty());
  FLEET_CHECK(r.message.find("has group/world permission bits") != std::string::npos);
  FLEET_CHECK(r.message.find("mode 0644") != std::string::npos);
#endif
#if defined(_WIN32)
  // Windows has no chmod, so the hint names the trustee and the remedy instead. The
  // "group bit alone is enough" half below is genuinely POSIX-only: there is no Windows
  // equivalent of 0620, so it is excluded rather than deleted or faked.
  FLEET_CHECK(r.message.find("read access to this user only") != std::string::npos);
#else
  FLEET_CHECK(r.message.find("chmod 600") != std::string::npos);
  const TmpTokenFile g("x\n", 0620); // a group bit alone is enough to refuse
  const fleet::auth::LoadResult r2 = fleet::auth::load_token(g.path);
  FLEET_CHECK(!r2.ok);
  FLEET_CHECK(r2.message.find("mode 0620") != std::string::npos);
#endif
}

// ---- needs_token (path-pure) -------------------------------------------------

FLEET_CASE(auth, needs_token_matrix) {
  // gated: /api/ as a PREFIX ...
  FLEET_CHECK(fleet::auth::needs_token("/api/board"));
  FLEET_CHECK(fleet::auth::needs_token("/api/events"));
  FLEET_CHECK(fleet::auth::needs_token("/api/"));            // the prefix itself
  FLEET_CHECK(fleet::auth::needs_token("/api/board/extra")); // gated even if 404 later
  // ... and /mcp EXACTLY.
  FLEET_CHECK(fleet::auth::needs_token("/mcp"));
  // Never gated — prefix and exactness pinned hard:
  FLEET_CHECK(!fleet::auth::needs_token("/")); // the page itself
  FLEET_CHECK(!fleet::auth::needs_token(""));
  FLEET_CHECK(!fleet::auth::needs_token("/api"));  // no trailing slash
  FLEET_CHECK(!fleet::auth::needs_token("/apiX")); // prefix exactness
  // Prefix is matched at offset 0, so traversal-looking paths under /api/ STAY gated
  // (normalizing paths is not the gate's job — it gates the string the wire
  // carried).
  FLEET_CHECK(fleet::auth::needs_token("/api/board/../etc"));
  FLEET_CHECK(!fleet::auth::needs_token("/mcp/")); // exact, not prefix
  FLEET_CHECK(!fleet::auth::needs_token("/mcpX"));
  FLEET_CHECK(!fleet::auth::needs_token("/app.js"));
  FLEET_CHECK(!fleet::auth::needs_token("/index.html"));
  FLEET_CHECK(!fleet::auth::needs_token("/style.css"));
  FLEET_CHECK(!fleet::auth::needs_token("/API/board"));    // case-sensitive prefix
  FLEET_CHECK(!fleet::auth::needs_token("/secure/api/x")); // must start at 0
}

// ---- the /git/ door (P16-D smart-HTTP lands here) -----------------------------

FLEET_CASE(auth, git_prefix_gated_bare_git_stays_exempt) {
  // The case NAME states the decision this matrix pins: "/git/" as a PREFIX is gated,
  // "/git" ALONE is not (it names no repository and no content), and a near miss such as
  // "/gitx" is not matched by prefix accident. Law, same one the gate carries at
  // core/auth.cpp: content-bearing doors carry the token — /git/<slug>/… answers with
  // repository bytes (the advertisement, the pack), so it is an /api/-class door, not a
  // static page. Nothing above is weakened: this case only adds paths.
  FLEET_CHECK(fleet::auth::needs_token("/git/fleet/info/refs"));
  FLEET_CHECK(fleet::auth::needs_token("/git/fleet/git-upload-pack"));
  FLEET_CHECK(fleet::auth::needs_token("/git/"));              // the prefix itself, like /api/
  FLEET_CHECK(!fleet::auth::needs_token("/git"));              // bare, no trailing slash
  FLEET_CHECK(!fleet::auth::needs_token("/gitx"));             // near miss, not a prefix
  FLEET_CHECK(!fleet::auth::needs_token("/gitX/fleet"));       // same, one level deeper
  FLEET_CHECK(!fleet::auth::needs_token("/secure/git/fleet")); // prefix must start at 0
  FLEET_CHECK(!fleet::auth::needs_token("/GIT/fleet"));        // case-sensitive, like /a
  // The voice studio rides the same gate as /api/ and /git/: the prefix, and
  // nothing near it.
  FLEET_CHECK(fleet::auth::needs_token("/voice/api/status"));
  FLEET_CHECK(fleet::auth::needs_token("/voice/audio/x.wav"));
  FLEET_CHECK(fleet::auth::needs_token("/voice/")); // the prefix itself
  FLEET_CHECK(!fleet::auth::needs_token("/voice")); // bare, no trailing slash
  FLEET_CHECK(!fleet::auth::needs_token("/voiceX/api/status"));
  FLEET_CHECK(!fleet::auth::needs_token("/secure/voice/api/status"));
  // Traversal-looking paths under the prefix STAY gated — the gate is a string
  // gate over what the wire carried, exactly as it is for /api/ (see the case above).
  FLEET_CHECK(fleet::auth::needs_token("/git/fleet/../private/info/refs"));
}

// ---- secret_equal -------------------------------------------------------------

FLEET_CASE(auth, secret_equal_all_paths) {
  FLEET_CHECK(fleet::auth::secret_equal("sekret", "sekret"));
  FLEET_CHECK(fleet::auth::secret_equal("", "")); // true — callers gate empties first
  // Length precheck:
  FLEET_CHECK(!fleet::auth::secret_equal("a", ""));
  FLEET_CHECK(!fleet::auth::secret_equal("", "a"));
  FLEET_CHECK(!fleet::auth::secret_equal("abc", "ab"));
  // Same length, differing content — first, middle, and last byte:
  FLEET_CHECK(!fleet::auth::secret_equal("abc", "xbc"));
  FLEET_CHECK(!fleet::auth::secret_equal("abc", "axc"));
  FLEET_CHECK(!fleet::auth::secret_equal("abc", "abx"));
  // Embedded NULs compared by length+bytes, not as C strings:
  const char one[] = {'a', '\0', 'b'};
  const char two[] = {'a', '\0', 'c'};
  FLEET_CHECK(fleet::auth::secret_equal(std::string_view(one, 3), std::string_view(one, 3)));
  FLEET_CHECK(!fleet::auth::secret_equal(std::string_view(one, 3), std::string_view(two, 3)));
}

// ---- unauthorized_response ------------------------------------------------------

FLEET_CASE(auth, unauthorized_response_shape) {
  const fleet::http::Response r = fleet::auth::unauthorized_response();
  FLEET_CHECK_EQ(r.status, 401);
  // R-3a: the four-key honesty law replaced the wave-4a fixed body — the wire
  // truth changed by ruling, so the expectation moves with it (R3, said here).
  FLEET_CHECK_EQ(r.body,
                 std::string("{\"code\":\"AUTH_FAILED\",\"message\":\"this door answers only "
                             "with a fleet credential\",\"detail\":\"\",\"hint\":\"the board's "
                             "key card mints one; pages read it through fleet-auth\"}"));
  FLEET_CHECK_EQ(r.headers.size(), std::size_t{2});
  FLEET_CHECK_EQ(r.headers[0].first, "Content-Type");
  FLEET_CHECK_EQ(r.headers[0].second, "application/json");
  FLEET_CHECK_EQ(r.headers[1].first, "Cache-Control");
  FLEET_CHECK_EQ(r.headers[1].second, "no-store");
  FLEET_CHECK(!has_header(r, "WWW-Authenticate"));
  // No echo, no hint: nothing in the wire form even mentions a token.
  FLEET_CHECK(r.dump().find("token") == std::string::npos);
}

// ---- pre_hook (the gate) ---------------------------------------------------------
// Mirrors the live drill matrix proven on-box (wave-4a): uncredentialed API → 401,
// exact Bearer → pass, wrong Bearer → 401, query fallback good/bad, statics pass,
// scheme case → 401.

FLEET_CASE(auth, hook_rejects_uncredentialed_api) {
  const auto hook = fleet::auth::pre_hook("sekret");
  check_rejection(hook(make_req("GET", "/api/board")));
  check_rejection(hook(make_req("POST", "/api/events")));
}

FLEET_CASE(auth, hook_bearer_exact_scheme) {
  const auto hook = fleet::auth::pre_hook("sekret");
  FLEET_CHECK(!hook(make_req("GET", "/api/board", "", "Bearer sekret")).has_value());
  // Scheme EXACT: case wrong, word wrong, spacing wrong, nothing-after-token wrong.
  check_rejection(hook(make_req("GET", "/api/board", "", "bearer sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "", "BEARER sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer  sekret"))); // 2 spaces
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer sekret "))); // trailing
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer sekretextra")));
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer "))); // bare
  check_rejection(hook(make_req("GET", "/api/board", "", "Basic sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "", "sekret"))); // no scheme
}

FLEET_CASE(auth, hook_query_token_fallback) {
  const auto hook = fleet::auth::pre_hook("sekret");
  FLEET_CHECK(!hook(make_req("GET", "/api/board", "token=sekret")).has_value());
  FLEET_CHECK(!hook(make_req("POST", "/mcp", "x=1&token=sekret")).has_value());
  check_rejection(hook(make_req("GET", "/api/board", "token=wrong")));
  check_rejection(hook(make_req("GET", "/api/board", "token="))); // empty value fails
  // parse_query percent-decodes, so a reserved-character secret works URL-encoded:
  const auto weird = fleet::auth::pre_hook("a=b&c");
  FLEET_CHECK(!weird(make_req("GET", "/api/board", "token=a%3Db%26c")).has_value());
  check_rejection(weird(make_req("GET", "/api/board", "token=a=b&c"))); // unencoded split
}

FLEET_CASE(auth, hook_statics_exempt) {
  const auto hook = fleet::auth::pre_hook("sekret");
  // What the hook SEES for statics: nullopt (dispatch continues; httpsrv runs this hook
  // before routes AND before the static fallback — http_server.cpp:564-606 — so "nullopt"
  // here is exactly what lets the page and app.js load).
  FLEET_CHECK(!hook(make_req("GET", "/")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/index.html")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/app.js")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/style.css")).has_value());
  // Exempt means EXEMPT — even wrong credentials on an ungated path must not 401:
  FLEET_CHECK(!hook(make_req("GET", "/", "token=wrong")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/app.js", "", "Bearer nope")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/apiX")).has_value()); // ungated: 404 later, not 401
}

FLEET_CASE(auth, hook_mcp_exact_gating) {
  const auto hook = fleet::auth::pre_hook("sekret");
  check_rejection(hook(make_req("POST", "/mcp")));
  check_rejection(hook(make_req("GET", "/mcp")));
  FLEET_CHECK(!hook(make_req("POST", "/mcp", "", "Bearer sekret")).has_value());
  // "/mcp" is EXACT: neighbors are ungated.
  FLEET_CHECK(!hook(make_req("GET", "/mcp/")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/mcpX")).has_value());
}

// ---- TASK E: the four 401 paths answer identically --------------------------
// The claim under audit: a MISSING Authorization header, an EMPTY one (the header
// present, its value the empty string), a WRONG-SCHEME one ("Token x"), and a
// RIGHT-LENGTH-WRONG-VALUE one all reach the same refusal. They do - one
// consequence of secret_equal's shape, asserted byte-for-byte below: the answer
// cannot reveal how far apart the two strings were, so an operator cannot
// bisect the secret by watching which refusals arrive.
//
// What is NOT asserted, and why: "constant-time" is not a behaviour this suite can
// observe. secret_equal (core/auth.cpp:84-92) has no early exit inside the loop
// and OR-accumulates the XORs - read as the code, not measured. A timer over a
// 6-byte string at -O2 would be pure noise, so no timing case is minted here.

FLEET_CASE(auth, the_four_uncredentialed_shapes_answer_identically) {
  const auto hook = fleet::auth::pre_hook("sekret");
  // 1. no header at all
  const std::optional<fleet::http::Response> missing = hook(make_req("GET", "/api/board"));
  check_rejection(missing);
  // 2. the header PRESENT and empty - not the same object as (1): headers are
  // carried as pairs, so this is a real second shape (token_ok's h->size() > 6
  // guard at core/auth.cpp:64-66 refuses it before any comparison happens).
  fleet::http::Request empty_hdr;
  empty_hdr.method = "GET";
  empty_hdr.path = "/api/board";
  empty_hdr.version = "HTTP/1.1";
  empty_hdr.headers.emplace_back("authorization", "");
  const std::optional<fleet::http::Response> empty = hook(empty_hdr);
  check_rejection(empty);
  // and an empty value with the scheme present ("Bearer ") is the third shape:
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer ")));
  // 3. wrong scheme
  const std::optional<fleet::http::Response> scheme =
      hook(make_req("POST", "/mcp", "", "Token sekret"));
  check_rejection(scheme);
  // 4. right length, wrong value (same length as "sekret")
  const std::optional<fleet::http::Response> same_len =
      hook(make_req("GET", "/api/trace", "", "Bearer zecret"));
  check_rejection(same_len);
  // and one byte off, so length cannot be the discriminator either
  const std::optional<fleet::http::Response> off_by_one =
      hook(make_req("GET", "/api/trace", "", "Bearer zsekret"));
  check_rejection(off_by_one);
  // IDENTICAL, not merely equivalent: the same status, the same body, the same
  // headers, in the same order. One refusal shape on every path.
  FLEET_CHECK(missing->dump() == empty->dump());
  FLEET_CHECK(missing->dump() == scheme->dump());
  FLEET_CHECK(missing->dump() == same_len->dump());
  FLEET_CHECK(missing->dump() == off_by_one->dump());
}

FLEET_CASE(auth, whitespace_and_bom_are_part_of_the_secret_not_trimmed) {
  const auto hook = fleet::auth::pre_hook("sekret");
  const std::string bom = std::string("\xEF\xBB\xBF", 3);
  // header side: a space after the token is part of the compared value
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer sekret ")));
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer  sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer\tsekret")));
  // and a UTF-8 BOM in the value is refused, not eaten
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer " + bom + "sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "", "Bearer sekret" + bom)));
  // query side: percent-decoding happens BEFORE the comparison, so a decoded
  // space or a decoded BOM is still not the secret
  check_rejection(hook(make_req("GET", "/api/board", "token=sekret%20")));
  check_rejection(hook(make_req("GET", "/api/board", "token=%20sekret")));
  check_rejection(hook(make_req("GET", "/api/board", "token=%EF%BB%BFsekret")));
  // the counterpart half, and the reason this is a law rather than a trim: a
  // secret that DOES end in a space (load_token trims only trailing '\n',
  // core/auth.cpp:153-157) authenticates only the exact bytes.
  const auto spaced = fleet::auth::pre_hook("sekret ");
  FLEET_CHECK(!spaced(make_req("GET", "/api/board", "", "Bearer sekret ")).has_value());
  check_rejection(spaced(make_req("GET", "/api/board", "", "Bearer sekret")));
}

FLEET_CASE(auth, every_route_the_two_routers_register_is_gated) {
  // ENUMERATED from the code, not from expectation: memoryd registers /mcp /status
  // /ingest /api/claims /api/trace /api/lifecycle /api/sessions /api/sessions/search
  // /api/sessions/export (memoryd.cpp:613-642); control_server registers /api/board
  // /api/system /api/peers /api/monitor /api/events /api/memory/claims
  // /api/memory/trace /api/memory/op (control_server.cpp:692-753, census-pinned by
  // test_control_routes.cpp, suite controlsrv) —
  // and, since N1 (2026-12-11), NOT /mcp: fleet-control's copy of that door is
  // removed. /mcp remains in the shared needs_token predicate to gate memoryd's
  // memory MCP (at fleet-control it is now 401 unauth / 404 auth). And, since N3
  // (2026-12-11), NOT /api/op either: the named-ops surface was retired (host
  // control belongs to control-mcp). No other route exists in either TU; what else
  // reaches the socket is the static fallback (/ /index.html /app.js /style.css),
  // which the module exempts on purpose (a browser cannot fetch a credential prompt
  // from a page that answers 401). The array below is therefore every route that
  // carries the gate — the two bare names /status and /ingest are the exempt
  // exception, checked below.
  const char* const registered[] = {
      // memoryd's gated routes (memoryd.cpp:613-642).
      "/mcp",
      "/api/claims",
      "/api/trace",
      "/api/lifecycle",
      "/api/sessions",
      "/api/sessions/search",
      "/api/sessions/export",
      // control_server's gated routes (control_server.cpp:692-760).
      "/api/board",
      "/api/system",
      "/api/peers",
      "/api/monitor",
      "/api/events",
      "/api/memory/claims",
      "/api/memory/trace",
      "/api/memory/op",
  };
  // spelled out, not minted in a loop: the point of this case is the enumeration,
  // so each route gets its own line and a failure names the route that lost its
  // gate. The list is what the two routers register - see the citation above.
  FLEET_CHECK(fleet::auth::needs_token(registered[0]));
  FLEET_CHECK(fleet::auth::needs_token(registered[1]));
  FLEET_CHECK(fleet::auth::needs_token(registered[2]));
  FLEET_CHECK(fleet::auth::needs_token(registered[3]));
  FLEET_CHECK(fleet::auth::needs_token(registered[4]));
  FLEET_CHECK(fleet::auth::needs_token(registered[5]));
  FLEET_CHECK(fleet::auth::needs_token(registered[6]));
  FLEET_CHECK(fleet::auth::needs_token(registered[7]));
  FLEET_CHECK(fleet::auth::needs_token(registered[8]));
  FLEET_CHECK(fleet::auth::needs_token(registered[9]));
  FLEET_CHECK(fleet::auth::needs_token(registered[10]));
  FLEET_CHECK(fleet::auth::needs_token(registered[11]));
  FLEET_CHECK(fleet::auth::needs_token(registered[12]));
  FLEET_CHECK(fleet::auth::needs_token(registered[13]));
  FLEET_CHECK(fleet::auth::needs_token(registered[14]));
  // The two bare names memoryd serves are NOT covered by needs_token - that is
  // exactly why memoryd.cpp:514-523 hands them to the SAME gate under mapped
  // paths (/api/status, /api/ingest); the mapping is the daemon's, not policy.
  FLEET_CHECK(!fleet::auth::needs_token("/status"));
  FLEET_CHECK(!fleet::auth::needs_token("/ingest"));
  const auto hook = fleet::auth::pre_hook("sekret");
  FLEET_CHECK(!hook(make_req("GET", "/status")).has_value()); // ungated on its own
  check_rejection(hook(make_req("GET", "/api/status")));      // gated as mapped
  check_rejection(hook(make_req("POST", "/api/ingest")));
  // what the daemons actually answer, then: no credential means 401 on every
  // registered route, both for the header and the query form.
  check_rejection(hook(make_req("GET", registered[0])));
  check_rejection(hook(make_req("GET", registered[1])));
  check_rejection(hook(make_req("GET", registered[2])));
  check_rejection(hook(make_req("GET", registered[3])));
  check_rejection(hook(make_req("GET", registered[4])));
  check_rejection(hook(make_req("GET", registered[5])));
  check_rejection(hook(make_req("GET", registered[6])));
  check_rejection(hook(make_req("GET", registered[7])));
  check_rejection(hook(make_req("GET", registered[8])));
  check_rejection(hook(make_req("GET", registered[9])));
  check_rejection(hook(make_req("GET", registered[10])));
  check_rejection(hook(make_req("GET", registered[11])));
  check_rejection(hook(make_req("GET", registered[12])));
  check_rejection(hook(make_req("GET", registered[13])));
  check_rejection(hook(make_req("GET", registered[14])));
}

FLEET_CASE(auth, a_bare_api_prefix_and_a_neighbour_stay_ungated) {
  // The boundary of the gate, kept honest: "/api" without the slash and a path
  // that merely LOOKS like one of the routes are not gated, so they answer 404
  // rather than 401 - a token that was not needed cannot be the reason a route
  // was not found. Pinning this keeps the "no route reachable without a token"
  // claim about the routes that EXIST, not about every string the wire can carry.
  const auto hook = fleet::auth::pre_hook("sekret");
  FLEET_CHECK(!fleet::auth::needs_token("/api"));
  FLEET_CHECK(!fleet::auth::needs_token("/apiX"));
  FLEET_CHECK(!fleet::auth::needs_token("/mcp/"));
  FLEET_CHECK(!hook(make_req("GET", "/api", "", "Bearer nope")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/apiX", "", "Bearer nope")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/mcp/", "", "Bearer nope")).has_value());
  // and a query that carries the token for an ungated path is ignored, not
  // consumed: the same request with a WRONG token still loads.
  FLEET_CHECK(!hook(make_req("GET", "/style.css", "token=nope")).has_value());
}

FLEET_CASE(auth, hook_empty_secret_gates_nothing) {
  // Belt honesty, moved with the lambda (control_server.cpp:650): an unset secret
  // satisfies NOTHING — pre_hook("") must not authenticate AND must not gate. The
  // install-side rule stays server-side: NO token → NO hook installed at all.
  const auto hook = fleet::auth::pre_hook("");
  FLEET_CHECK(!hook(make_req("GET", "/api/board")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/api/board", "token=")).has_value());
  FLEET_CHECK(!hook(make_req("POST", "/mcp")).has_value());
}
