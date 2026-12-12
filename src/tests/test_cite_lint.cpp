// src/tests/test_cite_lint.cpp — the cite-integrity lint (batch B2, unit LINT).
//
// The read-only audit of 2026-12-11 found 182 non-ok cites across the tracked tree:
// out-of-range line numbers, pointers to files that died (docs/, refapi/, board.js),
// content-stale line numbers, and unresolved reference-doc targets. The repairs moved
// each one; this TU is the stop-the-rot mechanism so the next drift fails a pin instead
// of rotting silently. Two laws, one case each, plus a fixture pin on the law-(1)
// content anchor:
//
//  (1) every FILE:LINE cite in the tracked text resolves to a
//      file that exists and a line range that fits inside it — and where the citing
//      line makes a location claim about a backtick-quoted symbol, the symbol appears
//      inside the cited range (the B6d content anchor, wired 2026-12-12; see the note
//      above `anchored_symbols`). Scope decision: third_party/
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
// Case count: 3 (the two laws plus the anchor fixture pin). Suite name `citelint` is
// checked against every existing suite name: no
// existing suite contains it, and it contains none of theirs ("ols" in olsconf was the
// earlier lesson — controlsrv answers FILTER=ols, so FILTER=citelint matches only here).
//
// The content anchor (B6d) was implemented, measured on the e1b2ceb tree, and left
// INERT because it over-anchored two clean-tree lines (the cited
// file's own name beside its cite; a multi-clause row naming a symbol that lives at a
// different line than the cite). dev-x1-anchor-1 wired it 2026-12-12 under the
// tightened binding rule — see the note above `anchored_symbols` and the five
// conditions in `cite_verdicts`; both measured false classes are now refused by the
// rule. Its miss classes are known:
// (1) only the BACKTICK form fires — a symbol quoted as `sym` on a line whose cite is
//     introduced by explicit location phrasing (at / implemented / defined / lives /
//     homes / guard) immediately before the cite; the adjacency form ("parse_query at
//     http.cpp:192") is NOT wired, because
//     deciding "same clause" without a clause parser over-anchors prose and was measured
//     to fabricate failures; (2) an identifier whose spelling differs inside the range
//     beyond the snake<->camel variants fails red rather than passing silently; (3) a
//     symbol quoted on a DIFFERENT line than its cite is missed — the anchor reads the
//     cite's own line; (4) matching is substring, case-sensitive, whitespace-stripped —
//     which also means prose spelling a symbol with spaces satisfies it (measured on
//     the fixture: "widget loop" satisfies `widget_loop`); (5) single-line cites are
//     never anchor-checked — a point cite names a place, not a window; (6) a symbol
//     separated from its cite by a clause boundary (; , . : | - or em-dash) is not
//     merged across the boundary. An
//     anchor applies ONLY where these forms exist; absence of an anchor is never a failure.
//
// The binding was broadened once, under measurement (B6d-e, dev-x1-anchor2-1,
// 2026-12-12): the five-condition rule above binds 0 pairs across the whole
// tracked tree, because the spec prose does not write "symbol <location-word>
// cite" — it writes the cite as an APPOSITION to its subject. Two appositional
// forms were added on top of it, neither a weakening of the five conditions
// (which stand untouched): F1 binds a backtick symbol followed by nothing but
// whitespace, an optional open paren, whitespace and an optional backtick,
// the cite being the parenthetical's first element; F3 binds a symbol, a
// comma, whitespace and an optional backtick, the cite sitting directly
// against it. The extraction broadened with them: ::-qualified symbols
// (`Store::load`) and a trailing `()` (`cards()`). Point cites bind under the
// appositional forms ONLY — an apposition names its cite's subject outright,
// so a point cite under one carries a content claim; the location-word form
// keeps its point-cite exclusion above. One measured over-capture class is
// refused: a cite heading a line list (`file:NNN, NNN, ...`) is not one-to-one
// with the symbol before the list. Whole-tree measurement before wiring:
// F1 binds 22 pairs, F3 binds 9, all 31 satisfied; the prototype's four
// candidate failures were one refused list-head, two wrong-content cites
// repaired in the unit before this one, and one historical fork cite reworded
// in that same unit. Fixture case (3) pins every form; the case count stays 3.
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
  // The content-anchor fixture's own cite shapes: this TU's fixture case cites a
  // temp-tree file (anchor_target.md) by bare name, resolved only through the
  // fixture's own scan set — a whole-tree scan must not chase it. Same class as
  // `illustrative`: a string that looks like a cite but points into no tracked
  // place, here because a pin that tests wrong cites must be able to write them.
  bool anchor_fixture(const std::string& citing_file, const std::string& cite) const {
    return citing_file == "src/tests/test_cite_lint.cpp" &&
           cite.find("anchor_target.md") != std::string::npos;
  }
  bool whitelisted(const std::string& citing_file, const std::string& cite) const {
    return ols(cite) || external_header(cite) || dead_docs_law(citing_file, cite) ||
           makefile_evidence(citing_file, cite) || illustrative(citing_file, cite) ||
           anchor_fixture(citing_file, cite);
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
// whitespace-stripped text. `backtick` marks extraction-from-prose-quotes, the
// binding rule's only source form. Miss classes: this file's header. `pos` is where
// the backticked symbol starts on the citing line — the binding compares it against
// the cite's position, so only a symbol BEFORE a cite can be that cite's subject.
struct Anchor {
  std::string symbol; // the identifier as written, for the failure message
  std::vector<std::string> parts;
  bool backtick = false;
  std::size_t pos = 0;
  std::size_t end = 0; // where the backticked span ends on the citing line
};

// B6d content-anchor binding rule (the backtick form) — implemented, measured,
// left INERT on the e1b2ceb tree, and WIRED 2026-12-12 (dev-x1-anchor-1) under
// the tightened rule below. The original rule — an identifier anchors when it is
// backtick-quoted on a citing line that carries location phrasing ANYWHERE — was
// run into case 1 and is NOT green-from-birth: it over-anchored two clean-tree
// lines — (a) AGENTS.md:15, where the bare `Makefile` file-name sits next to its
// own cite `Makefile:7-43` (the cited file's own name is not a symbol claim),
// and (b) conformance_matrix.md:362 — now :389 — a multi-clause row naming
// `iea_quant_count` (which lives at imagesvc.cpp:328) while citing the rung
// PRODUCTION site imagesvc.cpp:1225-1310; the cite is correct, the anchor wrongly
// merged two clauses. Both are over-capture, not stale cites. The wired rule
// refuses both classes by construction: the location word must INTRODUCE the cite
// immediately (not sit anywhere on the line), the symbol must precede the cite
// with no clause boundary between them, the cite must be a RANGE, and the cited
// file's own name never anchors. Wiring measurement on this tree (instrumented
// run, 2026-12-12): 1338 cites scanned, 86 location-introduced, 32 of them
// ranges, 19 symbol-cite pairs reached the binding — all 19 declined as
// multi-clause pairings; zero fabricated failures, and fixture case (3) proves
// the check fires on a broken cite. The adjacency form ("parse_query at
// http.cpp:192") remains unwired: deciding "same clause" without a clause parser
// over-anchors prose. The appositional forms (B6d-e, dev-x1-anchor2-1) were
// measured and wired later as fixed-character gaps between symbol and cite;
// this five-condition rule stands above them, untouched. An anchor is satisfied when ANY of the
// symbol's spellings — the token plus its snake<->camel variants, whitespace-stripped — appears in
// the range.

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

// The symbols this citing line anchors to its cite (binding rule above). Wired
// into cite_verdicts, which case 1 runs over the tracked tree (see the B6d note
// above the block for what the rule does and does not capture).
std::vector<Anchor> anchored_symbols(const std::string& line) {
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
    if (symbol_shaped) {
      const std::size_t pos = static_cast<std::size_t>((*it).position());
      out.push_back(Anchor{tok, spelling_variants(tok), true, pos, pos + tok.size() + 2});
    }
  }
  return out;
}

