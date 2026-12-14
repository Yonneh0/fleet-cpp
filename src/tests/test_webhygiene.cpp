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
//       the server's own number instead of slipping through to a 413. The
//       two-rung law joined the pin (dev-um780-rungpin-1, 2026-12-12): the
//       transport carries a second inbound rung, `kGitMaxBodyBytes` (512 MiB),
//       and the same case reads it from the same file, holds its value, and
//       holds the selection rule — body_rung()'s guard names the `/git/`
//       prefix and is the git rung's only feeder in the function, so a silent
//       change to the number or to the rule fails the case. Proven to bite
//       against scratch copies of the transport held under build/ (gitignored,
//       never committed, never the tracked file): red with the git rung
//       changed and red with the `/git/` guard removed; the read knob
//       FLEET_WEBHYGIENE_HTTP_SERVER exists only for that proof — unset, as
//       on every gate run, the case reads the tracked src/core/http_server.cpp.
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
//       the door reads negative (imagesvc.cpp:1623), so every negative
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
//   Addendum 22 adds the B14 precedence-law source-shape pin (2026-12-12):
//       the fetch shim's carry path is guarded by the caller-names-
//       Authorization test — the Authorization carry stands inside
//       `if (carried && !namesAuthorization(options))`, the predicate does
//       the case-insensitive header-name test, and no X-Api-Key stands in
//       code outside a comment. A substitute for a witness the browser
//       surface cannot give (headers never appear on it): it proves the file
//       says the law, not that the browser runs it; the register row stays P
//       with that limit named. Proven to bite: red against a scratch copy of
//       the shim under build/ with the guard removed and with it inverted —
//       the read knob in the case exists only for that proof; unset, the
//       case reads the tracked web/key-shim.js.
//   Addendum 23 folds the inline style= law tree-wide
//       (dev-um780-stylefold-1, 2026-12-12). The law was DIRTY at the B7e
//       measurement with 9 sites (sessions.html x3, studio.html x6), taken
//       to zero page by page as each page's stylesheet unit landed —
//       sessions.html by addendum 15, studio.html by addendum 16, both
//       measured 2026-12-12 with the same per-file attribute count the B7e
//       census used — and the per-page coverage now gives way to one
//       tree-wide pin: every web/*.html carries zero inline style=
//       attributes, walked through the same web_files helper the
//       neighbouring cases walk, so a sixth page lands in the pin with no
//       edit. Matched case-insensitively — the event-handler law's own
//       rationale, HTML attribute names are case-insensitive. The
//       addendum-16 studio case keeps the stylesheet-link and inline
//       <style>-block checks it carried: only the style= half moves, and
//       the moved half is wider — one page, then the whole tree. Proven to
//       bite against a scratch copy of the web tree under build/
//       (gitignored, never committed, never the tracked tree): red naming
//       each planted file and its line, including the last page
//       alphabetically; the read knob FLEET_WEBHYGIENE_WEB_DIR exists only
//       for that proof — unset, as on every gate run, the case reads the
//       tracked web/.
//   Addendum 24 pins the literal-markup half of the class law
//       (dev-x1-deadclass-1, 2026-12-12). Measured at the fork: 24 class
//       names stood in literal page markup with no rule anywhere in the
//       sheet — 20 in studio.html, 5 in sessions.html, tree in both.
//       Measurement split them: 21 are provably dead — styled by nothing
//       (no class selector, no attribute selector in the sheet, zero inline
//       style blocks in any page, no JS-inserted rule anywhere in web/) and
//       read by nothing (no querySelector, querySelectorAll,
//       getElementsByClassName, classList, matches, or closest reference in
//       web/*.js or in the pages' own inline script bodies) — and were
//       removed from the markup; 3 are read by the pages' own inline scripts
//       and stay, named in the case: ps-tab, which wires studio tab
//       navigation and both state filters through the
//       .ps-tab[data-tab] and .ps-tab[data-state] selectors, and note/small,
//       which the .note.small placeholder cleanup reads. The pin walks every
//       page through web_files like addendum 23 and demands every token of
//       every literal class= attribute be defined in the sheet, minus those
//       three named reads. It covers literal page markup and does not reach
//       script-built class names — measured across web/: about 323
//       script-side class sites, about 30 of which compose their names from
//       runtime data no static pin can see. Proven to bite: red against a
//       scratch copy of the web tree held OUTSIDE the repo with a planted
//       undefined class per file, naming each file and line; green on the
//       tracked tree. The read knob is FLEET_WEBHYGIENE_WEB_DIR, addendum
//       23's; unset, as on every gate run, the case reads the tracked web/.
//   Addendum 25 adds the network panel's no-cycle pin
//       (dev-um780-netpoll-1, 2026-12-12). The measured defect (matrix §C,
//       the row headed "board network panel polls a door that does not
//       exist"): the panel ran its poll hand under the shared UI.poll
//       (web/common.js:1428-1437, re-measured 2026-12-12) — an unconditional
//       while (true) — while UI.api (web/common.js:859-892) returns null on a
//       non-OK answer rather than throwing, so every 404 — a door that does
//       not exist, and will not, by the row's ruling — returned from refresh
//       normally, onError never ran, and the cycle could not end: eleven 404s
//       observed in one browser session. The fix (a350e5a) did not guard the
//       cycle, it removed it: the hand is gone, and the panel renders its one
//       honest state (standNoDoor, web/network.js:1785-1798) once and stands
//       there. This pin holds both halves of that shape: no cycle driver — no
//       ui.poll(, no setInterval(/setTimeout(, no unconditional loop — stands
//       anywhere in the panel's code, and the standing state is defined and
//       called exactly once after its definition. Proven to bite against a
//       scratch copy of the panel held under build/ (gitignored, never
//       committed, never the tracked file): red with the poll hand planted
//       back, and red with the standing call removed; the read knob
//       FLEET_WEBHYGIENE_NETWORK_JS exists only for that proof — unset, as on
//       every gate run, the case reads the tracked web/network.js.
//
// DEFERRED (measured, not pinned — see specs/conformance_matrix.md §F rows):
//   (4) "every class used is defined in the css" — split by addendum 24.
//       The literal-markup half is pinned: every token of every literal
//       class= attribute of shipped page markup is defined in the sheet,
//       minus the three named script-read classes. The script-built half
//       stays deferred and stays unreliable: the static census cannot see
//       names composed at run time (about 30 of the measured ~323
//       script-side class sites), so a green pin over them cannot be
//       asserted honestly yet.
//
// Suite name `webhygiene` is collision-checked both directions against every
// existing suite (no suite contains it, it contains none of theirs), and FILTER=web
// matches only here. Runs from the repo root like citelint, reading web/ over the
// filesystem.
//
// Case count: 18. The header said 14 while the suite carried 15 (measured
// 2026-12-12 by git grep -c '^FLEET_CASE' -- src/tests/test_webhygiene.cpp); the
// sixteenth is the listen-surface absence pin, addendum 21, and the
// seventeenth the B14 precedence-law source-shape pin, addendum 22. The
// two-rung extension of the addendum-9 body-cap case (dev-um780-rungpin-1,
// 2026-12-12) extended that case in place — no case added, no case removed —
// and the count stayed 17, re-measured the same way. The style= fold
// (dev-um780-stylefold-1, 2026-12-12) added the tree-wide pin of addendum
// 23 and removed no case — the studio case lost only its style= check,
// which moved, never the link and block checks it still carries — and the
// count moved to 18, re-measured the same way. The literal-markup class pin
// (dev-x1-deadclass-1, 2026-12-12) added addendum 24 and removed no case,
// and the count moved to 19, re-measured the same way. The network panel's
// no-cycle pin (dev-um780-netpoll-1, 2026-12-12) added addendum 25 and
// removed no case — the panel's poll hand left the tree in a350e5a, before
// this unit, and this case holds the shape that fix landed — and the count
// moved to 20, re-measured the same way.
#include "core/compat/win_posix.hpp"
#include "core/test.hpp"               // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ
#include "tools/sessionweb_policy.hpp" // the tool's served set, read not copied (F1)

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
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

