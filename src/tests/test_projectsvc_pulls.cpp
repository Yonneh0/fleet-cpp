// src/tests/test_projectsvc_pulls.cpp — the pins the phase-F pull doors answer to.
//
// THE LAW OF THIS FILE (same as test_projectsvc.cpp and test_projectsvc_issues.cpp):
// every pin asserts an EMITTED string or an EMITTED record, never an intention.
// Refusal words are quoted as the doors speak them on the wire. The store shape is
// spec §3's layout tree (specs/project_studio_spec.md:106): <repo>/ols/pulls/<n>/
// record.json, numbered from 1 upward, and the `ols/` exclude rider the issues
// wrote is pinned here too — the studio's side files must never dirty the worktree
// they stand in.
//
// MERGE PINS MEASURE THE REPOSITORY, NOT THE MESSAGE. A merge door that says
// "merged" while the ref stands where it was would pass a message-only pin, so
// every style pin re-reads the ref through gitcore and the commit object behind
// it (parents and tree, not prose).
//
// Suite root: pulls_ (case names via FLEET_CASE(pulls, ...)).

#include "servers/projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/test.hpp"

#include "gitcore/objects.h"
#include "gitcore/refs.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace projsvc = fleet::projsvc;
namespace gc = ols::gitcore;

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/puls-" + tag) {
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

void write_file(const fs::path& p, const std::string& bytes) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  FLEET_CHECK(static_cast<bool>(out));
}

std::string read_file_str(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::ostringstream() << in.rdbuf()).str());
}

// A commit of `files` over `parents` at epoch `secs`; returns its hex. The same
// builder test_projectsvc.cpp carries, for the same reason: the doors read
// objects, and an object the fixture did not write is an object the pin cannot
// name. Named locals throughout — gcc 15 at -O2 flags braced temporaries.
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
      FLEET_CHECK_EQ(tag + "write: " + why, tag + "write: no why given");
      return false;
    }
    dir_hex[dir] = id.to_hex();
    return true;
  };
  for (const std::string& d : ordered) {
    if (!write_tree(d))
      return {};
  }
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

// A checked-out studio repository: worktree at <dir>, git dir at <dir>/.git,
// one commit on refs/heads/main, and the worktree standing on that commit.
struct Repo {
  Scratch scratch;
  std::string dir;
  std::string gitdir;
  std::string main_oid;
  explicit Repo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/work";
    std::error_code ec;
    fs::create_directories(dir, ec);
    FLEET_CHECK(!ec);
    gitdir = dir + "/.git";
    FLEET_CHECK(gc::initBare(gitdir, "main"));
    std::vector<std::pair<std::string, std::string>> files; // named locals, per make_commit
    files.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
    std::vector<std::string> no_parents;
    main_oid = make_commit(gitdir, files, no_parents, 3000);
    gc::Repository r(gitdir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(main_oid)));
    write_file(fs::path(dir) / "file.txt", "alpha\nbeta\ngamma\n");
    // The fixture asserts the state it claims by re-reading it (the law test_projectsvc
    // :236-242 states): a branch that did not stand would make every pin below pass
    // for the wrong reason.
    gc::ObjectId back;
    FLEET_CHECK(r.resolveRef("refs/heads/main", back) == gc::RefStatus::Ok);
    FLEET_CHECK(back.to_hex() == main_oid);
  }
  // A branch at `oid`, written and re-read.
  std::string branch(const std::string& name, const std::string& oid) {
    gc::Repository r(gitdir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/" + name, gc::ObjectId(oid)));
    gc::ObjectId back;
    FLEET_CHECK(r.resolveRef("refs/heads/" + name, back) == gc::RefStatus::Ok);
    FLEET_CHECK(back.to_hex() == oid);
    return oid;
  }
  // The oid a ref stands at now, or "" when it stands at nothing.
  std::string ref(const std::string& name) {
    gc::Repository r(gitdir);
    gc::ObjectId back;
    if (r.resolveRef("refs/heads/" + name, back) != gc::RefStatus::Ok)
      return {};
    return back.to_hex();
  }
  gc::CommitObject commit(const std::string& oid) {
    std::string err;
    gc::LooseObject lo;
    FLEET_CHECK(gc::looseObjectReadAt(gitdir + "/objects", gc::ObjectId(oid), lo, err));
    gc::CommitObject c;
    FLEET_CHECK(gc::commitParse(lo.content, c, err));
    return c;
  }
  void studio(const std::string& json_text) {
    write_file(fs::path(dir) / "ols" / "studio.json", json_text);
  }
};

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

// Register one project at `dir` and hand back its id.
std::string add_project(Harness& h, const std::string& dir, const std::string& name) {
  const fleet::Result a = h.store.add(name, fs::path(dir));
  FLEET_CHECK(a.ok());
  fleet::Json::ParseErr pe;
  std::optional<fleet::Json> reg =
      fleet::Json::parse(read_file_str(fs::path(h.scratch.base) / "registry.json"), &pe);
  FLEET_CHECK(reg.has_value());
  const fleet::Json* jproj = reg->find("projects");
  FLEET_CHECK(jproj != nullptr && jproj->is_array());
  for (const fleet::Json& e : jproj->as_array()) {
    const fleet::Json* jd = e.find("dir");
    if (jd != nullptr && jd->is_string() && jd->as_string() == dir) {
      const fleet::Json* ji = e.find("id");
      if (ji != nullptr && ji->is_string())
        return ji->as_string();
    }
  }
  FLEET_CHECK(false);
  return {};
}

std::string msg_of(const Resp& r) {
  const fleet::Json* jm = r.body.find("message");
  return (jm != nullptr && jm->is_string()) ? jm->as_string() : std::string();
}