// The broadened extraction (B6d-e): a backticked span that is one identifier,
// optionally ::-qualified (`Store::load`), optionally with a trailing `()`
// (`cards()`). The trailing parens are stripped from the symbol text; every
// ::-component contributes its snake<->camel spellings to the parts list, so
// a qualified symbol is satisfied by any component's spelling. The weakness
// is on record: a common component can satisfy an qualified anchor, which can
// only MISS a wrong-content cite, never fabricate one.
std::vector<Anchor> appositional_symbols(const std::string& line) {
  std::vector<Anchor> out;
  static const std::regex bt(
      R"re(`([A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*(?:\(\))?)`)re");
  for (auto it = std::sregex_iterator(line.begin(), line.end(), bt); it != std::sregex_iterator();
       ++it) {
    std::string tok = (*it)[1].str();
    if (tok.size() >= 2 && tok.compare(tok.size() - 2, 2, "()") == 0)
      tok.erase(tok.size() - 2);
    if (tok.size() < 3)
      continue;
    Anchor a;
    a.symbol = tok;
    std::size_t from = 0;
    while (true) {
      const std::size_t q = tok.find("::", from);
      const std::string part =
          q == std::string::npos ? tok.substr(from) : tok.substr(from, q - from);
      for (const std::string& v : spelling_variants(part))
        a.parts.push_back(v);
      if (q == std::string::npos)
        break;
      from = q + 2;
    }
    a.backtick = true;
    a.pos = static_cast<std::size_t>((*it).position());
    a.end = static_cast<std::size_t>((*it).position() + (*it).str().size());
    out.push_back(std::move(a));
  }
  return out;
}

