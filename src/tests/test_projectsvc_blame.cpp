// src/tests/test_projectsvc_blame.cpp — the blame door's pins. The kernel under
// it carries its own suite (test_gitcore_blame.cpp); this file pins the DOOR:
// the shape it answers, the revs it walks, the path it refuses without, and the
// words it gives when the path never stood. Harness and fixture builder are the
// projectsvc suite's own, copied so this door is witnessed over the same wire.

#include "servers/projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/test.hpp"

#include "gitcore/objects.h"
#include "gitcore/refs.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;
namespace projsvc = fleet::projsvc;

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/prjbl-" + tag) {
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    FLEET_CHECK(!ec);
  }
  ~Scratch() {
    std::error_code ec;
    fs::remove_all(base, ec);
  }
};

// A commit of `files` over `parents` at epoch `secs`; returns its hex. Copied
// from the projectsvc suite's builder so both doors walk the same object shape.
std::string make_commit(const std::string& gitdir,
                        const std::vector<std::pair<std::string, std::string>>& files,
                        const std::vector<std::string>& parents, std::int64_t secs) {
  std::string why;
  std::map<std::string, std::string> blobs; // full path -> blob hex
  for (const auto& f : files) {
    gc::ObjectId id;
    if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Blob, f.second, id, why)) {
      FLEET_CHECK_EQ("blob[" + f.first + "]: " + why, "blob[" + f.first + "]: no why given");
      return {};
    }
    blobs[f.first] = id.to_hex();
  }
  std::set<std::string> dirs;
  for (const auto& kv : blobs) {
    std::size_t pos = kv.first.find('/');
    while (pos != std::string::npos) {
      dirs.insert(kv.first.substr(0, pos));
      pos = kv.first.find('/', pos + 1);
    }
  }
  std::vector<std::string> ordered(dirs.rbegin(), dirs.rend());
  std::sort(ordered.begin(), ordered.end(), [](const std::string& a, const std::string& b) {
    const std::size_t da = std::count(a.begin(), a.end(), '/');
    const std::size_t db = std::count(b.begin(), b.end(), '/');
    if (da != db)
      return da > db;
    return a > b;
  });
  std::map<std::string, std::string> dir_hex;
  auto write_tree = [&](const std::string& dir) -> bool {
    const std::string tag = "tree[" + (dir.empty() ? std::string("root") : dir) + "]: ";
    std::vector<gc::TreeEntry> entries;
    std::set<std::string> seen;
    const std::string pref = dir.empty() ? "" : dir + "/";
    auto add_entry = [&](const std::string& path) {
      if (path.rfind(pref, 0) != 0)
        return;
      const std::string rest = path.substr(pref.size());
      const std::size_t slash = rest.find('/');
      const std::string seg = rest.substr(0, slash);
      if (!seen.insert(seg).second)
        return;
      gc::TreeEntry e;
      e.name = seg;
      if (slash == std::string::npos) {
        e.mode = "100644";
        e.id = gc::ObjectId(blobs[path]);
      } else {
        e.mode = "40000";
        const auto it = dir_hex.find(pref + seg);
        if (it == dir_hex.end())
          return;
        e.id = gc::ObjectId(it->second);
      }
      entries.push_back(e);
    };
    for (const auto& kv : blobs)
      add_entry(kv.first);
    for (const std::string& d : ordered) {
      if (d.rfind(pref, 0) == 0 && d != dir && d.substr(pref.size()).find('/') == std::string::npos)
        add_entry(d);
    }
    std::sort(entries.begin(), entries.end(), [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
      return gc::treeEntryCompare(a, b) < 0;
    });
    gc::TreeObject t;
    t.entries = entries;
    std::string content;
    if (!gc::treeSerialize(t, content, why)) {
      FLEET_CHECK_EQ(tag + why, tag + "no why given");
      return false;
    }
    gc::ObjectId id;
    if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Tree, content, id, why)) {
      FLEET_CHECK_EQ(tag + why, tag + "no why given");
      return false;
    }
    dir_hex[dir] = id.to_hex();
    return true;
  };
  if (!write_tree(""))
    return {};
  gc::CommitObject c;
  c.tree = gc::ObjectId(dir_hex[""]);
  for (const std::string& p : parents)
    c.parents.push_back(gc::ObjectId(p));
  c.author = gc::Person{"Tester", "tester@fleet.invalid", secs, "+0000"};
  c.committer = c.author;
  c.message = "commit at " + std::to_string(secs);
  std::string bytes;
  if (!gc::commitSerialize(c, bytes, why)) {
    FLEET_CHECK_EQ(why, "no why given");
    return {};
  }
  gc::ObjectId id;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Commit, bytes, id, why)) {
    FLEET_CHECK_EQ(why, "no why given");
    return {};
  }
  return id.to_hex();
}

