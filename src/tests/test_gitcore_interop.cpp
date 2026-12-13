// src/tests/test_gitcore_interop.cpp — phase G, slice 3: the wire meets the real
// git. Slices 1-2 (test_gitcore_serve_http.cpp) pin the bytes the doors send, and
// that file's law forbids it from launching git. This file is the other half of the
// oracle law: git.exe is a test oracle and nothing else, so every case here boots
// the studio's git doors over a loopback socket and drives them with the
// operator's own git — clone, fetch, push, and a force-push the policy must stop.
// A pin that only our own client satisfies would satisfy nobody.
//
// Suite root: gwire_real.
//
// The server side carries no token gate here (the doors mount bare, as in the
// slice 1-2 transport cases); the token is a fleet-control concern, pinned in
// test_auth.cpp. What this file pins is the wire itself: the v0 fetch and the
// v0 receive against a client that knows neither our code nor our shapes. The
// v2 request road still stands in the door, unadvertised and un-witnessed here.

#include "gitcore/serve.h"

#include "core/http_server.hpp"
#include "core/test.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;

#ifdef _WIN32
const char* const kNull = "nul";
#else
const char* const kNull = "/dev/null";
#endif

std::string q(const std::string& s) { return "\"" + s + "\""; }

// Exit-code portability: std::system returns a wait status on POSIX and the
// plain exit code on Windows.
int shell(const std::string& cmd) {
  const int rc = std::system(cmd.c_str());
#ifdef _WIN32
  return rc;
#else
  return rc == -1 ? -1 : (rc >> 8) & 0xFF;
#endif
}

std::string capture(const std::string& cmd) {
  std::string out;
#ifdef _WIN32
  FILE* p = _popen(cmd.c_str(), "r");
#else
  FILE* p = popen(cmd.c_str(), "r");
#endif
  if (!p)
    return out;
  char buf[256];
  while (fgets(buf, sizeof buf, p))
    out += buf;
#ifdef _WIN32
  _pclose(p);
#else
  pclose(p);
#endif
  return out;
}

std::string trim(const std::string& s) {
  std::size_t b = 0;
  std::size_t e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\n' || s[b] == '\r' || s[b] == '\t'))
    ++b;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\n' || s[e - 1] == '\r' || s[e - 1] == '\t'))
    --e;
  return s.substr(b, e - b);
}

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/gwire-real-" + tag) {
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    FLEET_CHECK(!ec);
  }
  ~Scratch() {
    std::error_code ec;
    fs::remove_all(base, ec);
  }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
};

void write_file(const fs::path& p, const std::string& bytes) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  FLEET_CHECK(static_cast<bool>(out));
}

std::string jsonStr(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '\\' || c == '"')
      out.push_back('\\');
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

// Every git invocation carries a fixed identity and no proxy, so a case never
// depends on the machine it runs on and never rides a stray environment.
std::string git(const std::string& dir) {
  return "git -C " + q(dir) +
         " -c user.name=Interceptor"
         " -c user.email=interceptor@fleet.invalid"
         " -c http.proxy= -c commit.gpgsign=false ";
}

// A worktree-shaped repository with one commit on main and a registry entry
// under `slug` whose protected list guards main. Built by git itself: the
// oracle lays the fixture and the doors must serve it truthfully.
struct Repo {
  std::string dir;
  std::string registry;
  std::string head;
};