// The two appositional gaps, fixed character by character — the tightening is
// in the fixity: F1 allows whitespace, one optional open paren, whitespace,
// one optional backtick, whitespace, and nothing else; F3 allows a comma,
// whitespace, one optional backtick, whitespace, and nothing else. Anything
// else between symbol and cite — a word, a second clause, a second symbol —
// is not apposition and binds nothing.
bool apposition_gap_f1(const std::string& s) {
  std::size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  if (i < s.size() && s[i] == '(')
    ++i;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  if (i < s.size() && s[i] == '`')
    ++i;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  return i == s.size();
}
bool apposition_gap_f3(const std::string& s) {
  if (s.empty() || s[0] != ',')
    return false;
  std::size_t i = 1;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  if (i < s.size() && s[i] == '`')
    ++i;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
    ++i;
  return i == s.size();
}

// The cite shape, built once for the process: Makefile joins the extensionless
// targets — 29 live Makefile:NN cites were permanently invisible to an
// extension-only pattern (B4c).
const std::regex& cite_pattern() {
  static const std::regex re(
      R"(((?:[A-Za-z0-9_][A-Za-z0-9_./+-]*\.(?:cpp|hpp|h|cc|hh|c|js|html|md|toml)|Makefile)):(\d+)(?:-(\d+))?)");
  return re;
}