std::string code_of(const Resp& r) {
  const fleet::Json* jc = r.body.find("code");
  return (jc != nullptr && jc->is_string()) ? jc->as_string() : std::string();
}

std::string str_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
}

std::int64_t int_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_number()) ? v->as_int64() : -1;
}

// The honesty quartet, the way the wire states it: all four words present, the
// message carrying the fact. Every refusal pin below runs this.
bool quartet_ok(const Resp& r) {
  if (r.status == 200)
    return false;
  for (const char* k : {"code", "message", "detail", "hint"}) {
    const fleet::Json* v = r.body.find(k);
    if (v == nullptr || !v->is_string())
      return false;
  }
  return !str_at(r.body, "message").empty();
}

// Open a pull through the door and hand back its number.
int open_pull(int port, const std::string& id, const std::string& head, const std::string& base,
              const std::string& title) {
  const Resp made =
      api_post(port, "/api/project/pulls?id=" + id,
               "{\"head\":\"" + head + "\",\"base\":\"" + base + "\",\"title\":\"" + title + "\"}");
  FLEET_CHECK_EQ(made.status, 200);
  FLEET_CHECK_EQ(code_of(made), "OK");
  const Resp list = api_get(port, "/api/project/pulls?id=" + id);
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* jl = list.body.find("pulls");
  FLEET_CHECK(jl != nullptr && jl->is_array());
  FLEET_CHECK(!jl->as_array().empty());
  return static_cast<int>(jl->as_array()[0].find("number")->as_int64());
}

// One approval through the approve door, for the cases whose merge is EXPECTED to
// go through. The studio asks for at least one before a merge lands — spec §5.8
// puts the project threshold at 1..n and §5.5 gates the merge button on it being
// met — so a bare merge is refused with words, and that refusal is pinned in its
// own case below rather than papered over here.
void approve_pull(int port, const std::string& id, int pull, const std::string& who) {
  const Resp r =
      api_post(port, "/api/project/pulls/approve?id=" + id + "&pull=" + std::to_string(pull),
               R"({"who":")" + who + R"("})");
  FLEET_CHECK_EQ(r.status, 200);
}

// A feature branch off main that touches a file of its own: clean to merge. The
// branch point's file.txt is carried at its own bytes so the branch only ADDS.
// Leaving it out would read as a deletion, and a deletion merged into a branch
// that edited the same file is a delete/modify conflict — which the merge door
// answers honestly rather than merging, so the case would stop being a clean one.
std::string clean_feature(Repo& r, const std::string& name) {
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
  files.emplace_back("side.txt", "on the side\n");
  std::vector<std::string> parents{r.main_oid};
  return r.branch(name, make_commit(r.gitdir, files, parents, 4000));
}

// ---------------------------------------------------------------------------
// Cases.
// ---------------------------------------------------------------------------

FLEET_CASE(pulls, numbers_run_from_one_and_the_record_stands_where_the_contract_says) {
  Harness h("num");
  Repo r("num-repo");
  const std::string id = add_project(h, r.dir, "Pulls Num");
  h.start();
  const std::string feat = clean_feature(r, "feat-one");
  (void)feat;
  const Resp first = api_post(h.port, "/api/project/pulls?id=" + id,
                              R"({"head":"feat-one","base":"main","title":"the first"})");
  FLEET_CHECK_EQ(first.status, 200);
  FLEET_CHECK_EQ(code_of(first), "OK");
  FLEET_CHECK(msg_of(first).find("opened pull 1: the first (feat-one into main)") == 0u);
  const std::string second = clean_feature(r, "feat-two");
  (void)second;
  const Resp made = api_post(h.port, "/api/project/pulls?id=" + id,
                             R"({"head":"feat-two","base":"main","title":"the second"})");
  FLEET_CHECK_EQ(made.status, 200);
  FLEET_CHECK(msg_of(made).find("opened pull 2:") == 0u);
  // The record stands where the contract says, and the number is the directory.
  FLEET_CHECK(fs::is_regular_file(fs::path(r.dir) / "ols" / "pulls" / "1" / "record.json"));
  FLEET_CHECK(fs::is_regular_file(fs::path(r.dir) / "ols" / "pulls" / "2" / "record.json"));
  const Resp list = api_get(h.port, "/api/project/pulls?id=" + id);
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* jl = list.body.find("pulls");
  FLEET_CHECK(jl != nullptr && jl->is_array());
  FLEET_CHECK_EQ(jl->as_array().size(), 2u);
  // Newest first: the list reads top-down.
  FLEET_CHECK_EQ(int_at(jl->as_array()[0], "number"), 2);
  FLEET_CHECK_EQ(int_at(jl->as_array()[1], "number"), 1);
}

FLEET_CASE(pulls, the_exclude_rider_covers_the_pulls_tree_once) {
  Harness h("excl");
  Repo r("excl-repo");
  const std::string id = add_project(h, r.dir, "Pulls Excl");
  h.start();
  clean_feature(r, "feat");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/pulls?id=" + id,
                          R"({"head":"feat","base":"main","title":"one"})")
                     .status,
                 200);
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/pulls?id=" + id,
                          R"({"head":"feat","base":"main","title":"dup"})")
                     .status,
                 400); // refused as a duplicate, and the rider still stands once
  const std::string ex = read_file_str(fs::path(r.dir) / ".git" / "info" / "exclude");
  int ols_lines = 0;
  std::istringstream in(ex);
  std::string line;
  while (std::getline(in, line)) {
    if (line == "ols/")
      ++ols_lines;
  }
  FLEET_CHECK_EQ(ols_lines, 1);
}

