// src/tests/test_webhygiene.cpp — the static web-hygiene laws (batch B7e).
//
// The recovered predecessor states its own static page laws
// (~/recovered/ols-source/imagegen-readme.md:290-293: every id the scripts ask
// for exists in the html, every class used is defined in the css, and NO inline
// `style=` or `onclick=` attributes hide behind the CSP;
// ~/recovered/ols-source/webui-test.js:871-872 records the same prohibitions as test assertions).
// This TU ports the two that are GREEN on today's tree into pins, and leaves the rest as honest
// deferred rows in the matrix rather than pinning a law the tree does not yet satisfy.
//
// PINNED here (measured green at e1b2ceb + this batch):
//   (1) no inline event-handler attributes (`onclick=`, `onload=`, …) in any
//       web/*.html markup — behaviour lives in the scripts, never in an attribute.
//       Matched case-insensitively (B8d): `ONCLICK=` is the same attribute.
//   (2) every id a script reaches for is defined somewhere in the web tree: in a
//       page's markup (`id="x"`) OR created by a script itself (`st.id = "x"`,
//       an innerHTML `'<input id="x">'`). A reference to an id defined nowhere is
//       a dead reference. The dynamic-creation exemption is load-bearing: auth.js
//       and common.js create fleet-auth-css / fleet-auth-field / fleet-auth-word /
//       nav / topbar at runtime, so a markup-only reading would false-red them.
//       Referring scripts include the inline `<script>` bodies in the pages (B8d);
//       satisfaction is a whole-tree union, scoped in the case (A/B/C residues).
//   Addendum 9 adds a consistency pin: the client request-body cap equals the
//       server transport cap — common.js `UI.bodyBytes` == http_server.cpp
//       `kMaxBodyBytes` (1 MiB) — so a 1-2 MiB body is refused client-side with
//       the server's own number instead of slipping through to a 413.
//   Addendum 10 adds the door-doctrine law: every door path the page scripts ask
//       for must resolve against the servers' route tables, read from source;
//       dead doors live on a capped, evidence-per-line exception ledger that
//       only shrinks (B11).
//   Addendum 11 adds the page-link law (doc batch unit F): every destination a
//       page names in a same-origin link form must be answerable by a host that
//       serves the linking bytes, evaluated per host and never against the
//       union of hosts; dead ends live on their own capped ledger (kPageLink-
//       Exceptions), a different concern with a different why-shape.
//   Addendum 12 adds the credential-carry law: no web script appends a
//       credential-shaped query parameter (`?key=` / `&key=`) to a URL it
//       navigates to; the `?token=` boot path is excluded by ruling because
//       auth.js consumes and strips it (web/auth.js:115-132).
//   Addendum 13 adds the key-shim retirement pin (UNIT 25, 2026-12-11): the three
//       credential shapes that left web/key-shim.js with zero server readers and
//       zero callers — the X-Api-Key injection, the ols-key cookie carry, and the
//       olsKey.get export — are pinned absent by the literals that shipped them.
//       Tree-internal evidence only; the four protections that must not weaken
//       (B14 precedence, the Bearer carry, WALK_MARK walk-tracking, the 429 retry)
//       are the builder's browser-QC witness on the real deployment, not this case.
//   Addendum 14 adds the boot-gate law: no page may carry an
//       `if (window.fleetAuth)` guard with an else branch — on that guard the
//       else is the unauthenticated boot path: guard the boot, run the same boot
//       in the else, and a page whose auth.js never defined window.fleetAuth
//       boots unauthenticated instead of waiting. The conforming pages call
//       fleetAuth.ready() with no guard at all.
//   Addendum 15 adds the shared-stylesheet pin for the sessions page
//       (dev-x1-web-1, 2026-12-12): web/sessions.html must carry
//       <link rel="stylesheet" href="style.css"> and no inline <style>
//       block. The measured defect at landing: the page was a self-contained
//       38,676 B sheet with one inline <style> block (9,350 B measured,
//       lines 26-435) and no stylesheet link, where the three conforming
//       pages — index.html, voice.html, imagegen.html — each link style.css
//       once with zero inline styles. studio.html is the tree's other
//       non-conforming page and belongs to another lane, so the pin is
//       scoped to sessions.html.
//   Addendum 16 adds the shared-stylesheet pin for the studio page
//       (dev-x1-studio-2, 2026-12-12): web/studio.html must carry
//       <link rel="stylesheet" href="style.css">, no inline <style> block,
//       and no inline style= attribute. The sessions pin scoped itself to
//       sessions.html because studio.html belonged to another lane; this
//       unit is that lane. The measured defect at landing: one inline
//       <style> block (21,016 B measured including the tags, 21,001 B
//       inner) and six style= attributes, and no stylesheet link.
//   Addendum 17 adds the global [hidden] cascade pin (dev-x1-hidden-1,
//       2026-12-12): the shared sheet must carry a bare [hidden] rule
//       forcing display: none !important, and the sessions detail pane must
//       still lean on the hidden attribute. The measured defect at landing:
//       the sheet carried no [hidden] rule of its own while .panel sets
//       display: flex (style.css:589-603), an author declaration that beats
//       the UA's [hidden] { display: none }, so sessions.html's
//       section.panel#sec-detail carried hidden and rendered anyway on
//       page load; the page's only state change on the pane is
//       sec.hidden = false (sessions.html:366) and it never sets
//       style.display, so nothing else hid or showed it.
//   Addendum 18 adds the run-body wire pin (dev-x1-wire-1, 2026-12-12):
//       the image page posts the run's negative prompt under the name the
//       generate door reads — `negative`, the engine contract's own name
//       (engine_api.h:156) — and the wrong name the page carried at the fork
//       (negative_prompt, web/app.js:1234) stands nowhere in the page script.
//       The measured defect at landing: the page posted negative_prompt and
//       the door reads negative (imagesvc.cpp:1460-1462), so every negative
//       prompt the page asked for was dropped at the door.
//   Addendum 19 adds the keep-door name law (dev-x1-voicepage-1, 2026-12-12):
//       every name the page scripts post to /voice/api/voices/save carries
//       the .wav ending that door requires (voicesvc.cpp:460-470 refuses a
//       name without it: resolve_voice_reference answers <stem>.wav /
//       <stem>.txt alone under the presets directory, so a saved voice that
//       cannot resolve can never speak). The page stripped the ending before
//       posting — safeVoiceName cut everything after the last dot — so
//       keeping grandma.wav posted grandma and met the refusal; wavVoiceName
//       keeps safeVoiceName's plain-name law and appends the ending, and this
//       pin holds every save call site to it.
//
// DEFERRED (measured, not pinned — see specs/conformance_matrix.md §F rows):
//   (3) inline `style=` — was DIRTY at the B7e measurement with 9 sites
//       (sessions.html x3, studio.html x6). Both pages now measure zero,
//       each taken to zero by its own stylesheet unit: sessions.html by
//       addendum 15, studio.html by addendum 16, both measured 2026-12-12
//       with the same per-file attribute count the B7e census used. The two
//       page pins carry the count; a tree-wide pin remains deferred —
//       folding the page pins into one tree-wide case is deferred work.
//   (4) "every class used is defined in the css" — the static census is unreliable
//       on this tree (page-specific classes, script-built markup), so a green pin
//       cannot be asserted honestly yet. Deferred; needs a per-page harness.
//
// Suite name `webhygiene` is collision-checked both directions against every
// existing suite (no suite contains it, it contains none of theirs), and FILTER=web
// matches only here. Runs from the repo root like citelint, reading web/ over the
// filesystem.
//
// Case count: 14.
#include "core/compat/win_posix.hpp"
#include "core/test.hpp"               // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ
#include "tools/sessionweb_policy.hpp" // the tool's served set, read not copied (F1)

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

// The full text of one file; empty when unreadable (citelint's shape).
std::string read_all(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Every file in web/ with the given extension, by name.
std::vector<std::string> web_files(const char* ext) {
  std::vector<std::string> out;
  std::filesystem::directory_iterator it("web");
  for (const auto& e : it) {
    if (e.is_regular_file() && e.path().extension() == ext)
      out.push_back(e.path().filename().string());
  }
  return out;
}

} // namespace