struct Harness {
  Scratch scratch;
  projsvc::Store store;
  fleet::httpsrv::Server srv;
  int port = 0;
  explicit Harness(const std::string& tag)
      : scratch(tag), store(projsvc::Store::Paths{fs::path(scratch.base + "/registry.json")}) {
    projsvc::register_doors(srv, store);
  }
  void start() {
    FLEET_CHECK(srv.start(0).ok());
    port = srv.chosen_port();
    FLEET_CHECK(port > 0);
  }
  ~Harness() { srv.stop(); }
};

struct Resp {
  int status = 0;
  fleet::Json body;
  std::string raw;
};

Resp parse_resp(const fleet::httpclient::ClientResponse& r) {
  Resp out;
  out.status = r.status;
  out.raw = r.body;
  fleet::Json::ParseErr pe;
  const std::optional<fleet::Json> j = fleet::Json::parse(r.body, &pe);
  out.body = j.has_value() ? *j : fleet::Json{};
  return out;
}

Resp api_get(int port, const std::string& path) {
  fleet::httpclient::ClientResponse r;
  const fleet::Result tr = fleet::httpclient::get("127.0.0.1", port, path, r, 5000);
  FLEET_CHECK(tr.ok());
  return parse_resp(r);
}

Resp api_post(int port, const std::string& path, const std::string& body) {
  fleet::httpclient::ClientResponse r;
  const fleet::Result tr =
      fleet::httpclient::post("127.0.0.1", port, path, r, 5000, body, "application/json");
  FLEET_CHECK(tr.ok());
  return parse_resp(r);
}

// A directory as JSON-safe text: Windows paths carry backslashes, and a lone
// backslash in a JSON string is an invalid escape ("\U" is not \u). The door
// takes the path however the wire carries it; the fixture sends slashes.
std::string json_dir(const std::string& p) {
  std::string o = p;
  std::replace(o.begin(), o.end(), '\\', '/');
  return o;
}

std::string str_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
}

std::int64_t int_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_number()) ? v->as_int64() : -1;
}

bool has_key(const fleet::Json& j, const char* key) { return j.find(key) != nullptr; }

// A bare studio repo with `files` at one commit and a second commit over it.
// Both commits are returned; the ref stands at the second.
struct TwoCommitRepo {
  Scratch scratch;
  std::string dir;
  std::string first, second;
  explicit TwoCommitRepo(const std::string& tag,
                         const std::vector<std::pair<std::string, std::string>>& f1,
                         const std::vector<std::pair<std::string, std::string>>& f2)
      : scratch(tag) {
    dir = scratch.base + "/repo";
    FLEET_CHECK(gc::initBare(dir, "main"));
    std::vector<std::string> no_parents;
    first = make_commit(dir, f1, no_parents, 1700000001);
    FLEET_CHECK(!first.empty());
    std::vector<std::string> parents{first};
    second = make_commit(dir, f2, parents, 1700000002);
    FLEET_CHECK(!second.empty());
    gc::Repository r(dir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(second)));
  }
};

} // namespace