FLEET_CASE(pulls, approvals_comment_and_request_changes_are_three_different_records) {
  Harness h("appr");
  Repo r("appr-repo");
  const std::string id = add_project(h, r.dir, "Pulls Appr");
  h.start();
  clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "reviewed");
  const std::string q = "&pull=" + std::to_string(n);
  const Resp a = api_post(h.port, "/api/project/pulls/approve?id=" + id + q,
                          R"({"who":"ana","body":"looks right"})");
  FLEET_CHECK_EQ(a.status, 200);
  FLEET_CHECK(msg_of(a).find("approved pull " + std::to_string(n) + " as ana") == 0u);
  const Resp c = api_post(h.port, "/api/project/pulls/comment?id=" + id + q,
                          R"({"who":"bo","body":"a word"})");
  FLEET_CHECK_EQ(c.status, 200);
  FLEET_CHECK(msg_of(c).find("comment added to pull " + std::to_string(n)) == 0u);
  const Resp rc = api_post(h.port, "/api/project/pulls/request-changes?id=" + id + q,
                           R"({"who":"ana","body":"one more look"})");
  FLEET_CHECK_EQ(rc.status, 200);
  FLEET_CHECK(msg_of(rc).find("asked for changes on pull " + std::to_string(n)) == 0u);
  const Resp got = api_get(h.port, "/api/project/pulls/get?id=" + id + q);
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK_EQ(got.body.find("approvals")->as_array().size(), 2u);
  FLEET_CHECK_EQ(got.body.find("comments")->as_array().size(), 1u);
  const fleet::Json& first = got.body.find("approvals")->as_array()[0];
  FLEET_CHECK(str_at(first, "who") == "ana");
  FLEET_CHECK(str_at(first, "verdict") == "approve");
  FLEET_CHECK(str_at(first, "body") == "looks right");
  FLEET_CHECK(!str_at(first, "at").empty());
  FLEET_CHECK(str_at(first, "at").find('T') != std::string::npos); // ISO-8601, not an epoch
  const fleet::Json& last = got.body.find("approvals")->as_array()[1];
  FLEET_CHECK(str_at(last, "verdict") == "request-changes");
  const fleet::Json& comment = got.body.find("comments")->as_array()[0];
  FLEET_CHECK(str_at(comment, "who") == "bo");
  FLEET_CHECK(str_at(comment, "body") == "a word");
}

FLEET_CASE(pulls, ff_merge_moves_the_base_ref_and_marks_the_pull_merged) {
  Harness h("ff");
  Repo r("ff-repo");
  const std::string id = add_project(h, r.dir, "Pulls FF");
  h.start();
  const std::string feat = clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "fast");
  approve_pull(h.port, id, n, "ana"); // the threshold's floor is one, and it is met
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"ff"})");
  FLEET_CHECK_EQ(m.status, 200);
  FLEET_CHECK(msg_of(m).find("merged pull " + std::to_string(n) + ": feat into main (ff) at " +
                             feat) != std::string::npos);
  // The measurement, not the message: main stands at the head's oid now.
  FLEET_CHECK_EQ(r.ref("main"), feat);
  const Resp got =
      api_get(h.port, "/api/project/pulls/get?id=" + id + "&pull=" + std::to_string(n));
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK(str_at(got.body, "state") == "merged");
  FLEET_CHECK(str_at(*got.body.find("merge"), "style") == "ff");
  FLEET_CHECK(str_at(*got.body.find("merge"), "merge_commit") == feat);
  FLEET_CHECK(str_at(*got.body.find("merge"), "head_oid") == feat);
  // And the record on disk carries the same three oids.
  const std::string rec =
      read_file_str(fs::path(r.dir) / "ols" / "pulls" / std::to_string(n) / "record.json");
  FLEET_CHECK(rec.find("\"state\":\"merged\"") != std::string::npos);
  FLEET_CHECK(rec.find(feat) != std::string::npos);
}

FLEET_CASE(pulls, merge_commit_style_stands_one_commit_behind_two_parents) {
  Harness h("mc");
  Repo r("mc-repo");
  const std::string id = add_project(h, r.dir, "Pulls MC");
  h.start();
  // main moves after the branch point, so a fast-forward is not available.
  const std::string feat = clean_feature(r, "feat");
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "alpha\nBETA\ngamma\n");
  std::vector<std::string> parents{r.main_oid};
  const std::string main2 = make_commit(r.gitdir, files, parents, 5000);
  r.branch("main", main2);
  const int n = open_pull(h.port, id, "feat", "main", "two parents");
  approve_pull(h.port, id, n, "ana");
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"merge-commit"})");
  FLEET_CHECK_EQ(m.status, 200);
  FLEET_CHECK(msg_of(m).find("(merge-commit) at ") != std::string::npos);
  const std::string now = r.ref("main");
  FLEET_CHECK(now != main2);
  FLEET_CHECK(now != feat);
  const gc::CommitObject c = r.commit(now);
  FLEET_CHECK_EQ(c.parents.size(), 2u);
  FLEET_CHECK(c.parents[0].to_hex() == main2); // the target first
  FLEET_CHECK(c.parents[1].to_hex() == feat);  // then the head
  FLEET_CHECK(c.message.find("Merge ") == 0u); // gitcore's own words, not this door's
}

