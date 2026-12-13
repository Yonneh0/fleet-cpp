// src/tests/test_speclint.cpp — the SPEC.md conformance lint.
//
// Four cases, one per check, all reading SPEC.md from the repo root (the suite runs from
// there, like citelint):
//
//  (1) HEADINGS — every `## ` line fully matches `^## [a-z][a-z0-9-]*$` and every `### `
//      line fully matches `^### [a-z][a-z0-9-]*$`, nothing else on those lines. That is
//      SPEC's own observable convention. The H2 NAMES are then compared against the
//      pinned 19-name list of the sections this SPEC has today — a missing section, a
//      renamed one or an extra one is a finding. That half is a DRIFT PIN and nothing
//      more; pinned_h2_names() says so plainly and why.
//  (2) BULLET KEYS — every top-level bullet (a line matching `^- \*\*`) has the form
//      `- **kebab-key** — ` (a real em dash U+2014, one space each side) then text, and
//      the key is unique across the whole file. A top-level `- ` line that is not a
//      `- **` bullet has no place in this format and fails here too. Nested (indented)
//      bullets elaborate their parent claim: no key form, no label of their own.
//  (3) SPEC# ANCHORS — every `SPEC#<key>` reference in the tracked tree resolves to a
//      real anchor of SPEC.md: one of its `- **key** —` law bullets, or one of its `## `
//      H2 slugs. It replaced (2026-12-13, dev-4) the provenance-label check, whose
//      authority was RULES.md — see every_spec_key_reference_resolves_to_a_spec_anchor
//      for the whole exchange, including where that check's useful half is enforced now.
//  (4) ANCHORS — every `SPEC.md#<slug>` reference anywhere in the tracked tree resolves
//      to a heading slug of this file. The tracked list is read the way citelint reads
//      it (git ls-files -z; a directory walk stands in when git is absent; third_party/
//      is out of scope in both).
//
// A missing SPEC.md is a FAILURE in every case that reads it — never a silent pass.
//
// CRLF note: SPEC.md carries CRLF line endings; every line is read with one trailing CR
// stripped, so "nothing else on the line" means nothing beyond the platform's carriage
// return.
//
// Case count: 4. Suite name `speclint` checked against every existing suite name: no
// existing suite contains it, and no case name below contains another suite's word (the
// filter is a substring of suite + "." + name). Reference comments in this file are
// written `SPEC.md#<slug>` and `SPEC#<key>` WITH the angle brackets, so cases (3) and
// (4) do not read a comment here as a live reference.

#include "core/compat/win_posix.hpp"
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

// The full text of one file, empty when unreadable (same contract as citelint's read_all).
std::string read_all(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Split into lines, one trailing CR stripped from each (the file is CRLF), and the
// phantom empty final line of a trailing newline dropped.
std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t nl = text.find('\n', pos);
    std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    out.push_back(std::move(line));
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
  }
  if (!out.empty() && out.back().empty() && !text.empty() && text.back() == '\n')
    out.pop_back();
  return out;
}