FLEET_CASE(webhygiene, no_inline_event_handler_attributes_in_markup) {
  // Law (1): the pages answer clicks and input from their scripts, never from an
  // inline handler attribute. A tag-carried `on…=` followed by a quoted value is
  // the markup form; script-side `el.onclick = fn` has no quoted value and is not
  // what this law forbids. Matched case-INSENSITIVELY (B8d): HTML attribute names
  // are case-insensitive, so `ONCLICK=`/`OnClick=` are the same attribute as
  // `onclick=`. Measured against the tree 2026-12-11: no `on*=` attribute exists in
  // any case, so this is hardening, not a fix to a live violation.
  const std::regex attr(R"re(\<[a-zA-Z][^>]*\son[a-zA-Z]+\s*=\s*["'])re", std::regex::icase);
  std::vector<std::string> bad;
  for (const std::string& name : web_files(".html")) {
    const std::string text = read_all("web/" + name);
    auto begin = std::sregex_iterator(text.begin(), text.end(), attr);
    for (auto it = begin; it != std::sregex_iterator(); ++it)
      bad.push_back(name + ": " + it->str().substr(0, 60));
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: inline event-handler attribute in %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

FLEET_CASE(webhygiene, every_id_the_scripts_ask_for_is_defined_in_the_web_tree) {
  // Law (2): a script may reach for an id only if that id is defined somewhere in
  // the web tree — in a page's markup or created by a script. Collect the
  // definitions first, then every literal reference, and fail on a reference with
  // no definition.
  //
  // SCOPE (B8d disclosure): satisfaction is a whole-tree UNION — an id counts as
  // defined if it exists ANYWHERE in web/ (page markup, an external script, or an
  // inline script body), not necessarily on the page that reads it. Four residue
  // classes this knowingly admits: (A) cross-page — a page reads an id another page
  // defines; (B) comment-token — an id surviving only inside a comment counts;
  // (C) never-executed — an id defined in code that never runs; (D) dynamic
  // references — the reference regexes below are literal-only, so a reference built
  // at runtime (template literal, string concatenation, a variable argument, a
  // comma list like '#a, #b', any other accessor) is invisible to this pin.
  // Measured 2026-12-11: zero dynamic selectors on this tree, so class (D) hides no
  // live dead reference today; a future dynamic reference would need a runtime
  // check, not this regex. A per-page DOM harness would tighten (A)-(C) to
  // "defined where it runs"; the union is the honest static law this tree can pin
  // today.
  std::vector<std::string> html = web_files(".html");
  std::vector<std::string> js = web_files(".js");

  // Definitions: id="x" / id='x' in markup, and st.id = "x" / el.id='x' in scripts.
  // One regex covers both shapes because `.id = "x"` contains `id = "x"`; the
  // leading non-alphanumeric guard keeps `valid=`-style tails from matching.
  const std::regex def_re(R"re((?:^|[^A-Za-z0-9])id\s*=\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re");
  std::vector<std::string> defined;
  const auto collect_defs = [&](const std::string& text) {
    auto begin = std::sregex_iterator(text.begin(), text.end(), def_re);
    for (auto it = begin; it != std::sregex_iterator(); ++it)
      defined.push_back((*it)[1].str());
  };
  for (const std::string& name : html)
    collect_defs(read_all("web/" + name));
  for (const std::string& name : js)
    collect_defs(read_all("web/" + name));

  // References: getElementById('x'), querySelector(All)('#x'), and the $('#x') /
  // $("#x") helper the pages use. Checked over the external scripts AND over every
  // inline <script> body in the pages (B8d): an inline block is a real referrer.
  const std::regex ref_ge(R"re(getElementById\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["']\s*\))re");
  const std::regex ref_qs(R"re(querySelector(?:All)?\s*\(\s*["']#([A-Za-z][A-Za-z0-9_-]*))re");
  const std::regex ref_dq(R"re(\$\s*\(\s*["']#([A-Za-z][A-Za-z0-9_-]*))re");
  std::vector<std::string> dead;
  const auto check_refs = [&](const std::string& text, const std::string& where) {
    const std::regex* refs[] = {&ref_ge, &ref_qs, &ref_dq};
    for (const std::regex* re : refs) {
      auto begin = std::sregex_iterator(text.begin(), text.end(), *re);
      for (auto it = begin; it != std::sregex_iterator(); ++it) {
        const std::string id = (*it)[1].str();
        bool defined_ok = false;
        for (const std::string& d : defined)
          if (d == id) {
            defined_ok = true;
            break;
          }
        if (!defined_ok)
          dead.push_back(where + " reaches for #" + id + ", defined nowhere in web/");
      }
    }
  };
  for (const std::string& name : js)
    check_refs(read_all("web/" + name), name);

  // Inline <script> bodies are referrers too (B8d). Extracted by a bounded
  // substring walk, NOT a lazy `.*?` regex: libstdc++'s recursive matcher
  // overflows its stack on these page-sized inputs (measured 2026-12-11 —
  // SIGSEGV, gdb backtrace ~150k _M_dfs frames), so extraction stays linear.
  for (const std::string& name : html) {
    const std::string text = read_all("web/" + name);
    std::size_t pos = 0;
    while ((pos = text.find("<script", pos)) != std::string::npos) {
      const std::size_t gt = text.find('>', pos);
      if (gt == std::string::npos)
        break;
      const std::size_t body = gt + 1;
      const std::size_t end = text.find("</script", body);
      if (end == std::string::npos)
        break;
      check_refs(text.substr(body, end - body), name + " (inline script)");
      pos = end + 8; // strlen("</script")
    }
  }

  for (const std::string& d : dead)
    std::fprintf(stderr, "webhygiene: %s\n", d.c_str());
  FLEET_CHECK_EQ(dead.size(), 0u);
}

FLEET_CASE(webhygiene, the_client_body_cap_matches_the_server_transport_cap) {
  // Addendum 9: common.js gates a too-large request body client-side before it
  // is uploaded; its cap must equal the server's transport cap — http_server.cpp
  // kMaxBodyBytes = 1024 * 1024 (1 MiB) — or a 1-2 MiB body slips past the page
  // and earns a server 413 naming a different number. BOTH literals are pinned
  // here: the client copy alone would keep passing while the server drifted, and
  // the case is named for the BAND, not one end of it. Bounded single-line
  // regexes only (the page-sized lazy-quantifier segfault of B8d does not apply).
  const std::string client = read_all("web/common.js");
  const std::regex client_cap(R"re(UI\.bodyBytes\s*=\s*1024\s*\*\s*1024\b)re");
  FLEET_CHECK(std::regex_search(client, client_cap));
  const std::string server = read_all("src/core/http_server.cpp");
  const std::regex server_cap(R"re(kMaxBodyBytes\s*=\s*1024\s*\*\s*1024\s*;)re");
  FLEET_CHECK(std::regex_search(server, server_cap));
}

// Addendum 10 (B11) — the door-doctrine law. Every door path the page scripts
// ask for — every string literal starting /api/, /voice/ or /git/ in any
// web/*.js or in an inline <script> body, however it is called (ui.api,
// ui.actDoor, ui.postJob, ui.lastReading, bare fetch, streamEvents) — must
// RESOLVE against the servers' own route tables, read from source at run time,
// never from a duplicate list kept here:
//   exact    — equal to a registered same-path door;
//   prefix   — starts with a registered segment-prefix door (the match law
//              serves /voice/api/models/<id>/load, /voice/audio/<name>,
//              /api/jobs/<id>/events, /git/<slug>/... through prefixes);
//   fragment — a trailing-slash base that is a prefix of a registered door,
//              the construction bases pages build ids on ("/api/project/",
//              "/api/models/" when the door exists, ...).
// Sources read: control_server.cpp srv.route/route_prefix registrations;
// projectsvc.cpp doors(); imagesvc.cpp k_doors (trailing-slash entries are
// prefixes, same as register_page_names routes them); voicesvc.cpp doors() +
// its route_prefix segment handlers; configsvc.cpp doors(); sessionweb.cpp
// srv.route registrations (sessions.html is served by the sessionweb tool, so
// its five /api/sessions* doors resolve there, not on fleet-control); and
// gitcore/serve.cpp Doors::mount's "/git/" route_prefix.
// A path that resolves against none of them can only ever earn a 404: it is a
// DEAD DOOR. Dead doors are carried in kExceptions — every entry is a measured
// line of evidence (file, line, path, the ruling that records it as pending)
// and names its own removal condition, the ledger is capped at its exact
// current length, a site NOT on the ledger fails the case, and an entry whose
// call site no longer measures fails too (stale) — so the list only ever
// shrinks, and every shrink is a door that landed or a call that went away.
// Of the seven ledger entries, five are dead PATHS — no route answers them at
// all; two are dead OPERATIONS — their fragments resolve to prefix doors,
// but the action asked for is refused (the why-strings cite the refusal sites).
// Comment mentions are scanned too and must resolve like any other literal;
// the pin is about what the tree claims, not only what it executes.
FLEET_CASE(webhygiene, every_door_path_the_pages_call_resolves_against_the_server_route_tables) {
  struct DoorTables {
    std::vector<std::string> exact;
    std::vector<std::string> prefix;
  };
  DoorTables tables;

  // Fold every capture of `re` over one source file into a bucket. An
  // unreadable file contributes nothing; the tripwires below turn a parse
  // regression into a loud red instead of a wall of false dead sites.
  const auto fold = [&tables](const char* file, const char* re, bool to_prefix) {
    const std::string text = read_all(file);
    if (text.empty())
      return;
    const std::regex rx(re);
    for (auto it = std::sregex_iterator(text.begin(), text.end(), rx); it != std::sregex_iterator();
         ++it) {
      const std::string path = (*it)[1].str();
      (to_prefix ? tables.prefix : tables.exact).push_back(path);
    }
  };

  fold("src/servers/control_server.cpp", R"re(\bsrv\.route\(\s*"([^"]+)")re", false);
  fold("src/servers/control_server.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  fold("src/servers/projectsvc.cpp", R"re(\{\s*"(/api/[^"]+)")re", false);
  fold("src/servers/configsvc.cpp", R"re(\{\s*"(/api/[^"]+)")re", false);
  fold("src/servers/voicesvc.cpp", R"re(\{\s*"(/voice/[^"]+)")re", false);
  fold("src/servers/voicesvc.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  fold("src/tools/sessionweb.cpp", R"re(\bsrv\.route\(\s*"([^"]+)")re", false);
  fold("src/gitcore/serve.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  {
    // imagesvc: table entries ending in "/" are segment prefixes (register_page_names
    // routes them as route_prefix), everything else is a same-path door.
    const std::string text = read_all("src/servers/imagesvc.cpp");
    const std::regex rx(R"re(\{\s*"(/api/[^"]+)")re");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), rx); it != std::sregex_iterator();
         ++it) {
      const std::string path = (*it)[1].str();
      if (!path.empty() && path.back() == '/')
        tables.prefix.push_back(path);
      else
        tables.exact.push_back(path);
    }
  }

  // Tripwires: the tables must actually contain what the source says.
  FLEET_CHECK(!tables.exact.empty());
  FLEET_CHECK(!tables.prefix.empty());
  bool saw_board = false, saw_voice_models = false, saw_git = false;
  for (const auto& e : tables.exact)
    saw_board = saw_board || e == "/api/board";
  for (const auto& p : tables.prefix) {
    saw_voice_models = saw_voice_models || p == "/voice/api/models/";
    saw_git = saw_git || p == "/git/";
  }
  FLEET_CHECK(saw_board);        // control_server parse live
  FLEET_CHECK(saw_voice_models); // voicesvc prefix parse live
  FLEET_CHECK(saw_git);          // gitcore mount parse live

  // ---- the call sites: every door-shaped literal in every page script ----
  struct Site {
    std::string file; // "web/<name>"
    std::size_t line;
    std::string path; // the literal, ${...} normalised to <x>
  };
  std::vector<Site> sites;
  const std::regex lit(R"re((["'`])((?:/api/|/voice/|/git/)[A-Za-z0-9/_.?&=%:+~${},-]*)\1)re");
  const std::regex tmpl(R"re(\$\{[^}]*\})re");
  const auto line_at = [](const std::string& text, std::size_t pos) {
    return static_cast<std::size_t>(std::count(text.begin(), text.begin() + pos, '\n')) + 1;
  };
  const auto scan_lits = [&](const std::string& file, const std::string& text,
                             const std::string& page, std::size_t base) {
    for (auto it = std::sregex_iterator(text.begin(), text.end(), lit);
         it != std::sregex_iterator(); ++it) {
      const std::smatch& m = *it;
      std::string path = m[2].str();
      path = std::regex_replace(path, tmpl, "<x>");
      sites.push_back(
          {file, line_at(page, base + static_cast<std::size_t>(m.position())), std::move(path)});
    }
  };
  for (const auto& name : web_files(".js")) {
    const std::string text = read_all("web/" + name);
    scan_lits("web/" + name, text, text, 0);
  }
  for (const auto& name : web_files(".html")) {
    const std::string text = read_all("web/" + name);
    std::size_t pos = 0;
    while ((pos = text.find("<script", pos)) != std::string::npos) {
      const std::size_t gt = text.find('>', pos);
      if (gt == std::string::npos)
        break;
      const std::size_t body = gt + 1;
      const std::size_t end = text.find("</script", body);
      if (end == std::string::npos)
        break;
      scan_lits("web/" + name, text.substr(body, end - body), text, body);
      pos = end + 8; // strlen("</script")
    }
  }

  // ---- the ledger: measured dead doors, each with its ruling and exit ----
  struct Exception {
    const char* file;
    int line;
    const char* path;
    const char* why;     // the measured evidence + ruling that it is pending
    const char* removal; // the condition under which this entry retires
  };
  constexpr std::size_t kExceptionCount = 3;
  static const Exception kExceptions[kExceptionCount] = {
      {"web/app.js", 2721, "/api/models/",
       "fragment of the download hand's POST /api/models/<id>/download; matrix E "
       "records the door absent (X, no download entry in the table "
       "imagesvc.cpp:815-847, re-measured; disposition there is the operator's)",
       "retires when the door ships and matrix E turns it S"},
      {"web/monitor.js", 1639, "/api/jobs/reorder",
       "actDoor POST; the jobs handler knows the record, cancel and the events refusal "
       "only (imagesvc.cpp:2340-2381), so reorder answers 405 (method_not_allowed :2380)",
       "retires when a reorder action ships or the hand is dropped"},
      {"web/voice.js", 1364, "/voice/api/models/",
       "fragment of POST /voice/api/models/<id>/download; the models prefix handles load "
       "and unload only (voicesvc.cpp:823-843 answers anything else), and matrix F's B5a "
       "row records the download gap",
       "retires when the download door ships or the hand is dropped"},
  };
  for (const auto& e : kExceptions) {
    FLEET_CHECK(e.file != nullptr && e.path != nullptr);
    FLEET_CHECK(e.why != nullptr && e.removal != nullptr);
    FLEET_CHECK(e.why[0] != '\0' && e.removal[0] != '\0');
    FLEET_CHECK(e.line > 0);
  }

  // ---- resolution ----
  const auto strip_query = [](const std::string& p) {
    const std::size_t q = p.find_first_of("?#");
    return q == std::string::npos ? p : p.substr(0, q);
  };
  const auto resolves = [&](const std::string& p) {
    const std::string base = strip_query(p);
    for (const auto& e : tables.exact)
      if (e == base)
        return true;
    for (const auto& r : tables.prefix)
      if (base.rfind(r, 0) == 0)
        return true;
    if (!base.empty() && base.back() == '/')
      for (const auto& e : tables.exact)
        if (e.rfind(base, 0) == 0)
          return true;
    return false;
  };

  // ---- verdict: the inventory prints on every run; dead-and-unledgered
  // fails; a stale ledger entry fails (the list only shrinks) ----
  std::vector<std::string> dead, stale;
  for (const auto& s : sites) {
    const bool ok = resolves(s.path);
    bool on_ledger = false;
    for (const auto& e : kExceptions) {
      if (s.file == e.file && static_cast<long long>(s.line) == e.line && s.path == e.path) {
        on_ledger = true;
        break;
      }
    }
    // Two ledger entries are dead OPERATIONS, not dead paths: their
    // fragments resolve to prefix doors, but the action asked for is refused
    // (the why-strings cite the refusal sites). The print marks them so the
    // inventory shows all three ledger sites, not only the one dead path.
    const char* tag = ok ? (on_ledger ? "resolves+ledger  " : "resolves         ")
                         : (on_ledger ? "EXCEPTED(dead)   " : "DEAD(no ledger)  ");
    std::fprintf(stderr, "webhygiene-doors: %s %s:%zu %s\n", tag, s.file.c_str(), s.line,
                 s.path.c_str());
    if (!ok && !on_ledger)
      dead.push_back(s.file + ":" + std::to_string(s.line) + " " + s.path +
                     " resolves against no route table and is not on the ledger");
  }
  for (const auto& e : kExceptions) {
    bool found = false;
    for (const auto& s : sites) {
      if (s.file == e.file && static_cast<long long>(s.line) == e.line && s.path == e.path) {
        found = true;
        break;
      }
    }
    if (!found)
      stale.push_back(std::string(e.file) + ":" + std::to_string(e.line) + " " + e.path +
                      " is on the ledger but its call site no longer measures — "
                      "remove the entry (that is the ledger shrinking)");
  }
  for (const auto& d : dead)
    std::fprintf(stderr, "webhygiene: %s\n", d.c_str());
  for (const auto& s : stale)
    std::fprintf(stderr, "webhygiene: %s\n", s.c_str());
  FLEET_CHECK_EQ(dead.size(), 0u);
  FLEET_CHECK_EQ(stale.size(), 0u);
}

// Addendum 11 (doc batch unit F1) — the page-link law. A page can name a
// same-origin destination in ways the door pin cannot see: static anchor hrefs,
// the NAV array in common.js, stylesheet and script src attributes, CSS url(),
// the dynamic script array in index.html, and the fetch of root in key-shim.js.
// The door pin folds EVERY host's routes into one union table, which is correct
// for asking whether a door exists anywhere and is precisely why it could not
// see this bug class: sessions.html's five /api/sessions paths resolve on the
// tool's table, so the union said fine, while the link to that page sat on a
// host that registered none of them.
//
// The law, as briefed (self-contained re-brief): a link from A to D is a dead
// end if there EXISTS a host that serves A's bytes on which D is absent from
// that host's served set, or on which A's own door references fail that host's
// route table. Never evaluate against the union — per host only. Two hosts
// count: fleet-control and the sessionweb tool. memoryd is NOT a page host at
// all: it serves no page bytes — kNoPageStaticDir is defined at memoryd.cpp:97
// and set as its static dir at memoryd.cpp:649 (measured; the re-brief's cite
// of :647 is two lines off and is not repeated here).
//
// Served sets, ground truth per host, never copied: fleet-control serves all
// of web/ (control_server.cpp:107 kStaticDir = "web", set at :787); the tool
// serves exactly its policy allowlist, read here from sessionweb_policy.hpp's
// own sessionweb_static_allowlist() — a pin that copied the list would be
// proving its own copy. Reachability rides on top: a file is scanned on a host
// only if the host serves it AND the file is reachable from a page that host
// serves, following that page's own script and style references transitively
// (script src, stylesheet link href, quoted web-file names in inline <script>
// bodies — index.html's dynamic panel array — and url() targets). After F0
// the tool serves one page and that page loads nothing, so the tool scans
// exactly sessions.html; the board's five pages pull the whole tree.
//
// Three things are NOT references and are skipped, the reason standing here in
// the source (brief requirement):
//   - CSS attribute selectors such as a[href="..."] (the #nav rules in
//     style.css :477-3485 and common.js:47): a selector styles; it does not
//     navigate (lead ruling, doc batch F1). Pinning them would fail the build
//     on styling forever.
//   - Runtime-computed destinations: the machine picker's chosen address,
//     playUrl()'s fetched bytes, URL.createObjectURL, any src/href held in a
//     variable. A static scan cannot see them; claiming otherwise would be a
//     lie.
//   - memoryd: not a page host (above).
// Measured absent — nothing to scan: form/@action, window.open,
// location.assign/replace, <use>, <object>, <embed>, manifest=, poster= (the
// single grep hit for that family is prose at app.js:4375).
//
// Beyond the link law the pin runs the page-level law it implies: every html
// page a host serves must have its own door references resolve on that host.
// That is what puts sessions.html-on-fleet-control on the ledger: its five
// /api/sessions* doors are registered on memoryd (memoryd.cpp:636-645) and on
// the tool, and nowhere on the board.
//
// Dead ends ride kPageLinkExceptions — the same capped-list mechanism as the
// door ledger, plus a kind and a host field: an unledgered finding fails, a
// stale entry fails, the list only shrinks. Kept separate from the door ledger
// on purpose: different concern, different why-shape. The static file set is
// enumerated in process with std::filesystem; no git, no shell (R12).
FLEET_CASE(webhygiene, every_page_link_points_at_a_destination_its_serving_hosts_can_answer) {
  // ---- the two page hosts, each with its own route table ----
  struct RouteTable {
    std::vector<std::string> exact;
    std::vector<std::string> prefix;
  };
  RouteTable board, tool;
  const auto fold = [](RouteTable& t, const char* file, const char* re, bool to_prefix) {
    const std::string text = read_all(file);
    if (text.empty())
      return;
    const std::regex rx(re);
    for (auto it = std::sregex_iterator(text.begin(), text.end(), rx); it != std::sregex_iterator();
         ++it)
      (to_prefix ? t.prefix : t.exact).push_back((*it)[1].str());
  };
  // fleet-control: the same folds, files and shapes as the door case above —
  // kept in step with it by eye; if a fold changes there, it changes here.
  fold(board, "src/servers/control_server.cpp", R"re(\bsrv\.route\(\s*"([^"]+)")re", false);
  fold(board, "src/servers/control_server.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  fold(board, "src/servers/projectsvc.cpp", R"re(\{\s*"(/api/[^"]+)")re", false);
  fold(board, "src/servers/configsvc.cpp", R"re(\{\s*"(/api/[^"]+)")re", false);
  fold(board, "src/servers/voicesvc.cpp", R"re(\{\s*"(/voice/[^"]+)")re", false);
  fold(board, "src/servers/voicesvc.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  fold(board, "src/gitcore/serve.cpp", R"re(\bsrv\.route_prefix\(\s*"([^"]+)")re", true);
  {
    // imagesvc's k_doors: a trailing-slash entry is a segment prefix, read the
    // same way the door case reads it.
    const std::string text = read_all("src/servers/imagesvc.cpp");
    const std::regex rx(R"re(\{\s*"(/api/[^"]+)")re");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), rx); it != std::sregex_iterator();
         ++it) {
      const std::string path = (*it)[1].str();
      if (!path.empty() && path.back() == '/')
        board.prefix.push_back(path);
      else
        board.exact.push_back(path);
    }
  }
  // sessionweb: its five registrations.
  fold(tool, "src/tools/sessionweb.cpp", R"re(\bsrv\.route\(\s*"([^"]+)")re", false);
  // Tripwires: the tables must hold what the sources say.
  FLEET_CHECK(!board.exact.empty());
  FLEET_CHECK(!board.prefix.empty());
  FLEET_CHECK(tool.exact.size() >= 5);
  bool saw_sessions_door = false;
  for (const auto& e : tool.exact)
    saw_sessions_door = saw_sessions_door || e == "/api/sessions";
  FLEET_CHECK(saw_sessions_door);

  // ---- served sets, ground truth per host, never copied ----
  // fleet-control serves all of web/ (control_server.cpp:107 kStaticDir = "web",
  // set at :787), enumerated in process with std::filesystem (R12: no git, no
  // shell). sessionweb serves exactly its policy allowlist, read from the
  // header itself — a pin that copied the list would prove its own copy.
  std::vector<std::string> static_files; // "/..." names, walked recursively
  {
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator("web", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (it->is_regular_file()) {
        std::error_code ec2;
        const std::string rel = std::filesystem::relative(it->path(), "web", ec2).generic_string();
        if (!ec2)
          static_files.push_back("/" + rel);
      }
    }
  }
  FLEET_CHECK(!static_files.empty());
  const std::set<std::string> board_served(static_files.begin(), static_files.end());
  const std::set<std::string> tool_served = sessionweb_policy::sessionweb_static_allowlist();
  FLEET_CHECK(tool_served.count("/sessions.html") == 1);

  // ---- resolution against one host's own table (same shapes as the door case) ----
  const auto strip_query = [](const std::string& p) {
    const std::size_t q = p.find_first_of("?#");
    return q == std::string::npos ? p : p.substr(0, q);
  };
  const auto resolves = [&strip_query](const RouteTable& t, const std::string& p) {
    const std::string base = strip_query(p);
    for (const auto& e : t.exact)
      if (e == base)
        return true;
    for (const auto& r : t.prefix)
      if (base.rfind(r, 0) == 0)
        return true;
    if (!base.empty() && base.back() == '/')
      for (const auto& e : t.exact)
        if (e.rfind(base, 0) == 0)
          return true;
    return false;
  };
  // A file's own door references: the door literals in its own text, template
  // filler normalized to <x> exactly as the door case normalizes it. Fails when
  // any of them does not resolve against the table.
  const auto doorrefs_fail = [&resolves](const std::string& text, const RouteTable& t) {
    const std::regex lit(R"re((["'`])((?:/api/|/voice/|/git/)[A-Za-z0-9/_.?&=%:+~${},-]*)\1)re");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), lit);
         it != std::sregex_iterator(); ++it) {
      std::string p = (*it)[2].str();
      const std::size_t brace = p.find("${");
      if (brace != std::string::npos)
        p = p.substr(0, brace) + "<x>";
      if (p.empty() || p[0] != '/')
        continue;
      if (!resolves(t, p))
        return true;
    }
    return false;
  };

  // ---- reachability: script and style references, transitively ----
  // A file is scanned on a host only if the host serves it AND it is reachable
  // from a page that host serves. Anchor hrefs are NOT edges: they are
  // destination sites, evaluated below.
  const auto is_name = [](const std::string& v) {
    if (v.empty() || v[0] == '#')
      return false;
    if (v.rfind("//", 0) == 0)
      return false;
    for (const char ch : v) {
      const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                      (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '/' || ch == '-';
      if (!ok)
        return false;
    }
    return true;
  };
  const auto refs_of = [&is_name](const std::string& name, const std::string& text) {
    std::set<std::string> refs;
    const auto take = [&refs, &is_name](const std::string& v) {
      if (!is_name(v))
        return;
      std::string n = v;
      if (n[0] != '/')
        n = "/" + n;
      refs.insert(n);
    };
    const std::regex sre(R"re(<script[^>]*\bsrc\s*=\s*["']([^"']+)["'])re");
    const std::regex lre(R"re(<link[^>]*\bhref\s*=\s*["']([^"']+)["'])re");
    const std::regex ure(R"re(url\(\s*["']?([^"')]+)["']?\s*\))re");
    const std::regex fre(R"re(["']([A-Za-z0-9_.-]+\.(?:js|css|html|ico))["'])re");
    for (const std::regex* re : {&sre, &lre, &ure}) {
      for (auto it = std::sregex_iterator(text.begin(), text.end(), *re);
           it != std::sregex_iterator(); ++it)
        take((*it)[1].str());
    }
    const bool css = name.size() >= 4 && name.compare(name.size() - 4, 4, ".css") == 0;
    if (!css) {
      // quoted web-file names inside inline <script> bodies (index.html's
      // dynamic panel array); attributes are sre/lre's, taken above.
      std::size_t pos = 0;
      while ((pos = text.find("<script", pos)) != std::string::npos) {
        const std::size_t gt = text.find('>', pos);
        if (gt == std::string::npos)
          break;
        const std::size_t end = text.find("</script", gt + 1);
        if (end == std::string::npos)
          break;
        for (auto it = std::sregex_iterator(text.begin() + gt + 1, text.begin() + end, fre);
             it != std::sregex_iterator(); ++it)
          take((*it)[1].str());
        pos = end + 8;
      }
    }
    return refs;
  };
  const auto closure = [&](const std::set<std::string>& seeds) {
    std::set<std::string> seen = seeds;
    std::vector<std::string> work(seeds.begin(), seeds.end());
    while (!work.empty()) {
      const std::string f = work.back();
      work.pop_back();
      for (const auto& r : refs_of(f, read_all("web" + f)))
        if (seen.insert(r).second)
          work.push_back(r);
    }
    return seen;
  };
  std::set<std::string> board_seeds, tool_seeds;
  for (const auto& f : static_files) {
    if (f.size() >= 5 && f.compare(f.size() - 5, 5, ".html") == 0) {
      board_seeds.insert(f);
      if (tool_served.count(f) == 1)
        tool_seeds.insert(f);
    }
  }
  const std::set<std::string> board_reach = closure(board_seeds);
  const std::set<std::string> tool_reach = closure(tool_seeds);
  FLEET_CHECK(!board_reach.empty());
  FLEET_CHECK(tool_reach.count("/sessions.html") == 1);

  // ---- the sites: every link form in the reachable files ----
  struct Site {
    std::string from; // "web/<name>" — the same shape the ledger uses
    std::size_t line;
    std::string to;
  };
  const auto line_at = [](const std::string& text, std::size_t pos) {
    return static_cast<std::size_t>(std::count(text.begin(), text.begin() + pos, '\n')) + 1;
  };
  const std::regex attr_re(R"re((?:href|src)\s*=\s*["']([^"']+)["'])re");
  const std::regex url_re(R"re(url\(\s*["']?([^"')]+)["']?\s*\))re");
  const std::regex file_re(R"re(["']([A-Za-z0-9_.-]+\.(?:js|css|html|ico))["'])re");
  const std::regex root_re(R"re(fetch\(\s*["'](/)["'])re");
  const std::regex nav_re(R"re(["']([A-Za-z0-9_.-]+\.html)["'])re");
  const auto nav_sites = [&line_at, &nav_re](const std::string& text) {
    std::vector<Site> out;
    const std::size_t at = text.find("const NAV = [");
    if (at == std::string::npos)
      return out;
    std::size_t depth = 0, close = std::string::npos;
    for (std::size_t i = text.find('[', at); i < text.size(); ++i) {
      if (text[i] == '[')
        ++depth;
      else if (text[i] == ']' && --depth == 0) {
        close = i;
        break;
      }
    }
    if (close == std::string::npos)
      return out;
    const std::string block = text.substr(at, close - at + 1);
    for (auto it = std::sregex_iterator(block.begin(), block.end(), nav_re);
         it != std::sregex_iterator(); ++it)
      out.push_back({"web/common.js",
                     line_at(text, at + static_cast<std::size_t>((*it).position(1))),
                     (*it)[1].str()});
    return out;
  };
  const auto scan = [&](const std::set<std::string>& reach) {
    std::vector<Site> out;
    for (const auto& rf : reach) {
      const std::string from = "web" + rf;
      const std::string text = read_all(from);
      const auto add = [&](const std::string& scan_text, const std::string& line_text,
                           std::size_t base, const std::regex& re) {
        for (auto it = std::sregex_iterator(scan_text.begin(), scan_text.end(), re);
             it != std::sregex_iterator(); ++it) {
          const std::string v = (*it)[1].str();
          if (is_name(v))
            out.push_back(
                {from, line_at(line_text, base + static_cast<std::size_t>((*it).position(1))), v});
        }
      };
      const bool html = rf.size() >= 5 && rf.compare(rf.size() - 5, 5, ".html") == 0;
      const bool css = rf.size() >= 4 && rf.compare(rf.size() - 4, 4, ".css") == 0;
      if (html) {
        add(text, text, 0, attr_re);
        add(text, text, 0, url_re);
        std::size_t pos = 0;
        while ((pos = text.find("<script", pos)) != std::string::npos) {
          const std::size_t gt = text.find('>', pos);
          if (gt == std::string::npos)
            break;
          const std::size_t body = gt + 1;
          const std::size_t end = text.find("</script", body);
          if (end == std::string::npos)
            break;
          add(text.substr(body, end - body), text, body, file_re); // dynamic script arrays
          add(text.substr(body, end - body), text, body, root_re); // an inline root fetch, if any
          pos = end + 8;
        }
      } else if (css) {
        add(text, text, 0, url_re);
      } else if (rf.size() >= 3 && rf.compare(rf.size() - 3, 3, ".js") == 0) {
        add(text, text, 0, root_re);
        if (rf == "/common.js")
          for (auto& s : nav_sites(text))
            out.push_back(s);
      }
    }
    return out;
  };
  const std::vector<Site> board_sites = scan(board_reach);
  const std::vector<Site> tool_sites = scan(tool_reach);
  // What scan() deliberately does NOT scan, per the rule at the top: no
  // a[href="..."] selector form — a selector styles, it does not navigate
  // (lead ruling, doc batch F1); the #nav rules in style.css and common.js:47
  // name pages without linking to them. Runtime-computed destinations are
  // invisible to any static scan and are skipped, not claimed.

  // ---- evaluation: per host, per site ----
  // Dead on a host ⟺ the host serves the source's bytes (reachability already
  // guarantees it) AND (the destination is absent from that host's served set
  // OR the source's own door references fail that host's table). One dead host
  // suffices; the ledger keys (kind, from, line, to, hosts).
  struct Dead {
    std::string from;
    std::size_t line;
    std::string to;
    std::string hosts; // measured dead hosts, "+"-joined, fleet-control first
  };
  std::vector<Dead> dead;
  const auto eval_host = [&](const std::vector<Site>& sites, const char* name,
                             const std::set<std::string>& served, const RouteTable& routes) {
    for (const auto& s : sites) {
      std::string to = strip_query(s.to);
      if (!to.empty() && to[0] != '/')
        to = "/" + to;
      if (to == "/")
        to = "/index.html"; // serve_static maps the root (http_server.cpp:499-500)
      const std::string src_text = read_all(s.from);
      const bool absent = served.count(to) == 0;
      const bool a_fails = !absent && doorrefs_fail(src_text, routes);
      const bool why = absent || a_fails;
      const char* mech = why ? (absent ? "absent" : "source-doors-fail") : "-";
      std::fprintf(stderr, "webhygiene-pagelinks: %-4s %-16s %s:%zu -> %s (on %s)\n",
                   why ? "DEAD" : "ok", mech, s.from.c_str(), s.line, to.c_str(), name);
      if (!why)
        continue;
      bool merged = false;
      for (auto& d : dead) {
        if (d.from == s.from && d.line == s.line && d.to == to) {
          if (d.hosts.find(name) == std::string::npos)
            d.hosts = d.hosts.empty() ? name : d.hosts + "+" + name;
          merged = true;
          break;
        }
      }
      if (!merged)
        dead.push_back({s.from, s.line, to, name});
    }
  };
  eval_host(board_sites, "fleet-control", board_served, board);
  eval_host(tool_sites, "sessionweb", tool_served, tool);

  // ---- the page-level law: every html page a host serves must answer its own
  // doors on that host ----
  struct Finding {
    std::string kind;
    std::string from;
    std::string to;
    std::string host;
    std::size_t line;
  };
  std::vector<Finding> findings;
  for (const auto& d : dead)
    findings.push_back({"link", d.from, d.to, d.hosts, d.line});
  for (const auto& f : static_files) {
    if (f.size() < 5 || f.compare(f.size() - 5, 5, ".html") != 0)
      continue;
    if (doorrefs_fail(read_all("web" + f), board))
      findings.push_back({"served-page", "web" + f, "", "fleet-control", 0});
  }
  for (const auto& f : tool_served) {
    if (f.size() < 5 || f.compare(f.size() - 5, 5, ".html") != 0)
      continue;
    if (doorrefs_fail(read_all("web" + f), tool))
      findings.push_back({"served-page", "web" + f, "", "sessionweb", 0});
  }

  // ---- the ledger ----
  struct PageLinkException {
    const char* kind; // "link" or "served-page"
    const char* from;
    int line;
    const char* to;
    const char* host;
    const char* why;
    const char* removal;
  };
  // The entry's disposition, verbatim from the re-brief and the matrix
  // §D row "sessions.html reachable on the board host": the page is no longer
  // linked from any page on that host, it is reachable only by direct address,
  // and whether the board should refuse it outright is the operator's
  // decision, not ours. (F2 retired the two link entries — the anchors at
  // sessions.html:446-447 became a non-link element — leaving this one.)
  // The second entry is the link the gated page gains with its auth.js tag:
  // the same mismatch at link granularity, retiring with the same decision.
  // The last two are what the design-law unit (dev-x1-web-1, 2026-12-12)
  // gained the page with: the style.css link — carried dead on both hosts as
  // one finding until dev-x1-sess-1 (2026-12-12) put /style.css on the tool's
  // allowlist, retiring the tool-side half; the board side remains, by the
  // same door mismatch the auth.js entry records. And the sheet's own favicon
  // watermark, which rides into the tool's reachable set on the page's link
  // and stays off the tool's allowlist — the sheet now joins it, the favicon
  // has not. The auth.js cite's line moves with the page's new shape
  // (621 -> 197): the inline style block it used to sit behind is gone.
  // The favicon cite's line moves with the global hidden rule of
  // dev-x1-hidden-1 (172 -> 181): that rule landed at the head of the
  // sheet and shifted the watermark down nine lines.
  constexpr std::size_t kPageLinkExceptionCount = 4;
  static const PageLinkException kPageLinkExceptions[kPageLinkExceptionCount] = {
      {"served-page", "web/sessions.html", 0, "", "fleet-control",
       "the board host serves sessions.html but registers none of its five /api/sessions "
       "doors (they live on memoryd, memoryd.cpp:636-645, and on the tool). Disposition, "
       "verbatim: the page is no longer linked from any page on that host, it is reachable "
       "only by direct address, and whether the board should refuse it outright is the "
       "operator's decision, not ours",
       "retires when the operator's decision lands: the board refuses the page it cannot "
       "serve, or the board carries the five doors (matrix §D)"},
      {"link", "web/sessions.html", 197, "/auth.js", "fleet-control",
       "the board serves the gated page but registers none of its five /api/sessions "
       "doors — the same mismatch the served-page entry above records, at link "
       "granularity. The link's target is answerable on the tool host, whose allowlist "
       "now carries /auth.js; on the board the page's own door references fail the "
       "per-host check by construction",
       "retires with the served-page entry: the board refuses the page it cannot serve, "
       "or the board carries the five doors (operator's decision, matrix §D)"},
      {"link", "web/sessions.html", 27, "/style.css", "fleet-control",
       "the design-law unit (dev-x1-web-1, 2026-12-12) gave the page its "
       "stylesheet link, and the case carried it dead on both hosts as one "
       "finding; the tool-side mechanism retired with dev-x1-sess-1, which "
       "put /style.css on the tool's allowlist, so the sheet answers there "
       "now. What remains is the board side: the sheet is served, but the "
       "page's own five /api/sessions* door references fail the board's "
       "route table by construction — the doors live on memoryd and the "
       "tool — the same mismatch the auth.js entry and the served-page "
       "entry record, at the granularity of the stylesheet link",
       "retires with the served-page entry on the board side: the board "
       "refuses the page it cannot serve, or the board carries the five "
       "doors (operator's decision, matrix §D)"},
      {"link", "web/style.css", 181, "/favicon.ico", "sessionweb",
       "style.css enters the tool's reachable set only through the "
       "sessions page's stylesheet link; the sheet's own brand watermark "
       "(style.css:181, url(/favicon.ico)) is then a reference the tool "
       "host cannot answer — /favicon.ico is not on its three-entry "
       "allowlist (sessionweb_policy.hpp:43). The board answers it: the "
       "board serves all of web/",
       "retires when the tool's allowlist carries /favicon.ico, or "
       "sessions.html stops linking the sheet"},
  };
  for (const auto& e : kPageLinkExceptions) {
    FLEET_CHECK(e.kind != nullptr && e.from != nullptr && e.to != nullptr && e.host != nullptr &&
                e.why != nullptr && e.removal != nullptr);
    FLEET_CHECK(e.why[0] != '\0');
    FLEET_CHECK(e.removal[0] != '\0');
    FLEET_CHECK(e.line >= 0);
  }

  std::vector<std::string> unledgered;
  for (const auto& f : findings) {
    bool on = false;
    for (const auto& e : kPageLinkExceptions)
      if (f.kind == e.kind && f.from == e.from && f.line == static_cast<std::size_t>(e.line) &&
          f.to == e.to && f.host == e.host) {
        on = true;
        break;
      }
    if (!on)
      unledgered.push_back(f.kind + " " + f.from + ":" + std::to_string(f.line) + " -> " + f.to +
                           " dead on " + f.host + " and is not on the ledger");
  }
  std::vector<std::string> stale;
  for (const auto& e : kPageLinkExceptions) {
    bool found = false;
    for (const auto& f : findings)
      if (f.kind == e.kind && f.from == e.from && f.line == static_cast<std::size_t>(e.line) &&
          f.to == e.to && f.host == e.host) {
        found = true;
        break;
      }
    if (!found)
      stale.push_back(std::string(e.kind) + " " + e.from + ":" + std::to_string(e.line) + " -> " +
                      e.to + " on " + e.host +
                      " is on the ledger but no longer measures dead — remove the entry "
                      "(that is the ledger shrinking)");
  }
  for (const auto& u : unledgered)
    std::fprintf(stderr, "webhygiene: %s\n", u.c_str());
  for (const auto& s : stale)
    std::fprintf(stderr, "webhygiene: %s\n", s.c_str());
  FLEET_CHECK_EQ(unledgered.size(), 0u);
  FLEET_CHECK_EQ(stale.size(), 0u);
}

FLEET_CASE(webhygiene, no_web_js_appends_a_credential_query_to_an_outbound_url) {
  // Addendum 12 — the credential-carry law. A script must not append a
  // credential-shaped query parameter to a URL it navigates to. The defect this
  // pin replaces (measured 2026-12-11): the machine picker carried this visit's
  // key to another host as `?key=` (the picker's onchange in web/common.js).
  // That parameter authenticates nothing — the servers accept the Bearer header
  // or the query `token` only (src/core/auth.cpp:74-77) — and no consumer ever
  // read a `key` parameter, so the credential only landed in the destination
  // host's access log, the browser history, and any Referer it sent. The carry
  // is removed; this pin keeps it removed.
  //
  // SCOPE: the law is pinned as the two literals `?key=` and `&key=` across
  // every web/*.js — the shapes that shipped. A producer reassembled at runtime
  // ("?" + "key=" + ...) evades a literal pin by design; that gap is disclosed,
  // not hidden. The legitimate `?token=` boot path is deliberately NOT covered
  // and must not be folded into this law: web/auth.js's urlToken() (:115-132)
  // consumes it (read at :121, deleted from the address via replaceState at
  // :122-132). Renaming the carry's `key` to `token` would make the leak work,
  // which is worse, so the two shapes stay separate laws.
  const std::vector<std::string> shapes = {"?key=", "&key="};
  std::vector<std::string> bad;
  for (const std::string& name : web_files(".js")) {
    const std::string text = read_all("web/" + name);
    for (const std::string& shape : shapes) {
      std::size_t at = text.find(shape);
      while (at != std::string::npos) {
        const std::size_t line =
            static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
        bad.push_back(name + ":" + std::to_string(line) + " carries " + shape);
        at = text.find(shape, at + shape.size());
      }
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: credential-shaped query parameter in %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

FLEET_CASE(webhygiene, key_shim_names_none_of_the_three_dead_credential_shapes) {
  // Addendum 13 — UNIT 25's acceptance pin (2026-12-11). Three credential shapes
  // left web/key-shim.js with zero server readers and zero callers, measured
  // tree-wide on 2026-12-11: the X-Api-Key injection (the only other x-api-key
  // hits are the send-side git clients for external remotes — a different class,
  // not this fleet's credential), the ols-key cookie carry, and the olsKey.get
  // export. Each is pinned absent by the literal that shipped it. The pin is the
  // shape as it was: a reassembled variant (another quoting, another header
  // spelling) evades a literal pin by design — the same disclosed gap addendum 12
  // carries. The four protections that must not weaken — B14 precedence, the
  // Bearer carry, WALK_MARK walk-tracking, the 429 retry — are not this case's
  // business; they are witnessed by the builder's browser QC on the real
  // deployment. Tree-internal evidence only — an out-of-tree consumer cannot be
  // excluded here.
  struct DeadShape {
    const char* literal;
    const char* name;
  };
  static const DeadShape kDeadShapes[] = {
      {"headers[\"X-Api-Key\"]", "the X-Api-Key injection"},
      {"ols-key=", "the ols-key cookie carry"},
      {"get: stored", "the olsKey.get export"},
  };
  const std::string text = read_all("web/key-shim.js");
  std::vector<std::string> bad;
  for (const DeadShape& shape : kDeadShapes) {
    std::size_t at = text.find(shape.literal);
    while (at != std::string::npos) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
      bad.push_back(std::string("web/key-shim.js:") + std::to_string(line) + " still carries " +
                    shape.name + " (" + shape.literal + ")");
      at = text.find(shape.literal, at + std::string(shape.literal).size());
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

FLEET_CASE(webhygiene, the_studio_pages_gate_their_main_scripts_behind_fleet_auth) {
  // R-2's contract on the gated pages (lead ruling 2026-12-11, unit ordered
  // 2026-12-12): a locked page issues ZERO API calls (auth.js:4-5), so
  // imagegen.html and voice.html declare their probe before auth.js loads and
  // inject their main script only inside fleetAuth.ready() — the board's own
  // pattern (web/index.html:145-183). Before the fix both pages carried static
  // <script src="app.js"> / <script src="voice.js"></script> tags and no probe,
  // and the injected main polled every ~2 s with no backoff while locked.
  // sessions.html joined the same contract 2026-12-12: its main script is the
  // page's own inline block, so there is no external tag to ban (the empty
  // name skips that check) and the four gate properties bind it whole.
  const char* pages[][2] = {
      {"web/imagegen.html", "app.js"}, {"web/voice.html", "voice.js"}, {"web/sessions.html", ""}};
  std::vector<std::string> bad;
  for (const auto& page : pages) {
    const std::string text = read_all(page[0]);
    if (text.empty()) {
      bad.push_back(std::string(page[0]) + ": unreadable or empty from the repo root");
      continue;
    }
    if (page[1][0] != '\0') {
      const std::string static_main = "<script src=\"" + std::string(page[1]) + "\"></script>";
      if (text.find(static_main) != std::string::npos)
        bad.push_back(std::string(page[0]) + ": still carries the static " + page[1] + " tag");
    }
    const auto probe = text.find("window.FLEET_AUTH_PROBE");
    const auto auth = text.find("src=\"auth.js\"");
    if (probe == std::string::npos)
      bad.push_back(std::string(page[0]) + ": declares no FLEET_AUTH_PROBE");
    else if (auth == std::string::npos)
      bad.push_back(std::string(page[0]) + ": loads no auth.js");
    else if (probe > auth)
      bad.push_back(std::string(page[0]) + ": declares its probe after auth.js loads");
    if (text.find("fleetAuth.ready(") == std::string::npos)
      bad.push_back(std::string(page[0]) + ": never gates on fleetAuth.ready()");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

FLEET_CASE(webhygiene, no_fleet_auth_guard_carries_an_unauthenticated_else_branch) {
  // Addendum 14 — the boot-gate law. Every gated page boots only inside
  // fleetAuth.ready(): the module fires the callback only on a held AND
  // validated token (web/auth.js:8-9), and a locked page issues zero API calls
  // (web/auth.js:4-5). The escape-hatch shape this case exists to fail on
  // guards the boot with `if (window.fleetAuth)` and runs the SAME boot in the
  // else branch, so a page whose auth.js failed to load or never defined
  // window.fleetAuth boots UNAUTHENTICATED instead of waiting; the conforming
  // pages call fleetAuth.ready() with no guard at all (web/index.html:162,
  // web/imagegen.html:551, web/voice.html:429, web/sessions.html:811). The
  // pin: no web/*.html may carry an `if (window.fleetAuth)` guard with an else
  // branch — on that guard an else is code that runs precisely when auth is
  // NOT established, which is the escape.
  //
  // Detection: each guard match is walked to the end of its own then-statement
  // — a block via its matching close brace, a simple statement via its first
  // unquoted `;` — and an `else` word found there is the guard's own. The
  // conforming compound guards (studio.html's 401 relock arms, whose condition
  // leads with something else) do not match the guard regex and are untouched.
  // Disclosed gaps: the walker does not parse comments inside the then-statement
  // (a `;` inside a comment there would end the walk early), and an `if` nested
  // as the whole then-statement binds its own else to the inner if, which this
  // walker would flag as the guard's — both shapes measured absent on this tree
  // at landing.
  const std::regex guard(R"re(if\s*\(\s*window\.fleetAuth\s*\))re");
  std::vector<std::string> bad;
  for (const std::string& name : web_files(".html")) {
    const std::string text = read_all("web/" + name);
    for (auto it = std::sregex_iterator(text.begin(), text.end(), guard);
         it != std::sregex_iterator(); ++it) {
      const std::size_t n = text.size();
      std::size_t i = static_cast<std::size_t>(it->position(0)) + it->length();
      while (i < n && std::isspace(static_cast<unsigned char>(text[i])))
        ++i;
      if (i < n && text[i] == '{') {
        // Block form: run to the matching close brace.
        int depth = 0;
        while (i < n) {
          if (text[i] == '{')
            ++depth;
          else if (text[i] == '}' && --depth == 0) {
            ++i;
            break;
          }
          ++i;
        }
      } else {
        // Simple-statement form: run to the first unquoted `;`; strings are
        // skipped so a `;` inside a literal does not end the statement.
        char quote = 0;
        while (i < n) {
          const char c = text[i];
          if (quote != 0) {
            if (c == quote)
              quote = 0;
          } else if (c == '\'' || c == '"') {
            quote = c;
          } else if (c == ';') {
            ++i;
            break;
          }
          ++i;
        }
      }
      // Past the then-statement: skip whitespace and comments, then look for
      // the guard's own `else` word.
      for (;;) {
        while (i < n && std::isspace(static_cast<unsigned char>(text[i])))
          ++i;
        if (i + 1 < n && text[i] == '/' && text[i + 1] == '/') {
          while (i < n && text[i] != '\n')
            ++i;
          continue;
        }
        if (i + 1 < n && text[i] == '/' && text[i + 1] == '*') {
          i += 2;
          while (i + 1 < n && !(text[i] == '*' && text[i + 1] == '/'))
            ++i;
          i = i + 1 < n ? i + 2 : n;
          continue;
        }
        break;
      }
      const bool is_else = i + 4 <= n && text.compare(i, 4, "else") == 0 &&
                           (i + 4 == n || !(std::isalnum(static_cast<unsigned char>(text[i + 4])) ||
                                            text[i + 4] == '_' || text[i + 4] == '$'));
      if (is_else) {
        const std::size_t line =
            static_cast<std::size_t>(std::count(
                text.begin(), text.begin() + static_cast<std::size_t>(it->position(0)), '\n')) +
            1;
        bad.push_back(name + ":" + std::to_string(line) +
                      " guards the boot with an if (window.fleetAuth) and carries an "
                      "else branch - the unauthenticated boot path");
      }
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 15 (dev-x1-web-1, 2026-12-12) — the shared-stylesheet pin for the
// sessions page. The measured defect it fails on: web/sessions.html was a
// self-contained page carrying one inline <style> block (9,350 B measured,
// lines 26-435 at landing) and no link to style.css, while the web design law
// (AGENTS.md §2, operator ruling 2026-12-12) puts the page on the shared
// end-of-era sheet: the three conforming pages — index.html, voice.html,
// imagegen.html — each carry <link rel="stylesheet" href="style.css"> once
// with zero inline styles (measured 2026-12-12). Scoped to sessions.html on
// purpose: studio.html is the tree's other non-conforming page (1 <style>
// block, 6 style= attributes, no stylesheet link, measured 2026-12-12) and
// belongs to another lane — a tree-wide scan would pin a red this unit cannot
// make green. The law stated: the page links the shared stylesheet through a
// <link> tag carrying both rel="stylesheet" and href="style.css" — attribute
// order inside the tag is not pinned — and carries no inline <style> block.
FLEET_CASE(webhygiene,
           the_sessions_page_links_the_shared_stylesheet_and_carries_no_inline_style_block) {
  const std::string text = read_all("web/sessions.html");
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back("web/sessions.html: unreadable or empty from the repo root");
  } else {
    const std::regex link_tag(R"re(<link\b[^>]*>)re");
    bool linked = false;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), link_tag);
         it != std::sregex_iterator(); ++it) {
      const std::string tag = it->str();
      if (tag.find("rel=\"stylesheet\"") != std::string::npos &&
          tag.find("href=\"style.css\"") != std::string::npos)
        linked = true;
    }
    if (!linked)
      bad.push_back("web/sessions.html: no link tag carries rel=stylesheet for style.css");
    const std::regex style_block(R"re(<style\b)re", std::regex::icase);
    std::size_t blocks = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), style_block);
         it != std::sregex_iterator(); ++it)
      ++blocks;
    if (blocks != 0)
      bad.push_back("web/sessions.html carries " + std::to_string(blocks) +
                    " inline style block(s)");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 16 (dev-x1-studio-2, 2026-12-12) — the shared-stylesheet pin for
// the studio page, the sessions pin's sibling. The measured defect it fails
// on: web/studio.html carried one inline <style> block (21,016 B measured
// including the tags, 21,001 B inner), six inline style= attributes, and no
// stylesheet link, while the web design law (AGENTS.md §2, operator ruling
// 2026-12-12) puts the page on the shared end-of-era sheet. Addendum 15
// scoped itself to sessions.html because studio.html belonged to another
// lane; this unit is that lane. The law stated: the page links the shared
// stylesheet through a <link> tag carrying both rel="stylesheet" and
// href="style.css" — attribute order inside the tag is not pinned — carries
// no inline <style> block, and carries no inline style= attribute. The
// style= test is this page's own addition: the design law's conformance
// measure is zero inline styles, and the six sites are part of the same
// defect; the B7e census row in specs/conformance_matrix.md moves with the
// migration commit.
FLEET_CASE(webhygiene, the_studio_page_links_the_shared_stylesheet_and_carries_no_inline_style) {
  const std::string text = read_all("web/studio.html");
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back("web/studio.html: unreadable or empty from the repo root");
  } else {
    const std::regex link_tag(R"re(<link\b[^>]*>)re");
    bool linked = false;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), link_tag);
         it != std::sregex_iterator(); ++it) {
      const std::string tag = it->str();
      if (tag.find("rel=\"stylesheet\"") != std::string::npos &&
          tag.find("href=\"style.css\"") != std::string::npos)
        linked = true;
    }
    if (!linked)
      bad.push_back("web/studio.html: no link tag carries rel=stylesheet for style.css");
    const std::regex style_block(R"re(<style\b)re", std::regex::icase);
    std::size_t blocks = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), style_block);
         it != std::sregex_iterator(); ++it)
      ++blocks;
    if (blocks != 0)
      bad.push_back("web/studio.html carries " + std::to_string(blocks) + " inline style block(s)");
    // The style= attribute law, scoped to this page: `style` followed by `=`
    // and a quote. The page's JS property writes (node.style.x = …) carry a
    // dot between style and the assignment and do not match this form;
    // measured against the pre-migration file the regex finds exactly the
    // six markup sites and zero script sites.
    const std::regex style_attr(R"re(\bstyle\s*=\s*["'])re");
    for (auto it = std::sregex_iterator(text.begin(), text.end(), style_attr);
         it != std::sregex_iterator(); ++it) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + it->position(0), '\n')) +
          1;
      bad.push_back("web/studio.html:" + std::to_string(line) +
                    " carries an inline style= attribute");
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 17 (dev-x1-hidden-1, 2026-12-12) — the global [hidden] cascade
// pin. The measured defect at landing: the sheet carried no [hidden] rule of
// its own, while .panel sets display: flex (web/style.css:589-603), an author
// declaration that beats the UA's [hidden] { display: none }; sessions.html's
// <section class="panel" id="sec-detail" hidden> therefore rendered on page
// load instead of waiting for a row pick. The page only clears the attribute
// — sec.hidden = false at web/sessions.html:366 — and never sets
// style.display, so the pane was visible-by-cascade, empty, until a session
// was chosen. The fix is the sheet's own global rule; the grep that chose it
// over a page-local JS toggle: the only [hidden] selectors in the sheet are
// the five class-scoped ones (.row, .opt-row, .viewer-runs, .viewer-tick,
// .job-card-fields) and every one forces display: none; auth.js injects
// #fleet-auth[hidden]{display:none}; the studio ids that carry hidden carry
// no display rule anywhere in the sheet; index.html and voice.html carry no
// hidden attribute at all. Nothing intentionally shows a hidden element, so
// the global rule breaks no intentional display. This pin states both halves
// of the landed law: the sheet carries a bare [hidden] rule forcing
// display: none !important, and the sessions detail pane still leans on the
// attribute. Red by construction before the fix — the bare rule did not
// exist in the sheet at the tree this unit forked from.
FLEET_CASE(webhygiene, the_shared_sheet_carries_a_global_hidden_rule) {
  const std::string css = read_all("web/style.css");
  const std::string page = read_all("web/sessions.html");
  std::vector<std::string> bad;
  if (css.empty()) {
    bad.push_back("web/style.css: unreadable or empty from the repo root");
  } else {
    // A bare [hidden] selector whose block forces
    // display: none !important. Bare means the character before the
    // selector, past whitespace, is the close of the rule above it or of a
    // comment, so the class-scoped forms like .row[hidden] do not match —
    // they would satisfy the pin without the global rule ever landing.
    const std::regex rule(R"re(([};]|\*\/)[ \t\r\n]*\[hidden\][ \t]*\{([^}]*)\})re");
    bool found = false;
    for (auto it = std::sregex_iterator(css.begin(), css.end(), rule); it != std::sregex_iterator();
         ++it) {
      const std::string body = it->str(2);
      if (body.find("display") != std::string::npos && body.find("none") != std::string::npos &&
          body.find("!important") != std::string::npos)
        found = true;
    }
    if (!found)
      bad.push_back("web/style.css: no bare [hidden] rule forcing "
                    "display: none !important");
  }
  if (page.empty()) {
    bad.push_back("web/sessions.html: unreadable or empty from the repo root");
  } else {
    // The detail pane still leans on the attribute: the tag carrying
    // id="sec-detail" carries hidden, so the global rule is what hides it.
    const std::regex tag(R"re(<[^>]*id="sec-detail"[^>]*>)re");
    std::smatch m;
    if (!std::regex_search(page, m, tag)) {
      bad.push_back("web/sessions.html: no tag carries id=\"sec-detail\"");
    } else if (m[0].str().find("hidden") == std::string::npos) {
      bad.push_back("web/sessions.html: the sec-detail tag carries no "
                    "hidden attribute");
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 18 (dev-x1-wire-1, 2026-12-12) — the run body the page posts to
// /api/generate carries the run's negative prompt under the name the door
// reads. The door reads `negative` (src/servers/imagesvc.cpp:1460-1462) —
// the engine contract's own name (src/engine/engine_api.h:156, iea_generate
// takes `negative`) — and the page posted `negative_prompt` at the fork, on
// the line the fix rewrote, so every negative prompt the page asked for was
// dropped at the door. This pin states both halves of the landed wire: the wrong name
// stands nowhere in the page script, and the name the door reads stands in
// it. The page-side name is pinned here because the door-side pin lives in
// the suite that can see the run's params (imgsvc, the wire pin there); a
// page that drifted back to the old name would leave the door-side pin green
// while the wire was broken again, and only this case sees the page.
FLEET_CASE(webhygiene, the_image_page_posts_the_negative_prompt_under_the_name_the_door_reads) {
  const std::string text = read_all("web/app.js");
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back("web/app.js: unreadable or empty from the repo root");
  } else {
    std::size_t at = text.find("negative_prompt");
    while (at != std::string::npos) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
      bad.push_back("web/app.js:" + std::to_string(line) +
                    " still carries negative_prompt, the name the generate door does not read");
      at = text.find("negative_prompt", at + 1);
    }
    if (text.find("negative:") == std::string::npos)
      bad.push_back("web/app.js: carries no negative: key, the field the generate door reads");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 19 (dev-x1-voicepage-1, 2026-12-12) — the keep-door name law: every
// name the page scripts post to /voice/api/voices/save carries the .wav ending
// the save door requires. The door refuses a name that does not end in .wav
// (src/servers/voicesvc.cpp:460-470, cc07be8): resolve_voice_reference answers
// <stem>.wav / <stem>.txt under the presets directory (:695-706), so a saved
// voice that cannot resolve can never speak. The page used to strip the ending
// before posting — safeVoiceName (web/voice.js:1645-1652) cuts everything
// after the last dot — so keeping "grandma.wav" posted "grandma" and met the
// refusal. The fix keeps safeVoiceName's plain-name law and appends the
// ending through wavVoiceName; this pin holds every save call site to it: each
// save-door literal in a page script must carry a name: field whose value is
// the helper itself, a string literal ending in .wav, or a local this file
// shows wavVoiceName formed — the hands convert once and post the converted
// name, so the pin witnesses the value's origin, not its spelling at the
// call — and the script that carries the sites must define wavVoiceName with
// the .wav literal in its body. A save site posting a bare, stripped, or
// otherwise-formed name turns this red. What the pin does not witness is a
// local reassigned to a non-wav value between its formation and the post.
FLEET_CASE(webhygiene, every_name_the_pages_post_to_the_save_door_carries_the_wav_ending) {
  std::vector<std::string> bad;
  std::size_t save_sites = 0;
  for (const auto& name : web_files(".js")) {
    const std::string file = "web/" + name;
    const std::string text = read_all(file);
    if (text.empty()) {
      bad.push_back(file + ": unreadable or empty from the repo root");
      continue;
    }
    const std::regex save_lit(R"re((["'`])/voice/api/voices/save\1)re");
    std::size_t sites_here = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), save_lit);
         it != std::sregex_iterator(); ++it) {
      ++sites_here;
      const std::size_t at = static_cast<std::size_t>(it->position(0)) + it->length(0);
      const std::size_t end = std::min(at + 600, text.size());
      const std::string after = text.substr(at, end - at);
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
      const std::regex name_field(R"re(\bname:\s*)re");
      std::smatch nm;
      if (!std::regex_search(after, nm, name_field)) {
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the save call carries no name: field within reach");
        continue;
      }
      const std::string value =
          after.substr(static_cast<std::size_t>(nm.position(0)) + nm.length(0), 160);
      // Form one: the value is the ending-forming helper itself.
      if (value.rfind("wavVoiceName(", 0) == 0)
        continue;
      // Form two: a string literal carrying the .wav ending.
      bool wav_literal = false;
      if (!value.empty() && (value[0] == '"' || value[0] == '\'')) {
        const std::size_t close = value.find(value[0], 1);
        if (close != std::string::npos) {
          const std::string literal = value.substr(1, close - 1);
          wav_literal = literal.size() >= 4 && literal.compare(literal.size() - 4, 4, ".wav") == 0;
        }
      }
      if (wav_literal)
        continue;
      // Form three: a local this file shows wavVoiceName formed.
      const std::regex lead(R"re(^\s*([A-Za-z_][A-Za-z0-9_]*))re");
      std::smatch lm;
      if (std::regex_search(value, lm, lead)) {
        const std::string local = lm[1].str();
        const std::regex assigned("\\b" + local + "\\s*=\\s*wavVoiceName\\s*\\(");
        if (std::regex_search(text, assigned))
          continue;
      }
      {
        const std::string shown = value.substr(0, std::min<std::size_t>(value.size(), 60));
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the name posted to the save door is neither wavVoiceName(, a .wav string "
                      "literal, nor a local wavVoiceName formed: " +
                      shown);
      }
    }
    if (sites_here == 0)
      continue;
    save_sites += sites_here;
    // The naming law itself: this script must carry wavVoiceName, and its body
    // up to the line-start close must carry the .wav ending it appends.
    const std::regex helper(R"re(function wavVoiceName\([^)]*\)[\s\S]*?\n\})re");
    std::smatch hm;
    if (!std::regex_search(text, hm, helper)) {
      bad.push_back(file + ": carries save-door calls but no wavVoiceName function for them");
      continue;
    }
    if (hm[0].str().find("\".wav\"") == std::string::npos)
      bad.push_back(file + ": wavVoiceName carries no \".wav\" literal for the ending it appends");
  }
  if (save_sites == 0)
    bad.push_back("no web script carries a /voice/api/voices/save call — the law sees nothing");
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 20 (dev-x1-renamewire-1, 2026-12-12) — the rename wire: every
// rename call site in the web scripts posts the body the rename door reads,
// and the new name it hands the door carries the .wav ending. The door reads
// `from` and `to` (src/servers/voicesvc.cpp:1011-1013) and refuses any other
// body with "the rename body names no voices" (:1015-1016); the page's hand
// posted {name, new_name} at the fork (web/voice.js:1507-1510) — keys the door
// does not read — so every rename the page attempted answered that refusal,
// and no pin saw the wire from either end. This case holds the page to the
// door: at every /voice/api/voices/rename literal in a web script it demands
// the from: and to: keys within reach of the call, forbids the new_name: key
// the fork carried, and holds the value of to: to the same three-form wav law
// the save pin above states — the wavVoiceName( call itself, a .wav string
// literal, or a local this file shows wavVoiceName formed — because the rename
// door refuses a new name carrying no .wav (Store::voice_rename, the save
// door's orphan law carried across: resolve_voice_reference, :695-706,
// answers <stem>.wav alone, so a renamable-away ending orphans the voice).
// What this pin witnesses: the key shape the door reads and the new name's
// origin at the call. What it cannot see: a call that builds the body object
// elsewhere and hands it in whole, and a to: local reassigned to a non-wav
// value after wavVoiceName formed it — the same blind spots addendum 19
// names for the save sites.
FLEET_CASE(webhygiene, the_voice_page_renames_under_the_names_the_door_reads) {
  std::vector<std::string> bad;
  std::size_t rename_sites = 0;
  for (const auto& name : web_files(".js")) {
    const std::string file = "web/" + name;
    const std::string text = read_all(file);
    if (text.empty()) {
      bad.push_back(file + ": unreadable or empty from the repo root");
      continue;
    }
    const std::regex rename_lit(R"re((["'`])/voice/api/voices/rename\1)re");
    std::size_t sites_here = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), rename_lit);
         it != std::sregex_iterator(); ++it) {
      ++sites_here;
      const std::size_t at = static_cast<std::size_t>(it->position(0)) + it->length(0);
      const std::size_t end = std::min(at + 600, text.size());
      const std::string after = text.substr(at, end - at);
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
      if (after.find("from:") == std::string::npos)
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the rename call carries no from: field, the current name the door "
                      "reads");
      if (after.find("to:") == std::string::npos)
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the rename call carries no to: field, the new name the door reads");
      if (after.find("new_name:") != std::string::npos)
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the rename call still carries new_name:, the key the door does not "
                      "read");
      const std::regex to_field(R"re(\bto:\s*)re");
      std::smatch tm;
      if (!std::regex_search(after, tm, to_field))
        continue; // the missing-field complaint above already carries this site
      const std::string value =
          after.substr(static_cast<std::size_t>(tm.position(0)) + tm.length(0), 160);
      // Form one: the value is the ending-forming helper itself.
      if (value.rfind("wavVoiceName(", 0) == 0)
        continue;
      // Form two: a string literal carrying the .wav ending.
      bool wav_literal = false;
      if (!value.empty() && (value[0] == '"' || value[0] == '\'')) {
        const std::size_t close = value.find(value[0], 1);
        if (close != std::string::npos) {
          const std::string literal = value.substr(1, close - 1);
          wav_literal = literal.size() >= 4 && literal.compare(literal.size() - 4, 4, ".wav") == 0;
        }
      }
      if (wav_literal)
        continue;
      // Form three: a local this file shows wavVoiceName formed.
      const std::regex lead(R"re(^\s*([A-Za-z_][A-Za-z0-9_]*))re");
      std::smatch lm;
      if (std::regex_search(value, lm, lead)) {
        const std::string local = lm[1].str();
        const std::regex assigned("\\b" + local + "\\s*=\\s*wavVoiceName\\s*\\(");
        if (std::regex_search(text, assigned))
          continue;
      }
      {
        const std::string shown = value.substr(0, std::min<std::size_t>(value.size(), 60));
        bad.push_back(file + ":" + std::to_string(line) +
                      ": the new name posted to the rename door is neither wavVoiceName(, a .wav "
                      "string literal, nor a local wavVoiceName formed: " +
                      shown);
      }
    }
    if (sites_here == 0)
      continue;
    rename_sites += sites_here;
  }
  if (rename_sites == 0)
    bad.push_back("no web script carries a /voice/api/voices/rename call — the law sees nothing");
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}
