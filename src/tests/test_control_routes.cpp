// test_control_routes.cpp — the N5 route census for fleet-control's own surface.
//
// control_server.cpp carries main() and is never a fleet-test input (the Makefile's
// main-TU law, the same one that keeps memoryd.cpp out), so the census cannot call
// the registrations — it reads the TU as text and measures what the daemon would
// register. The reference census below is HAND-LISTED, not generated: a generated
// pin (parse-and-compare-to-itself) is a tautology that can never fail, and the
// failures worth catching are exactly the silent ones — N1 removed /mcp and N3
// removed /api/op without anything objecting. A hand-list fails in BOTH directions:
// a removed route misses from the census, and an unlisted new route appears in the
// source with no pin — either way a human must look and update the census on
// purpose. That cost is the feature: adding a route SHOULD make a human decide
// where it is written down.
//
// Scan law: every line is cut at its first "//" before matching, so a commented-out
// registration does not count as registered (the red-witness for this pin works by
// commenting one route out). String literals carrying "//" would truncate their
// line early; no route literal in this TU contains one, and if a future path ever
// did, the census fails loudly rather than passing silently.
//
// The run must happen from the repo root (the gate runs ./build/fleet-test there);
// a missing source file fails the case with a message, never passes silently.
//
// Surface covered: the eight direct srv.route doors (control_server.cpp:692-753),
// the four door-table mounts and the git prefix mount (:759-767), the configsvc
// doors (:782), and the static fallback (:784). The studios' internal door tables
// are pinned by their own suites (projectsvc's doors() per specs/conformance_matrix.md
// §A); this census covers what fleet-control itself registers.

#include "core/test.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// The census source, read with line comments cut. ok=false when the file cannot
// be opened (the suite must run from the repo root).
std::vector<std::string> scanned_lines(bool& ok) {
  std::ifstream in("src/servers/control_server.cpp");
  ok = static_cast<bool>(in);
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line)) {
    const std::size_t cut = line.find("//");
    if (cut != std::string::npos)
      line.resize(cut);
    lines.push_back(line);
  }
  return lines;
}

std::string join(const std::vector<std::string>& v) {
  std::ostringstream os;
  for (std::size_t i = 0; i < v.size(); ++i) {
    if (i)
      os << "; ";
    os << v[i];
  }
  return os.str();
}

std::string whole_text(const std::vector<std::string>& lines) {
  std::ostringstream os;
  for (const std::string& line : lines)
    os << line << "\n";
  return os.str();
}

std::size_t count_occurrences(const std::string& hay, const std::string& needle) {
  std::size_t n = 0;
  for (std::size_t at = hay.find(needle); at != std::string::npos;
       at = hay.find(needle, at + needle.size()))
    ++n;
  return n;
}

} // namespace

FLEET_CASE(controlsrv, the_eight_direct_routes_match_the_hand_census) {
  // Hand census measured 2026-12-11 (N5): every srv.route path control_server.cpp
  // registers. The law this pin serves: a route may not appear or vanish without a
  // human updating this list (specs/conformance_matrix.md §A).
  const std::vector<std::string> census = {
      "/api/board",  "/api/system",        "/api/peers",        "/api/monitor",
      "/api/events", "/api/memory/claims", "/api/memory/trace", "/api/memory/op"};
  bool ok = false;
  const std::vector<std::string> lines = scanned_lines(ok);
  FLEET_CHECK(ok && "cannot open src/servers/control_server.cpp - run from the repo root");

  std::vector<std::string> parsed;
  for (const std::string& line : lines) {
    const std::string needle = "srv.route(\"";
    std::size_t at = 0;
    while ((at = line.find(needle, at)) != std::string::npos) {
      const std::size_t open = at + needle.size();
      const std::size_t close = line.find('"', open);
      if (close == std::string::npos)
        break; // malformed line: the set comparison below fails loudly, not silently
      parsed.emplace_back(line.substr(open, close - open));
      at = close + 1;
    }
  }
  std::vector<std::string> got = parsed;
  std::sort(got.begin(), got.end());
  std::vector<std::string> want = census;
  std::sort(want.begin(), want.end());
  // Sorted-multiset equality, so the failure prints BOTH lists: a lost route names
  // itself in the diff, and so does an unlisted new one (the drift-loud law - see
  // the file header).
  FLEET_CHECK_EQ(join(got), join(want));
}

FLEET_CASE(controlsrv, the_mount_surface_is_the_four_tables_git_and_statics) {
  // The mounts control_server performs, spelled as they stand: each exactly once,
  // and no other mount riding along - the generic counters equal the named ones, so
  // a fifth door table or a second git mount fails here instead of hiding.
  bool ok = false;
  const std::vector<std::string> lines = scanned_lines(ok);
  FLEET_CHECK(ok && "cannot open src/servers/control_server.cpp - run from the repo root");
  const std::string text = whole_text(lines);
  FLEET_CHECK_EQ(count_occurrences(text, "fleet::projsvc::register_doors(srv"), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "fleet::imgsvc::register_doors(srv"), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "fleet::voicesvc::register_doors(srv"), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "fleet::configsvc::register_doors(srv"), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "studio->git->mount(srv)"), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "srv.set_static_dir("), 1u);
  FLEET_CHECK_EQ(count_occurrences(text, "register_doors("), 4u);
  FLEET_CHECK_EQ(count_occurrences(text, "->mount("), 1u);
}

FLEET_CASE(controlsrv, the_retired_n1_n3_surface_stays_absent) {
  // The regression lock for the two removals this tree learned: N1 took /mcp and
  // its tool machinery out of fleet-control (the door belongs to memoryd now);
  // N3 took the named-ops surface (/api/op) out entirely. Reintroduction of any
  // of these tokens in control_server.cpp's CODE fails here by name. Mentions in
  // comments are cut by the scan law - the N1 law comment at :743-744 stays legal.
  bool ok = false;
  const std::vector<std::string> lines = scanned_lines(ok);
  FLEET_CHECK(ok && "cannot open src/servers/control_server.cpp - run from the repo root");
  const std::string text = whole_text(lines);
  const char* const retired[] = {"/mcp",        "/api/op",        "route_mcp", "route_op_surface",
                                 "tool_list",   "tools_call",     "tool_text", "kMcpProtocol",
                                 "kServerName", "kServerVersion", "OpSpec"};
  std::vector<std::string> found;
  for (const char* const tok : retired) {
    if (text.find(tok) != std::string::npos)
      found.emplace_back(tok);
  }
  // An empty list joins to the empty string: the comparison passes when nothing
  // retired reappeared, and a failure prints the tokens that did.
  FLEET_CHECK_EQ(join(found), std::string(""));
}