FLEET_CASE(pulls, squash_style_stands_one_commit_with_one_parent) {
  Harness h("sq");
  Repo r("sq-repo");
  const std::string id = add_project(h, r.dir, "Pulls SQ");
  h.start();
  const std::string feat = clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "squashed");
  approve_pull(h.port, id, n, "ana");
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"squash"})");
  FLEET_CHECK_EQ(m.status, 200);
  FLEET_CHECK(msg_of(m).find("(squash) at ") != std::string::npos);
  const std::string now = r.ref("main");
  FLEET_CHECK(now != r.main_oid);
  const gc::CommitObject c = r.commit(now);
  FLEET_CHECK_EQ(c.parents.size(), 1u);
  FLEET_CHECK(c.parents[0].to_hex() == r.main_oid);
  FLEET_CHECK(c.message.find("Squash ") == 0u);
  // The squashed tree is the merged tree: main brought nothing the branch had not.
  FLEET_CHECK(c.tree.to_hex() == r.commit(feat).tree.to_hex());
}

FLEET_CASE(pulls, a_conflict_answers_conflict_true_with_the_three_sides_and_moves_nothing) {
  Harness h("conf");
  Repo r("conf-repo");
  const std::string id = add_project(h, r.dir, "Pulls Conf");
  h.start();
  // Both sides rewrite the same line: no merge can settle it.
  std::vector<std::pair<std::string, std::string>> ours;
  ours.emplace_back("file.txt", "alpha\nOURS\ngamma\n");
  std::vector<std::string> parents{r.main_oid};
  const std::string main2 = make_commit(r.gitdir, ours, parents, 5000);
  r.branch("main", main2);
  std::vector<std::pair<std::string, std::string>> theirs;
  theirs.emplace_back("file.txt", "alpha\nTHEIRS\ngamma\n");
  const std::string feat = make_commit(r.gitdir, theirs, {r.main_oid}, 5100);
  r.branch("feat", feat);
  const int n = open_pull(h.port, id, "feat", "main", "conflicted");
  approve_pull(h.port, id, n, "ana"); // pay the threshold; the conflict is answered, not refused
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"merge-commit"})");
  FLEET_CHECK_EQ(m.status, 200); // answered, not refused: nothing was asked wrong
  const fleet::Json* jc = m.body.find("conflict");
  FLEET_CHECK(jc != nullptr && jc->is_bool() && jc->as_bool());
  FLEET_CHECK_EQ(int_at(m.body, "pull"), n);
  const fleet::Json* jf = m.body.find("files");
  FLEET_CHECK(jf != nullptr && jf->is_array());
  FLEET_CHECK_EQ(jf->as_array().size(), 1u);
  const fleet::Json& f = jf->as_array()[0];
  FLEET_CHECK(str_at(f, "path") == "file.txt");
  FLEET_CHECK(str_at(f, "kind") == "both-changed");
  FLEET_CHECK(str_at(f, "baseText") == "alpha\nbeta\ngamma\n");
  FLEET_CHECK(str_at(f, "oursText") == "alpha\nOURS\ngamma\n");
  FLEET_CHECK(str_at(f, "theirsText") == "alpha\nTHEIRS\ngamma\n");
  FLEET_CHECK(!str_at(f, "ours").empty());
  FLEET_CHECK(!str_at(f, "theirs").empty());
  FLEET_CHECK(!str_at(f, "base").empty());
  // Nothing moved and nothing was stored: the refusal-free answer left the world
  // exactly as the ask found it.
  FLEET_CHECK_EQ(r.ref("main"), main2);
  const Resp got =
      api_get(h.port, "/api/project/pulls/get?id=" + id + "&pull=" + std::to_string(n));
  FLEET_CHECK(str_at(got.body, "state") == "open");
}

// The conflict answer's hint asks the operator to "settle the paths the studio
// cannot settle, then ask for the merge again". These two cases pin that road:
// /pulls/resolve stands the settle on the record, the re-ask carries it into
// gitcore's resolution overload (merge.h:98-171), and the answer says which
// paths it took and which it never needed. The landed bytes are read back from
// the objects themselves — the world, not the words.
FLEET_CASE(pulls, a_resolved_conflict_lands_the_settled_bytes_and_names_the_path_took) {
  Harness h("res1");
  Repo r("res1-repo");
  const std::string id = add_project(h, r.dir, "Pulls Res1");
  h.start();
  std::vector<std::pair<std::string, std::string>> ours;
  ours.emplace_back("file.txt", "alpha\nOURS\ngamma\n");
  std::vector<std::string> parents{r.main_oid};
  const std::string main2 = make_commit(r.gitdir, ours, parents, 5000);
  r.branch("main", main2);
  std::vector<std::pair<std::string, std::string>> theirs;
  theirs.emplace_back("file.txt", "alpha\nTHEIRS\ngamma\n");
  const std::string feat = make_commit(r.gitdir, theirs, {r.main_oid}, 5100);
  r.branch("feat", feat);
  const int n = open_pull(h.port, id, "feat", "main", "resolvable");
  approve_pull(h.port, id, n, "ana");
  const Resp c1 =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"merge-commit"})");
  FLEET_CHECK_EQ(c1.status, 200);
  const fleet::Json* jc1 = c1.body.find("conflict");
  FLEET_CHECK(jc1 != nullptr && jc1->is_bool() && jc1->as_bool());
  // The settle: the exact bytes the settled blob is to carry.
  const Resp rs =
      api_post(h.port, "/api/project/pulls/resolve?id=" + id + "&pull=" + std::to_string(n),
               R"({"file":"file.txt","content":"alpha\nSETTLED\ngamma\n"})");
  FLEET_CHECK_EQ(rs.status, 200);
  // The re-ask: the same door, now carrying the standing resolution.
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"merge-commit"})");
  FLEET_CHECK_EQ(m.status, 200);
  const fleet::Json* jm = m.body.find("merged");
  FLEET_CHECK(jm != nullptr && jm->is_bool() && jm->as_bool());
  const std::string mc = str_at(m.body, "merge_commit");
  FLEET_CHECK(!mc.empty());
  const fleet::Json* jt = m.body.find("took");
  FLEET_CHECK(jt != nullptr && jt->is_array());
  bool took_named = false;
  if (jt != nullptr && jt->is_array()) {
    for (const fleet::Json& e : jt->as_array()) {
      if (e.is_string() && e.as_string() == "file.txt")
        took_named = true;
    }
  }
  FLEET_CHECK(took_named);
  // The base ref moved to the merge commit, and the landed tree carries the
  // settled bytes at the settled path.
  FLEET_CHECK_EQ(r.ref("main"), mc);
  const gc::CommitObject landed = r.commit(mc);
  std::string terr;
  gc::LooseObject tlo;
  FLEET_CHECK(gc::looseObjectReadAt(r.gitdir + "/objects", landed.tree, tlo, terr));
  gc::TreeObject tr;
  FLEET_CHECK(gc::treeParse(tlo.content, tr, terr));
  bool found = false;
  for (const gc::TreeEntry& e : tr.entries) {
    if (e.name == "file.txt") {
      found = true;
      std::string berr;
      gc::LooseObject blo;
      FLEET_CHECK(gc::looseObjectReadAt(r.gitdir + "/objects", e.id, blo, berr));
      FLEET_CHECK(blo.content == "alpha\nSETTLED\ngamma\n");
    }
  }
  FLEET_CHECK(found);
  const Resp got =
      api_get(h.port, "/api/project/pulls/get?id=" + id + "&pull=" + std::to_string(n));
  FLEET_CHECK(str_at(got.body, "state") == "merged");
}