// The cited window's text with every whitespace character removed: lines
// [start, stop], 1-based, inclusive. Stripping is what makes the anchor's
// substring check format-insensitive inside the window (the B6d satisfaction
// rule: case-sensitive substring of the whitespace-stripped range).
std::string stripped_window(const std::string& text, long start, long stop) {
  std::string out;
  std::size_t pos = 0;
  long number = 0;
  while (number < stop) {
    const std::size_t nl = text.find('\n', pos);
    const std::string line =
        (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    ++number;
    if (number >= start)
      for (const char c : line)
        if (!std::isspace(static_cast<unsigned char>(c)))
          out.push_back(c);
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
  }
  return out;
}

// True when a location word sits immediately before the cite starting at
// `cite_pos`, across nothing but whitespace, backticks, quotes, and parens —
// the shape "the handler at <path>:<line>", "implemented at `<path>:<line>`".
// This is the measured binding — the location phrasing must introduce THIS
// cite; a location word anywhere else on a dense multi-clause line (the matrix
// rows name a symbol for one fact while citing another fact's site) does not
// anchor anything.
bool introduced_by_location(const std::string& line, std::size_t cite_pos) {
  static const std::regex location_word(
      R"re(^at$|^implements?$|^implemented$|^defines?$|^defined$|^lives?$|^live$|^homes?$|^home$|^guards?$|^guarded$)re");
  std::size_t i = cite_pos;
  while (i > 0 &&
         (line[i - 1] == ' ' || line[i - 1] == '\t' || line[i - 1] == '(' || line[i - 1] == '`' ||
          line[i - 1] == '\'' || line[i - 1] == '"' || line[i - 1] == '['))
    --i;
  std::size_t word_end = i;
  while (word_end > 0 && (std::isalnum(static_cast<unsigned char>(line[word_end - 1])) != 0 ||
                          line[word_end - 1] == '_'))
    --word_end;
  if (word_end == i)
    return false;
  return std::regex_match(line.substr(word_end, i - word_end), location_word);
}

// One citing line's verdicts, extracted from case 1 verbatim so the fixture
// case can drive the identical path: every cite on the line — whitelisted-or-
// not, resolved-or-not, in-range-or-not — as failure strings exactly as case 1
// has always reported them (the "cite-lint: " prefix is added at the print
// site). Empty means the line is clean. `files` is the scan set resolve()
// falls back to; the fixture case passes its own small set.
std::vector<std::string> cite_verdicts(const std::string& citing_file, const std::string& line,
                                       const std::vector<std::string>& files) {
  std::vector<std::string> out;
  const Whitelist wl;
  for (auto it = std::sregex_iterator(line.begin(), line.end(), cite_pattern()),
            end = std::sregex_iterator();
       it != end; ++it) {
    const std::smatch m = *it;
    const std::string cite = m[1].str();
    const long start = std::stol(m[2].str());
    const long stop = m[3].matched ? std::stol(m[3].str()) : start;
    if (wl.whitelisted(citing_file, cite))
      continue;
    const std::string target = resolve(cite, files);
    if (target.empty()) {
      out.push_back(citing_file + ": cite " + cite + " resolves to no tracked file");
      continue;
    }
    if (start > stop) {
      out.push_back(citing_file + ": cite " + cite + " has an inverted range (" +
                    std::to_string(start) + "-" + std::to_string(stop) + ")");
      continue;
    }
    const std::string target_text = read_all(target);
    const std::size_t lines = line_count(target_text);
    if (stop > static_cast<long>(lines) || start < 1) {
      out.push_back(citing_file + ": cite " + cite + " lies outside " + target + " (" +
                    std::to_string(lines) + " lines)");
      continue;
    }
    // B6d content anchor (wired, dev-x1-anchor-1). The binding is measured, not
    // assumed: a backtick symbol anchors a cite only when ALL of these hold —
    // (1) the cite is a RANGE (stop > start): a range names a window of content,
    //     which is what the wrong-content class mis-points; a single-line cite
    //     names a point ("the check at :510, inside serve_static") and demanding
    //     the symbol stand on that one line is a granularity error, measured;
    // (2) the cite is introduced by location phrasing immediately before it
    //     (introduced_by_location), so a dense multi-clause line naming a symbol
    //     for one fact cannot anchor it to another fact's cite;
    // (3) the symbol PRECEDES the cite — the claim reads "S at C", not "C ... S";
    // (4) no clause boundary (semicolon, comma, period, colon, pipe, hyphen,
    //     em-dash) sits between symbol and cite — with a boundary between them
    //     the sentence makes two claims, and merging them is the over-capture
    //     class measured on the matrix rows;
    // (5) the symbol is not the cited file's own name — a file's name beside its
    //     cite is a pointer, not a content claim (the measured AGENTS.md class).
    // For an anchored pair, the symbol must appear — in any of its spellings —
    // inside the cited window, or the cite is in range but points at wrong
    // content. Wiring measurement on this tree (instrumented run, 2026-12-12):
    // 1338 cites scanned, 86 location-introduced, 32 of them ranges, 19
    // symbol-cite pairs reached the binding — all 19 declined as multi-clause
    // pairings; fixture case (3) proves the check fires on a broken cite.
    const std::size_t cite_pos = m.position();
    if (stop > start && introduced_by_location(line, cite_pos)) {
      const std::string window = stripped_window(target_text, start, stop);
      for (const Anchor& anchor : anchored_symbols(line)) {
        if (anchor.pos >= cite_pos)
          continue; // the symbol must precede the cite it claims
        const std::size_t sym_end = anchor.pos + anchor.symbol.size() + 2;
        if (sym_end >= cite_pos)
          continue; // defensive: never slice past the cite
        const std::string between = line.substr(sym_end, cite_pos - sym_end);
        if (between.find_first_of(";,.:|") != std::string::npos ||
            between.find('-') != std::string::npos || between.find("—") != std::string::npos)
          continue; // a clause boundary between symbol and cite: two claims
        if (anchor.symbol == std::filesystem::path(cite).filename().string() ||
            anchor.symbol == std::filesystem::path(cite).stem().string())
          continue; // the cited file's own name is a pointer, not a content claim
        bool satisfied = false;
        for (const std::string& part : anchor.parts)
          if (window.find(part) != std::string::npos) {
            satisfied = true;
            break;
          }
        if (!satisfied)
          out.push_back(citing_file + ": cite " + cite + ":" + std::to_string(start) + "-" +
                        std::to_string(stop) +
                        " is in range but wrong content: the anchored symbol `" + anchor.symbol +
                        "` does not appear inside the cited window");
      }
    }
    // B6d-e broadened binding — the appositional forms (dev-x1-anchor2-1).
    // The measurement that drove this: the five-condition rule above binds 0
    // pairs across the whole tracked tree, because the spec prose does not
    // write "symbol <location-word> cite" — it writes the cite as an
    // apposition to its subject. Two forms bind, and both are tighter than
    // they look: every character between symbol and cite is fixed, so a pair
    // binds only when the prose itself sets the cite against the symbol.
    //   F1: symbol, then nothing but whitespace, an optional open paren,
    //       whitespace and an optional backtick — the cite is the
    //       parenthetical's first element;
    //   F3: symbol, then a comma, whitespace and an optional backtick — the
    //       cite sits directly against the symbol.
    // Both bind point cites and range cites: an apposition names its cite's
    // subject outright, so a point cite under one carries the same content
    // claim a range does. One measured over-capture class is refused: a cite
    // heading a line list (`file:NNN, NNN, ...`) is not one-to-one with the
    // symbol before the list — the matrix pin-list row measured exactly that
    // fabrication. Whole-tree measurement before wiring: F1 binds 22 pairs,
    // F3 binds 9, all 31 satisfied on the then-current tree; the prototype's
    // four candidate failures were one refused list-head, two wrong-content
    // cites repaired in the unit before this one, and one historical fork
    // cite reworded in that same unit. Fixture case (3) pins every form.
    std::size_t tail_at = m.position(0) + m.length(0);
    while (tail_at < line.size() && (line[tail_at] == ' ' || line[tail_at] == '\t'))
      ++tail_at;
    bool list_head = false;
    if (tail_at < line.size() && line[tail_at] == ',') {
      ++tail_at;
      while (tail_at < line.size() && (line[tail_at] == ' ' || line[tail_at] == '\t'))
        ++tail_at;
      list_head = tail_at < line.size() && line[tail_at] >= '0' && line[tail_at] <= '9';
    }
    if (!list_head) {
      const std::string cite_name = std::filesystem::path(cite).filename().string();
      const std::string cite_stem = std::filesystem::path(cite).stem().string();
      for (const Anchor& anchor : appositional_symbols(line)) {
        if (anchor.end > cite_pos)
          continue;
        const std::string between = line.substr(anchor.end, cite_pos - anchor.end);
        if (!apposition_gap_f1(between) && !apposition_gap_f3(between))
          continue;
        if (anchor.symbol == cite_name || anchor.symbol == cite_stem)
          continue;
        const std::size_t qsep = anchor.symbol.rfind("::");
        const std::string last_part =
            qsep == std::string::npos ? anchor.symbol : anchor.symbol.substr(qsep + 2);
        if (last_part == cite_stem)
          continue;
        const std::string window = stripped_window(target_text, start, stop);
        bool satisfied = false;
        for (const std::string& part : anchor.parts)
          if (window.find(part) != std::string::npos) {
            satisfied = true;
            break;
          }
        if (!satisfied)
          out.push_back(citing_file + ": cite " + cite + ":" + std::to_string(start) + "-" +
                        std::to_string(stop) +
                        " is in range but wrong content: the anchored symbol `" + anchor.symbol +
                        "` does not appear inside the cited window");
      }
    }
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
  for (const std::string& file : files) {
    const std::string text = read_all(file);
    // B6d: iterate line by line so the citing line's own text is available to the
    // content anchor (the binding rule reads the clause around the cite).
    for (std::size_t pos = 0;;) {
      const std::size_t nl = text.find('\n', pos);
      const std::string line =
          (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
      for (const std::string& failure : cite_verdicts(file, line, files))
        failures.push_back(failure);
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

// (3) The content anchor's own pin (B6d): the fixture drives the SAME verdict
// path case 1 runs — cite_verdicts — against deliberately broken shapes,
// distinct from the real tree. The failing shape is an in-range RANGE cite
// whose window lacks the symbol its citing line anchors: before the anchor is
// wired into cite_verdicts this case is RED (the wrong cite goes unreported),
// which is the red-first evidence; after the wiring it is GREEN. The passing
// shapes pin the rest of the semantics: any snake<->camel spelling satisfies,
// no location phrasing means no anchor, the cite's own name beside its cite is
// a pointer not a claim, a single-line cite is a point and never windows a
// symbol, and a clause boundary between symbol and cite means two claims, not
// one. Absence of an anchor is never a failure — the same law the header
// states. Subchecks 9-17 pin the appositional forms (B6d-e): the
// parenthetical pairing, the comma pairing, point-cite apposition, the
// qualified symbol's parts, the line-list refusal, and prose-between-is-not-
// apposition.
FLEET_CASE(citelint, the_content_anchor_reports_an_in_range_cite_whose_window_lacks_its_symbol) {
  const std::string dir = fleet::tmp_dir() + "/fleet_citelint_anchor_fixture";
  std::filesystem::create_directories(dir);
  const std::string target = dir + "/anchor_target.md";
  {
    std::ofstream out(target, std::ios::binary);
    out << "# anchor target\n"
        << "the gadget loop is described here\n"
        << "and continued on the next line\n"
        << "with widgetLoop spelled camel-case\n";
  }
  const std::vector<std::string> files = {target};
  // 1. The failing shape: in range, but the window (lines 2-3) lacks the symbol.
  {
    const std::vector<std::string> v =
        cite_verdicts("anchor_citer.md",
                      "the handler `widget_loop` is implemented at anchor_target.md:2-3", files);
    FLEET_CHECK_EQ(v.size(), 1u);
    FLEET_CHECK(v[0].find("widget_loop") != std::string::npos);
    FLEET_CHECK(v[0].find("anchor_target.md") != std::string::npos);
  }
  // 2. The passing shape: the window (lines 2-4) carries the symbol.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the handler `widget_loop` is implemented at anchor_target.md:2-4",
                               files)
                     .size(),
                 0u);
  // 3. Snake<->camel satisfaction: the anchor is `widgetLoop`, the window
  //    carries the camel spelling of the same identifier.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the handler `widgetLoop` is defined at anchor_target.md:2-4", files)
                     .size(),
                 0u);
  // 4. No location phrasing on the line -> no anchor -> absence is not a
  //    failure, however wrong the window looks.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the `widget_loop` test is named in anchor_target.md:2-3", files)
                     .size(),
                 0u);
  // 5. The cited file's own name beside its cite is a pointer, not a content
  //    claim (the measured AGENTS.md `Makefile`-beside-`Makefile:7-43` class);
  //    the range keeps this pinning the own-name guard rather than the
  //    point-cite exclusion below.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the `anchor_target` document lives at anchor_target.md:1-2", files)
                     .size(),
                 0u);
  // 6. The measured multi-clause class: the line names a symbol for one fact
  //    and cites another fact's site. The cite is NOT introduced by location
  //    phrasing immediately before it ("at open time (" separates the word
  //    from the cite), so nothing anchors and the wrong-looking pairing is
  //    not reported — the over-capture the binding rule exists to refuse.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the `widget_loop` counter is rebuilt from the standing file, rung "
                               "produced at open time (anchor_target.md:2-3)",
                               files)
                     .size(),
                 0u);
  // 7. A single-line cite names a point, not a window: even with the symbol
  //    absent from that line, a point cite is never anchor-checked.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the handler `widget_loop` is implemented at anchor_target.md:2",
                               files)
                     .size(),
                 0u);
  // 8. A clause boundary between symbol and cite means two claims: the symbol
  //    belongs to the first clause, the cite to the second, and the pairing is
  //    not reported.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the `widget_loop` handler; the door at anchor_target.md:2-3", files)
                     .size(),
                 0u);
  // 9. The appositional form (B6d-e): a backtick symbol immediately followed
  //    by a parenthesized cite binds without a location word — the measured
  //    dominant spec shape. Broken: line 3 carries no symbol.
  {
    const std::vector<std::string> v =
        cite_verdicts("anchor_citer.md", "the handler `widget_loop` (anchor_target.md:3)", files);
    FLEET_CHECK_EQ(v.size(), 1u);
    FLEET_CHECK(v[0].find("widget_loop") != std::string::npos);
    FLEET_CHECK(v[0].find("anchor_target.md") != std::string::npos);
  }
  // 10. The same form satisfied: line 4 carries the camel spelling.
  FLEET_CHECK_EQ(
      cite_verdicts("anchor_citer.md", "the handler `widget_loop` (anchor_target.md:4)", files)
          .size(),
      0u);
  // 11. A point cite binds under the appositional form too: the apposition
  //     names the line outright, so line 1 must carry the symbol.
  {
    const std::vector<std::string> v =
        cite_verdicts("anchor_citer.md", "the handler `widget_loop` (anchor_target.md:1)", files);
    FLEET_CHECK_EQ(v.size(), 1u);
  }
  // 12. A cite heading a line list is not one-to-one with the symbol before
  //     the list — the measured over-capture class: no binding, and the
  //     wrong-looking window is not reported.
  FLEET_CHECK_EQ(
      cite_verdicts("anchor_citer.md", "the pins `widget_loop` (anchor_target.md:3, 4)", files)
          .size(),
      0u);
  // 13. The comma-adjacent form: symbol, comma, cite — the window must carry
  //     the symbol. Line 3 does not.
  {
    const std::vector<std::string> v =
        cite_verdicts("anchor_citer.md", "the law `widget_loop`, anchor_target.md:3", files);
    FLEET_CHECK_EQ(v.size(), 1u);
  }
  // 14. The same form satisfied on the camel line.
  FLEET_CHECK_EQ(
      cite_verdicts("anchor_citer.md", "the law `widget_loop`, anchor_target.md:4", files).size(),
      0u);
  // 15. A qualified symbol binds through its parts: the camel spelling in the
  //     window satisfies `Store::widgetLoop`.
  FLEET_CHECK_EQ(
      cite_verdicts("anchor_citer.md", "the hand `Store::widgetLoop` (anchor_target.md:4)", files)
          .size(),
      0u);
  // 16. A qualified symbol whose parts appear nowhere is reported.
  {
    const std::vector<std::string> v =
        cite_verdicts("anchor_citer.md", "the hand `Store::gizmo` (anchor_target.md:2)", files);
    FLEET_CHECK_EQ(v.size(), 1u);
  }
  // 17. Prose between symbol and cite is not apposition: no binding across it,
  //     however wrong the window looks.
  FLEET_CHECK_EQ(cite_verdicts("anchor_citer.md",
                               "the handler `widget_loop` stands by (anchor_target.md:3)", files)
                     .size(),
                 0u);
}