// Every file in the given directory with the given extension, by name. The
// root defaults to the tracked web/ tree — every case reads it — and the
// tree-wide style= pin (addendum 23) alone carries a knob that points the
// root at a scratch copy held under build/ for its mutation proof; the
// knob is unset on every gate run.
std::vector<std::string> web_files(const char* ext, const std::string& root = "web") {
  std::vector<std::string> out;
  std::filesystem::directory_iterator it(root);
  for (const auto& e : it) {
    if (e.is_regular_file() && e.path().extension() == ext)
      out.push_back(e.path().filename().string());
  }
  return out;
}

// The generated-page set, shared by the markup-hygiene walks: the pages that
// are build outputs, not sheet pages. web/weather.html is the weather
// dashboard built by hasWeather/build.js through the release doors — a
// self-contained single file carrying its own sheet inline by design (it runs
// from file:/// with no server), with style= strings inside its own runtime
// templates. The shared-sheet markup laws govern the tree's sheet pages; a
// generated artifact answers to its own source tree (hasWeather/), not to this
// suite's sheet law. Bounded and named: every other page walks as before. The
// event-handler law does NOT take this exemption — the built page carries no
// inline handler attribute, and the law keeps holding it to that.
const std::set<std::string>& generated_pages() {
  static const std::set<std::string> pages = {"weather.html"};
  return pages;
}

// The comment/code split of a JavaScript source, string-aware: `//` line
// comments and `/* */` block comments OUTSIDE string literals are removed and
// everything else stands, newlines preserved so line numbers of what follows
// hold. The shape laws match on the stripped text, so no check here can be
// satisfied by prose — a guard that exists only in a comment fails the law it
// appears to state. Disclosed limits, measured for this tree: web/key-shim.js
// carries no backticks and no block comments (grep, 2026-12-12), so the
// walker's three quote states cover every string form the file can hold; a
// regex literal containing `//` would be misread as a comment — none stands in
// this file.
std::string strip_js_comments(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  char quote = 0;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      out.push_back(c);
      if (c == '\\' && i + 1 < s.size())
        out.push_back(s[++i]);
      else if (c == quote)
        quote = 0;
      continue;
    }
    if (c == '\'' || c == '"' || c == '`') {
      quote = c;
      out.push_back(c);
      continue;
    }
    if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
      while (i < s.size() && s[i] != '\n')
        ++i;
      if (i < s.size())
        out.push_back('\n'); // the newline itself stands, line numbers hold
      continue;
    }
    if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
      std::size_t j = i + 2;
      while (j + 1 < s.size() && !(s[j] == '*' && s[j + 1] == '/'))
        ++j;
      for (std::size_t k = i; k < j + 1 && k < s.size(); ++k)
        if (s[k] == '\n')
          out.push_back('\n');
      i = (j + 1 < s.size()) ? j + 1 : s.size();
      continue;
    }
    out.push_back(c);
  }
  return out;
}

