// src/tests/test_projectsvc_tags.cpp — the pins the tag doors answer to.
//
// Suite root: tags_ (case names via FLEET_CASE(tags, ...)). The doors stand on
// projectsvc.cpp: GET /api/project/tags lists refs under refs/tags/ as {name,
// oid}; POST /api/project/tags stands a LIGHT tag {name, rev?}; POST
// /api/project/tags/delete takes one down. A body carrying a message stands an
// annotated tag object; a body carrying the annotated key is refused in words:
// the door reads the message key and no other. Every pin below asserts an
// EMITTED string, per the law of the projectsvc pins.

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
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;
namespace projsvc = fleet::projsvc;

// ---------------------------------------------------------------------------
// Scratch and fixture, the same shape the projectsvc pins carry.
// ---------------------------------------------------------------------------
struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/prjtags-" + tag) {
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

// A commit of `files` over `parents` at epoch `secs`; returns its hex. Copied in
// shape from the projectsvc pins: loose objects, sorted trees, one author.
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

// A checked-out studio repository with one commit at refs/heads/main, the same
// shape the projectsvc fixtures stand on.
struct WorkRepo {
  Scratch scratch;
  std::string dir;
  std::string gitdir;
  std::string commit_oid;
  explicit WorkRepo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/work";
    std::error_code ec;
    fs::create_directories(dir, ec);
    gitdir = dir + "/.git";
    FLEET_CHECK(gc::initBare(gitdir, "main"));
    std::vector<std::pair<std::string, std::string>> files; // named locals, as everywhere
    files.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
    std::vector<std::string> no_parents;
    commit_oid = make_commit(gitdir, files, no_parents, 3000);
    gc::Repository r(gitdir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(commit_oid)));
    write_file(fs::path(dir) / "file.txt", "alpha\nbeta\ngamma\n");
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

// ---------------------------------------------------------------------------
// Wire helpers.
// ---------------------------------------------------------------------------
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

std::string str_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
}

bool json_has_str(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return v != nullptr && v->is_string();
}

const fleet::Json* row_by_name(const fleet::Json& body, const std::string& name) {
  if (!body.is_array())
    return nullptr;
  for (const fleet::Json& row : body.as_array()) {
    if (str_at(row, "name") == name)
      return &row;
  }
  return nullptr;
}

} // namespace

FLEET_CASE(tags, the_tag_list_starts_empty_and_answers_what_stands) {
  Harness h("list");
  h.start();
  WorkRepo repo("lr");
  FLEET_CHECK(h.store.add("Listed", fs::path(repo.dir)).ok());

  const Resp empty = api_get(h.port, "/api/project/tags?id=listed");
  FLEET_CHECK_EQ(empty.status, 200);
  FLEET_CHECK(empty.body.is_array());
  FLEET_CHECK_EQ(empty.body.as_array().size(), 0u);

  const Resp made =
      api_post(h.port, "/api/project/tags?id=listed", R"({"name":"v1","rev":"main"})");
  FLEET_CHECK_EQ(made.status, 200);
  const Resp after = api_get(h.port, "/api/project/tags?id=listed");
  FLEET_CHECK(after.body.is_array());
  FLEET_CHECK_EQ(after.body.as_array().size(), 1u);
  const fleet::Json* row = row_by_name(after.body, "v1");
  FLEET_CHECK(row != nullptr);
  if (row != nullptr)
    FLEET_CHECK_EQ(str_at(*row, "oid"), repo.commit_oid);
}