FLEET_CASE(pulls, a_delete_settle_drops_the_path_and_an_unused_settle_is_spoken) {
  Harness h("res2");
  Repo r("res2-repo");
  const std::string id = add_project(h, r.dir, "Pulls Res2");
  h.start();
  std::vector<std::pair<std::string, std::string>> ours;
  ours.emplace_back("file.txt", "alpha\nOURS\ngamma\n");
  std::vector<std::string> parents{r.main_oid};
  const std::string main2 = make_commit(r.gitdir, ours, parents, 5000);
  r.branch("main", main2);
  std::vector<std::pair<std::string, std::string>> theirs;
  theirs.emplace_back("file.txt", "alpha\nTHEIRS\ngamma\n");
  const std::string feat = make_commit(r.gitdir, theirs, {r.main_oid}, 5100);
  r.branch("feat", feat);
  const int n = open_pull(h.port, id, "feat", "main", "dropped");
  approve_pull(h.port, id, n, "ana");
  // Settle the conflict away: the path does not stand. And settle a path the
  // merge will never stumble on — the answer must say so, not swallow it.
  const Resp rs =
      api_post(h.port, "/api/project/pulls/resolve?id=" + id + "&pull=" + std::to_string(n),
               R"({"file":"file.txt","delete":true})");
  FLEET_CHECK_EQ(rs.status, 200);
  const Resp ru =
      api_post(h.port, "/api/project/pulls/resolve?id=" + id + "&pull=" + std::to_string(n),
               R"({"file":"gone.txt","content":"never needed\n"})");
  FLEET_CHECK_EQ(ru.status, 200);
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"merge-commit"})");
  FLEET_CHECK_EQ(m.status, 200);
  const fleet::Json* jm = m.body.find("merged");
  FLEET_CHECK(jm != nullptr && jm->is_bool() && jm->as_bool());
  const std::string mc = str_at(m.body, "merge_commit");
  FLEET_CHECK(!mc.empty());
  const fleet::Json* ju = m.body.find("unused");
  FLEET_CHECK(ju != nullptr && ju->is_array());
  bool unused_named = false;
  if (ju != nullptr && ju->is_array()) {
    for (const fleet::Json& e : ju->as_array()) {
      if (e.is_string() && e.as_string() == "gone.txt")
        unused_named = true;
    }
  }
  FLEET_CHECK(unused_named);
  // The landed tree does not carry the dropped path.
  const gc::CommitObject landed = r.commit(mc);
  std::string terr;
  gc::LooseObject tlo;
  FLEET_CHECK(gc::looseObjectReadAt(r.gitdir + "/objects", landed.tree, tlo, terr));
  gc::TreeObject tr;
  FLEET_CHECK(gc::treeParse(tlo.content, tr, terr));
  for (const gc::TreeEntry& e : tr.entries) {
    FLEET_CHECK(e.name != "file.txt");
  }
}

FLEET_CASE(pulls, close_of_an_unmerged_branch_refuses_with_words_and_a_count) {
  Harness h("cls");
  Repo r("cls-repo");
  const std::string id = add_project(h, r.dir, "Pulls Close");
  h.start();
  // Two commits the base has not seen.
  const std::string f1 = clean_feature(r, "feat");
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("more.txt", "and more\n");
  const std::string f2 = make_commit(r.gitdir, files, {f1}, 4100);
  r.branch("feat", f2);
  const int n = open_pull(h.port, id, "feat", "main", "unmerged");
  const Resp closed =
      api_post(h.port, "/api/project/pulls/close?id=" + id + "&pull=" + std::to_string(n), "{}");
  FLEET_CHECK(quartet_ok(closed));
  FLEET_CHECK(msg_of(closed).find("carries 2 commit(s) the branch main has not seen") !=
              std::string::npos);
  FLEET_CHECK(msg_of(closed).find("pull " + std::to_string(n)) != std::string::npos);
  const Resp still =
      api_get(h.port, "/api/project/pulls/get?id=" + id + "&pull=" + std::to_string(n));
  FLEET_CHECK(str_at(still.body, "state") == "open");
}