bool starts_with(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::size_t count_occurrences(const std::string& s, const std::string& needle) {
  std::size_t n = 0;
  std::size_t pos = 0;
  while ((pos = s.find(needle, pos)) != std::string::npos) {
    ++n;
    pos += needle.size();
  }
  return n;
}

// The 19 H2 sections SPEC.md has today (measured: `Select-String -Path SPEC.md -Pattern
// '^## '` on 2026-12-13). DRIFT PIN, not an order law: it guards SPEC.md against an
// accidental structural edit — a section dropped, a heading reworded out of the kebab
// grammar, a section added that nobody named — and it imposes NO order on SPEC.md. The
// comparison below is set membership in both directions; the order this list is written
// in is the order the sections happen to stand in, and reordering SPEC.md does not make
// this case red. Same standing as the door census pin in
// src/tests/test_projectsvc.cpp:546: a count of what the surface IS, so a change to the
// surface must be a change someone chose.
const std::vector<std::string>& pinned_h2_names() {
  static const std::vector<std::string> set = {"product",
                                               "stack",
                                               "entry-points",
                                               "files",
                                               "surface",
                                               "endpoints",
                                               "ui",
                                               "behaviour",
                                               "deploy",
                                               "done",
                                               "gates",
                                               "image-studio",
                                               "project-studio",
                                               "audio-studio",
                                               "memory",
                                               "sessions",
                                               "board",
                                               "toolchain",
                                               "not-doing"};
  return set;
}

// GitHub-style slug of a heading line's text: lowercase, spaces to hyphens, everything
// outside [a-z0-9-_] dropped. The kebab headings of this file pass through unchanged.
std::string slugify(const std::string& heading_text) {
  std::string out;
  for (char c : heading_text) {
    if (c == ' ') {
      out.push_back('-');
      continue;
    }
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalnum(u) != 0 || c == '-' || c == '_')
      out.push_back(static_cast<char>(std::tolower(u)));
  }
  return out;
}

// Every heading slug of SPEC.md (every level): the target set of check (4).
std::vector<std::string> spec_heading_slugs(const std::vector<std::string>& lines) {
  std::vector<std::string> slugs;
  for (const std::string& ln : lines) {
    std::size_t hashes = 0;
    while (hashes < ln.size() && hashes < 6 && ln[hashes] == '#')
      ++hashes;
    if (hashes == 0 || hashes >= ln.size() || ln[hashes] != ' ')
      continue;
    slugs.push_back(slugify(ln.substr(hashes + 1)));
  }
  return slugs;
}

// Every `- **key** — ` law bullet of SPEC.md: the anchor set of the `SPEC#<key>` form,
// together with the H2 slugs. An H3 slug is deliberately NOT an anchor here: `SPEC#<key>`
// names a LAW, and a subsection heading names a place. (Check (4)'s older `SPEC.md#<slug>`
// form resolves against any heading level — the key form is the stricter of the two.)
std::vector<std::string> spec_law_bullet_keys(const std::vector<std::string>& lines) {
  static const std::regex bullet(R"(^- \*\*([a-z][a-z0-9-]*)\*\* — .*)");
  std::vector<std::string> keys;
  for (const std::string& ln : lines) {
    std::smatch m;
    if (std::regex_match(ln, m, bullet))
      keys.push_back(m[1].str());
  }
  return keys;
}