FLEET_CASE(tags, a_tag_stands_at_head_and_at_a_named_rev_and_by_bare_id) {
  Harness h("revs");
  h.start();
  WorkRepo repo("rv");
  FLEET_CHECK(h.store.add("Revs", fs::path(repo.dir)).ok());

  const Resp at_head = api_post(h.port, "/api/project/tags?id=revs", R"({"name":"head-tag"})");
  FLEET_CHECK_EQ(at_head.status, 200);
  const Resp at_rev =
      api_post(h.port, "/api/project/tags?id=revs", R"({"name":"rev-tag","rev":"main"})");
  FLEET_CHECK_EQ(at_rev.status, 200);
  const Resp at_id =
      api_post(h.port, "/api/project/tags?id=revs",
               std::string(R"({"name":"id-tag","rev":")") + repo.commit_oid + R"("})");
  FLEET_CHECK_EQ(at_id.status, 200);

  const Resp all = api_get(h.port, "/api/project/tags?id=revs");
  FLEET_CHECK_EQ(all.body.as_array().size(), 3u);
  for (const char* name : {"head-tag", "rev-tag", "id-tag"}) {
    const fleet::Json* row = row_by_name(all.body, name);
    FLEET_CHECK(row != nullptr);
    if (row != nullptr)
      FLEET_CHECK_EQ(str_at(*row, "oid"), repo.commit_oid);
  }
}

FLEET_CASE(tags, an_annotated_tag_stands_with_its_message_and_peels_to_its_commit) {
  Harness h("annot");
  h.start();
  WorkRepo repo("an");
  FLEET_CHECK(h.store.add("Annot", fs::path(repo.dir)).ok());
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/tags?id=annot",
                          R"({"name":"ann1","rev":"main","message":"the first annotated"})")
                     .status,
                 200);
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/tags?id=annot", R"({"name":"lite1"})").status, 200);
  const Resp all = api_get(h.port, "/api/project/tags?id=annot");
  FLEET_CHECK_EQ(all.body.as_array().size(), 2u);
  const fleet::Json* ann = row_by_name(all.body, "ann1");
  const fleet::Json* lite = row_by_name(all.body, "lite1");
  FLEET_CHECK(ann != nullptr);
  FLEET_CHECK(lite != nullptr);
  if (ann != nullptr) {
    const std::string tag_oid = str_at(*ann, "oid");
    FLEET_CHECK(tag_oid != repo.commit_oid);
    FLEET_CHECK_EQ(str_at(*ann, "target"), repo.commit_oid);
    gc::LooseObject lo;
    std::string why;
    FLEET_CHECK(gc::looseObjectReadAt(repo.gitdir + "/objects", gc::ObjectId(tag_oid), lo, why));
    FLEET_CHECK(lo.kind == gc::ObjectKind::Tag);
    gc::TagObject t;
    std::string twhy;
    FLEET_CHECK(gc::tagParse(lo.content, t, twhy));
    FLEET_CHECK_EQ(t.message, std::string("the first annotated"));
    FLEET_CHECK_EQ(t.name, std::string("ann1"));
  }
  if (lite != nullptr)
    FLEET_CHECK_EQ(str_at(*lite, "target"), repo.commit_oid);
}

FLEET_CASE(tags, the_tag_door_refuses_a_present_name_a_full_ref_and_an_unknown_rev) {
  Harness h("refuse");
  h.start();
  WorkRepo repo("rf");
  FLEET_CHECK(h.store.add("Refuse", fs::path(repo.dir)).ok());
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/tags?id=refuse", R"({"name":"dup"})").status, 200);

  const Resp again = api_post(h.port, "/api/project/tags?id=refuse", R"({"name":"dup"})");
  FLEET_CHECK_EQ(again.status, 400);
  FLEET_CHECK(str_at(again.body, "message").find("already stands") != std::string::npos);
  FLEET_CHECK(json_has_str(again.body, "detail"));
  FLEET_CHECK(json_has_str(again.body, "hint"));

  const Resp full =
      api_post(h.port, "/api/project/tags?id=refuse", R"({"name":"refs/tags/deep","rev":"main"})");
  FLEET_CHECK_EQ(full.status, 400);
  FLEET_CHECK(str_at(full.body, "message").find("adds refs/tags/ itself") != std::string::npos);

  const Resp ghost =
      api_post(h.port, "/api/project/tags?id=refuse", R"({"name":"gone","rev":"no-such-rev"})");
  FLEET_CHECK_EQ(ghost.status, 400);
  FLEET_CHECK(str_at(ghost.body, "message").find("stands as no branch, tag or id") !=
              std::string::npos);

  const Resp empty =
      api_post(h.port, "/api/project/tags?id=refuse", R"({"name":"ann","message":""})");
  FLEET_CHECK_EQ(empty.status, 400);
  FLEET_CHECK(str_at(empty.body, "message").find("empty one is no message") != std::string::npos);
  // and the refusal left the door's own list untouched
  const Resp after = api_get(h.port, "/api/project/tags?id=refuse");
  FLEET_CHECK_EQ(after.body.as_array().size(), 1u);
}