FLEET_CASE(pulls, a_pull_whose_branch_is_fully_in_the_base_closes) {
  Harness h("clso");
  Repo r("clso-repo");
  const std::string id = add_project(h, r.dir, "Pulls CloseOk");
  h.start();
  const std::string feat = clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "then merged elsewhere");
  // The merge happens outside the pull (a `git merge` on the box would do the
  // same): the branch is fully in the base, so closing loses nothing.
  gc::Repository rep(r.gitdir);
  gc::RefUpdate u;
  u.name = "refs/heads/main";
  u.newOid = gc::ObjectId(feat);
  u.expectedOldOid = gc::ObjectId(r.main_oid);
  FLEET_CHECK(rep.commitRefs({u}));
  const Resp closed =
      api_post(h.port, "/api/project/pulls/close?id=" + id + "&pull=" + std::to_string(n), "{}");
  FLEET_CHECK_EQ(closed.status, 200);
  FLEET_CHECK(msg_of(closed).find("closed pull " + std::to_string(n)) == 0u);
  const Resp got =
      api_get(h.port, "/api/project/pulls/get?id=" + id + "&pull=" + std::to_string(n));
  FLEET_CHECK(str_at(got.body, "state") == "closed");
  // Closing what is closed says nothing new, and a merged pull is not closed.
  const Resp twice =
      api_post(h.port, "/api/project/pulls/close?id=" + id + "&pull=" + std::to_string(n), "{}");
  FLEET_CHECK_EQ(twice.status, 400);
  FLEET_CHECK(msg_of(twice).find("already closed") != std::string::npos);
}

FLEET_CASE(pulls, reopen_takes_a_closed_pull_back_and_refuses_what_is_not_closed) {
  Harness h("rop");
  Repo r("rop-repo");
  const std::string id = add_project(h, r.dir, "Pulls Reopen");
  h.start();
  clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "reopenable");
  const std::string q = "&pull=" + std::to_string(n);
  // An open pull does not reopen: the door says so rather than answering nothing.
  const Resp open_again = api_post(h.port, "/api/project/pulls/reopen?id=" + id + q, "{}");
  FLEET_CHECK(quartet_ok(open_again));
  FLEET_CHECK(msg_of(open_again).find("already open") != std::string::npos);
  // Put the branch into the base the way the close door demands, then close it.
  gc::Repository rep(r.gitdir);
  gc::RefUpdate u;
  u.name = "refs/heads/main";
  u.newOid = gc::ObjectId(r.ref("feat"));
  u.expectedOldOid = gc::ObjectId(r.main_oid);
  FLEET_CHECK(rep.commitRefs({u}));
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/pulls/close?id=" + id + q, "{}").status, 200);
  // And closed it comes back, record and all.
  const Resp back = api_post(h.port, "/api/project/pulls/reopen?id=" + id + q, "{}");
  FLEET_CHECK_EQ(back.status, 200);
  FLEET_CHECK(msg_of(back).find("reopened pull " + std::to_string(n)) == 0u);
  const Resp got = api_get(h.port, "/api/project/pulls/get?id=" + id + q);
  FLEET_CHECK(str_at(got.body, "state") == "open");
  // A merged pull does not reopen: a merge is not undone by a word.
  approve_pull(h.port, id, n, "ana");
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/pulls/merge?id=" + id + q, R"({"style":"ff"})").status, 200);
  const Resp merged = api_post(h.port, "/api/project/pulls/reopen?id=" + id + q, "{}");
  FLEET_CHECK(quartet_ok(merged));
  FLEET_CHECK(msg_of(merged).find("is merged; a merge is not undone by a word") !=
              std::string::npos);
  // A second pull, closed the same way, whose head branch then goes away: the
  // door refuses rather than writing back a record that could never merge.
  std::vector<std::pair<std::string, std::string>> more;
  more.emplace_back("second.txt", "the second one\n");
  const std::string feat2 = make_commit(r.gitdir, more, {r.ref("main")}, 6200);
  rep.writeLooseRef("refs/heads/feat-two", gc::ObjectId(feat2));
  const int m = open_pull(h.port, id, "feat-two", "main", "doomed");
  gc::RefUpdate w;
  w.name = "refs/heads/main";
  w.newOid = gc::ObjectId(feat2);
  w.expectedOldOid = gc::ObjectId(r.ref("main"));
  FLEET_CHECK(rep.commitRefs({w}));
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/pulls/close?id=" + id + "&pull=" + std::to_string(m), "{}")
          .status,
      200);
  const fs::path gone = fs::path(r.gitdir) / "refs" / "heads" / "feat-two";
  FLEET_CHECK(fs::exists(gone));
  std::error_code dec;
  fs::remove(gone, dec);
  FLEET_CHECK(!dec);
  FLEET_CHECK(!fs::exists(gone)); // the branch is truly gone, not merely unread
  const Resp vanished =
      api_post(h.port, "/api/project/pulls/reopen?id=" + id + "&pull=" + std::to_string(m), "{}");
  FLEET_CHECK(quartet_ok(vanished));
  FLEET_CHECK(msg_of(vanished).find("stands as no ref") != std::string::npos);
  FLEET_CHECK(msg_of(vanished).find("feat-two") != std::string::npos);
}

