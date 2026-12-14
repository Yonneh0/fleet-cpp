// stalecheck.cpp — the build door's staleness oracle and clock, in C++.
//
// The release doors are scripts; everything they lean on is C++. This tool
// is what build-rel.bat leans on: it answers two questions a batch file
// cannot answer honestly on its own.
//
//   stalecheck <listfile> <objdir>
//       Reads one source path per line. For each, the object path is
//       <objdir>\<source with / and \ replaced by _>.obj. A source is
//       stale when its object is missing, when the source is newer than
//       its object, or when any dependency listed in the object's -MMD
//       dep file (<object>.d) is newer than the object. Stale entries are
//       printed as "<source> <object>", one per line, in list order.
//       Exit 0 when the scan ran — a scan that ran and found nothing is
//       a clean tree, and a scan that could not run says so on stderr
//       with a nonzero exit. The oracle failing must never read as
//       "nothing is stale".
//
//   stalecheck --moment
//       Prints the current UTC time as ISO-8601 seconds
//       (2026-12-13T21:04:05Z), the fleet's wire time. The version stamp
//       carries it; the batch door reads it from here so the door itself
//       needs no other clock.
//
// Stdlib only, no fleet headers: the door compiles it in one invocation
// and the tree it answers to is the tree being built.
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// One entry of the list file: a source path, trimmed.
struct Entry {
  std::string src;
};

std::vector<Entry> read_list(const std::filesystem::path& path) {
  std::vector<Entry> out;
  std::ifstream in(path);
  if (!in) {
    std::cerr << "stalecheck: cannot open list file " << path << "\n";
    std::exit(1);
  }
  std::string line;
  while (std::getline(in, line)) {
    // Trim trailing whitespace and any CR (a list written on Windows).
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t' ||
                             line.back() == '\r'))
      line.pop_back();
    if (line.empty())
      continue;
    out.push_back({line});
  }
  return out;
}

std::filesystem::path obj_for(const std::filesystem::path& src,
                              const std::filesystem::path& objdir) {
  std::string mangled = src.string();
  for (char& c : mangled)
    if (c == '/' || c == '\\')
      c = '_';
  return objdir / (mangled + ".obj");
}

// The dependencies a -MMD dep file names: the text after the first colon,
// backslash-continuations joined, split on whitespace.
std::vector<std::string> deps_of(const std::filesystem::path& dfile) {
  std::vector<std::string> deps;
  std::ifstream in(dfile);
  if (!in)
    return deps;
  std::string raw;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\\')
      raw += line.substr(0, line.size() - 1) + " ";
    else
      raw += line + " ";
  }
  const std::size_t colon = raw.find(':');
  if (colon == std::string::npos)
    return deps;
  std::istringstream rest(raw.substr(colon + 1));
  std::string dep;
  while (rest >> dep)
    deps.push_back(dep);
  return deps;
}

bool newer_than(const std::filesystem::path& p,
                const std::filesystem::file_time_type& t) {
  std::error_code ec;
  const auto mt = std::filesystem::last_write_time(p, ec);
  if (ec)
    return false; // a dep we cannot stat does not make the entry stale
  return mt > t;
}

bool is_stale(const std::filesystem::path& src,
              const std::filesystem::path& obj) {
  std::error_code ec;
  if (!std::filesystem::exists(obj, ec))
    return true;
  const auto obj_time = std::filesystem::last_write_time(obj, ec);
  if (ec)
    return true; // an object we cannot stat is as good as missing
  if (newer_than(src, obj_time))
    return true;
  std::filesystem::path dfile = obj;
  dfile += ".d";
  for (const std::string& dep : deps_of(dfile))
    if (newer_than(dep, obj_time))
      return true;
  return false;
}

int run_moment() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t tt = std::chrono::system_clock::to_time_t(now);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &tt);
#else
  gmtime_r(&tt, &utc);
#endif
  char buf[32];
  const int n = std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                              utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                              utc.tm_hour, utc.tm_min, utc.tm_sec);
  if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(buf)) {
    std::cerr << "stalecheck: moment formatting overflowed\n";
    return 1;
  }
  std::cout << buf << "\n";
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--moment")
    return run_moment();
  if (argc != 3) {
    std::cerr << "usage: stalecheck <listfile> <objdir>\n"
              << "       stalecheck --moment\n";
    return 2;
  }
  const std::filesystem::path listfile(argv[1]);
  const std::filesystem::path objdir(argv[2]);
  for (const Entry& e : read_list(listfile)) {
    const std::filesystem::path src(e.src);
    const std::filesystem::path obj = obj_for(src, objdir);
    if (is_stale(src, obj))
      std::cout << e.src << " " << obj.string() << "\n";
  }
  return 0;
}