FLEET_CASE(tags, the_delete_door_takes_down_what_stands_and_refuses_what_is_absent) {
  Harness h("del");
  h.start();
  WorkRepo repo("dl");
  FLEET_CHECK(h.store.add("Delete", fs::path(repo.dir)).ok());
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/tags?id=delete", R"({"name":"v9"})").status, 200);

  const Resp gone = api_post(h.port, "/api/project/tags/delete?id=delete", R"({"name":"v9"})");
  FLEET_CHECK_EQ(gone.status, 200);
  const Resp after = api_get(h.port, "/api/project/tags?id=delete");
  FLEET_CHECK_EQ(after.body.as_array().size(), 0u);

  const Resp twice = api_post(h.port, "/api/project/tags/delete?id=delete", R"({"name":"v9"})");
  FLEET_CHECK_EQ(twice.status, 400);
  FLEET_CHECK(str_at(twice.body, "message").find("no tag stands by that name") !=
              std::string::npos);
}

FLEET_CASE(tags, every_tag_door_row_answers_the_quartet_and_the_table_counts_the_new_rows) {
  Harness h("census");
  h.start();
  WorkRepo repo("cs");
  FLEET_CHECK(h.store.add("Census", fs::path(repo.dir)).ok());
  const Resp list = api_get(h.port, "/api/project/tags?id=census");
  FLEET_CHECK_EQ(list.status, 200);
  const Resp no_id = api_get(h.port, "/api/project/tags?id=none-such");
  FLEET_CHECK_EQ(no_id.status, 400);
  FLEET_CHECK(json_has_str(no_id.body, "code"));
  FLEET_CHECK(json_has_str(no_id.body, "message"));
  FLEET_CHECK(json_has_str(no_id.body, "detail"));
  FLEET_CHECK(json_has_str(no_id.body, "hint"));
  // The census pin moves with the table: pulls/resolve (a92b37b) added one POST row/path;
  // the bundle doors (984cbff) added one GET row and one POST row on two new paths;
  // the search door added one GET row on one new path (register §A "search (paths+issues)");
  // the ssh identity doors (2026-12-12) added GET+POST rows on two new paths —
  // /api/project/keys and /api/project/trust-host (register §A "keys GET / new /
  // trust-host", SPEC.md#project-studio remotes-credstore-ssh / remotes-known-hosts);
  // the file-set door (2026-12-13) added one POST row on one new path -
  // /api/project/file/set, the editor's save road (SPEC.md#studio-editor editor-save-door).
  // the doors census row (2026-12-14) added one GET row on one new path -
  // /api/project/doors, the table answering for itself.
  // the settings-tab rows (2026-12-14) added one GET and one POST on two new
  // paths - /api/project/stats and /api/project/gc, SPEC.md settings-fields.
  // the probe row (2026-12-14) added one GET on one new path -
  // /api/project/remotes/probe, SPEC.md#project-studio remotes-green-checks.
  // the tree door (2026-12-14) added one POST on one existing path -
  // /api/project/tree, the branch's persistent tree, SPEC.md#branch-trees.
  // the migrate door (2026-12-14) added one POST on one new path -
  // /api/project/migrate, the legacy-shape restructurer, SPEC.md#branch-trees.
  int gets = 0, posts = 0, rows = 0;
  std::set<std::string> paths;
  for (const projsvc::DoorSpec& d : projsvc::doors()) {
    ++rows;
    paths.insert(std::string(d.path));
    if (std::string(d.method) == "GET")
      ++gets;
    else
      ++posts;
  }
  FLEET_CHECK_EQ(rows, 69);
  FLEET_CHECK_EQ(gets, 29);
  FLEET_CHECK_EQ(posts, 40);
  FLEET_CHECK_EQ(paths.size(), 60u);
}