// From the index of a '{', the index of its matching '}', or npos when the
// file never closes it — a malformed shape, which fails whatever check asked.
std::size_t match_brace(const std::string& s, std::size_t open) {
  int depth = 0;
  for (std::size_t i = open; i < s.size(); ++i) {
    if (s[i] == '{')
      ++depth;
    else if (s[i] == '}' && --depth == 0)
      return i;
  }
  return std::string::npos;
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
  // The page's own reach helpers (dev-x1-listen-2): ui.E, ui.selectValue,
  // ui.chosenOption, fillSelect, fillVoiceSelect and keepFileDoor resolve ids for
  // the page, and a literal id handed to any of them is a reference like any
  // other. The blind spot this closes: the listen panel's ids were reached only
  // through these helpers, so the three literal forms above never saw a reach
  // there — an id removed from the markup while a helper still asked for it would
  // have stayed invisible. keepFileDoor carries two ids, the field and the form,
  // so its pattern takes both and every group below is checked. ui.chosenOption
  // takes a node, not an id; its literal form is pinned so a call site that ever
  // hands one counts. The union law and its disclosed residues above are
  // unchanged — this widens what counts as a reference, never narrows a check.
  const std::vector<std::regex> ref_helpers = {
      std::regex(R"re(\bui\.E\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
      std::regex(R"re(\bui\.selectValue\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
      std::regex(R"re(\bui\.chosenOption\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
      std::regex(R"re(\bfillSelect\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
      std::regex(R"re(\bfillVoiceSelect\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
      std::regex(
          R"re(\bkeepFileDoor\s*\(\s*["']([A-Za-z][A-Za-z0-9_-]*)["']\s*,\s*["']([A-Za-z][A-Za-z0-9_-]*)["'])re"),
  };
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
    for (const std::regex& re : ref_helpers) {
      auto begin = std::sregex_iterator(text.begin(), text.end(), re);
      for (auto it = begin; it != std::sregex_iterator(); ++it) {
        for (std::size_t group = 1; group < it->size(); ++group) {
          const std::string id = (*it)[group].str();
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
  //
  // The two-rung law (dev-um780-rungpin-1, 2026-12-12): the transport carries
  // TWO inbound body rungs — the general kMaxBodyBytes above, and the git rung
  // kGitMaxBodyBytes = 512 MiB — and body_rung() picks the rung per request:
  // the git rung only to /git/ targets, the general rung to every other door.
  // The addendum-9 band pinned one rung; nothing in the tree held the git
  // rung's value or the rule that says which door gets which. The case now
  // holds both, read from the same transport file:
  //   (1) the client/general pairing — unchanged above;
  //   (2) the git rung's value: kGitMaxBodyBytes = 512ull * 1024ull * 1024ull,
  //       so a silent change to the number fails here;
  //   (3) the selection rule, structurally, the shape body_rung() actually
  //       carries: its guard names the /git/ prefix and returns the git rung,
  //       the git rung has exactly one feeder inside the function (removing
  //       the guard empties it, a second feeder doubles it), and the general
  //       rung is the fall-through.
  //
  // The read path. Production — the gate, the NUC, every normal run — is the
  // tracked src/core/http_server.cpp, and FLEET_WEBHYGIENE_HTTP_SERVER is
  // unset. The knob redirects ONLY this case's transport read, for the
  // mutation proof against scratch copies held OUTSIDE the tree (build/,
  // gitignored — never a tracked file, never committed); no other case
  // carries it and nothing in the suite writes the file. The knob shape
  // follows the suite's own FLEET_WEBHYGIENE_KEY_SHIM precedent and the
  // env-knob precedents it names (test_sshx.cpp:30 FLEET_SSH_LIVE,
  // test_tts.cpp:212 FLEET_TTS_DIR); the zero-getenv law binds the product's
  // daemons — every knob arrives via argv — not this suite's reads. What this
  // pin cannot see, named rather than hidden: a reshape that keeps the
  // guard's meaning under different names — the guard holds the shipped
  // shape, and a deliberate reshape moves the pin with it.
  const std::string client = read_all("web/common.js");
  const std::regex client_cap(R"re(UI\.bodyBytes\s*=\s*1024\s*\*\s*1024\b)re");
  FLEET_CHECK(std::regex_search(client, client_cap));
  const char* knob = std::getenv("FLEET_WEBHYGIENE_HTTP_SERVER");
  const std::string server_file = (knob && knob[0]) ? knob : "src/core/http_server.cpp";
  const std::string server = read_all(server_file);
  const std::regex server_cap(R"re(kMaxBodyBytes\s*=\s*1024\s*\*\s*1024\s*;)re");
  FLEET_CHECK(std::regex_search(server, server_cap));
  // (2) The git rung's own value, read from the same file: the literal the
  //     git doors' twin must agree with, so a silent change to the number
  //     cannot slide past a pin.
  const std::regex git_cap(
      R"re(kGitMaxBodyBytes\s*=\s*512ull\s*\*\s*1024ull\s*\*\s*1024ull\s*;)re");
  FLEET_CHECK(std::regex_search(server, git_cap));
  // (3) The selection rule. body_rung() is where the transport picks the
  //     rung; the guard's /git/ prefix test feeding the git rung is the
  //     rule's only door.
  std::vector<std::string> bad;
  std::smatch fn;
  const std::regex body_rung_def(R"re(size_t\s+body_rung\s*\()re");
  if (!std::regex_search(server, fn, body_rung_def)) {
    bad.push_back("the transport file carries no body_rung( function — the "
                  "per-request rung selection is gone");
  } else {
    const std::size_t open = static_cast<std::size_t>(fn.position(0)) + fn.length(0);
    const std::size_t brace = server.find('{', open);
    const std::size_t close =
        brace == std::string::npos ? std::string::npos : match_brace(server, brace);
    if (close == std::string::npos) {
      bad.push_back("body_rung carries no readable body");
    } else {
      const std::string body = server.substr(brace, close - brace + 1);
      const std::regex guard(R"re(rfind\(\s*"/git/"\s*,\s*0\s*\)\s*==\s*0)re");
      if (!std::regex_search(body, guard))
        bad.push_back("body_rung carries no guard naming the /git/ prefix "
                      "feeding the git rung — removed, inverted, or "
                      "reconditioned");
      // The git rung has exactly one feeder inside the function: the guard's
      // arm. Zero feeders = the guard is gone; two = a second door claims
      // the git rung, and "only /git/ targets" is false.
      std::size_t feeders = 0;
      for (std::size_t pos = body.find("kGitMaxBodyBytes"); pos != std::string::npos;
           pos = body.find("kGitMaxBodyBytes", pos + 1))
        ++feeders;
      if (feeders != 1)
        bad.push_back("body_rung carries " + std::to_string(feeders) +
                      " kGitMaxBodyBytes references — the git rung must have "
                      "exactly one feeder, the /git/ guard's arm");
      const std::regex general_fallthrough(R"re(return\s+kMaxBodyBytes\s*;)re");
      if (!std::regex_search(body, general_fallthrough))
        bad.push_back("body_rung never returns kMaxBodyBytes — the general "
                      "rung is no longer the fall-through every other door "
                      "keeps");
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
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
  constexpr std::size_t kExceptionCount = 1;
  static const Exception kExceptions[kExceptionCount] = {
      {"web/monitor.js", 1639, "/api/jobs/reorder",
       "actDoor POST; the jobs handler knows the record, cancel and the events refusal "
       "only (imagesvc.cpp:2340-2381), so reorder answers 405 (method_not_allowed :2380)",
       "retires when a reorder action ships or the hand is dropped"},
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
  const auto scan = [&](const std::set<std::string>& reach, bool include_nav) {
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
        // The nav entries common.js renders are relative hrefs: they resolve against
        // the host that served the page, so on the board they are fleet-control's own
        // pages. The forensics page is not among them (it is reached by its own
        // absolute entry / FLEET_NAV_ONLY), so charging these literals to sessionweb
        // would resolve bare names against a host that never serves them.
        if (include_nav && rf == "/common.js")
          for (auto& s : nav_sites(text))
            out.push_back(s);
      }
    }
    return out;
  };
  const std::vector<Site> board_sites = scan(board_reach, true);
  const std::vector<Site> tool_sites = scan(tool_reach, false);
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
        to = "/index.html"; // serve_static maps the root (http_server.cpp:649-650)
      // A generated destination that has not been built: /weather.html is the
      // weather page the release doors build (hasWeather/build.js). Where the
      // doors have run it stands and is evaluated like any served page; where
      // they have not, its absence is an unbuilt page, not a dead link — the
      // nav names the product's page, and the product builds it. Present: the
      // normal path below. Absent: skipped here, named, not ledged.
      if (served.count(to) == 0) {
        std::string bare = to;
        if (!bare.empty() && bare[0] == '/')
          bare = bare.substr(1);
        if (generated_pages().count(bare) != 0)
          continue;
      }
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
  // (621 -> 197): the inline style block it used to sit behind is gone; the
  // 2026-12-14 measurement found the tags again at 227/228, seventeen lines
  // below the recorded 210/211 - the page grew above the tags, and the ledger
  // follows the measurement, not the other way round.
  // The favicon cite's line moves with the global hidden rule of
  // dev-x1-hidden-1 (172 -> 181): that rule landed at the head of the
  // sheet and shifted the watermark down nine lines. And again with the
  // .mono rule of 2026-12-14 (181 -> 188): that rule landed above it and
  // shifted the watermark down seven more. And again at 79e88bb
  // (188 -> 195): the auth row's grid comment landed above the brand mark
  // and moved it seven more - the measurement of 2026-12-14 found it
  // there, and the ledger followed. The ledger follows the
  // measurement, every time.
  constexpr std::size_t kPageLinkExceptionCount = 5;
  static const PageLinkException kPageLinkExceptions[kPageLinkExceptionCount] = {
      {"served-page", "web/sessions.html", 0, "", "fleet-control",
       "the board host serves sessions.html but registers none of its five /api/sessions "
       "doors (they live on memoryd, memoryd.cpp:636-645, and on the tool). Disposition, "
       "verbatim: the page is no longer linked from any page on that host, it is reachable "
       "only by direct address, and whether the board should refuse it outright is the "
       "operator's decision, not ours",
       "retires when the operator's decision lands: the board refuses the page it cannot "
       "serve, or the board carries the five doors (matrix §D)"},
      {"link", "web/sessions.html", 227, "/auth.js", "fleet-control",
       "the board serves the gated page but registers none of its five /api/sessions "
       "doors — the same mismatch the served-page entry above records, at link "
       "granularity. The link's target is answerable on the tool host, whose allowlist "
       "now carries /auth.js; on the board the page's own door references fail the "
       "per-host check by construction",
       "retires with the served-page entry: the board refuses the page it cannot serve, "
       "or the board carries the five doors (operator's decision, matrix §D)"},
      {"link", "web/sessions.html", 32, "/style.css", "fleet-control",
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
      {"link", "web/sessions.html", 228, "/common.js", "fleet-control",
       "the board serves the gated page but registers none of its five /api/sessions "
       "doors — the same mismatch the served-page entry records, at the granularity "
       "of the page's own script tag. The target answers on the tool host, whose "
       "allowlist carries /common.js; on the board the page's door references fail "
       "the per-host check by construction",
       "retires with the served-page entry: the board refuses the page it cannot "
       "serve, or the board carries the five doors (operator's decision, matrix §D)"},
      {"link", "web/style.css", 195, "/favicon.ico", "sessionweb",
       "style.css enters the tool's reachable set only through the "
       "sessions page's stylesheet link; the sheet's own brand watermark "
       "(style.css:195, url(/favicon.ico)) is then a reference the tool "
       "host cannot answer — /favicon.ico is not on its four-entry "
       "allowlist (sessionweb_policy.hpp:53). The board answers it: the "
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
  // web/imagegen.html:551, web/voice.html:386, web/sessions.html:811). The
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
// no inline <style> block, and carried no inline style= attribute. The
// style= test was this page's own addition: the design law's conformance
// measure is zero inline styles, and the six sites are part of the same
// defect. The style= half has since moved tree-wide — addendum 23 walks
// every web/*.html for it — and this case keeps the stylesheet-link and
// inline-<style>-block checks it still carries; the matrix F inline-style
// row moved with the fold.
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
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// The settle affordance (plan: "Add the pull settle affordance to studio.html"):
// the merge door answers a conflict as a payload, not a refusal, and the page's
// job is to offer the settle the door's own hint names. The markers are the
// affordance itself — a conflict branch on the merge answer, a settle box that
// posts to the resolve door under the path the conflict named, a take-theirs arm
// and a delete-path arm — so the page can settle without the operator hand-
// packing JSON.
FLEET_CASE(webhygiene, the_studio_page_offers_a_settle_on_a_conflicted_merge) {
  const std::string text = read_all("web/studio.html");
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back("web/studio.html: unreadable or empty from the repo root");
  } else {
    if (text.find("b.conflict === true") == std::string::npos)
      bad.push_back("web/studio.html: the merge answer's conflict never branches to a settle");
    if (text.find("/api/project/pulls/resolve") == std::string::npos)
      bad.push_back("web/studio.html: no settle posts to the resolve door");
    if (text.find("take theirs") == std::string::npos)
      bad.push_back("web/studio.html: no take-theirs arm on the settle box");
    if (text.find("delete: true") == std::string::npos &&
        text.find("delete:true") == std::string::npos)
      bad.push_back("web/studio.html: no delete-path arm on the settle box");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 23 (dev-um780-stylefold-1, 2026-12-12) — the tree-wide inline
// style= pin, folded from the per-page coverage. The law: no web page
// carries an inline style= attribute. It was dirty at the B7e measurement
// with 9 sites (sessions.html x3, studio.html x6), taken to zero page by
// page as each page's stylesheet unit landed (addendum 15 for sessions,
// addendum 16 for studio, both 2026-12-12), and the addendum-16 case
// carried the attribute law for one page. One page is not the law: a sixth
// page would have landed outside the pin with no red. This case walks the
// same file set the neighbouring cases walk — web_files(".html"), so the
// set is enumerated in process and grows with the tree, never hard-coded —
// and demands zero style= attributes across all of it.
//
// Shape: the addendum-16 regex, widened two ways, never narrowed. It is
// matched case-INSENSITIVELY — the event-handler law's own rationale, HTML
// attribute names are case-insensitive — where the per-page pin matched
// case-sensitively. The scan covers the whole file text, scripts included,
// exactly where the per-page pin scanned: a JS property write of the
// node.style.x = … shape carries a dot between style and the assignment
// and does not match, and the tree measured zero matches of either case
// across all five pages at the fold (2026-12-12, the same per-file
// attribute count the B7e census used). What the pin cannot see, named
// rather than hidden: a style carried through a DOM property write
// (el.style.color = …) is not an attribute and stays outside the law —
// the law is the markup form the CSP story names.
//
// The read path. Production — the gate, the NUC, every normal run — is the
// tracked web/ tree, and FLEET_WEBHYGIENE_WEB_DIR is unset. The knob
// redirects ONLY this case's walk, for the mutation proof against a
// scratch copy of the web tree held OUTSIDE the tree (build/, gitignored
// — never a tracked file, never committed): with an attribute planted in
// two pages, including the last page alphabetically, the case is red
// naming each file and its line. No other case carries the knob and
// nothing in the suite writes the tree. The knob shape follows the
// suite's own FLEET_WEBHYGIENE_KEY_SHIM and FLEET_WEBHYGIENE_HTTP_SERVER
// precedent.
FLEET_CASE(webhygiene, every_page_carries_no_inline_style_attribute) {
  const char* knob = std::getenv("FLEET_WEBHYGIENE_WEB_DIR");
  const std::string root = (knob && knob[0]) ? knob : "web";
  std::vector<std::string> names = web_files(".html", root);
  std::sort(names.begin(), names.end()); // deterministic order; the walk
                                         // covers every page, the last
                                         // alphabetically included
  std::vector<std::string> bad;
  if (names.empty())
    bad.push_back(root + ": carries no .html page — the law sees nothing");
  const std::regex style_attr(R"re(\bstyle\s*=\s*["'])re", std::regex::icase);
  for (const std::string& name : names) {
    if (generated_pages().count(name) != 0)
      continue; // a generated artifact: its style= strings live inside its own
                // runtime templates, and the law governs the sheet pages
    const std::string file = root + "/" + name;
    const std::string text = read_all(file);
    if (text.empty()) {
      bad.push_back(file + ": unreadable or empty from the walk root");
      continue;
    }
    for (auto it = std::sregex_iterator(text.begin(), text.end(), style_attr);
         it != std::sregex_iterator(); ++it) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + it->position(0), '\n')) +
          1;
      bad.push_back(file + ":" + std::to_string(line) + " carries an inline style= attribute");
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 24 (dev-x1-deadclass-1, 2026-12-12) — the literal-markup class
// law. Measured at the fork: 24 class names stood in literal page markup
// with no rule anywhere in the sheet — 20 in studio.html, 5 in sessions.html,
// tree in both. Measurement split them. 21 are provably dead and were removed
// from the markup in the same unit: styled by nothing — no class selector and
// no attribute selector in web/style.css, zero inline style blocks in any
// page, and no JS-inserted rule anywhere in web/ (no insertRule, cssText,
// CSSStyleSheet, or style write in any web/*.js) — and read by nothing: no
// querySelector, querySelectorAll, getElementsByClassName, classList,
// matches, or closest reference to them stands in any web/*.js or in the
// pages' own inline script bodies, the whole-tree search the dead-class
// claim requires and the one a markup-only grep misses. 3 are read by the
// pages' own inline scripts and stay, named in the exception set below:
// ps-tab, which document.querySelectorAll wires to studio tab navigation and
// both state filters (#pstabs .ps-tab[data-tab] at web/studio.html:2059 and
// :2116, #pullstate .ps-tab[data-state] at :3151 and :3158, #issstate
// .ps-tab[data-state] at :4025 and :4032 — removing the class dead-ends the
// tabs), and note/small, which the querySelectorAll(".note.small")
// placeholder cleanup reads at web/studio.html:982 and :1134.
//
// SCOPE, said plainly where the law is stated: this case covers literal page
// markup and does not reach script-built class names. Measured across web/:
// about 323 script-side class sites stand, and about 30 of them compose their
// names from runtime data — API fields, function returns, element-factory
// parameters — so no static pin can see them. el("div", "note small", …) and
// innerHTML strings are constructed at run time and stay outside this law. A
// passing case that read as if it certified the whole law would be the
// false-in-tree claim R-26 and R-27 exist to prevent, so the limit is named
// here instead of hidden.
//
// Shape: the addendum-23 habits, whole. It walks the same file set the
// neighbouring cases walk — web_files(".html"), enumerated in process, sorted,
// never hard-coded — and fails on an empty file set rather than passing
// vacuously. The defined set is read from the sheet at the walk root (the
// knob's copy when the knob is set): comments stripped, quoted selector
// strings removed so [href="index.html"] does not mint a class, and .token
// harvested from every selector. A class attribute in any quoting form HTML
// allows is tokenized on whitespace; every token outside the defined set and
// outside the three named reads fails the case as <file>:<line>. Proven to
// bite per the addendum-23 proof: red against a scratch copy of the web tree
// held OUTSIDE the repo with a planted undefined class per page, naming each
// file and line; green on the tracked tree. The read knob is
// FLEET_WEBHYGIENE_WEB_DIR, the same knob addendum 23 established; unset, as
// on every gate run, the case reads the tracked web/.
FLEET_CASE(webhygiene, every_literal_markup_class_is_defined_in_the_shared_sheet) {
  const char* knob = std::getenv("FLEET_WEBHYGIENE_WEB_DIR");
  const std::string root = (knob && knob[0]) ? knob : "web";
  std::vector<std::string> names = web_files(".html", root);
  std::sort(names.begin(), names.end()); // deterministic order; the walk
                                         // covers every page, the last
                                         // alphabetically included
  std::vector<std::string> bad;
  if (names.empty())
    bad.push_back(root + ": carries no .html page — the law sees nothing");

  // The named exception set: the three literal-markup classes the pages' own
  // inline scripts read, measured 2026-12-12 and cited in the comment above.
  // A measured residue, not a licence: any new undefined class reds this case.
  static const std::set<std::string> read_by_page_scripts = {"note", "ps-tab", "small"};

  // The defined set: every class the sheet styles, read from the walk root.
  std::set<std::string> defined;
  const std::string css = read_all(root + "/style.css");
  if (css.empty()) {
    bad.push_back(root + "/style.css: unreadable or empty from the walk root");
  } else {
    std::string stripped;
    stripped.reserve(css.size());
    for (std::size_t i = 0; i < css.size();) {
      if (css.compare(i, 2, "/*") == 0) {
        const std::size_t end = css.find("*/", i + 2);
        if (end == std::string::npos)
          break;
        i = end + 2;
      } else {
        stripped.push_back(css[i++]);
      }
    }
    const std::regex selector(R"re(([^{}]+)\{)re");
    const std::regex quoted(R"re("[^"]*"|'[^']*')re");
    const std::regex token(R"re(\.([A-Za-z_][A-Za-z0-9_-]*))re");
    for (auto s = std::sregex_iterator(stripped.begin(), stripped.end(), selector);
         s != std::sregex_iterator(); ++s) {
      const std::string sel = std::regex_replace(s->str(), quoted, std::string());
      for (auto t = std::sregex_iterator(sel.begin(), sel.end(), token);
           t != std::sregex_iterator(); ++t)
        defined.insert(t->str(1));
    }
  }

  // Script bodies and comments leave the page text, every newline they
  // carried staying a newline, so a failure names the file's own line.
  // Script-built class names are out of scope by design — the comment above
  // says so where the law is stated.
  // Blanked by scanning, not by pattern. libstdc++'s regex executor recurses once per step of a
  // lazy repetition, so `<script...>[\s\S]*?</script>` over a page the size of studio.html grows
  // the stack until the process dies: this case has been taking the whole gate down with SIGSEGV
  // — gdb shows ~150,000 `_M_dfs` frames — instead of reporting anything, and no totals line ever
  // came out of a filtered run of it. A scan produces exactly what the regex produced: every byte
  // between the open and the close becomes a space, every newline inside stays a newline, so a
  // failure still names the file's own line.
  const auto lower_copy = [](const std::string& s) {
    std::string o = s;
    for (char& c : o)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
  };
  const auto blank_scripts = [](const std::string& low, std::string out) {
    std::size_t at = 0;
    while ((at = low.find("<script", at)) != std::string::npos) {
      const std::size_t body = at + 7;
      if (body < low.size() &&
          (std::isalnum(static_cast<unsigned char>(low[body])) || low[body] == '_')) {
        at = body; // <scripting> is not <script>
        continue;
      }
      const std::size_t gt = low.find('>', body);
      const std::size_t close = low.find("</script", body);
      if (gt == std::string::npos || close == std::string::npos || close < gt)
        break;
      const std::size_t close_gt = low.find('>', close);
      const std::size_t stop = (close_gt == std::string::npos) ? out.size() : close_gt + 1;
      for (std::size_t k = at; k < stop; ++k)
        if (out[k] != '\n')
          out[k] = ' ';
      at = stop;
    }
    return out;
  };
  const auto blank_comments = [](const std::string& low, std::string out) {
    std::size_t at = 0;
    while ((at = low.find("<!--", at)) != std::string::npos) {
      const std::size_t close = low.find("-->", at + 4);
      if (close == std::string::npos)
        break;
      const std::size_t stop = close + 3;
      for (std::size_t k = at; k < stop; ++k)
        if (out[k] != '\n')
          out[k] = ' ';
      at = stop;
    }
    return out;
  };
  const std::regex attr_d(R"re(class\s*=\s*"([^"]*)")re", std::regex::icase);
  const std::regex attr_s(R"re(class\s*=\s*'([^']*)')re", std::regex::icase);
  const std::regex attr_u(R"re(class\s*=\s*([^\s"'>]+))re", std::regex::icase);

  for (const std::string& name : names) {
    if (generated_pages().count(name) != 0)
      continue; // a generated artifact: its markup answers to its own source
                // tree, not to the sheet law (generated_pages, above)
    const std::string file = root + "/" + name;
    std::string text = read_all(file);
    if (text.empty()) {
      bad.push_back(file + ": unreadable or empty from the walk root");
      continue;
    }
    // Separate bindings, not one expression: argument evaluation order is unspecified, and
    // lower_copy(text) must see the text before std::move hands it to the scanner.
    const std::string low_markup = lower_copy(text);
    text = blank_scripts(low_markup, std::move(text));
    const std::string low_blanked = lower_copy(text);
    text = blank_comments(low_blanked, std::move(text));

    struct Hit {
      std::size_t pos;
      std::string value;
    };
    std::vector<Hit> hits;
    const std::regex* const attrs[] = {&attr_d, &attr_s, &attr_u};
    for (const std::regex* re : attrs) {
      for (auto it = std::sregex_iterator(text.begin(), text.end(), *re);
           it != std::sregex_iterator(); ++it) {
        const std::size_t pos = static_cast<std::size_t>(it->position(0));
        // A word, underscore, or hyphen before the match means data-class=
        // and friends, not the class attribute.
        if (pos > 0) {
          const char c = text[pos - 1];
          if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')
            continue;
        }
        hits.push_back(Hit{pos, it->str(1)});
      }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.pos < b.pos; });
    for (const Hit& h : hits) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + h.pos, '\n')) + 1;
      std::size_t at = 0;
      while (at < h.value.size()) {
        const std::size_t first = h.value.find_first_not_of(" \t\r\n\f", at);
        if (first == std::string::npos)
          break;
        const std::size_t last = h.value.find_first_of(" \t\r\n\f", first);
        const std::string token =
            h.value.substr(first, last == std::string::npos ? std::string::npos : last - first);
        at = last == std::string::npos ? h.value.size() : last + 1;
        if (defined.count(token) != 0 || read_by_page_scripts.count(token) != 0)
          continue;
        bad.push_back(file + ":" + std::to_string(line) + " uses class " + token +
                      " in literal markup and the sheet defines no rule for it");
      }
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
// reads. The door reads `negative` (src/servers/imagesvc.cpp:1623) —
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
// before posting — safeVoiceName (web/voice.js:1587-1594) cuts everything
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
// posted {name, new_name} at its rename hand — keys the door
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

FLEET_CASE(webhygiene,
           the_voice_page_carries_no_listen_surface_and_no_script_posts_to_the_listen_door) {
  const std::string door_literal = "/voice/api/listen";
  std::vector<std::string> bad;
  // (1) the voice page's markup declares no listen- id.
  const std::string page = read_all("web/voice.html");
  if (page.empty()) {
    bad.push_back("web/voice.html: unreadable or empty from the repo root");
  } else {
    const std::regex id_re(R"re((?:^|[^A-Za-z0-9])id\s*=\s*["'](listen-[A-Za-z0-9_-]*)["'])re");
    for (auto it = std::sregex_iterator(page.begin(), page.end(), id_re);
         it != std::sregex_iterator(); ++it) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(
              page.begin(), page.begin() + static_cast<std::size_t>(it->position(0)), '\n')) +
          1;
      bad.push_back("web/voice.html:" + std::to_string(line) + " declares id=\"" + (*it)[1].str() +
                    "\" — the listen surface is removed and the page declares no listen- id");
    }
  }
  // (2) no web script carries the door literal, external scripts and inline
  // bodies alike.
  for (const std::string& name : web_files(".js")) {
    const std::string text = read_all("web/" + name);
    std::size_t at = text.find(door_literal);
    while (at != std::string::npos) {
      const std::size_t line =
          static_cast<std::size_t>(std::count(text.begin(), text.begin() + at, '\n')) + 1;
      bad.push_back("web/" + name + ":" + std::to_string(line) + " carries " + door_literal +
                    " — no web script posts to the listen door");
      at = text.find(door_literal, at + door_literal.size());
    }
  }
  for (const std::string& name : web_files(".html")) {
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
      const std::string block = text.substr(body, end - body);
      std::size_t at = block.find(door_literal);
      while (at != std::string::npos) {
        const std::size_t line =
            static_cast<std::size_t>(std::count(text.begin(), text.begin() + body + at, '\n')) + 1;
        bad.push_back("web/" + name + " (inline script):" + std::to_string(line) + " carries " +
                      door_literal + " — no web script posts to the listen door");
        at = block.find(door_literal, at + door_literal.size());
      }
      pos = end + 8; // strlen("</script")
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 22 (2026-12-12) — the B14 precedence-law source-shape pin.
//
// The law the register row "web auth: typed credential locked out by the fetch
// shim (B14)" records, as the file itself states it: a credential the caller
// brings rides unaltered — when the caller's own options name an Authorization
// header, this shim neither overwrites it nor injects a stored credential
// beside it (web/key-shim.js:133-145, the law's own words in the file). The
// measured shape: the law's comment block at web/key-shim.js:133-145, the
// predicate `namesAuthorization` defined at web/key-shim.js:152 with its
// case-insensitive header-name test at web/key-shim.js:158, the carry guard
// `if (carried && !namesAuthorization(options))` at web/key-shim.js:167, and
// the carry's own write `headers["Authorization"] = "Bearer " + carried` at
// web/key-shim.js:172 — the one credential write in the file, inside that
// guard.
//
// Why this is a source-shape pin, and what it cannot claim: the law's second
// half — that no X-Api-Key rides alongside a caller-borne Authorization —
// cannot be witnessed from the browser (that surface reports request lines and
// statuses only, never headers, and a header the machine ignores changes no
// observable answer), there is no JavaScript runner in this tree, and pinning
// the decision function in C++ would be fiction. This case substitutes what
// exists: the file says the law. It proves the guard stands in code, the carry
// sits inside it, the predicate does the case-insensitive test, and no X-Api-Key
// stands in code at all (the file's three X-Api-Key occurrences measured are
// comment prose at web/key-shim.js:135, web/key-shim.js:140, web/key-shim.js:142).
// It does NOT prove the browser runs the law — that runtime gap stays named in
// the register row, which stays P.
//
// The pin is proven to bite, not merely to pass: a source-shape law lands green
// on the shipped tree, so the failure side was witnessed against scratch copies
// of the shim held OUTSIDE the tree (build/, gitignored — never a tracked
// file, never committed, never web/): with the guard removed and with the
// guard inverted, this case turns red against the copy while the tracked file
// stands untouched. The knob below exists only for that proof; unset — as on
// every gate run — the case reads the tracked web/key-shim.js.
//
// What this pin cannot see, named rather than hidden: a reshape that keeps the
// guard's meaning under different names — the guard holds the shipped shape,
// and a deliberate reshape moves the pin with it — and the comment stripper's
// disclosed limits at its definition above.
FLEET_CASE(webhygiene, the_key_shim_carry_is_guarded_by_the_caller_names_authorization_test) {
  // The read path. Production — the gate, the NUC, every normal run — is the
  // tracked web/key-shim.js, and FLEET_WEBHYGIENE_KEY_SHIM is unset. The knob
  // redirects ONLY this case's read, for the mutation proof named above; no
  // other case carries it and nothing in the suite writes the file. The
  // env-knob shape follows the suite's own precedent (test_sshx.cpp:30
  // FLEET_SSH_LIVE, test_tts.cpp:212 FLEET_TTS_DIR); the zero-getenv law
  // binds the product's daemons — every knob arrives via argv — not this
  // suite's reads.
  const char* knob = std::getenv("FLEET_WEBHYGIENE_KEY_SHIM");
  const std::string file = (knob && knob[0]) ? knob : "web/key-shim.js";
  const std::string text = read_all(file);
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back(file + ": unreadable or empty");
  } else {
    const std::string code = strip_js_comments(text);

    // (1) The predicate: defined, and its body does the case-insensitive
    // authorization test — lowercases the header name, compares to
    // "authorization", returns true on the match. A gutted predicate would
    // leave the guard standing over nothing: with it never true the carry
    // runs for every caller, which is the lockout the law exists to prevent.
    const std::regex pred_def(R"re(function\s+namesAuthorization\s*\()re");
    std::smatch pm;
    if (!std::regex_search(code, pm, pred_def)) {
      bad.push_back("code carries no function namesAuthorization( — the law's predicate is gone");
    } else {
      const std::size_t open =
          code.find('{', static_cast<std::size_t>(pm.position(0)) + pm.length(0));
      const std::size_t close =
          open == std::string::npos ? std::string::npos : match_brace(code, open);
      if (close == std::string::npos) {
        bad.push_back("namesAuthorization carries no readable body");
      } else {
        const std::string body = code.substr(open, close - open + 1);
        if (body.find(".toLowerCase()") == std::string::npos)
          bad.push_back("namesAuthorization's body never lowercases a header name — the "
                        "case-insensitive test is gone");
        if (body.find("\"authorization\"") == std::string::npos &&
            body.find("'authorization'") == std::string::npos)
          bad.push_back("namesAuthorization's body never names the authorization header");
        if (body.find("return true") == std::string::npos)
          bad.push_back("namesAuthorization's body never returns true on the match");
      }
    }

    // (2) The guard: the carry path runs on `carried && !namesAuthorization(options)`
    // — the negation is the law; without it the carry answers the caller's own
    // credential. Removed, inverted, or reconditioned, the law is gone.
    const std::regex guard(
        R"re(if\s*\(\s*carried\s*&&\s*!\s*namesAuthorization\s*\(\s*options\s*\)\s*\)\s*\{)re");
    std::smatch gm;
    const bool guard_found = std::regex_search(code, gm, guard);
    if (!guard_found) {
      std::string why = "code carries no carry guard of the shape "
                        "if (carried && !namesAuthorization(options)) { — removed, inverted, "
                        "or reconditioned";
      std::smatch raw;
      if (std::regex_search(text, raw, guard))
        why += " (the shape exists only inside a comment — prose does not guard a code path)";
      bad.push_back(why);
    }

    // (3) The carry sits inside the guard: every headers["Authorization"] write
    // in code is one the guard gates, and the guarded path does carry. A write
    // outside the gate is the lockout wearing a different name; an empty guard
    // is a law with nothing behind it.
    if (guard_found) {
      const std::size_t open = static_cast<std::size_t>(gm.position(0)) + gm.length(0) - 1;
      const std::size_t close = match_brace(code, open);
      if (close == std::string::npos) {
        bad.push_back("the carry guard's block never closes");
      } else {
        const std::regex carry(R"re(headers\s*\[\s*["']Authorization["']\s*\]\s*=)re");
        bool any_inside = false;
        for (auto it = std::sregex_iterator(code.begin(), code.end(), carry);
             it != std::sregex_iterator(); ++it) {
          const std::size_t pos = static_cast<std::size_t>(it->position(0));
          if (pos > open && pos < close) {
            any_inside = true;
          } else {
            bad.push_back("a headers[\"Authorization\"] write sits outside the carry guard — "
                          "the carry must run only when the caller names no credential");
          }
        }
        if (!any_inside)
          bad.push_back("no headers[\"Authorization\"] carry stands inside the guard block — "
                        "the guarded path injects nothing");
      }
    }

    // (4) No X-Api-Key in code: the law's second half — no X-Api-Key rides
    // alongside a caller-borne Authorization — holds in source only if no code
    // path injects the header anywhere. The three shipped occurrences are
    // comment prose; any occurrence in stripped code fails.
    const std::regex xkey(R"re(x-api-key)re", std::regex::icase);
    std::smatch xm;
    if (std::regex_search(code, xm, xkey))
      bad.push_back("code injects or names X-Api-Key outside a comment — the law's second "
                    "half: no X-Api-Key rides alongside a caller-borne Authorization");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

// Addendum 25 (dev-um780-netpoll-1, 2026-12-12) — the network panel's
// no-cycle law. The measured defect (matrix §C, the row headed "board network
// panel polls a door that does not exist"): the panel ran its poll hand under
// the shared UI.poll (web/common.js:1428-1437, re-measured 2026-12-12) — an
// unconditional while (true) — while UI.api (web/common.js:859-892) returns
// null on a non-OK answer rather than throwing, so every 404 — a door that
// does not exist, and will not, by the row's ruling — returned from refresh
// normally, onError never ran, and the cycle could not end: eleven 404s
// observed in one browser session. The fix (a350e5a) did not guard the cycle,
// it removed it: the hand is gone, and the panel renders its one honest state
// (standNoDoor, web/network.js:1785-1798) once and stands there. This pin
// holds both halves of that shape: (1) no cycle driver — no ui.poll(, no
// setInterval(/setTimeout(, no unconditional loop — stands anywhere in the
// panel's code; a 404 is a permanent answer, not a transient fault to retry,
// and a door that will never exist must not be hammered on a timer; and (2)
// the code that stops the cycle sits where it must sit: the standing state is
// defined and called exactly once, after its definition — the cycle cannot
// run because no loop is wired and the panel's one state is drawn. What the
// pin does not witness: the rendered wording — the row records that half as
// unpinned by design, with the browser witness on the throwaway pair still
// owed — nor a request whose path is composed at run time; the door-doctrine
// pin (addendum 10) reds a re-appeared /api/network literal, dead and off the
// ledger, while this case reds the cycle itself, including against a door
// that does resolve. The shape carries two restrictions of its own: a rename
// moves the pin with the name, and a standNoDoor( spelled inside a string
// literal reads as a call. Proven to bite against a scratch copy of the panel
// held under build/ (gitignored, never committed, never the tracked file):
// red with the poll hand planted back, and red with the standing call removed.
FLEET_CASE(webhygiene, the_network_panel_wires_no_cycle_driver_and_stands_its_absence_once) {
  // The read path. Production — the gate, the NUC, every normal run — is the
  // tracked web/network.js, and FLEET_WEBHYGIENE_NETWORK_JS is unset. The
  // knob redirects ONLY this case's read, for the mutation proof named above;
  // the env-knob shape follows the suite's own precedent (addendum 22's
  // FLEET_WEBHYGIENE_KEY_SHIM, addendum 23's FLEET_WEBHYGIENE_WEB_DIR).
  const char* knob = std::getenv("FLEET_WEBHYGIENE_NETWORK_JS");
  const std::string file = (knob && knob[0]) ? knob : "web/network.js";
  const std::string text = read_all(file);
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back(file + ": unreadable or empty");
  } else {
    const std::string code = strip_js_comments(text);
    // Line numbers hold in the stripped code: strip_js_comments keeps every
    // newline, so a position in the code names its own line in the file.
    const auto line_of = [&code](std::size_t pos) {
      return static_cast<std::size_t>(std::count(code.begin(), code.begin() + pos, '\n')) + 1;
    };

    // (1) No cycle driver in the panel's code. ui.poll is the shared hand the
    // storm ran under; setInterval/setTimeout are the timers that would re-wake
    // a cycle without a hand; an unconditional loop is the cycle wearing no
    // hand's name. Every form a retry-on-timer hand takes, and none may stand:
    // a permanent answer is not a transient fault, and a door that will never
    // exist must not be hammered.
    const std::vector<std::pair<std::regex, std::pair<const char*, const char*>>> drivers = {
        {std::regex(R"re(ui\.poll\s*\()re"),
         {"the shared poll hand ui.poll(", "the storm's mechanism: a permanent "
                                           "answer retried on a timer"}},
        {std::regex(R"re(set(?:Interval|Timeout)\s*\()re"),
         {"a self-waking timer", "a cycle the panel does not run"}},
        {std::regex(R"re(while\s*\(\s*(?:true|1)\s*\)|for\s*\(\s*;\s*;\s*\))re"),
         {"an unconditional loop", "a cycle that cannot end"}},
    };
    for (const auto& [rx, why] : drivers) {
      for (auto it = std::sregex_iterator(code.begin(), code.end(), rx);
           it != std::sregex_iterator(); ++it) {
        bad.push_back(file + ":" + std::to_string(line_of(it->position(0))) + " wires " +
                      why.first + " — " + why.second);
      }
    }

    // (2) The state that stands: defined, and called exactly once after its
    // definition. The fix removed the cycle rather than guarding it, so the
    // shape that stops it is this single draw — a panel that re-wires a hand
    // without it, or draws the state before the definition it stands on, is
    // not the shape this pin holds.
    const std::regex def(R"re(\bfunction\s+standNoDoor\s*\()re");
    std::smatch dm;
    if (!std::regex_search(code, dm, def)) {
      bad.push_back(file + ": code carries no function standNoDoor( — the state that "
                           "stands is gone");
    } else {
      const std::size_t def_at = static_cast<std::size_t>(dm.position(0));
      const std::size_t def_end = def_at + dm.length(0);
      const std::regex call(R"re(\bstandNoDoor\s*\()re");
      std::size_t calls = 0;
      std::size_t call_pos = std::string::npos;
      for (auto it = std::sregex_iterator(code.begin(), code.end(), call);
           it != std::sregex_iterator(); ++it) {
        const std::size_t pos = static_cast<std::size_t>(it->position(0));
        if (pos >= def_at && pos < def_end)
          continue; // the definition's own name is not a call
        ++calls;
        call_pos = pos;
      }
      if (calls == 0) {
        bad.push_back(file + ": standNoDoor is defined and never called — the panel "
                             "renders nothing");
      } else if (calls > 1) {
        bad.push_back(file + ": standNoDoor( is called more than once — the panel "
                             "renders its absence once and stands there");
      } else if (call_pos < def_at) {
        bad.push_back(file + ":" + std::to_string(line_of(call_pos)) +
                      ": the standNoDoor( call sits before its definition — the state "
                      "that stands is not drawn after it");
      }
    }
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}

FLEET_CASE(webhygiene, the_studio_editor_pins_its_component_ids) {
  // The studio-editor unit's test-first: the editor stands under its own
  // name. ps-editor hosts the view, ps-editor-gutter wears the pending band
  // against the base text, ps-editor-status speaks the condition; the page
  // reaches the component by one path and the vendored CodeMirror build
  // stays a single file with no relative module specifier, so the pin reads
  // the tree, not a build. Measured against the tree as it stands after the
  // component landed: web/ps-editor.js carries the three ids, studio.html
  // imports ./ps-editor.js, and the vendored bundle is 381,666 bytes of
  // self-contained ESM.
  const std::string comp = read_all("web/ps-editor.js");
  const std::regex idExact(R"(\"ps-editor\")");
  FLEET_CHECK(std::regex_search(comp, idExact));
  FLEET_CHECK(comp.find("ps-editor-gutter") != std::string::npos);
  FLEET_CHECK(comp.find("ps-editor-status") != std::string::npos);
  FLEET_CHECK(comp.find("2 * 1024 * 1024") != std::string::npos);

  const std::string studio = read_all("web/studio.html");
  FLEET_CHECK(studio.find("./ps-editor.js") != std::string::npos);

  const std::string cm = read_all("web/vendor/codemirror-6.0.2.esm.js");
  FLEET_CHECK(cm.size() > 300000u);
  FLEET_CHECK(cm.find("from\"./") == std::string::npos);
  FLEET_CHECK(cm.find("import\"./") == std::string::npos);
}

// The parallel studio's state namespacing (the parallel-studio unit): the page's
// mutable state is per-project, never global. The pins read the page as text —
// the per-slug containers, the shared oid-keyed blob store, the exact-key
// invalidation, the branch riding the URL. Red before the unit: the keys are
// global (ols-project-cache-v1, ols-studio-revs-v1, ols-project-tab) and the
// invalidation is a substring match.
FLEET_CASE(webhygiene, the_studio_page_namespaces_its_state_per_project) {
  const std::string text = read_all("web/studio.html");
  std::vector<std::string> bad;
  if (text.empty()) {
    bad.push_back("web/studio.html: unreadable or empty from the repo root");
  } else {
    // Per-slug containers: the cache, the rev stamp, the tab and the branch
    // memory each ride the project's slug, never one global key.
    if (text.find("ols-project-cache-v1:") == std::string::npos)
      bad.push_back("web/studio.html: no per-slug cache container (ols-project-cache-v1:<slug>)");
    if (text.find("ols-studio-revs-v1:") == std::string::npos)
      bad.push_back("web/studio.html: no per-slug rev stamp (ols-studio-revs-v1:<slug>)");
    if (text.find("ols-project-tab:") == std::string::npos)
      bad.push_back("web/studio.html: no per-project tab memory (ols-project-tab:<slug>)");
    if (text.find("ols-project-branch:") == std::string::npos)
      bad.push_back("web/studio.html: no per-project branch memory (ols-project-branch:<slug>)");
    // The shared oid-keyed blob store: content-addressed, one key for all.
    if (text.find("ols-project-blobs-v1") == std::string::npos)
      bad.push_back("web/studio.html: no shared oid-keyed blob store (ols-project-blobs-v1)");
    // The global keys are gone: no bare global key string stands any more.
    if (text.find("\"ols-project-cache-v1\"") != std::string::npos)
      bad.push_back("web/studio.html: the global cache key stands");
    if (text.find("\"ols-studio-revs-v1\"") != std::string::npos)
      bad.push_back("web/studio.html: the global rev key stands");
    if (text.find("\"ols-project-tab\"") != std::string::npos)
      bad.push_back("web/studio.html: the global tab key stands");
    // Exact-key invalidation: the substring match retires.
    if (text.find("key.indexOf(needle)") != std::string::npos)
      bad.push_back("web/studio.html: the substring invalidation match stands");
    // branch= rides the URL and studioUrl().
    if (text.find("\"branch=\"") == std::string::npos)
      bad.push_back("web/studio.html: branch= never rides the URL");
  }
  for (const std::string& b : bad)
    std::fprintf(stderr, "webhygiene: %s\n", b.c_str());
  FLEET_CHECK_EQ(bad.size(), 0u);
}