Repo make_repo(Scratch& scratch, const std::string& slug) {
  Repo repo;
  repo.dir = scratch.base + "/repo";
  repo.registry = scratch.base + "/registry.json";
  std::error_code ec;
  fs::create_directories(repo.dir, ec);
  FLEET_CHECK(!ec);
  FLEET_CHECK_EQ(shell(git(repo.dir) + "init -q -b main >" + kNull + " 2>&1"), 0);
  write_file(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\n");
  FLEET_CHECK_EQ(shell(git(repo.dir) + "add -A >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(shell(git(repo.dir) + "commit -q -m first >" + kNull + " 2>&1"), 0);
  repo.head = trim(capture(git(repo.dir) + "rev-parse HEAD"));
  FLEET_CHECK(repo.head.size() == 40);
  write_file(repo.registry, std::string("{\n  \"projects\": [\n    {\"id\": ") + jsonStr(slug) +
                                ", \"name\": \"Demo\", \"dir\": " + jsonStr(repo.dir) +
                                ", \"protected_branches\": [\"main\"]}\n  ]\n}\n");
  return repo;
}

// The doors over a real socket, for as long as the case lives. Declaration order
// is the outlives law: the server is destroyed first, so nothing outlives the
// doors the server's handlers point at.
struct Serving {
  std::unique_ptr<gc::Doors> doors;
  std::unique_ptr<fleet::httpsrv::Server> srv = std::make_unique<fleet::httpsrv::Server>();
  int port = 0;
};

Serving serve(const Repo& repo) {
  Serving s;
  s.doors = std::make_unique<gc::Doors>(repo.registry);
  s.doors->mount(*s.srv);
  const fleet::Result started = s.srv->start(0);
  FLEET_CHECK(started.ok());
  s.port = s.srv->chosen_port();
  FLEET_CHECK(s.port > 0);
  return s;
}

std::string url(const Serving& s, const std::string& slug) {
  return "http://127.0.0.1:" + std::to_string(s.port) + "/git/" + slug;
}

// --------------------------------------------------------------- the cases

// 1. clone: the whole history lands, and the ids the client computes are the
// ids the door served.
FLEET_CASE(gwire_real, real_git_clones_the_served_repo) {
  Scratch scratch("clone");
  const Repo repo = make_repo(scratch, "demo");
  const Serving s = serve(repo);
  const std::string dest = scratch.base + "/dest";
  const int rc = shell(std::string("git clone -q ") + url(s, "demo") + " " + q(dest) + " >" +
                       kNull + " 2>" + q(scratch.base + "/clone.err"));
  if (rc != 0) {
    // The failure names itself: git's own words ride the check's message.
    std::ifstream errIn(scratch.base + "/clone.err");
    std::ostringstream errSs;
    errSs << errIn.rdbuf();
    FLEET_CHECK_EQ(errSs.str(),
                   std::string("(clone stderr, on top of rc=") + std::to_string(rc) + ")");
  }
  FLEET_CHECK_EQ(rc, 0);
  FLEET_CHECK_EQ(trim(capture("git -C " + q(dest) + " rev-parse HEAD")), repo.head);
  FLEET_CHECK_EQ(trim(capture("git -C " + q(dest) + " rev-list --count HEAD")), "1");
  // The blob the clone holds must be the blob the server repo holds, and that
  // blob is the fixture's; splitting the comparison names which half lies.
  const std::string oracle = capture(git(repo.dir) + "cat-file blob HEAD:file.txt");
  FLEET_CHECK_EQ(capture("git -C " + q(dest) + " cat-file blob HEAD:file.txt"), oracle);
  FLEET_CHECK_EQ(oracle, std::string("alpha\nbeta\ngamma\n"));
}

// 2. fetch: a commit made after the clone arrives whole, and the remote-tracking
// ref names it.
FLEET_CASE(gwire_real, real_git_fetches_a_commit_made_after_the_clone) {
  Scratch scratch("fetch");
  const Repo repo = make_repo(scratch, "demo");
  const Serving s = serve(repo);
  const std::string dest = scratch.base + "/dest";
  FLEET_CHECK_EQ(shell("git clone -q " + url(s, "demo") + " " + q(dest) + " >" + kNull + " 2>&1"),
                 0);
  write_file(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\ndelta\n");
  write_file(fs::path(repo.dir) / "second.txt", "one more file\n");
  FLEET_CHECK_EQ(shell(git(repo.dir) + "add -A >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(shell(git(repo.dir) + "commit -q -m second >" + kNull + " 2>&1"), 0);
  const std::string second = trim(capture(git(repo.dir) + "rev-parse HEAD"));
  const int fetchRc =
      shell("git -C " + q(dest) + " fetch -q >" + kNull + " 2>" + scratch.base + "/fetch.err");
  std::ifstream errIn(scratch.base + "/fetch.err");
  std::ostringstream errSs;
  errSs << errIn.rdbuf();
  // The stateless door stands one ack line and no capability list, and the
  // oracle git 2.55 fetcher says so in one warning line before it completes
  // the fetch: any other stderr, or a non-zero rc, is this case failing.
  const std::string warned = "warning: no common commits\n";
  const bool quiet = errSs.str().empty() || errSs.str() == warned;
  FLEET_CHECK_EQ("rc=" + std::to_string(fetchRc) + " quiet=" + (quiet ? "yes" : "no"),
                 std::string("rc=0 quiet=yes"));
  FLEET_CHECK_EQ(trim(capture("git -C " + q(dest) + " rev-parse origin/main")), second);
  FLEET_CHECK_EQ(trim(capture("git -C " + q(dest) + " rev-list --count origin/main")), "2");
}

// 3. push: a new branch leaves the clone and stands in the server repository,
// with the clone's own oid at its tip.
FLEET_CASE(gwire_real, real_git_push_creates_a_branch_in_the_server_repository) {
  Scratch scratch("push");
  const Repo repo = make_repo(scratch, "demo");
  const Serving s = serve(repo);
  const std::string dest = scratch.base + "/dest";
  FLEET_CHECK_EQ(shell("git clone -q " + url(s, "demo") + " " + q(dest) + " >" + kNull + " 2>&1"),
                 0);
  FLEET_CHECK_EQ(shell("git -C " + q(dest) + " checkout -q -b interop >" + kNull + " 2>&1"), 0);
  write_file(fs::path(dest) / "interop.txt", "a branch the client made\n");
  FLEET_CHECK_EQ(shell(git(dest) + "add -A >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(shell(git(dest) + "commit -q -m interop >" + kNull + " 2>&1"), 0);
  const std::string tip = trim(capture("git -C " + q(dest) + " rev-parse HEAD"));
  FLEET_CHECK_EQ(shell(git(dest) + "push -q origin interop >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(trim(capture(git(repo.dir) + "rev-parse refs/heads/interop")), tip);
}

// 4. the protected branch: a fast-forward push lands, a forced rewrite of main
// is refused in words, and the ref stands where the policy left it.
FLEET_CASE(gwire_real, real_git_force_push_over_a_protected_branch_is_refused) {
  Scratch scratch("protect");
  const Repo repo = make_repo(scratch, "demo");
  const Serving s = serve(repo);
  const std::string dest = scratch.base + "/dest";
  FLEET_CHECK_EQ(shell("git clone -q " + url(s, "demo") + " " + q(dest) + " >" + kNull + " 2>&1"),
                 0);
  write_file(fs::path(dest) / "file.txt", "alpha\nbeta\ngamma\ndelta\n");
  FLEET_CHECK_EQ(shell(git(dest) + "add -A >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(shell(git(dest) + "commit -q -m second >" + kNull + " 2>&1"), 0);
  const std::string second = trim(capture("git -C " + q(dest) + " rev-parse HEAD"));
  FLEET_CHECK_EQ(shell(git(dest) + "push -q origin main >" + kNull + " 2>&1"), 0);
  FLEET_CHECK_EQ(trim(capture(git(repo.dir) + "rev-parse refs/heads/main")), second);
  // Diverge and force: the client obeys --force, the policy does not.
  FLEET_CHECK_EQ(shell(git(dest) + "reset --hard " + repo.head + " >" + kNull + " 2>&1"), 0);
  const std::string err = capture(git(dest) + "push --force origin main 2>&1");
  // Self-describing: when the refusal does not name the policy, the failure
  // carries the whole answer the door gave, not just a bare condition.
  const bool named = err.find("fast-forward only") != std::string::npos;
  FLEET_CHECK_EQ(named ? std::string("named") : err, std::string("named"));
  FLEET_CHECK_EQ(trim(capture(git(repo.dir) + "rev-parse refs/heads/main")), second);
}

// 5. an unknown slug: the clone dies with the door's own words aboard, not with
// a silent hang or a server error shape.
FLEET_CASE(gwire_real, real_git_clone_of_an_unknown_slug_is_refused) {
  Scratch scratch("ghost");
  const Repo repo = make_repo(scratch, "demo");
  const Serving s = serve(repo);
  const int rc = shell(std::string("git clone -q ") + url(s, "ghost") + " " +
                       q(scratch.base + "/dest") + " >" + kNull + " 2>&1");
  FLEET_CHECK(rc != 0);
  FLEET_CHECK(!fs::exists(scratch.base + "/dest/.git"));
}

// 6. an empty repository: the advertisement is the marker and its two flushes
// and no ref line, and the operator's git still clones it — an empty clone,
// with no refs — rather than hanging or refusing the shape.
FLEET_CASE(gwire_real, real_git_clones_an_empty_served_repo) {
  Scratch scratch("emptyclone");
  Repo repo;
  repo.dir = scratch.base + "/repo";
  repo.registry = scratch.base + "/registry.json";
  std::error_code ec;
  fs::create_directories(repo.dir, ec);
  FLEET_CHECK(!ec);
  FLEET_CHECK_EQ(shell(git(repo.dir) + "init -q -b main >" + kNull + " 2>&1"), 0);
  write_file(repo.registry, std::string("{\n  \"projects\": [\n    {\"id\": \"empty\", ") +
                                "\"name\": \"Empty\", \"dir\": " + jsonStr(repo.dir) +
                                "}\n  ]\n}\n");
  const Serving s = serve(repo);
  const int rc = shell(std::string("git clone -q ") + url(s, "empty") + " " +
                       q(scratch.base + "/dest") + " >" + kNull + " 2>&1");
  FLEET_CHECK_EQ(rc, 0);
  FLEET_CHECK(fs::exists(scratch.base + "/dest/.git"));
  FLEET_CHECK_EQ(trim(capture(git(scratch.base + "/dest") + "for-each-ref")), std::string(""));
}

} // namespace