FLEET_CASE(projectsvc, the_blame_door_attributes_each_line_to_the_commit_that_changed_it) {
  Harness h("blame");
  h.start();
  const TwoCommitRepo repo("blame-attr", {{"a.txt", "one\ntwo\nthree\n"}},
                           {{"a.txt", "ONE\ntwo\nthree\n"}});
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Blame Repo\", \"dir\": \"" + json_dir(repo.dir) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  const Resp r = api_get(h.port, "/api/project/blame?id=blame-repo&path=a.txt");
  FLEET_CHECK_EQ(r.status, 200);
  const fleet::Json* rows = r.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array());
  FLEET_CHECK(rows != nullptr && rows->as_array().size() == 3);
  if (rows != nullptr && rows->as_array().size() == 3) {
    const fleet::Json& l1 = rows->as_array()[0];
    const fleet::Json& l2 = rows->as_array()[1];
    const fleet::Json& l3 = rows->as_array()[2];
    FLEET_CHECK_EQ(str_at(l1, "commit"), repo.second);
    FLEET_CHECK_EQ(int_at(l1, "line"), static_cast<std::int64_t>(1));
    FLEET_CHECK_EQ(str_at(l2, "commit"), repo.first);
    FLEET_CHECK_EQ(str_at(l3, "commit"), repo.first);
    FLEET_CHECK_EQ(int_at(l3, "line_in_commit"), static_cast<std::int64_t>(3));
  }
  const fleet::Json* commits = r.body.find("commits");
  FLEET_CHECK(commits != nullptr && commits->is_array() && commits->as_array().size() == 2);
  if (commits != nullptr && commits->as_array().size() == 2) {
    // Oldest first: the commit that added the file stands before the one that
    // changed a line of it.
    FLEET_CHECK_EQ(str_at(commits->as_array()[0], "oid"), repo.first);
    FLEET_CHECK_EQ(str_at(commits->as_array()[1], "oid"), repo.second);
    FLEET_CHECK_EQ(str_at(commits->as_array()[0], "subject"), std::string("commit at 1700000001"));
  }
  FLEET_CHECK(!has_key(r.body, "words"));
}

FLEET_CASE(projectsvc, the_blame_door_says_a_path_that_never_stood_is_absent_not_wrong) {
  Harness h("blame-absent");
  h.start();
  const TwoCommitRepo repo("blame-absent-repo", {{"a.txt", "one\n"}}, {{"a.txt", "two\n"}});
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Blame Absent\", \"dir\": \"" + json_dir(repo.dir) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp r = api_get(h.port, "/api/project/blame?id=blame-absent&path=ghost.txt");
  FLEET_CHECK_EQ(r.status, 200);
  const fleet::Json* rows = r.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array() && rows->as_array().empty());
  FLEET_CHECK(str_at(r.body, "words").find("does not stand") != std::string::npos);
}

FLEET_CASE(projectsvc, the_blame_door_names_the_path_it_needs_got) {
  Harness h("blame-nopath");
  h.start();
  const TwoCommitRepo repo("blame-nopath-repo", {{"a.txt", "one\n"}}, {{"a.txt", "two\n"}});
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Blame No Path\", \"dir\": \"" + json_dir(repo.dir) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp r = api_get(h.port, "/api/project/blame?id=blame-no-path");
  FLEET_CHECK(r.status != 200);
  FLEET_CHECK(str_at(r.body, "message").find("no path") != std::string::npos);
}

FLEET_CASE(projectsvc, the_blame_door_keeps_old_lines_their_true_commit_when_lines_shift) {
  Harness h("blame-shift");
  h.start();
  const TwoCommitRepo repo("blame-shift-repo", {{"a.txt", "one\ntwo\nthree\n"}},
                           {{"a.txt", "zero\none\ntwo\nthree\n"}});
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Blame Shift\", \"dir\": \"" + json_dir(repo.dir) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp r = api_get(h.port, "/api/project/blame?id=blame-shift&path=a.txt");
  FLEET_CHECK_EQ(r.status, 200);
  const fleet::Json* rows = r.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->as_array().size() == 4);
  if (rows != nullptr && rows->as_array().size() == 4) {
    FLEET_CHECK_EQ(str_at(rows->as_array()[0], "commit"), repo.second);
    for (int i = 1; i < 4; ++i)
      FLEET_CHECK_EQ(str_at(rows->as_array()[static_cast<std::size_t>(i)], "commit"), repo.first);
    FLEET_CHECK_EQ(int_at(rows->as_array()[1], "line_in_commit"), static_cast<std::int64_t>(1));
    FLEET_CHECK_EQ(int_at(rows->as_array()[3], "line_in_commit"), static_cast<std::int64_t>(3));
  }
}