// The tracked text surfaces, read the way citelint reads them: `git ls-files -z` is the
// authority, and where git is absent (it is, on this box) the directory walk of the same
// roots stands in; third_party/ is out of scope in both. A root that is not there is
// skipped, not crashed on; a walk error is a FINDING, never a silent pass. Shared by
// cases (3) and (4) so the two lints cannot drift apart on what "tracked" means.
std::vector<std::string> tracked_text_files(std::vector<std::string>& walk_findings) {
  std::vector<std::string> files;
  std::vector<std::string> tracked;
  if (FILE* p = popen("git ls-files -z", "r")) {
    char buf[65536];
    std::string acc;
    std::size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0)
      acc.append(buf, n);
    if (pclose(p) == 0) {
      std::size_t pos = 0;
      while (pos < acc.size()) {
        const std::size_t z = acc.find('\0', pos);
        const std::size_t end = (z == std::string::npos) ? acc.size() : z;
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
      std::error_code rec_ec;
      if (!std::filesystem::is_directory(root, rec_ec) || rec_ec)
        continue;
      std::filesystem::recursive_directory_iterator it(
          root, std::filesystem::directory_options::skip_permission_denied, rec_ec);
      if (rec_ec) {
        walk_findings.push_back("speclint: cannot walk root \"" + root + "\": " +
                                rec_ec.message());
        continue;
      }
      const std::filesystem::recursive_directory_iterator end;
      for (; it != end;) {
        const std::filesystem::directory_entry e = *it;
        std::error_code reg_ec;
        const bool regular = std::filesystem::is_regular_file(e.path(), reg_ec);
        if (reg_ec) {
          walk_findings.push_back("speclint: cannot stat \"" + e.path().generic_string() +
                                  "\": " + reg_ec.message());
        } else if (regular) {
          const std::string rel = e.path().generic_string();
          if (rel.find("third_party") == std::string::npos)
            files.push_back(rel);
        }
        it.increment(rec_ec);
        if (rec_ec) {
          walk_findings.push_back("speclint: walk of \"" + root + "\" failed: " +
                                  rec_ec.message());
          break;
        }
      }
    }
  } else {
    for (const std::string& f : tracked) {
      if (f.find("third_party/") != std::string::npos)
        continue;
      files.push_back(f);
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}

} // namespace

// (1) The heading law: every `## `/`### ` line is a lowercase kebab slug with nothing
//     else on it; the H2 NAMES match the pinned 19-name drift list (membership both
//     ways, order not checked).
FLEET_CASE(speclint,
           every_heading_line_is_a_lowercase_kebab_slug_and_the_h2_names_match_the_pinned_list) {
  FLEET_CHECK(std::filesystem::exists("SPEC.md"));
  const std::string text = read_all("SPEC.md");
  FLEET_CHECK(!text.empty());
  const std::vector<std::string> lines = split_lines(text);
  static const std::regex h2_slug(R"(^## [a-z][a-z0-9-]*$)");
  static const std::regex h3_slug(R"(^### [a-z][a-z0-9-]*$)");
  std::vector<std::string> failures;
  std::vector<std::string> h2s;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string& ln = lines[i];
    if (starts_with(ln, "### ")) {
      if (!std::regex_match(ln, h3_slug))
        failures.push_back("SPEC.md:" + std::to_string(i + 1) +
                           ": H3 line is not a bare lowercase kebab slug: " + ln);
    } else if (starts_with(ln, "## ")) {
      if (!std::regex_match(ln, h2_slug))
        failures.push_back("SPEC.md:" + std::to_string(i + 1) +
                           ": H2 line is not a bare lowercase kebab slug: " + ln);
      else
        h2s.push_back(ln.substr(3));
    }
  }
  // Membership, both directions — no order law. See pinned_h2_names().
  const std::vector<std::string>& expected = pinned_h2_names();
  for (const std::string& w : expected)
    if (std::find(h2s.begin(), h2s.end(), w) == h2s.end())
      failures.push_back("H2 section '" + w +
                         "' of the pinned list is missing from SPEC.md (drift pin: a "
                         "section dropped, renamed, or reworded out of the kebab grammar)");
  for (const std::string& g : h2s)
    if (std::find(expected.begin(), expected.end(), g) == expected.end())
      failures.push_back("H2 section '" + g +
                         "' is not on the pinned list (drift pin: a section added, or one "
                         "renamed — name it in the list only if the change was chosen)");
  for (const std::string& f : failures)
    std::fprintf(stderr, "speclint: %s\n", f.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}

// (2) The bullet-key law: every top-level bullet is `- **kebab-key** — ` with a real em
//     dash U+2014, one space each side, then text; keys unique across the file; and a
//     top-level `- ` line that is not a `- **` bullet has no place in R-15's format.
FLEET_CASE(speclint, every_top_level_bullet_carries_a_unique_well_formed_key) {
  FLEET_CHECK(std::filesystem::exists("SPEC.md"));
  const std::string text = read_all("SPEC.md");
  FLEET_CHECK(!text.empty());
  const std::vector<std::string> lines = split_lines(text);
  static const std::regex bullet(R"(^- \*\*([a-z][a-z0-9-]*)\*\* — \S.*)");
  std::vector<std::string> failures;
  std::map<std::string, std::size_t> seen; // key -> first line carrying it
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string& ln = lines[i];
    if (!starts_with(ln, "- "))
      continue;
    if (!starts_with(ln, "- **")) {
      failures.push_back("SPEC.md:" + std::to_string(i + 1) +
                         ": top-level bullet is not a `- **key** — ` bullet: " + ln);
      continue;
    }
    std::smatch m;
    if (!std::regex_match(ln, m, bullet)) {
      failures.push_back("SPEC.md:" + std::to_string(i + 1) +
                         ": malformed bullet key form (need `- **kebab-key** — ` with one "
                         "space each side of a real em dash, then text): " +
                         ln.substr(0, 60));
      continue;
    }
    const std::string key = m[1].str();
    const auto it = seen.find(key);
    if (it != seen.end())
      failures.push_back("SPEC.md:" + std::to_string(i + 1) + ": duplicate bullet key '" + key +
                         "' (first at line " + std::to_string(it->second) + ")");
    else
      seen.emplace(key, i + 1);
  }
  for (const std::string& f : failures)
    std::fprintf(stderr, "speclint: %s\n", f.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}

// (3) The SPEC# anchor law: every `SPEC#<key>` reference in the tracked tree resolves to a
//     real anchor of SPEC.md — one of its `- **key** — ` law bullets, or one of its `## `
//     H2 slugs. This REPLACED the provenance-label check (2026-12-13). That check's
//     authority was RULES.md R-15, a file the operator deleted and this repo's quarantine
//     voids (handoff/lead.md), so the suite had no standing to demand one label per
//     top-level bullet; the useful half of what labels guarded — claims traceable to real
//     files — is already enforced, with standing, by citelint over SPEC.md's own cites.
//     What this case enforces instead is authority this repo does have: a reference in code
//     points at something that exists. It bites on first run, which is the point.
FLEET_CASE(speclint, every_spec_key_reference_resolves_to_a_spec_anchor) {
  FLEET_CHECK(std::filesystem::exists("SPEC.md"));
  const std::string text = read_all("SPEC.md");
  FLEET_CHECK(!text.empty());
  const std::vector<std::string> lines = split_lines(text);

  // The anchor set: every law bullet key, plus every H2 section slug. An H3 slug is NOT an
  // anchor here — `SPEC#<key>` names a law or a top-level section, not a subsection.
  std::set<std::string> anchors;
  const std::vector<std::string> law_keys = spec_law_bullet_keys(lines);
  anchors.insert(law_keys.begin(), law_keys.end());
  for (const std::string& ln : lines)
    if (ln.rfind("## ", 0) == 0)
      anchors.insert(slugify(ln.substr(3)));

  std::vector<std::string> walk_findings;
  const std::vector<std::string> files = tracked_text_files(walk_findings);

  std::vector<std::string> failures;
  for (const std::string& w : walk_findings)
    failures.push_back(w);
  // A scan that read nothing is a red case, not a green one: this suite has already shipped
  // a lint that passed by opening zero files, so the floor is asserted, not assumed.
  if (files.empty())
    failures.push_back("speclint: scanned zero tracked files — the anchor case cannot pass "
                       "on an empty scan");

  const std::regex ref(R"(SPEC#([a-z][a-z0-9-]*))");
  for (const std::string& f : files) {
    const std::string body = read_all(f);
    std::string::const_iterator at = body.cbegin();
    std::smatch m;
    while (at < body.cend() && std::regex_search(at, body.cend(), m, ref)) {
      const std::string key = m[1].str();
      if (anchors.find(key) == anchors.end())
        failures.push_back(f + ": SPEC#" + key +
                           " resolves to no law bullet and no H2 slug");
      at = m.suffix().first;
    }
  }
  for (const std::string& msg : failures)
    std::fprintf(stderr, "speclint: %s\n", msg.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}

// (4) The anchor law: every SPEC.md#<slug> reference in the tracked tree resolves to a
//     heading slug of SPEC.md.
FLEET_CASE(speclint, every_spec_md_anchor_reference_resolves_to_a_heading_slug) {
  FLEET_CHECK(std::filesystem::exists("SPEC.md"));
  const std::string text = read_all("SPEC.md");
  FLEET_CHECK(!text.empty());
  const std::vector<std::string> lines = split_lines(text);
  const std::vector<std::string> slugs = spec_heading_slugs(lines);
  const std::set<std::string> slug_set(slugs.begin(), slugs.end());
  // The tracked list, read the way citelint reads it: git ls-files -z is the authority;
  // the directory walk stands in when git is absent. third_party/ is out of scope in
  // both. Unlike citelint, every tracked file is scanned (an anchor reference may sit
  // in any text file, extension or not).
  std::vector<std::string> files;
  std::vector<std::string> walk_findings; // walk errors are findings, not a dead case
  {
    std::vector<std::string> tracked;
    if (FILE* p = popen("git ls-files -z", "r")) {
      char buf[65536];
      std::string acc;
      std::size_t n = 0;
      while ((n = std::fread(buf, 1, sizeof buf, p)) > 0)
        acc.append(buf, n);
      if (pclose(p) == 0) {
        std::size_t pos = 0;
        while (pos < acc.size()) {
          const std::size_t z = acc.find('\0', pos);
          const std::size_t end = (z == std::string::npos) ? acc.size() : z;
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
        // A root that is not there is skipped, not crashed on: the iterator's
        // constructor throws on a missing root, and `specs` is not in this tree.
        // The error_code overloads keep an unreadable entry a finding, not a death.
        std::error_code rec_ec;
        if (!std::filesystem::is_directory(root, rec_ec) || rec_ec)
          continue;
        std::filesystem::recursive_directory_iterator it(
            root, std::filesystem::directory_options::skip_permission_denied, rec_ec);
        if (rec_ec) {
          walk_findings.push_back(
              "speclint: cannot walk root \"" + root + "\": " + rec_ec.message());
          continue;
        }
        const std::filesystem::recursive_directory_iterator end;
        for (; it != end;) {
          const std::filesystem::directory_entry e = *it;
          std::error_code reg_ec;
          const bool regular = std::filesystem::is_regular_file(e.path(), reg_ec);
          if (reg_ec) {
            walk_findings.push_back("speclint: cannot stat \"" + e.path().generic_string() +
                                    "\": " + reg_ec.message());
          } else if (regular) {
            const std::string rel = e.path().generic_string();
            if (rel.find("third_party") == std::string::npos)
              files.push_back(rel);
          }
          it.increment(rec_ec);
          if (rec_ec) {
            walk_findings.push_back(
                "speclint: walk of \"" + root + "\" failed: " + rec_ec.message());
            break;
          }
        }
      }
    } else {
      for (const std::string& f : tracked) {
        if (f.find("third_party/") != std::string::npos)
          continue;
        files.push_back(f);
      }
    }
  }
  std::sort(files.begin(), files.end());
  static const std::regex anchor(R"(SPEC\.md#([a-z0-9-]+))");
  std::vector<std::string> failures;
  failures.insert(failures.end(), walk_findings.begin(), walk_findings.end());
  for (const std::string& f : files) {
    const std::string body = read_all(f);
    for (auto it = std::sregex_iterator(body.begin(), body.end(), anchor),
              end = std::sregex_iterator();
         it != end; ++it) {
      const std::string slug = (*it)[1].str();
      if (slug_set.find(slug) == slug_set.end())
        failures.push_back(f + ": dangling anchor SPEC.md#" + slug +
                           " (no such heading slug in SPEC.md)");
    }
  }
  for (const std::string& f : failures)
    std::fprintf(stderr, "speclint: %s\n", f.c_str());
  FLEET_CHECK_EQ(failures.size(), 0u);
}