FLEET_CASE(pulls, merge_refuses_below_the_threshold_the_project_settings_ask_for) {
  Harness h("thr");
  Repo r("thr-repo");
  r.studio(R"({"approval_threshold":2})");
  const std::string id = add_project(h, r.dir, "Pulls Thr");
  h.start();
  const std::string feat = clean_feature(r, "feat");
  (void)feat;
  const int n = open_pull(h.port, id, "feat", "main", "needs two");
  const std::string q = "&pull=" + std::to_string(n);
  const Resp one = api_post(h.port, "/api/project/pulls/approve?id=" + id + q, R"({"who":"ana"})");
  FLEET_CHECK_EQ(one.status, 200);
  const Resp early = api_post(h.port, "/api/project/pulls/merge?id=" + id + q, R"({"style":"ff"})");
  FLEET_CHECK(quartet_ok(early));
  FLEET_CHECK(msg_of(early).find("asks for 2 approval(s) and this pull holds 1") !=
              std::string::npos);
  FLEET_CHECK_EQ(r.ref("main"), r.main_oid); // nothing moved on a refused merge
  const Resp two = api_post(h.port, "/api/project/pulls/approve?id=" + id + q, R"({"who":"bo"})");
  FLEET_CHECK_EQ(two.status, 200);
  const Resp late = api_post(h.port, "/api/project/pulls/merge?id=" + id + q, R"({"style":"ff"})");
  FLEET_CHECK_EQ(late.status, 200);
  FLEET_CHECK(msg_of(late).find("merged pull " + std::to_string(n)) == 0u);
}

FLEET_CASE(pulls, a_request_changes_verdict_blocks_the_merge_until_it_is_answered) {
  Harness h("blk");
  Repo r("blk-repo");
  r.studio(R"({"approval_threshold":1})");
  const std::string id = add_project(h, r.dir, "Pulls Blk");
  h.start();
  clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "blocked");
  const std::string q = "&pull=" + std::to_string(n);
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/pulls/approve?id=" + id + q, R"({"who":"ana"})").status, 200);
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/pulls/request-changes?id=" + id + q, R"({"who":"bo"})").status,
      200);
  const Resp blocked =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + q, R"({"style":"ff"})");
  FLEET_CHECK(quartet_ok(blocked));
  FLEET_CHECK(msg_of(blocked).find("a reviewer asked for changes") != std::string::npos);
  // The same reviewer approving again answers it.
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/pulls/approve?id=" + id + q, R"({"who":"bo"})").status, 200);
  const Resp through =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + q, R"({"style":"ff"})");
  FLEET_CHECK_EQ(through.status, 200);
}

FLEET_CASE(pulls, the_branch_list_carries_ahead_behind_default_and_protected) {
  Harness h("brl");
  Repo r("brl-repo");
  r.studio(R"({"default_branch":"main","protected":["feature"]})");
  const std::string id = add_project(h, r.dir, "Pulls Brl");
  h.start();
  const std::string feat = clean_feature(r, "feature");
  const Resp b = api_get(h.port, "/api/project/branches?id=" + id);
  FLEET_CHECK_EQ(b.status, 200);
  FLEET_CHECK(b.body.is_array());
  FLEET_CHECK_EQ(b.body.as_array().size(), 2u);
  for (const fleet::Json& row : b.body.as_array()) {
    const std::string nm = str_at(row, "name");
    if (nm == "main") {
      const fleet::Json* jd = row.find("default");
      FLEET_CHECK(jd != nullptr && jd->is_bool() && jd->as_bool());
      FLEET_CHECK_EQ(int_at(row, "ahead"), 0);
      FLEET_CHECK_EQ(int_at(row, "behind"), 0);
    } else if (nm == "feature") {
      const fleet::Json* jd = row.find("default");
      FLEET_CHECK(jd != nullptr && jd->is_bool() && !jd->as_bool());
      const fleet::Json* jp = row.find("protected");
      FLEET_CHECK(jp != nullptr && jp->is_bool() && jp->as_bool());
      FLEET_CHECK_EQ(int_at(row, "ahead"), 1); // the branch carries one commit
      FLEET_CHECK_EQ(int_at(row, "behind"), 0);
      FLEET_CHECK(str_at(row, "oid") == feat);
    } else {
      FLEET_CHECK(false); // a branch this fixture never named
    }
  }
}

FLEET_CASE(pulls, the_branch_list_pills_track_open_pulls_and_merges) {
  Harness h("pill");
  Repo r("pill-repo");
  const std::string id = add_project(h, r.dir, "Pulls Pill");
  h.start();
  clean_feature(r, "feat");
  auto pill_of = [&](const std::string& name) {
    const Resp b = api_get(h.port, "/api/project/branches?id=" + id);
    FLEET_CHECK_EQ(b.status, 200);
    for (const fleet::Json& row : b.body.as_array()) {
      if (str_at(row, "name") == name)
        return str_at(row, "status");
    }
    return std::string("<no row>");
  };
  FLEET_CHECK(pill_of("feat") == ""); // no pull yet, not stale, not protected
  const int n = open_pull(h.port, id, "feat", "main", "pill");
  FLEET_CHECK(pill_of("feat") == "open-pr");
  approve_pull(h.port, id, n, "ana");
  const Resp m =
      api_post(h.port, "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
               R"({"style":"ff"})");
  FLEET_CHECK_EQ(m.status, 200);
  FLEET_CHECK(pill_of("feat") == "merged"); // its commits are in the default branch now
  // A branch that DIVERGED — commits of its own, and commits the default has since
  // taken — is stale: neither merged nor open, and behind the default.
  std::vector<std::pair<std::string, std::string>> more;
  more.emplace_back("other.txt", "other\n");
  const std::string side = make_commit(r.gitdir, more, {r.main_oid}, 6100);
  gc::Repository rep(r.gitdir);
  FLEET_CHECK(rep.writeLooseRef("refs/heads/side", gc::ObjectId(side)));
  FLEET_CHECK(pill_of("side") == "stale");
}

