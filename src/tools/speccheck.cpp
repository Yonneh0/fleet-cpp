// src/tools/speccheck.cpp — the footprint instrument: it diffs each SPEC's
// `## files` / `## surface` / `## endpoints` tables against the tree and
// reports FACTS, never a verdict — MISSING (a declared path absent from the
// disk) and UNDECLARED (a source or web file the table does not declare).
// Scope follows the ruling: the SPEC `## files` preamble names what the
// table intentionally omits — portability shims (src/core/compat/**) and
// internal files that own no door, page, seam, contract, or build door
// (src/core internals, tool-internal headers, service cores behind their
// host rows). Those files are reported RULED-OUT, never UNDECLARED; a file
// outside the ruled trees is judged by the table alone.
// Usage: speccheck [<SPEC.md> ...]   (default: SPEC.md). Wiring it into a
// gate is a gate change; this tool reports.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

// Split a markdown table row on '|', trimming cells and dropping the empty edge cells.
static std::vector<std::string> cells(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : line) {
    if (c == '|') { out.push_back(trim(cur)); cur.clear(); }
    else cur.push_back(c);
  }
  if (!out.empty() && out.front().empty()) out.erase(out.begin());
  if (!out.empty() && out.back().empty()) out.pop_back();
  return out;
}

static bool is_separator(const std::vector<std::string>& c) {
  if (c.empty()) return false;
  for (const auto& cell : c)
    for (char ch : cell)
      if (ch != '-' && ch != ':' && ch != ' ') return false;
  return true;
}

static bool has_ext(const fs::path& p, const std::vector<std::string>& exts) {
  std::string e = p.extension().string();
  for (const auto& x : exts) if (e == x) return true;
  return false;
}

// The SPEC `## files` preamble's ruled omissions, mechanical:
//   - portability shims: everything under src/core/compat/
//   - src/core internals: undeclared files under src/core/
//   - tool-internal headers: headers under src/tools/
//   - service cores behind their host rows: undeclared files under src/servers/
// A file in none of these trees is judged by the table alone.
static bool ruled_out(const std::string& rel) {
  if (rel.rfind("src/core/compat/", 0) == 0) return true;
  if (rel.rfind("src/core/", 0) == 0) return true;
  if (rel.rfind("src/servers/", 0) == 0) return true;
  if (rel.rfind("src/tools/", 0) == 0) {
    static const std::vector<std::string> hdrs{".hpp", ".h", ".hh", ".hxx"};
    for (const auto& h : hdrs)
      if (rel.size() >= h.size() &&
          rel.compare(rel.size() - h.size(), h.size(), h) == 0)
        return true;
  }
  return false;
}

int main(int argc, char** argv) {
  std::vector<fs::path> specs;
  for (int i = 1; i < argc; ++i) specs.emplace_back(argv[i]);
  if (specs.empty()) specs.emplace_back("SPEC.md");

  const std::vector<std::string> src_exts{".cpp", ".hpp", ".h", ".c", ".cc"};
  const std::vector<std::string> web_exts{".js", ".mjs", ".html", ".css", ".ts"};

  for (const auto& spec : specs) {
    std::cout << "speccheck: " << spec.string() << "\n";
    if (!fs::exists(spec)) { std::cout << "  SPEC FILE ABSENT\n"; continue; }
    fs::path root = fs::path(spec).parent_path();
    if (root.empty()) root = fs::path(".");

    std::vector<std::string> declared;
    int n_surface = 0, n_endpoints = 0;
    bool have_files = false, have_surface = false, have_endpoints = false;

    std::ifstream in(spec);
    std::string line;
    int section = 0;  // 0 none, 1 files, 2 surface, 3 endpoints
    while (std::getline(in, line)) {
      std::string t = trim(line);
      if (t.rfind("## ", 0) == 0) {
        std::string h = t.substr(3);
        section = 0;
        if (h == "files") { section = 1; have_files = true; }
        else if (h == "surface") { section = 2; have_surface = true; }
        else if (h == "endpoints") { section = 3; have_endpoints = true; }
        continue;
      }
      if (section == 0 || t.empty() || t[0] != '|') continue;
      auto c = cells(line);
      if (is_separator(c)) continue;
      if (section == 1) {
        if (!c.empty() && (c[0] == "path" || c[0] == "Path")) continue;  // header row
        if (!c.empty() && !c[0].empty()) declared.push_back(c[0]);
      } else if (section == 2) {
        if (!c.empty() && c[0] == "kind") continue;
        if (c.size() >= 2) ++n_surface;
      } else {
        if (!c.empty() && c[0] == "class") continue;
        if (c.size() >= 2) ++n_endpoints;
      }
    }

    std::cout << "  ## files declared: " << declared.size()
              << (have_files ? "" : "   (NO ## files SECTION)") << "\n";
    std::cout << "  ## surface rows:   " << n_surface
              << (have_surface ? "" : "   (NO ## surface SECTION)") << "\n";
    std::cout << "  ## endpoints rows: " << n_endpoints
              << (have_endpoints ? "" : "   (NO ## endpoints SECTION)") << "\n";

    int missing = 0;
    for (const auto& d : declared) {
      if (!fs::exists(root / d)) { std::cout << "  MISSING: " << d << "\n"; ++missing; }
    }

    std::vector<std::string> undeclared;
    std::vector<std::pair<fs::path, const std::vector<std::string>*>> dirs;
    dirs.emplace_back(fs::path("src"), &src_exts);
    dirs.emplace_back(fs::path("web"), &web_exts);
    for (const auto& [dir, exts] : dirs) {
      fs::path base = root / dir;
      if (!fs::exists(base)) continue;
      for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied), end;
           it != end; ++it) {
        const auto& p = it->path();
        if (!it->is_regular_file() || !has_ext(p, *exts)) continue;
        std::string rel = fs::relative(p, root).generic_string();
        bool found = false;
        // A declared entry that names a directory covers everything under it:
        // the table declares libraries and vendor bundles as units ("src/gitcore",
        // "web/vendor/"), and their files are the unit's internals, not separate
        // surface. Exact match first, then every ancestor directory of the file.
        for (const auto& d : declared) {
          if (d == rel) { found = true; break; }
          std::string dir = d;
          while (!dir.empty() && dir.back() == '/') dir.pop_back();
          if (rel.size() > dir.size() && rel.compare(0, dir.size(), dir) == 0 &&
              rel[dir.size()] == '/') { found = true; break; }
        }
        if (!found) undeclared.push_back(rel);
      }
    }
    std::sort(undeclared.begin(), undeclared.end());
    std::vector<std::string> ruled;
    std::vector<std::string> findings;
    for (const auto& u : undeclared)
      (ruled_out(u) ? ruled : findings).push_back(u);
    for (const auto& u : ruled) std::cout << "  RULED-OUT: " << u << "\n";
    for (const auto& u : findings) std::cout << "  UNDECLARED: " << u << "\n";

    std::cout << "  facts: missing=" << missing << " undeclared=" << findings.size()
              << " ruled-out=" << ruled.size() << "\n";
  }
  std::cout << "speccheck reports facts, never a verdict.\n";
  return 0;
}
