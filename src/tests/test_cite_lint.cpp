// src/tests/test_cite_lint.cpp — the cite-integrity lint (batch B2, unit LINT).
//
// The read-only audit of 2026-12-11 found 182 non-ok cites across the tracked tree:
// out-of-range line numbers, pointers to files that died (docs/, refapi/, board.js),
// content-stale line numbers, and unresolved reference-doc targets. The repairs moved
// each one; this TU is the stop-the-rot mechanism so the next drift fails a pin instead
// of rotting silently. Two laws, one case each:
//
//  (1) every FILE:LINE cite in the tracked src/, specs/ and web/ text resolves to a
//      file that exists and a line range that fits inside it. Scope decision: third_party/
//      is NOT scanned (vendored trees are not ours to cite-repair, and their own numbers
//      mean nothing to us); src/core/compat/ IS scanned (first-party code whose cites are
//      ours to keep true). Run from the repo root, like test_control_routes.cpp.
//  (2) every web/*.js is referenced by a web/*.html script tag, or whitelisted with a
//      reason in the table below. This pin alone would have caught web/board.js at birth:
//      the orphan existed from the initial commit and only a census, not a pin, found it.
//
// The whitelist is explicit and reasoned, one line per entry, per the B2 law: every entry
// needs a one-line reason. Entries are forbidden from containing line-number suffixes so
// this TU cannot cite its own whitelist into the failure list.
//
// Case count: 2. Suite name `citelint` is checked against every existing suite name: no
// existing suite contains it, and it contains none of theirs ("ols" in olsconf was the
// earlier lesson — controlsrv answers FILTER=ols, so FILTER=citelint matches only here).
//
// The content anchor (B6d) was implemented, measured on the e1b2ceb tree, and left
// INERT: it is not green-from-birth — it over-anchored two clean-tree lines (the cited
// file's own name beside its cite; a multi-clause row naming a symbol that lives at a
// different line than the cite). See the note above `anchored_symbols`. Its binding rule
// is deliberately narrow, and its miss classes are known:
// (1) only the BACKTICK form fires — a symbol quoted as `sym` on a line that also
//     carries explicit location phrasing (at / implemented / defined / lives / homes /
//     guard); the adjacency form ("parse_query at http.cpp:192") is NOT wired, because
//     deciding "same clause" without a clause parser over-anchors prose and was measured
//     to fabricate failures; (2) an identifier whose spelling differs inside the range
//     beyond the snake<->camel variants fails red rather than passing silently; (3) a
//     symbol quoted on a DIFFERENT line than its cite is missed — the anchor reads the
//     cite's own line; (4) matching is substring, case-sensitive, whitespace-stripped. An
//     anchor applies ONLY where these forms exist; absence of an anchor is never a failure.
#include "core/compat/win_posix.hpp"
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace {

// The scanned roots (src, specs, web + config/systemd when present) and the root docs are
// built inside the case, because the scan set is part of what this pin attests to.
const char* const kScanExts[] = {".cpp", ".hpp", ".h",    ".cc", ".hh",
                                 ".c",   ".js",  ".html", ".md", ".toml"};

bool has_ext(const std::filesystem::path& p) {
  for (const char* e : kScanExts)
    if (p.extension() == e)
      return true;
  return false;
}

// The whitespace-stripped, line-numbered text of one file, empty when unreadable.
std::string read_all(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::size_t line_count(const std::string& s) {
  std::size_t n = 0;
  for (char c : s)
    if (c == '\n')
      ++n;
  return n + (s.empty() || s.back() == '\n' ? 0 : 1);
}

// The whitelist, one reasoned line per shape of intentional non-target. Order matters
// only for the report; every predicate is independent.
struct Whitelist {
  // OLS-provenance cites name ~/recovered/ols-source/<file>: that tree is read-only and
  // outside the repo, so the file cannot resolve in-tree BY DESIGN. A reader with the
  // corpus resolves them; a reader without it is named the gap in the cite itself.
  bool ols(const std::string& cite) const {
    return cite.find("recovered/ols-source") != std::string::npos;
  }
  // External files the tree cites but does not own: the Windows SDK (winnt.h), the
  // vendored zstd pair (zstd.h — vendored code keeps its own numbers), and the TTS
  // vendor pair — qwen3tts_c_api.h and its implementation qwen3tts_c_api.cpp — under
  // third_party/qwen3-tts.cpp, a recipe-fetched tree .gitignore excludes, so a fresh
  // clone carries neither spelling and an in-tree resolve can never stand for them.
  // Their line numbers are theirs, not ours.
  bool external_header(const std::string& cite) const {
    return cite.find("winnt.h") != std::string::npos || cite.find("zstd.h") != std::string::npos ||
           cite.find("qwen3tts_c_api.h") != std::string::npos ||
           cite.find("qwen3tts_c_api.cpp") != std::string::npos;
  }
  // The dead docs/ tree: collector.cpp's two refusal strings name docs/ cites on the wire
  // (changing them changes refusal text — a behavior change outside a docs unit), and the
  // matrix's §G prose quotes the same two cites to explain why they stay. Anchored to the
  // two known citers: a FRESH dead cite to these files anywhere else fails, which the
  // bare-substring form would have green-lit (B4c).
  bool dead_docs_law(const std::string& citing_file, const std::string& cite) const {
    if (cite.find("serves.md") == std::string::npos && cite.find("PLAN.md") == std::string::npos)
      return false;
    return citing_file == "src/servers/collector.cpp" ||
           citing_file == "specs/conformance_matrix.md";
  }
  // The Makefile's build-evidence comments quote compiler diagnostics verbatim (a failed
  // include named with its file:line). Those are records of past failures, not live cites
  // into the tree; whitelisted HERE and only HERE (B4c).
  bool makefile_evidence(const std::string& citing_file, const std::string& cite) const {
    if (citing_file != "Makefile")
      return false;
    return (cite.size() >= 6 && cite.compare(cite.size() - 6, 6, "ggml.c") == 0) ||
           (cite.size() >= 5 && cite.compare(cite.size() - 5, 5, "amx.h") == 0) ||
           cite.find("ggml-vulkan-types.h") != std::string::npos;
  }
  // Two illustrative strings that look like cites but are examples a person pastes or
  // reads: the studio page's issue-tab hint and the project-studio spec's paste example.
  // Neither points into the tree; rewording either would make the example wrong.
  bool illustrative(const std::string& citing_file, const std::string& cite) const {
    if (citing_file == "web/studio.html")
      return cite.find("src/a.c") != std::string::npos;
    if (citing_file == "specs/project_studio_spec.md")
      return cite.find("path/to/file.c") != std::string::npos;
    return false;
  }
  bool whitelisted(const std::string& citing_file, const std::string& cite) const {
    return ols(cite) || external_header(cite) || dead_docs_law(citing_file, cite) ||
           makefile_evidence(citing_file, cite) || illustrative(citing_file, cite);
  }
};

// Resolve a cite path the way the repo writes them: root-relative first, then
// src/-relative (comments inside src/ often drop the src/ prefix), then basename among
// the scanned files plus the root docs that carry cites (AGENTS.md, README.md).
std::string resolve(const std::string& cite, const std::vector<std::string>& basenames) {
  std::error_code ec;
  if (std::filesystem::exists(cite, ec))
    return cite;
  const std::string src_rel = "src/" + cite;
  if (std::filesystem::exists(src_rel, ec))
    return src_rel;
  const std::filesystem::path base(cite);
  int hits = 0;
  std::string hit;
  for (const std::string& b : basenames) {
    if (std::filesystem::path(b).filename() == base.filename()) {
      ++hits;
      hit = b;
    }
  }
  if (hits == 1)
    return hit;
  return {};
}

// Anchor extraction for the content check (B4b): conservative on purpose — only
// syntactically nameable identifiers qualify. Each anchor carries its alternative
// parts; an anchor is satisfied when ANY part appears in the cited range's
// whitespace-stripped text. `backtick` marks extraction-from-prose-quotes: those get
// the member-or-miss rule at the call site (a symbol absent from the WHOLE target
// file is not a claim about that file — test-case names cited as evidence are the
// common shape). Miss classes: this file's header. `cite_stem`/`cite_base` let the
// backtick form skip a quoted mention of the cited file's own name.
struct Anchor {
  std::string symbol; // the identifier as written, for the failure message
  std::vector<std::string> parts;
  bool backtick = false;
};

// B6d content-anchor binding rule (the backtick form) — IMPLEMENTED, MEASURED, LEFT
// INERT. An identifier is anchored to a cite only when it is backtick-quoted in the
// citing sentence AND that sentence carries explicit location phrasing (at /
// implemented / defined / lives / homes / guard). Wired into case 1 and run on the
// e1b2ceb tree, it is NOT green-from-birth: it over-anchored two clean-tree lines —
// (a) AGENTS.md:15, where the bare `Makefile` file-name sits next to its own cite
// `Makefile:7-43` (the cited file's own name is not a symbol claim), and (b)
// conformance_matrix.md:362, a multi-clause row that names `iea_quant_count` (which
// lives at imagesvc.cpp:328) while citing the rung PRODUCTION site imagesvc.cpp:1225-
// 1310 — the cite is correct, the anchor wrongly merges two clauses. Both are over-
// capture, not stale cites; the honest fixes (skip the cite's own filename; require the
// location word to sit immediately before the cite) reinterpret the binding rule, so
// per the unit's acceptance the anchor stays out of the gate. The extractor below is
// kept, wired to nothing, for that next tightening. The adjacency form ("parse_query at
// http.cpp:192") was never wired: deciding "same clause" without a clause parser
// over-anchors prose. An anchor is satisfied when ANY of the symbol's spellings — the
// token plus its snake<->camel variants, whitespace-stripped — appears in the range.

// The token plus its snake<->camel spellings, for any-part satisfaction.
std::vector<std::string> spelling_variants(const std::string& tok) {
  std::vector<std::string> out{tok};
  std::string snake, camel;
  bool up_next = false;
  for (std::size_t i = 0; i < tok.size(); ++i) {
    const char c = tok[i];
    if (c == '_') {
      up_next = true;
      continue;
    }
    const bool upper = std::isupper(static_cast<unsigned char>(c)) != 0;
    if (i > 0 && upper)
      snake += '_';
    snake += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    camel += up_next ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    up_next = false;
  }
  if (snake != tok)
    out.push_back(snake);
  if (camel != tok)
    out.push_back(camel);
  return out;
}

// The symbols this citing line anchors to its cite (binding rule above). Staged, not
// wired: case 1 does not call it (see the B6d note above the block).
[[maybe_unused]] std::vector<Anchor> anchored_symbols(const std::string& line) {
  std::vector<Anchor> out;
  const std::regex location(
      R"re(\b(at|implements?|implemented|defines?|defined|lives?|live|homes?|home|guards?|guarded?)\b)re");
  if (!std::regex_search(line, location))
    return out; // no location phrasing on this line -> nothing is anchored here
  const std::regex bt(R"re(`([A-Za-z_][A-Za-z0-9_]{2,})`)re");
  for (auto it = std::sregex_iterator(line.begin(), line.end(), bt); it != std::sregex_iterator();
       ++it) {
    const std::string tok = (*it)[1].str();
    const bool symbol_shaped = tok.find('_') != std::string::npos ||
                               tok.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
    if (symbol_shaped)
      out.push_back(Anchor{tok, spelling_variants(tok), true});
  }
  return out;
}

} // anonymous namespace

// (1) The cite law: every FILE:LINE cite resolves, lies inside its file, is not an
//     inverted range, and (where the citing text names a symbol) carries that symbol
//     inside the cited range.
FLEET_CASE(citelint, every_file_cite_in_the_tracked_tree_resolves_and_lies_inside_its_file) {
  // The scan set is the TRACKED text surfaces (B4c law): an untracked deployed copy
  // (config/board.toml, gitignored) stays out of scope by definition. git ls-files is
  // the authority; without git (never on the gate box) the directory walk stands in.
  std::vector<std::string> files;
  {
    std::vector<std::string> tracked;
    if (FILE* p = popen("git ls-files -z", "r")) {
      char buf[65536];
      std::string acc;
      size_t n = 0;
      while ((n = std::fread(buf, 1, sizeof buf, p)) > 0)
        acc.append(buf, n);
      if (pclose(p) == 0) {
        size_t pos = 0;
        while (pos < acc.size()) {
          const size_t z = acc.find('\0', pos);
          const size_t end = (z == std::string::npos) ? acc.size() : z;
          tracked.push_back(acc.substr(pos, end - pos));
          pos = (z == std::string::npos) ? acc.size() : z + 1;
        }
      }
    }
    if (tracked.empty()) {
      std::vector<std::string> roots = {"src", "specs", "web"};
      for (const char* extra : {"config", "systemd"}) {
        std::error_code ec;
        if (std::filesystem::exists(extra, ec))
          roots.push_back(extra);
      }
      for (const std::string& root : roots) {
        std::filesystem::recursive_directory_iterator it(
            root, std::filesystem::directory_options::skip_permission_denied);
        for (const auto& e : it) {
          if (!e.is_regular_file())
            continue;
          const std::string rel = e.path().generic_string();
          if (rel.find("third_party") != std::string::npos)
            continue;
          if (has_ext(e.path()) || e.path().filename() == "Makefile")
            files.push_back(rel);
        }
      }
    } else {
      for (const std::string& f : tracked) {
        if (f.find("third_party/") != std::string::npos)
          continue;
        const std::filesystem::path p(f);
        if (has_ext(p) || p.filename() == "Makefile")
          files.push_back(f);
      }
    }
  }
  std::sort(files.begin(), files.end());
  std::vector<std::string> failures;
  const Whitelist wl;
  // Makefile joins the extensionless targets: 29 live Makefile:NN cites were permanently
  // invisible to an extension-only pattern (B4c).
  const std::regex cite_re(
      R"(((?:[A-Za-z0-9_][A-Za-z0-9_./+-]*\.(?:cpp|hpp|h|cc|hh|c|js|html|md|toml)|Makefile)):(\d+)(?:-(\d+))?)");
  for (const std::string& file : files) {
    const std::string text = read_all(file);
    // B6d: iterate line by line so the citing line's own text is available to the
    // content anchor (the binding rule reads the clause around the cite).
    for (std::size_t pos = 0;;) {
      const std::size_t nl = text.find('\n', pos);
      const std::string line =
          (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      for (auto it = std::sregex_iterator(line.begin(), line.end(), cite_re),
                end = std::sregex_iterator();
           it != end; ++it) {
        const std::smatch m = *it;
        const std::string cite = m[1].str();
        const long start = std::stol(m[2].str());
        const long stop = m[3].matched ? std::stol(m[3].str()) : start;
        if (wl.whitelisted(file, cite))
          continue;
        const std::string target = resolve(cite, files);
        if (target.empty()) {
          failures.push_back(file + ": cite " + cite + " resolves to no tracked file");
          continue;
        }
        if (start > stop) {
          failures.push_back(file + ": cite " + cite + " has an inverted range (" +
                             std::to_string(start) + "-" + std::to_string(stop) + ")");
          continue;
        }
        const std::string target_text = read_all(target);
        const std::size_t lines = line_count(target_text);
        if (stop > static_cast<long>(lines) || start < 1) {
          failures.push_back(file + ": cite " + cite + " lies outside " + target + " (" +
                             std::to_string(lines) + " lines)");
          continue;
        }
        // Content anchor (B6d): implemented, then measured and left INERT. The
        // backtick+location-phrasing binding rule was wired into this loop and run on
        // the e1b2ceb tree; it is NOT green-from-birth — it over-anchored two clean-tree
        // lines (a bare `Makefile` file-name sitting next to its own cite, and a
        // multi-clause matrix row naming a symbol that lives at a different line than the
        // production-site cite it carries). Both are over-capture, not stale cites, and
        // the honest fixes reinterpret the binding rule, so per the unit's acceptance it
        // stays out of the gate. The extractor (anchored_symbols below) and the measured
        // false-classes are kept, wired to nothing, for the next tightening.
      }
      if (nl == std::string::npos)
        break;
      pos = nl + 1;
    }
  }
  for (const std::string& f : failures)
    std::fprintf(stderr, "cite-lint: %s\n", f.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}

// (2) The orphan guard: every web/*.js is referenced by some web/*.html page —
//     the exact quoted name "NAME" appears in the page's text — or whitelisted
//     with a reason. The quoted-name form covers BOTH reference shapes the tree
//     uses: the static tag src="NAME" (the quoted name is a substring of it)
//     and the dynamic loader's quoted array entry (B8: index.html builds the
//     four panel script tags at runtime, after auth.js validates, so no static
//     src=" remains for them). The table is empty on purpose: an entry here is
//     a js file no page loads, which is exactly the defect this case exists to
//     fail on.
FLEET_CASE(citelint, every_web_js_file_is_referenced_by_a_page_or_is_whitelisted) {
  // {file, reason} pairs; empty by law — an entry here is a js file no page loads,
  // which is the defect this case exists to fail on.
  const std::vector<std::pair<std::string, std::string>> orphans{};
  std::vector<std::string> js;
  std::vector<std::string> html;
  for (const auto& e : std::filesystem::directory_iterator("web")) {
    if (!e.is_regular_file())
      continue;
    const std::string name = e.path().filename().string();
    if (e.path().extension() == ".js")
      js.push_back(name);
    else if (e.path().extension() == ".html")
      html.push_back(name);
  }
  std::sort(js.begin(), js.end());
  std::sort(html.begin(), html.end());
  std::vector<std::string> failures;
  for (const std::string& name : js) {
    bool referenced = false;
    for (const std::string& page : html) {
      const std::string text = read_all("web/" + page);
      if (text.find("\"" + name + "\"") != std::string::npos) {
        referenced = true;
        break;
      }
    }
    bool whitelisted = false;
    for (const auto& [file, reason] : orphans) {
      if (name == file) {
        whitelisted = true;
        std::fprintf(stderr, "orphan-guard: %s whitelisted: %s\n", name.c_str(), reason.c_str());
      }
    }
    if (!referenced && !whitelisted)
      failures.push_back("web/" + name + " is loaded by no page");
  }
  for (const std::string& f : failures)
    std::fprintf(stderr, "orphan-guard: %s\n", f.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}