FLEET_CASE(pulls, every_refusal_answers_the_quartet_and_names_its_next_step) {
  Harness h("quart");
  Repo r("quart-repo");
  const std::string id = add_project(h, r.dir, "Pulls Quart");
  h.start();
  clean_feature(r, "feat");
  const int n = open_pull(h.port, id, "feat", "main", "quartet");
  struct Case {
    const char* what;
    // true: the door answers GET, so the ask rides GET. Posting a read URL answers
    // 405 with an error body that carries no quartet at all, which would fail this
    // table for a reason that has nothing to do with the refusal being pinned.
    bool read;
    int status;
    std::string path;
    std::string body;
    std::string want;
  };
  const std::vector<Case> cases = {
      // The gate that answers an ask with no id is serve_post's own, ahead of the
      // registry lookup, so the fragment pinned here is the gate's words.
      {"no project id", false, 400, "/api/project/pulls",
       R"({"head":"feat","base":"main","title":"t"})", "needs the project id"},
      {"no pull number", false, 400, "/api/project/pulls/comment?id=" + id, R"({"body":"hi"})",
       "needs the pull request's number"},
      {"unreadable pull number", true, 400, "/api/project/pulls/get?id=" + id + "&pull=zero", "",
       "not one this door can carry"},
      {"unknown pull", true, 400, "/api/project/pulls/get?id=" + id + "&pull=99", "",
       "no pull request carries the number 99"},
      {"head branch that does not stand", false, 400, "/api/project/pulls?id=" + id,
       R"({"head":"ghost","base":"main","title":"t"})", "stands as no ref"},
      {"head and base the same", false, 400, "/api/project/pulls?id=" + id,
       R"({"head":"main","base":"main","title":"t"})",
       "does not run into the branch it comes from"},
      {"a key the door does not read", false, 400, "/api/project/pulls?id=" + id,
       R"({"head":"feat","base":"main","title":"t","dir":"/tmp"})", "carries a key (dir)"},
      {"a title over the ceiling", false, 400, "/api/project/pulls?id=" + id,
       std::string(R"({"head":"feat","base":"main","title":")") + std::string(201, 'x') + "\"}",
       "must be 1..200 chars"},
      {"a style the engine does not know", false, 400,
       "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n), R"({"style":"rebase"})",
       "is not ff, merge-commit or squash"},
      {"a merge ask that carries a key", false, 400,
       "/api/project/pulls/merge?id=" + id + "&pull=" + std::to_string(n),
       R"({"style":"ff","force":true})", "carries a key (force)"},
      {"a comment on a missing pull", false, 400,
       "/api/project/pulls/comment?id=" + id + "&pull=99", R"({"body":"hi"})",
       "no pull request carries the number 99"},
      {"an approval on a missing pull", false, 400,
       "/api/project/pulls/approve?id=" + id + "&pull=99", R"({"who":"ana"})",
       "no pull request carries the number 99"},
      {"a close of a missing pull", false, 400, "/api/project/pulls/close?id=" + id + "&pull=99",
       "{}", "no pull request carries the number 99"},
      {"a duplicate open pull", false, 400, "/api/project/pulls?id=" + id,
       R"({"head":"feat","base":"main","title":"again"})", "is already open from feat into main"},
  };
  for (const Case& c : cases) {
    const Resp rr = c.read ? api_get(h.port, c.path) : api_post(h.port, c.path, c.body);
    FLEET_CHECK_EQ(rr.status, c.status);
    FLEET_CHECK(quartet_ok(rr));
    FLEET_CHECK(msg_of(rr).find(c.want) != std::string::npos);
  }
  // The read doors refuse through the same four words, on their own channel.
  const Resp bad_state = api_get(h.port, "/api/project/pulls?id=" + id + "&state=maybe");
  FLEET_CHECK_EQ(bad_state.status, 400);
  FLEET_CHECK(quartet_ok(bad_state));
  FLEET_CHECK(msg_of(bad_state).find("not open, merged, closed or all") != std::string::npos);
  const Resp unknown_project = api_get(h.port, "/api/project/pulls?id=none");
  FLEET_CHECK_EQ(unknown_project.status, 400);
  FLEET_CHECK(quartet_ok(unknown_project));
}

FLEET_CASE(pulls, a_bare_project_refuses_the_pulls_and_says_why) {
  Harness h("bare");
  Scratch sc("bare-scratch");
  const std::string gdir = sc.base + "/bare.git";
  FLEET_CHECK(gc::initBare(gdir, "main"));
  const fleet::Result added = h.store.add("Bare", fs::path(gdir));
  FLEET_CHECK(added.ok());
  h.start();
  // The id is the slug the registry mints for "Bare" (slug_id lowercases).
  const Resp list = api_get(h.port, "/api/project/pulls?id=bare");
  FLEET_CHECK_EQ(list.status, 403); // CapabilityUnavailable, the issues' own answer
  FLEET_CHECK(quartet_ok(list));
  FLEET_CHECK(msg_of(list).find("the project stands bare") != std::string::npos);
  const Resp made =
      api_post(h.port, "/api/project/pulls?id=bare", R"({"head":"a","base":"b","title":"t"})");
  FLEET_CHECK_EQ(made.status, 403);
  FLEET_CHECK(msg_of(made).find("bare repository keeps no worktree") != std::string::npos);
}

} // namespace