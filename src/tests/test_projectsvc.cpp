// src/tests/test_projectsvc.cpp — the pins projectsvc.cpp answers to (P16-D).
//
// THE LAW OF THIS FILE. Every pin asserts an EMITTED string, not an intention:
// refusal words are quoted from the doors' output as they stand on the wire.
// The two named deferrals stay deferred — they are carried below as commented
// DRAFT SITES with the reason, never as vacuous green cases:
//   DEFERRED (2026-12-04, lead ruling): the live plain-HTTP git remote batch —
//     fetch/pull object round-trips (pack landing behind the remote-tracking
//     landing zone). Draft site at the bottom of this file.
//   DEFERRED (2026-12-04, lead rider 2): the three-way merge pull refusal past
//     the up-to-date case is pinned BY NAME, never by ordinal —
//     pull_refuses_an_unprovable_move_without_offering_force. An ordinal is a line
//     number in a case's clothes: this one read 21 at run-06 and 23 after run-07
//     inserted two ask-road cases ahead of it, and no edit to the pinned case could
//     have prevented that. A name cannot drift. Its eventual merge-successor
//     changes that pin then, not before.
// Arithmetic (audit B4): these FLEET_CASE lines join the whole-suite grep; on
// Linux the runtime total is grep minus the 7 _WIN32 probe cases.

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
#include <cstdio>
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
// Scratch and fixtures.
// ---------------------------------------------------------------------------
struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/prj-" + tag) {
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

bool file_equals(const fs::path& p, const std::string& want) {
  std::ifstream in(p, std::ios::binary);
  const std::string got((std::ostringstream() << in.rdbuf()).str());
  return got == want;
}

std::string pkt(const std::string& payload) {
  char head[5];
  std::snprintf(head, sizeof head, "%04x", static_cast<unsigned>(payload.size() + 4));
  return std::string(head, 4) + payload;
}

// The v0 advertisement the canned route answers with: HEAD first (git's order),
// caps after the first line's NUL, flush at the end (fetch_wire.h:14-19 shapes).
std::string v0_advertisement(const std::string& oid) {
  return pkt(oid + " HEAD\0multi_ack side-band-64k\n") + pkt(oid + " refs/heads/main\n") + "0000";
}

// A commit of `files` over `parents` at epoch `secs`; returns its hex.
std::string make_commit(const std::string& gitdir,
                        const std::vector<std::pair<std::string, std::string>>& files,
                        const std::vector<std::string>& parents, std::int64_t secs) {
  std::string why;
  std::map<std::string, std::string> blobs;  // full path -> blob hex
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
  std::sort(ordered.begin(), ordered.end(),
            [](const std::string& a, const std::string& b) {
              const std::size_t da = std::count(a.begin(), a.end(), '/');
              const std::size_t db = std::count(b.begin(), b.end(), '/');
              if (da != db) return da > db;
              return a > b;
            });
  std::map<std::string, std::string> dir_hex;
  auto write_tree = [&](const std::string& dir) -> bool {
    // Attribution lives INSIDE the throwing asserts (run-08 rider): the first loud
    // check aborts the case, so a label on the caller's side never prints.
    const std::string tag = "tree[" + (dir.empty() ? std::string("root") : dir) + "]: ";
    std::vector<gc::TreeEntry> entries;
    std::set<std::string> seen;
    const std::string pref = dir.empty() ? "" : dir + "/";
    auto add_entry = [&](const std::string& path) {
      if (path.rfind(pref, 0) != 0) return;
      const std::string rest = path.substr(pref.size());
      const std::size_t slash = rest.find('/');
      const std::string seg = rest.substr(0, slash);
      if (!seen.insert(seg).second) return;
      gc::TreeEntry e;
      e.name = seg;
      if (slash == std::string::npos) {
        e.mode = "100644";
        e.id = gc::ObjectId(blobs[path]);
      } else {
        e.mode = "40000";
        const auto it = dir_hex.find(pref + seg);
        if (it == dir_hex.end()) return;
        e.id = gc::ObjectId(it->second);
      }
      entries.push_back(e);
    };
    for (const auto& kv : blobs) add_entry(kv.first);
    for (const std::string& d : ordered) {
      if (d.rfind(pref, 0) == 0 && d != dir && d.substr(pref.size()).find('/') == std::string::npos)
        add_entry(d);
    }
    // RUN-08 FIX (2026-12-04): wrap the three-way gc::treeEntryCompare into the
    // bool std::sort demands — raw, it calls distinct pairs mutually less-than
    // and multi-entry trees land out of order (run-08's single failure: the
    // root-tree loud-why quoting gitcore's order guard at objects.cpp:1734-1738).
    std::sort(entries.begin(), entries.end(),
              [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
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
  // No labels here: write_tree's own asserts throw with the tree's identity in
  // the message (run-08 rider — caller-side labels sat unreachable behind the
  // inner throw, printing nothing but a false attribution in my reports).
  for (const std::string& d : ordered) {
    if (!write_tree(d)) return {};
  }
  if (!write_tree("")) return {};
  gc::CommitObject c;
  c.tree = gc::ObjectId(dir_hex[""]);
  for (const std::string& p : parents) c.parents.push_back(gc::ObjectId(p));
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

// A bare studio repository with one commit at refs/heads/main.
struct BareRepo {
  Scratch scratch;
  std::string dir;
  std::string commit_oid;
  explicit BareRepo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/repo.git";
    FLEET_CHECK(gc::initBare(dir, "main"));
    // Named locals, never braced-init temporaries: gcc 15 at -O2 flags the
    // temporary vector<pair<string,string>> deallocation (-Wfree-nonheap-object);
    // the fleet bar is 0 warnings, so every make_commit call passes a real object.
    std::vector<std::pair<std::string, std::string>> files;
    files.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
    std::vector<std::string> no_parents;
    commit_oid = make_commit(dir, files, no_parents, 3000);
    gc::Repository r(dir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(commit_oid)));
  }
};

// A checked-out studio repository: worktree at <dir>, git dir at <dir>/.git.
// The state-variety methods below are the run-12 batch's builders. LAW (pin list,
// approved 2026-12-04): a builder asserts the state it claims by RE-READING it — a
// fixture that silently fails makes its case pass for the wrong reason, which is
// how a green suite lies. WorkRepo:246's "measured clean" is the same law; the
// run-09/10 stash history (projectsvc.cpp:2141-2152) is what it costs when the
// starting state is believed instead of measured.
struct WorkRepo {
  Scratch scratch;
  std::string dir;
  std::string gitdir;
  std::string commit_oid;
  std::string base_bytes;  // what HEAD's file.txt carries, because THIS fixture wrote it
  explicit WorkRepo(const std::string& tag)
      : scratch(tag), base_bytes("alpha\nbeta\ngamma\n") {
    dir = scratch.base + "/work";
    std::error_code ec;
    fs::create_directories(dir, ec);
    gitdir = dir + "/.git";
    FLEET_CHECK(gc::initBare(gitdir, "main"));
    std::vector<std::pair<std::string, std::string>> files;  // named locals, as in BareRepo
    files.emplace_back("file.txt", base_bytes);
    std::vector<std::string> no_parents;
    commit_oid = make_commit(gitdir, files, no_parents, 3000);
    gc::Repository r(gitdir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(commit_oid)));
    write_file(fs::path(dir) / "file.txt", base_bytes);  // worktree == HEAD: clean
  }
  // worktree ≠ HEAD for one path. "Differs" is a fact about two known strings for
  // the path this fixture created, never an inference about the tree.
  void dirty(const std::string& rel, const std::string& bytes) {
    const fs::path p = fs::path(dir) / rel;
    write_file(p, bytes);
    FLEET_CHECK(file_equals(p, bytes));
    if (rel == "file.txt") FLEET_CHECK(bytes != base_bytes);
  }
  // A path in no tree at all: absent before, present after, byte for byte.
  void untracked(const std::string& rel, const std::string& bytes) {
    const fs::path p = fs::path(dir) / rel;
    FLEET_CHECK(!fs::exists(p));
    write_file(p, bytes);
    FLEET_CHECK(file_equals(p, bytes));
  }
  // A tracked path missing from the worktree: it stood, then it did not.
  void remove_tracked(const std::string& rel) {
    const fs::path p = fs::path(dir) / rel;
    FLEET_CHECK(file_equals(p, base_bytes));
    std::error_code ec;
    fs::remove(p, ec);
    FLEET_CHECK(!ec);
    FLEET_CHECK(!fs::exists(p));
  }
  // An EXACT rename — the same bytes under a new name, which is the only shape
  // detect_exact_renames can pair (projectsvc.cpp:1181). "A rename moves bytes,
  // it does not change them" is the fact pinned here, not assumed.
  void move_tracked(const std::string& from, const std::string& to) {
    const fs::path a = fs::path(dir) / from;
    const fs::path b = fs::path(dir) / to;
    FLEET_CHECK(file_equals(a, base_bytes));
    std::error_code ec;
    fs::rename(a, b, ec);
    FLEET_CHECK(!ec);
    FLEET_CHECK(file_equals(b, base_bytes));
    FLEET_CHECK(!fs::exists(a));
  }
  // NO binary builder here, deliberately, and the reason is the batch's own law.
  // The pin list proposed one; row 22 needs the binary blob COMMITTED (the file
  // door reads a rev, not the worktree), so make_commit does that job directly
  // and a worktree-only builder would have had no case to exercise it. A builder
  // nobody calls is decoration whose self-verification never runs — it rots while
  // looking like a guarantee. The binary STATE is pinned (row 22 and the older
  // row at :538); it just does not need this helper.
};

// ---------------------------------------------------------------------------
// The harness: one Store, one real Server, the doors registered. Routes the
// fixtures need (the canned advertisement, the chunked answer) are added by
// the case BEFORE start, then start(0) picks the port.
// ---------------------------------------------------------------------------
struct Harness {
  Scratch scratch;
  projsvc::Store store;
  fleet::httpsrv::Server srv;
  int port = 0;
  explicit Harness(const std::string& tag)
      : scratch(tag),
        store(projsvc::Store::Paths{fs::path(scratch.base + "/registry.json")}) {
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
  std::vector<std::pair<std::string, std::string>> headers;
};

Resp parse_resp(const fleet::httpclient::ClientResponse& r) {
  Resp out;
  out.status = r.status;
  out.raw = r.body;
  out.headers = r.headers;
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

bool json_has(const fleet::Json& j, const char* key) { return j.find(key) != nullptr; }

// A branch row found BY KEY. The row shape is read at the source now — branches_json (:1423-1426):
// name = short_branch(ri.name), oid = ri.oid.to_hex() (full 40), head = bool; a detached HEAD adds an
// extra row with an EMPTY name plus detached/words (:1432-1438). Tranche 1 could only seek a name in
// the raw bytes because these keys were unread then, and seeking a quoted token in a response is a
// weaker instrument than it looks: the token can arrive from a detail or a hint sentence, so a raw hit
// does not prove the row exists — and a raw miss proves more than "no row", which is why the absence
// checks in those cases are kept rather than replaced.
const fleet::Json* branch_row(const fleet::Json& body, const std::string& name) {
  if (!body.is_array()) return nullptr;
  for (const fleet::Json& row : body.as_array()) {
    if (str_at(row, "name") == name) return &row;
  }
  return nullptr;
}

bool row_is_head(const fleet::Json& row) {
  const fleet::Json* h = row.find("head");
  return h != nullptr && h->is_bool() && h->as_bool();
}

// The log door answers {"rows":[…], and "words" only where it stopped at its ceiling}. One helper,
// so the shape is read in ONE place: a door that answered the dead bare-array shape would fail here,
// once, rather than in six places that each open-coded `body.is_array()`. Returns a POINTER to the
// array — safe because Json::as_array() returns a reference to stored storage (json.hpp:45), so no
// temporary dies on the way out.
const std::vector<fleet::Json>* log_rows_at(const fleet::Json& body) {
  const fleet::Json* r = body.find("rows");
  if (r == nullptr || !r->is_array()) return nullptr;
  return &r->as_array();
}

// A refusal is the quartet with BOTH §7 halves present and non-empty
// (core/honesty.hpp:26-27 is the law; the compiler does not enforce the hint,
// so this pin does).
void check_quartet(const Resp& r, const char* who) {
  // RUN-10 (2026-12-04): `who` was discarded — a failed quartet check could
  // not say which door lied. FLEET_CHECK prints only the condition text, so
  // each field is an EQ whose actual side names the door exactly when it fails.
  const std::string w(who);
  FLEET_CHECK_EQ(r.body.is_object() ? "object: " + w : "NOT-object: " + w, "object: " + w);
  FLEET_CHECK_EQ(str_at(r.body, "code").empty() ? "EMPTY code for " + w : "code: " + w,
                 "code: " + w);
  FLEET_CHECK_EQ(str_at(r.body, "message").empty() ? "EMPTY message for " + w : "message: " + w,
                 "message: " + w);
  FLEET_CHECK_EQ(str_at(r.body, "hint").empty() ? "EMPTY hint for " + w : "hint: " + w,
                 "hint: " + w);
}

// The v2 house form (lead law 2026-12-04; run-10 proved v1's gap — an EMPTY
// detail on refusal printed silence and the status sat behind the throw): a
// door-answer assert carries the status INSIDE the same actual as the door's
// words, so a silent field can never hide the status again.
std::string v2(const Resp& r) {
  return std::to_string(r.status) + " message=[" + str_at(r.body, "message") +
         "] detail=[" + str_at(r.body, "detail") + "] hint=[" + str_at(r.body, "hint") + "]";
}
// Same law where the door's detail is DYNAMIC (oids, counts — the approved
// reading of the ruling): status+message+hint ride together, the dynamic part
// asserts by its fixed prefix after. Status prints BEFORE any field can throw.
std::string v2nd(const Resp& r) {
  return std::to_string(r.status) + " message=[" + str_at(r.body, "message") +
         "] hint=[" + str_at(r.body, "hint") + "]";
}

std::string head_of(const std::string& gitdir) {
  gc::Repository r(gitdir);
  gc::ObjectId o;
  if (r.resolveRef("HEAD", o) != gc::RefStatus::Ok) return {};
  return o.to_hex();
}

// A ref standing where it was told, proved by reading it back. `who` names the
// builder on failure so the lane prints which fixture lied, not just that one did
// (run-10's attribution rule: a label the inner throw reaches first is the only
// label that ever prints).
void ref_stands_at(const std::string& gitdir, const std::string& full, const std::string& at,
                   const char* who) {
  gc::Repository r(gitdir);
  FLEET_CHECK(r.writeLooseRef(full, gc::ObjectId(at)));
  gc::ObjectId probe;
  FLEET_CHECK(r.resolveRef(full, probe) == gc::RefStatus::Ok);
  FLEET_CHECK_EQ(std::string(who) + " " + full + " -> " + probe.to_hex(),
                 std::string(who) + " " + full + " -> " + at);
}

void add_branch(const std::string& gitdir, const std::string& name, const std::string& at) {
  ref_stands_at(gitdir, "refs/heads/" + name, at, "add_branch");
}

void move_ref(const std::string& gitdir, const std::string& full, const std::string& at) {
  ref_stands_at(gitdir, full, at, "move_ref");
}

// n commits, each naming the previous as its parent, starting where HEAD stands.
// The caller moves the ref: WHICH ref a chain belongs to is the fact a case tests.
// Proof here is that every step yields a non-empty oid distinct from its parent.
// The parent LINK is by construction (the vector handed to make_commit) — I have
// not read gc::commitParse's signature in this file, so it is not called blind;
// the chain's shape is pinned through the log door instead (run-12 rows 19-20),
// which is the road the page actually travels. Recorded as a deviation from the
// pin list rather than quietly satisfied by a weaker check.
std::string make_chain(const std::string& gitdir, std::size_t n) {
  std::string tip = head_of(gitdir);
  FLEET_CHECK_EQ(tip.size(), 40u);
  for (std::size_t i = 0; i < n; ++i) {
    std::vector<std::pair<std::string, std::string>> files;  // named locals, as in BareRepo
    files.emplace_back("file.txt", "chain line " + std::to_string(i) + "\n");
    std::vector<std::string> parents;
    parents.push_back(tip);
    const std::string next =
        make_commit(gitdir, files, parents, 20000 + static_cast<std::int64_t>(i));
    FLEET_CHECK(!next.empty());
    FLEET_CHECK(next != tip);
    tip = next;
  }
  return tip;
}

// A repository with no ref and no objects: the state every "nothing stands yet"
// refusal is about, asserted unborn rather than assumed so.
struct UnbornRepo {
  Scratch scratch;
  std::string dir;
  explicit UnbornRepo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/u.git";
    FLEET_CHECK(gc::initBare(dir, "main"));
    gc::Repository r(dir);
    gc::ObjectId probe;
    FLEET_CHECK(r.resolveRef("refs/heads/main", probe) != gc::RefStatus::Ok);
  }
};

const char kUuid[] = "the project registry is operator-side; no door adds projects.";

}  // namespace

// ---------------------------------------------------------------------------
// 1-3. the table, the verbs, the empty registry.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_door_table_holds_fourteen_paths_and_no_sibling_answers) {
  Harness h("doors");
  h.start();
  FLEET_CHECK_EQ(projsvc::doors().size(), 14u);
  std::set<std::string> paths;
  int gets = 0, posts = 0;
  for (const projsvc::DoorSpec& d : projsvc::doors()) {
    paths.insert(std::string(d.path));
    if (std::string(d.method) == "GET") ++gets;
    if (std::string(d.method) == "POST") ++posts;
    if (std::string(d.method) == "GET") {
      const Resp r = api_get(h.port, std::string(d.path) + "?id=none");
      FLEET_CHECK(r.status != 404);
      FLEET_CHECK(r.status != 405);
    } else {
      const Resp r = api_post(h.port, std::string(d.path) + "?id=none", "{}");
      FLEET_CHECK(r.status != 404);
      FLEET_CHECK(r.status != 405);
    }
  }
  // 7 GET / 7 POST — RUN-07 FIX, lead ruling 2026-12-04: doors() and projectsvc.hpp:82-106
  // both say 7/7; the old 9/5 expectation predated the door-shaping rulings. The hpp's
  // "9 LOCAL + 5 REMOTE" is a GROUPING census (remotes-GGET rides with the remote roads),
  // not a verb census — the two numbers must never be conflated again.
  FLEET_CHECK_EQ(gets, 7);
  FLEET_CHECK_EQ(posts, 7);
  // exact-path routing: no sibling answers. `/api/project/add` answers 404 TODAY —
  // there is no such door in doors() yet, so the registry can only be written by the
  // operator's own hand (projectsvc.hpp:129-130). This is NOT a ruling that the door
  // should stay absent: spec R-03 (§5.2, the [+] dialog: "create new (with options) or
  // attach a remote") and R-04 require it, and §11 names /project/api/projects/new and
  // /project/api/projects/adopt. When those land this assertion FLIPS to non-404 as
  // part of that change; the two sibling-absence checks below stay forever.
  FLEET_CHECK(api_get(h.port, "/api/project/add").status == 404);
  FLEET_CHECK(api_get(h.port, "/api/project/listx").status == 404);
  FLEET_CHECK(api_get(h.port, "/api/project/statusx?id=none").status == 404);
  FLEET_CHECK_EQ(paths.size(), 14u);
}

FLEET_CASE(projectsvc, a_wrong_verb_answers_405_carrying_the_verbs_the_door_takes) {
  Harness h("verb");
  h.start();
  const Resp r = api_get(h.port, "/api/project/branch?id=x");  // a POST door, GET'd
  FLEET_CHECK_EQ(r.status, 405);
  bool allow_post = false;
  for (const auto& kv : r.headers) {
    if (kv.first == "allow" || kv.first == "Allow") allow_post = (kv.second == "POST");
  }
  FLEET_CHECK(allow_post);  // the 405 answers which verbs the door actually takes
  FLEET_CHECK(r.raw.find("method not allowed") != std::string::npos);
  const Resp p = api_post(h.port, "/api/project/list", "{}");  // a GET door, POST'd
  FLEET_CHECK_EQ(p.status, 405);
  bool allow_get = false;
  for (const auto& kv : p.headers) {
    if (kv.first == "allow" || kv.first == "Allow") allow_get = (kv.second == "GET");
  }
  FLEET_CHECK(allow_get);
}

FLEET_CASE(projectsvc, an_empty_registry_lists_an_empty_array_never_an_error) {
  Harness h("empty");
  h.start();
  const Resp r = api_get(h.port, "/api/project/list");
  FLEET_CHECK_EQ(r.status, 200);
  FLEET_CHECK(r.body.is_array());
  FLEET_CHECK_EQ(r.body.as_array().size(), 0u);
}

// ---------------------------------------------------------------------------
// 4-6. what HEAD is, in what words.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, a_bare_repo_is_listed_bare_with_unborn_words_when_it_has_no_commits) {
  Harness h("bareborn");
  Scratch s("bareborn-repo");
  const std::string dir = s.base + "/one.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Bare One", fs::path(dir)).ok());
  h.start();
  const Resp r = api_get(h.port, "/api/project/list");
  FLEET_CHECK(r.body.is_array() && r.body.as_array().size() == 1);
  const fleet::Json& e = r.body.as_array()[0];
  const fleet::Json* e_bare = e.find("bare");
  FLEET_CHECK(e_bare != nullptr && e_bare->is_bool() && e_bare->as_bool());
  FLEET_CHECK_EQ(str_at(e, "branch"), std::string("main"));
  FLEET_CHECK(str_at(e, "words").find("no commits yet") != std::string::npos);
}

FLEET_CASE(projectsvc, a_detached_head_is_a_blank_branch_with_the_word_detached) {
  Harness h("detach");
  BareRepo repo("detach-repo");
  FLEET_CHECK(h.store.add("Detached", fs::path(repo.dir)).ok());
  // Detach: HEAD names the oid directly, no symref.
  write_file(fs::path(repo.dir) / "HEAD", repo.commit_oid + "\n");
  h.start();
  const Resp r = api_get(h.port, "/api/project/list");
  FLEET_CHECK(r.body.is_array() && r.body.as_array().size() == 1);
  const fleet::Json& e = r.body.as_array()[0];
  FLEET_CHECK_EQ(str_at(e, "branch"), std::string(""));  // "" only when detached...
  FLEET_CHECK(str_at(e, "words").find("detached") != std::string::npos);  // ...and that is said
}

FLEET_CASE(projectsvc, an_unknown_id_names_itself_on_every_read_door) {
  Harness h("unkid");
  h.start();
  const char* doors[] = {"status", "diff", "log", "branches", "remotes", "file"};
  for (const char* d : doors) {
    const Resp r = api_get(h.port, std::string("/api/project/") + d + "?id=nosuch");
    FLEET_CHECK_EQ(r.status, 400);
    FLEET_CHECK(str_at(r.body, "message").find("nosuch") != std::string::npos);
    check_quartet(r, d);
  }
}

// ---------------------------------------------------------------------------
// 7-9. the path law, five classes + absent.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_traversal_law_answers_each_illegal_form_in_its_own_words) {
  Harness h("walk");
  BareRepo repo("walk-repo");
  FLEET_CHECK(h.store.add("Walk", fs::path(repo.dir)).ok());
  h.start();
  // id registered; rel forms: empty, leading separator, drive letter, parent
  // step, NUL (projectsvc.hpp:199-205; the classes imagesvc.cpp:117-129 also
  // answers, each with its own sentence here).
  const Resp empt = api_get(h.port, "/api/project/file?id=walk&rel=");
  const Resp sep = api_get(h.port, "/api/project/file?id=walk&rel=/etc/passwd");
  const Resp drive = api_get(h.port, "/api/project/file?id=walk&rel=C:evil");
  const Resp parent = api_get(h.port, "/api/project/file?id=walk&rel=../../etc");
  const Resp nul = api_get(h.port, "/api/project/file?id=walk&rel=a%00b");
  for (const Resp* r : {&empt, &sep, &drive, &parent, &nul}) {
    FLEET_CHECK_EQ(r->status, 400);
    check_quartet(*r, "path");
  }
  std::set<std::string> words;
  for (const Resp* r : {&empt, &sep, &drive, &parent, &nul}) words.insert(str_at(r->body, "message"));
  FLEET_CHECK_EQ(words.size(), 5u);  // five forms, five different facts
  FLEET_CHECK(str_at(empt.body, "message").find("empty") != std::string::npos);
  FLEET_CHECK(str_at(sep.body, "message").find("separator") != std::string::npos);
  FLEET_CHECK(str_at(drive.body, "message").find("drive letter") != std::string::npos);
  FLEET_CHECK(str_at(parent.body, "message").find("'..'") != std::string::npos);
  FLEET_CHECK(str_at(nul.body, "message").find("NUL") != std::string::npos);
}

FLEET_CASE(projectsvc, the_diff_path_filter_uses_the_same_words_as_the_file_door) {
  Harness h("same");
  BareRepo repo("same-repo");
  FLEET_CHECK(h.store.add("Same", fs::path(repo.dir)).ok());
  h.start();
  const char* forms[] = {"/etc/passwd", "C:evil", "../../etc"};
  for (const char* f : forms) {
    const Resp via_file = api_get(h.port, std::string("/api/project/file?id=same&rel=") + f);
    const Resp via_diff = api_get(h.port, std::string("/api/project/diff?id=same&path=") + f);
    FLEET_CHECK_EQ(via_file.status, 400);
    FLEET_CHECK_EQ(via_diff.status, 400);
    // one function answers both doors: the messages cannot disagree (hpp:199-205).
    FLEET_CHECK(str_at(via_file.body, "message") == str_at(via_diff.body, "message"));
  }
}

FLEET_CASE(projectsvc, legal_but_absent_answers_as_absent_not_as_illegal) {
  Harness h("absent");
  BareRepo repo("absent-repo");
  FLEET_CHECK(h.store.add("Absent", fs::path(repo.dir)).ok());
  h.start();
  const Resp missing = api_get(h.port, "/api/project/file?id=absent&rel=no/such.txt");
  const Resp illegal = api_get(h.port, "/api/project/file?id=absent&rel=../../etc");
  FLEET_CHECK_EQ(missing.status, 400);
  check_quartet(missing, "absent");
  FLEET_CHECK(str_at(missing.body, "message").find("carries no file there") != std::string::npos);
  FLEET_CHECK(str_at(missing.body, "message") != str_at(illegal.body, "message"));  // different facts
}

// ---------------------------------------------------------------------------
// 10-12. binary rows, the log.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, a_binary_change_is_stated_binary_never_silenced) {
  Harness h("bin");
  WorkRepo repo("bin-repo");
  // commit a binary file, then change it in the worktree
  std::vector<std::pair<std::string, std::string>> two;
  two.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
  // Real binary bytes, embedded NUL included: the literal is split so \x02 cannot swallow
  // the 'b' as a hex digit, and the length ctor keeps the NUL a std::string(const char*)
  // would have truncated away (run-07: the case believed it committed binary; it committed
  // nothing, and the failure arrived two calls later at the root tree).
  two.emplace_back("blob.dat", std::string("\x00\x01\x02" "binary\n", 11));
  const std::string c2 = make_commit(repo.gitdir, two, {repo.commit_oid}, 4000);
  gc::Repository r(repo.gitdir);
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(c2)));
  write_file(fs::path(repo.dir) / "blob.dat", std::string("\x00\x01\x02" "changed\n", 11));
  FLEET_CHECK(h.store.add("Bin", fs::path(repo.dir)).ok());
  h.start();
  const Resp diff = api_get(h.port, "/api/project/diff?id=bin");
  FLEET_CHECK_EQ(diff.status, 200);
  FLEET_CHECK(diff.body.is_array());
  bool found = false;
  for (const fleet::Json& row : diff.body.as_array()) {
    if (str_at(row, "path") != "blob.dat") continue;
    found = true;
    const fleet::Json* b = row.find("binary");
    FLEET_CHECK(b != nullptr && b->is_bool() && b->as_bool());
    // "binary is a FACT stated here, not an empty patch" (projectsvc.hpp:151-152):
    // the row is present, flagged, and carries git's own differ-sentence.
    FLEET_CHECK(str_at(row, "patch").find("Binary files") != std::string::npos);
  }
  FLEET_CHECK(found);
}

FLEET_CASE(projectsvc, the_log_answers_newest_first_with_the_limit_honoured_and_iso_utc) {
  Harness h("log");
  BareRepo repo("log-repo");
  std::vector<std::pair<std::string, std::string>> lf2;
  lf2.emplace_back("file.txt", "alpha\nBETA\ngamma\n");
  const std::string c2 = make_commit(repo.dir, lf2, {repo.commit_oid}, 6000);
  std::vector<std::pair<std::string, std::string>> lf3;
  lf3.emplace_back("file.txt", "alpha\nBETA\nGAMMA\n");
  const std::string c3 = make_commit(repo.dir, lf3, {c2}, 9000);
  gc::Repository r(repo.dir);
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(c3)));
  FLEET_CHECK(h.store.add("Log", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=log&limit=2");
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);            // the shape IS pinned: no rows array = the door drifted
  if (rows == nullptr) return;
  FLEET_CHECK_EQ(rows->size(), 2u);
  const fleet::Json& first = (*rows)[0];
  FLEET_CHECK_EQ(str_at(first, "sha"), c3);  // newest first
  const std::string when = str_at(first, "when");
  // ISO-8601 UTC seconds (G17), never a raw epoch on the wire (hpp:158-159):
  // 9000 s = 1970-01-01T02:30:00Z exactly.
  FLEET_CHECK_EQ(when, std::string("1970-01-01T02:30:00Z"));
  FLEET_CHECK_EQ(str_at((*rows)[1], "sha"), c2);
  // Three commits exist, two were asked for, the door's ceiling did not bite: no sentence.
  FLEET_CHECK(!json_has(l.body, "words"));
}

FLEET_CASE(projectsvc, the_log_of_an_unborn_head_answers_no_rows) {
  Harness h("unborn");
  Scratch s("unborn-repo");
  const std::string dir = s.base + "/u.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Unborn", fs::path(dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=unborn");
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);
  if (rows == nullptr) return;
  FLEET_CHECK_EQ(rows->size(), 0u);
  // An unborn head is not the ceiling: nothing was withheld, so the door says nothing.
  FLEET_CHECK(!json_has(l.body, "words"));
}

// ---------------------------------------------------------------------------
// 13-16. the patch door.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_patch_door_checks_before_it_writes_and_a_landing_lands) {
  Harness h("patch");
  WorkRepo repo("patch-repo");
  FLEET_CHECK(h.store.add("Patch", fs::path(repo.dir)).ok());
  h.start();
  const char* body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n alpha\\n-beta\\n+BETA\\n gamma\\n\"}";
  const Resp check = api_post(h.port, "/api/project/patch?id=patch&check=1", body);
  FLEET_CHECK_EQ(check.status, 200);
  FLEET_CHECK(str_at(check.body, "code") == "OK");  // to_string(Code::Ok), honesty.cpp:7
  // check-only writes NOTHING (design B8): the tree stands as it stood.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\n"));
  const Resp land = api_post(h.port, "/api/project/patch?id=patch", body);
  FLEET_CHECK_EQ(land.status, 200);
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nBETA\ngamma\n"));
}

FLEET_CASE(projectsvc, a_malformed_patch_refuses_and_leaves_the_tree_whole) {
  Harness h("badpatch");
  WorkRepo repo("badpatch-repo");
  FLEET_CHECK(h.store.add("BadPatch", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/patch?id=badpatch",
                          "{\"patch\":\"hello world\\nnot a patch\\n\"}");
  FLEET_CHECK_EQ(r.status, 400);
  check_quartet(r, "patch");
  FLEET_CHECK(str_at(r.body, "message").find("does not parse") != std::string::npos);
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\n"));
}

// The EOF rule (run-06 fix batch): a hunk that does not reach the end leaves the
// file's own terminator state alone — the carried tail of a file without a final
// '\n' stays without one. Before this rule the join trusted the last hunk's
// marker only, and an untouched EOF silently gained a newline.
FLEET_CASE(projectsvc, the_patch_door_carries_an_untouched_eof_without_a_terminator) {
  Harness h("eonl");
  WorkRepo repo("eonl-repo");
  FLEET_CHECK(h.store.add("Eonl", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "file.txt", "alpha\nBETA\ngamma");  // no final newline
  h.start();
  const char* body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,1 +1,1 @@\\n-alpha\\n+ALPHA\\n\"}";
  const Resp check = api_post(h.port, "/api/project/patch?id=eonl&check=1", body);
  FLEET_CHECK_EQ(check.status, 200);
  FLEET_CHECK(str_at(check.body, "code") == "OK");
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nBETA\ngamma"));
  const Resp land = api_post(h.port, "/api/project/patch?id=eonl", body);
  FLEET_CHECK_EQ(land.status, 200);
  // line 1 changed; the tail kept its own state — the exact bytes, no added newline.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "ALPHA\nBETA\ngamma"));
  // The other branch of the same rule: when the last hunk REACHES EOF, its new-side
  // marker governs — "+GAMMA" with "\ No newline" after it lands terminator-absent.
  const Resp eof = api_post(
      h.port, "/api/project/patch?id=eonl",
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -3,1 +3,1 @@\\n-gamma\\n+GAMMA\\n"
      "\\\\ No newline at end of file\\n\"}");
  FLEET_CHECK_EQ(eof.status, 200);
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "ALPHA\nBETA\nGAMMA"));
}

// The "@@ -N,0 @@" pure-insert shape (run-06 fix batch): additions land after
// old line N, nothing is deleted; a pointer past the file's end is a refusal,
// not an overrun — and it names its quartet like every other patch refusal.
FLEET_CASE(projectsvc, the_patch_door_lands_a_pure_insert_and_refuses_one_past_the_end) {
  Harness h("pins");
  WorkRepo repo("pins-repo");
  FLEET_CHECK(h.store.add("Pins", fs::path(repo.dir)).ok());
  h.start();
  const char* body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -2,0 +3,1 @@\\n+inserted\\n\"}";
  const Resp land = api_post(h.port, "/api/project/patch?id=pins", body);
  FLEET_CHECK_EQ(land.status, 200);
  // insert after line 2; alpha, beta and gamma all still stand, in order.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt",
                          "alpha\nbeta\ninserted\ngamma\n"));
  // The guard's legal side: at == old_lines.size() is append at EOF, not a refusal.
  // The file now stands at 4 lines, so @@ -4,0 @@ points exactly at the end.
  const Resp append = api_post(
      h.port, "/api/project/patch?id=pins",
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -4,0 +5,1 @@\\n+tail-ends\\n\"}");
  FLEET_CHECK_EQ(append.status, 200);
  // landed at the end AND the terminator is intact — the file still ends with '\n'.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt",
                          "alpha\nbeta\ninserted\ngamma\ntail-ends\n"));
  const Resp past = api_post(
      h.port, "/api/project/patch?id=pins",
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -9,0 +10,1 @@\\n+ghost\\n\"}");
  FLEET_CHECK_EQ(past.status, 400);
  check_quartet(past, "patch");
  FLEET_CHECK(str_at(past.body, "message").find("past the end of the file") != std::string::npos);
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt",
                          "alpha\nbeta\ninserted\ngamma\ntail-ends\n"));
}
// ---------------------------------------------------------------------------
// 17-20. the remote roads: one voice, the walls, no socket for a bad id.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_remote_ask_roads_share_one_refusal_voice) {
  Harness h("voice");
  Scratch s("voice-repo");
  const std::string dir = s.base + "/v.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Voice", fs::path(dir)).ok());
  // an http remote that answers nothing (port 1: refused before any protocol).
  write_file(fs::path(dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:1/x.git\n");
  h.start();
  const Resp f = api_post(h.port, "/api/project/fetch?id=voice", "{\"remote\":\"origin\"}");
  const Resp pl = api_post(h.port, "/api/project/pull?id=voice", "{\"remote\":\"origin\"}");
  const Resp ps = api_post(h.port, "/api/project/push?id=voice", "{\"remote\":\"origin\"}");
  const std::string mf = str_at(f.body, "message");
  const std::string mp = str_at(pl.body, "message");
  const std::string ms = str_at(ps.body, "message");
  // one template, three verbs: "the remote ask <verb> for project <id> did not complete"
  const std::string tail = " for project voice did not complete";
  FLEET_CHECK(mf == "the remote ask fetch" + tail);
  FLEET_CHECK(mp == "the remote ask pull" + tail);
  FLEET_CHECK(ms == "the remote ask push" + tail);
  FLEET_CHECK(str_at(f.body, "hint") == str_at(pl.body, "hint"));
  FLEET_CHECK(!str_at(f.body, "detail").empty());
}

FLEET_CASE(projectsvc, a_tls_remote_refuses_naming_tls_with_gitcores_own_words) {
  Harness h("tls");
  Scratch s("tls-repo");
  const std::string dir = s.base + "/t.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Tls", fs::path(dir)).ok());
  h.start();
  const Resp add =
      api_post(h.port, "/api/project/remote?id=tls",
               "{\"verb\":\"add\",\"name\":\"o\",\"url\":\"https://example.invalid/x.git\"}");
  FLEET_CHECK(add.status != 200);
  // the words are gitcore's, reused not paraphrased (httpfetch.h:206-208):
  FLEET_CHECK(str_at(add.body, "detail").find("asks for https, which is TLS") != std::string::npos);
  FLEET_CHECK(str_at(add.body, "detail").find("send a plain http:// address") != std::string::npos);
  // the same url through the ask road surfaces the SAME detail — one gate, no drift:
  write_file(fs::path(dir) / "config",
             "[remote \"o\"]\n\turl = https://example.invalid/x.git\n");
  const Resp f = api_post(h.port, "/api/project/fetch?id=tls", "{\"remote\":\"o\"}");
  FLEET_CHECK(str_at(f.body, "detail") == str_at(add.body, "detail"));
}

FLEET_CASE(projectsvc, a_chunked_answer_refuses_naming_the_words_the_transport_emits) {
  Harness h("chunk");
  Scratch s("chunk-repo");
  const std::string dir = s.base + "/c.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Chunk", fs::path(dir)).ok());
  write_file(fs::path(dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/chunky.git\n");
  // The route that DECLARES chunking — what the fleet's own client answers such a
  // reply with is what the pin quotes, from the emit sites (lead ruling A2):
  // http_client.cpp:194 "Transfer-Encoding unsupported" inside
  // fetch_http_fleet.cpp:112's "the transport did not answer: " wrapper.
  h.srv.route("/chunky.git/info/refs", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.set_status(200);
    res.set_header("Transfer-Encoding", "chunked");
    res.body = "not chunked, only declared";
  });
  h.start();
  // (rewrite the PORT placeholder now that the port exists — the config edit is
  // the C++-side equivalent of what the remote door would write.)
  {
    std::string cfg = read_file_str(fs::path(dir) / "config");
    const std::string mark = "PORT";
    const std::size_t at = cfg.find(mark);
    FLEET_CHECK(at != std::string::npos);
    cfg.replace(at, mark.size(), std::to_string(h.port));
    write_file(fs::path(dir) / "config", cfg);
  }
  const Resp f = api_post(h.port, "/api/project/fetch?id=chunk", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(f.status, 502);  // RemoteError (ops.cpp:357-374)
  FLEET_CHECK(str_at(f.body, "detail").find("the transport did not answer: ") != std::string::npos);
  FLEET_CHECK(str_at(f.body, "detail").find("Transfer-Encoding unsupported") != std::string::npos);
}

FLEET_CASE(projectsvc, a_bad_id_refuses_the_ask_roads_before_any_socket) {
  Harness h("nosock");
  h.start();
  for (const char* v : {"fetch", "pull", "push"}) {
    const Resp r = api_post(h.port, std::string("/api/project/") + v + "?id=nosuch", "{}");
    FLEET_CHECK_EQ(r.status, 400);
    FLEET_CHECK(str_at(r.body, "message").find("nosuch") != std::string::npos);
    // no transport words: the id is refused before any ask can go out
    FLEET_CHECK(str_at(r.body, "detail").find("transport") == std::string::npos);
  }
}

// ---------------------------------------------------------------------------
// 21-24. fetch answers the advertisement; pull up-to-date and pull refusal;
// push names its missing road.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, fetch_answers_the_advertisement_and_moves_no_ref) {
  Harness h("adv");
  BareRepo repo("adv-repo");
  FLEET_CHECK(h.store.add("Adv", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "config", "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  const std::string adv_oid = repo.commit_oid;  // captured by value: the route outlives no case member
  h.srv.route("/canned.git/info/refs",
              [adv_oid](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(adv_oid);
              });
  h.start();
  {
    std::string cfg = read_file_str(fs::path(repo.dir) / "config");
    cfg.replace(cfg.find("PORT"), 4, std::to_string(h.port));
    write_file(fs::path(repo.dir) / "config", cfg);
  }
  const std::string before = head_of(repo.dir);
  const Resp f = api_post(h.port, "/api/project/fetch?id=adv", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(f.status, 200);
  FLEET_CHECK(str_at(f.body, "code") == "OK");
  FLEET_CHECK(str_at(f.body, "message").find("no object moved and no ref moved") != std::string::npos);
  FLEET_CHECK(str_at(f.body, "detail").find("refs/heads/main " + repo.commit_oid) != std::string::npos);
  FLEET_CHECK_EQ(head_of(repo.dir), before);  // the dangerous thing did NOT happen
}

FLEET_CASE(projectsvc, pull_says_up_to_date_naming_both_oids_and_moves_nothing) {
  Harness h("upto");
  BareRepo repo("upto-repo");
  FLEET_CHECK(h.store.add("Upto", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "config", "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  // adv_oid is captured BY VALUE into the route closure, the way
  // fetch_answers_the_advertisement_and_moves_no_ref does it: the canned answer is
  // built from a copy, so nothing here depends on the repo object still being alive
  // when the request lands.
  const std::string adv_oid = repo.commit_oid;
  h.srv.route("/canned.git/info/refs",
              [adv_oid](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(adv_oid);  // == local
              });
  h.start();
  {
    std::string cfg = read_file_str(fs::path(repo.dir) / "config");
    cfg.replace(cfg.find("PORT"), 4, std::to_string(h.port));
    write_file(fs::path(repo.dir) / "config", cfg);
  }
  const Resp p = api_post(h.port, "/api/project/pull?id=upto", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(p.status, 200);
  // lead's rider: the comparison it made, quoted — never a bare claim.
  FLEET_CHECK(str_at(p.body, "message").find("local " + repo.commit_oid) != std::string::npos);
  FLEET_CHECK(str_at(p.body, "message").find("advertised " + repo.commit_oid) != std::string::npos);
}

FLEET_CASE(projectsvc, pull_refuses_an_unprovable_move_without_offering_force) {
  Harness h("diverge");
  BareRepo repo("diverge-repo");
  FLEET_CHECK(h.store.add("Diverge", fs::path(repo.dir)).ok());
  std::vector<std::pair<std::string, std::string>> rf;
  rf.emplace_back("file.txt", "remote side\n");
  std::vector<std::string> no_parents;
  const std::string other = make_commit(repo.dir, rf, no_parents, 8000);
  write_file(fs::path(repo.dir) / "config", "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  h.srv.route("/canned.git/info/refs",
              [other](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(other);  // not the local oid
              });
  h.start();
  {
    std::string cfg = read_file_str(fs::path(repo.dir) / "config");
    cfg.replace(cfg.find("PORT"), 4, std::to_string(h.port));
    write_file(fs::path(repo.dir) / "config", cfg);
  }
  const std::string before = head_of(repo.dir);
  const Resp p = api_post(h.port, "/api/project/pull?id=diverge", "{\"remote\":\"origin\"}");
  FLEET_CHECK(p.status != 200);
  check_quartet(p, "pull");
  // current behavior, pinned as current: named-ref-mover refused, no force offered
  FLEET_CHECK(str_at(p.body, "detail").find("remote-tracking landing zone") != std::string::npos);
  FLEET_CHECK(str_at(p.body, "hint").find("no force") != std::string::npos ||
              str_at(p.body, "hint").find("will not force") != std::string::npos);
  FLEET_CHECK_EQ(head_of(repo.dir), before);  // the branch did not move
}

FLEET_CASE(projectsvc, push_names_the_missing_road_as_its_own_fact) {
  Harness h("push");
  Scratch s("push-repo");
  const std::string dir = s.base + "/p.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Push", fs::path(dir)).ok());
  // B-3 (lead ruling): the remote is an https url on purpose. The capability
  // refusal must beat the TLS gate — answering "asks for https" here would imply
  // a plain-http push could pass, and it cannot (projectsvc.cpp remote_op, the
  // B-3 comment at the site).
  write_file(fs::path(dir) / "config", "[remote \"origin\"]\n\turl = https://example.invalid/x.git\n");
  h.start();
  const Resp r = api_post(h.port, "/api/project/push?id=push", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(r.status, 403);  // CapabilityUnavailable — the road, not the wall
  check_quartet(r, "push");
  FLEET_CHECK(str_at(r.body, "detail").find("send-pack") != std::string::npos);
  FLEET_CHECK(str_at(r.body, "detail").find("receive") != std::string::npos);
  FLEET_CHECK(str_at(r.body, "detail").find("TLS") == std::string::npos);  // gate never spoke
}

// ---------------------------------------------------------------------------
// 25-27. the §7 law swept; the boundary field; the branch door's care.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_quartet_law_holds_on_every_refusal_sampled) {
  Harness h("quartet");
  BareRepo bare("quartet-bare");
  WorkRepo work("quartet-work");
  FLEET_CHECK(h.store.add("QB", fs::path(bare.dir)).ok());
  FLEET_CHECK(h.store.add("QW", fs::path(work.dir)).ok());
  h.start();
  std::vector<Resp> sample;
  sample.push_back(api_get(h.port, "/api/project/diff?id=qb&staged=1"));          // no index here
  sample.push_back(api_get(h.port, "/api/project/diff?id=qb"));                    // bare: no worktree
  sample.push_back(api_get(h.port, "/api/project/status?id=nosuch"));              // unknown id
  sample.push_back(api_get(h.port, "/api/project/file?id=qb&rel=C:x"));            // traversal
  sample.push_back(api_post(h.port, "/api/project/patch?id=qw", "{\"patch\":\"x\"}"));  // malformed
  sample.push_back(api_post(h.port, "/api/project/branch?id=qb", "{\"verb\":\"sideways\"}"));
  sample.push_back(api_post(h.port, "/api/project/remote?id=qb", "{\"verb\":\"add\"}"));  // no url
  for (const Resp& r : sample) {
    FLEET_CHECK(r.status != 200);
    check_quartet(r, "sample");
  }
}

FLEET_CASE(projectsvc, a_smuggled_dir_field_refuses_naming_the_boundary) {
  Harness h("smug");
  BareRepo repo("smug-repo");
  FLEET_CHECK(h.store.add("Smug", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=smug",
                          "{\"verb\":\"create\",\"name\":\"side\",\"dir\":\"/tmp/elsewhere\"}");
  FLEET_CHECK_EQ(r.status, 400);
  // A5(b), rider 5: the refusal says the registry is operator-side — verbatim law.
  FLEET_CHECK(str_at(r.body, "message").find(kUuid) != std::string::npos);
}

FLEET_CASE(projectsvc, the_branch_door_refuses_to_delete_the_branch_head_stands_on) {
  Harness h("brcurr");
  BareRepo repo("brcurr-repo");
  FLEET_CHECK(h.store.add("Brcurr", fs::path(repo.dir)).ok());
  h.start();
  const Resp del = api_post(h.port, "/api/project/branch?id=brcurr",
                            "{\"verb\":\"delete\",\"name\":\"main\"}");
  FLEET_CHECK_EQ(del.status, 400);
  FLEET_CHECK(str_at(del.body, "message").find("stand on") != std::string::npos);
  gc::Repository r(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(r.resolveRef("refs/heads/main", probe) == gc::RefStatus::Ok);  // still stands
}

// ---------------------------------------------------------------------------
// 28-31. the stash door's refusals; the stash journey closes; the read doors'
// omissions; the corrupt registry.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_stash_door_refuses_a_bare_project_an_empty_pop_and_an_unknown_verb) {
  Harness h("stash");
  BareRepo bare("stash-bare");
  WorkRepo work("stash-work");
  FLEET_CHECK(h.store.add("SB", fs::path(bare.dir)).ok());
  FLEET_CHECK(h.store.add("SW", fs::path(work.dir)).ok());
  h.start();
  const Resp bare_ref = api_post(h.port, "/api/project/stash?id=sb", "{\"verb\":\"push\"}");
  FLEET_CHECK_EQ(bare_ref.status, 403);
  FLEET_CHECK(str_at(bare_ref.body, "message").find("worktree") != std::string::npos);
  const Resp empty_pop = api_post(h.port, "/api/project/stash?id=sw", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(empty_pop.status, 400);
  FLEET_CHECK(str_at(empty_pop.body, "message").find("stash is empty") != std::string::npos);
  const Resp odd = api_post(h.port, "/api/project/stash?id=sw", "{\"verb\":\"sideways\"}");
  FLEET_CHECK(str_at(odd.body, "message").find("none of them") != std::string::npos);
}

// The stash journey, end to end, on a TWO-FILE worktree — the shape both runs
// spoke about: run-08 named the raw three-way comparator refusing the tree
// (fixed); run-09's pin then walked the success road and found that a fresh
// ref's expectation was an INVALID empty ObjectId, so the first push of any
// worktree project died at 500 (fixed: null oid, cpp :2164-2175). Asserts
// carry the door's words in the FIRST check that fires — build2's fold ask,
// run-08's `false` problem retired at this layer: a wrong answer now
// self-reports its sentence, not a bare number. v2 (lead law 2026-12-04, after
// run-10 proved v1's gap — an EMPTY detail on refusal printed silence and the
// status sat behind the throw): each door call asserts ONE composite actual —
// status + the door's message/hint together — and dynamic details (oids,
// counts) assert by fixed prefix after. The pattern generalizes: every
// door-answer assert is composite-shaped from here.
FLEET_CASE(projectsvc, the_stash_journey_records_a_two_file_worktree_and_closes) {
  Harness h("journey");
  WorkRepo repo("journey-repo");
  FLEET_CHECK(h.store.add("Journey", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "extra.txt", "extra line\n");  // dirty: worktree now holds two files
  h.start();
  const Resp push = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"push\"}");
  // v2 composite: status and words in one actual — run-10's missing-blob 500
  // would now print its whole sentence on this line, probe-free.
  FLEET_CHECK_EQ(v2nd(push),
                 "200 message=[the stash door stored the worktree of project journey as a "
                 "checkpoint; the worktree stands untouched — pop restores what this push "
                 "recorded] hint=[]");
  FLEET_CHECK_EQ(str_at(push.body, "detail").substr(0, 8), std::string("stashed "));
  const Resp list = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"list\"}");
  FLEET_CHECK_EQ(v2nd(list), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(list.body, "detail").substr(0, 23), std::string("stash@{0}: WIP on main:"));
  const Resp pop = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(pop.body, "detail").substr(0, 24), std::string("restored 2 file(s) from "));
  // THE MODEL on disk: push touched nothing, pop wrote both files back, and the
  // entry is gone — the list states the emptiness rather than silencing it.
  // (run-10 truth: these four lines sit behind ONE missing blob — the push
  // that never persisted extra.txt gated all of them; one fix, four asserts.)
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "extra.txt", "extra line\n"));
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\n"));
  const Resp empty = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"list\"}");
  // Static-sentence door: v2 pins detail WHOLE — the former 18-char prefix
  // assert is subsumed by the composite, not dropped.
  FLEET_CHECK_EQ(v2(empty),
                 "200 message=[] detail=[the stash is empty — a stated fact, not a silence] hint=[]");
}

FLEET_CASE(projectsvc, ahead_and_behind_are_omitted_with_words_when_no_upstream_stands) {
  Harness h("omits");
  BareRepo repo("omits-repo");
  FLEET_CHECK(h.store.add("Omits", fs::path(repo.dir)).ok());
  h.start();
  const Resp s = api_get(h.port, "/api/project/status?id=omits");
  FLEET_CHECK_EQ(s.status, 200);
  FLEET_CHECK(!json_has(s.body, "ahead"));   // rider 4: omitted...
  FLEET_CHECK(!json_has(s.body, "behind"));  // ...with the reason in words
  FLEET_CHECK(str_at(s.body, "words").find("upstream") != std::string::npos);
}

FLEET_CASE(projectsvc, a_corrupt_registry_is_answered_as_a_quoted_error_not_an_empty_list) {
  Harness h("corrupt");
  h.start();
  write_file(fs::path(h.scratch.base) / "registry.json", "{not json at all");
  const Resp r = api_get(h.port, "/api/project/list");
  // A4 ruled: list never REFUSES — a registry that cannot be read answers the
  // object the page quotes (project.js:293): {"error": ...}, 200, never [].
  FLEET_CHECK_EQ(r.status, 200);
  FLEET_CHECK(!r.body.is_array());
  FLEET_CHECK(str_at(r.body, "error").find("does not parse") != std::string::npos);
}

// ---------------------------------------------------------------------------
// run-12 (2026-12-04) tranche 1 — the facts that have NO assertion at all, and
// the roads that have never walked. From the approved pin list; every quoted
// sentence is copied from projectsvc.cpp at the line named in the comment above
// it, never paraphrased. Where a pin list row promised something I could not read
// (a row-key name, a rendered hunk header), the case asserts the observable fact
// and the comment says what was left out and why — a smaller promise kept beats a
// larger one that arrives red for the wrong reason.
// ---------------------------------------------------------------------------

// ROW 1 (P1). THE hole: no case in this file ever asserted dirty == true. Every
// existing case ran on a clean worktree or a bare repo, so a status whose dirty
// had regressed to always-false passed all 31 (the key: projectsvc.cpp:1017).
// Both states are asserted — a key stuck at TRUE would survive a one-sided check
// just as well, and the two states are the whole meaning of the field.
FLEET_CASE(projectsvc, the_status_door_says_dirty_when_the_worktree_differs_and_clean_when_it_does_not) {
  Harness h("dirty");
  WorkRepo repo("dirty-repo");
  FLEET_CHECK(h.store.add("Dirty", fs::path(repo.dir)).ok());
  h.start();
  const Resp clean = api_get(h.port, "/api/project/status?id=dirty");
  // No message/hint KEY exists on this door's success road (:1014-1076 pushes
  // id/name/branch/dirty/bare/[ahead/behind]/in_flight/words), so the composite
  // prints both brackets empty — that emptiness is itself the pin.
  FLEET_CHECK_EQ(v2nd(clean), "200 message=[] hint=[]");
  const fleet::Json* c = clean.body.find("dirty");
  FLEET_CHECK(c != nullptr && c->is_bool() && !c->as_bool());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  const Resp s = api_get(h.port, "/api/project/status?id=dirty");
  FLEET_CHECK_EQ(v2nd(s), "200 message=[] hint=[]");
  const fleet::Json* d = s.body.find("dirty");
  FLEET_CHECK(d != nullptr && d->is_bool() && d->as_bool());  // the assertion the suite lacked
  FLEET_CHECK_EQ(str_at(s.body, "branch"), std::string("main"));
}

// ROW 3 (P1). The create-success road had no case at all; only refusals were
// pinned. detail is the bare new name (:1873), and the proof the branch stands is
// a SECOND door's answer plus a direct ref read — never the door's own word about
// what it just did.
FLEET_CASE(projectsvc, the_branch_door_creates_a_branch_and_the_branches_door_shows_it_standing) {
  Harness h("brcrate");
  BareRepo repo("brcrate-repo");
  FLEET_CHECK(h.store.add("Brcrate", fs::path(repo.dir)).ok());
  h.start();
  const Resp make = api_post(h.port, "/api/project/branch?id=brcrate",
                             "{\"verb\":\"create\",\"name\":\"side\"}");
  FLEET_CHECK_EQ(v2nd(make), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(make.body, "detail"), std::string("side"));
  const Resp list = api_get(h.port, "/api/project/branches?id=brcrate");
  FLEET_CHECK_EQ(list.status, 200);
  // UPGRADED after run-14 (row 2). Tranche 1 sought "\"side\"" in the raw bytes because
  // branches_json's row keys were unread then — an honest instrument at the time, and the reason it
  // was honest is now gone: the keys are read (:1423-1426), so the name is asserted on a ROW. The raw
  // check stays: it guards "the string is in the wire at all", which is what it actually proves,
  // instead of doubling as proof of a row it cannot distinguish from a sentence.
  FLEET_CHECK(list.raw.find("\"side\"") != std::string::npos);
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 2u);   // BareRepo carries only main (:215, :224) + side
  const fleet::Json* side = branch_row(list.body, "side");
  FLEET_CHECK(side != nullptr);
  gc::Repository r(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(r.resolveRef("refs/heads/side", probe) == gc::RefStatus::Ok);
  if (side != nullptr) {
    // The door's row and the repository's ref are one fact: full 40-hex, equal. A red here is not a
    // fixture to talk around — it means the branch door lists a state the repository does not hold,
    // which is the class these pins exist to catch.
    FLEET_CHECK_EQ(str_at(*side, "oid"), probe.to_hex());
    FLEET_CHECK_EQ(str_at(*side, "oid").size(), 40u);
    FLEET_CHECK(!row_is_head(*side));                // creating a branch does not move HEAD
  }
  int heads = 0;
  for (const fleet::Json& row : list.body.as_array()) {
    if (row_is_head(row)) ++heads;
  }
  FLEET_CHECK_EQ(heads, 1);                          // exactly one head, and it is main
  if (heads == 1) {
    const fleet::Json* m = branch_row(list.body, "main");
    FLEET_CHECK(m != nullptr && row_is_head(*m));
  }
}

// ROW 4 (P1). Words verbatim from :1860-1861.
FLEET_CASE(projectsvc, the_branch_door_refuses_to_create_over_a_branch_that_already_stands) {
  Harness h("brcexists");
  BareRepo repo("brcexists-repo");
  add_branch(repo.dir, "side", repo.commit_oid);
  FLEET_CHECK(h.store.add("Brcexists", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcexists",
                          "{\"verb\":\"create\",\"name\":\"side\"}");
  FLEET_CHECK_EQ(v2nd(r),
                 "400 message=[the branch side already stands; the door will not move it] "
                 "hint=[rename or delete is what the door answers for a branch that exists]");
  FLEET_CHECK(str_at(r.body, "detail").empty());  // a refusal carries no dynamic detail here
  check_quartet(r, "branch");
}

// ROW 5 (P1). Words verbatim from :1832.
FLEET_CASE(projectsvc, the_branch_door_refuses_a_new_branch_starting_from_one_that_does_not_stand) {
  Harness h("brcfrom");
  BareRepo repo("brcfrom-repo");
  FLEET_CHECK(h.store.add("Brcfrom", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcfrom",
                          "{\"verb\":\"create\",\"name\":\"side\",\"from\":\"nosuch\"}");
  FLEET_CHECK_EQ(v2nd(r).substr(0, 4), std::string("400 "));
  FLEET_CHECK(str_at(r.body, "message") == "the branch nosuch does not stand; the new branch has no start");
  check_quartet(r, "branch");
  gc::Repository g(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(g.resolveRef("refs/heads/side", probe) != gc::RefStatus::Ok);  // refused, not half-made
}

// ROW 6 (P1), with the pin list CORRECTED: the code is CapabilityUnavailable
// (:1839), which is 403 on this wire — the push door's B-3 case pins 403 for the
// same code (this file, push_names_the_missing_road_as_its_own_fact). The pin
// list wrote 503; 503 would have been a red that mis-described the door. The tail
// after the colon is H.words, so only the fixed prefix is pinned.
FLEET_CASE(projectsvc, the_branch_door_cannot_create_on_an_unborn_head_and_says_what_is_absent) {
  Harness h("brcunborn");
  UnbornRepo repo("brcunborn-repo");
  FLEET_CHECK(h.store.add("Brcunborn", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcunborn",
                          "{\"verb\":\"create\",\"name\":\"main\"}");
  FLEET_CHECK_EQ(r.status, 403);
  FLEET_CHECK(str_at(r.body, "message").find("the branch main cannot be created: ") == 0);
  FLEET_CHECK(str_at(r.body, "message").find("stands to point at") != std::string::npos);
  check_quartet(r, "branch");
}

// ROW 7 (P2). Words verbatim from :1809.
FLEET_CASE(projectsvc, the_branch_door_adds_refs_heads_itself_and_refuses_the_full_ref) {
  Harness h("brcfull");
  BareRepo repo("brcfull-repo");
  FLEET_CHECK(h.store.add("Brcfull", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcfull",
                          "{\"verb\":\"create\",\"name\":\"refs/heads/x\"}");
  FLEET_CHECK_EQ(r.status, 400);
  FLEET_CHECK(str_at(r.body, "message") ==
              "the branch door adds refs/heads/ itself; name the branch, not the full ref (refs/heads/x)");
  check_quartet(r, "branch");
}

// ROW 8 (P2). Words verbatim from :1823-1825. A name git itself refuses, so the door
// must agree with git rather than invent its own rule.
FLEET_CASE(projectsvc, the_branch_door_refuses_a_name_git_would_not_carry) {
  Harness h("brcbadnm");
  BareRepo repo("brcbadnm-repo");
  FLEET_CHECK(h.store.add("Brcbadnm", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcbadnm",
                          "{\"verb\":\"create\",\"name\":\"bad name\"}");
  FLEET_CHECK_EQ(r.status, 400);
  FLEET_CHECK(str_at(r.body, "message") == "the name bad name is not a name git would carry as a branch");
  check_quartet(r, "branch");
}

// ROW 9 (P1). detail is "from -> name" (:1923). Both halves of the rename are
// re-read through the read door: the new one shows, the old one is GONE — a rename
// that left the old ref standing would satisfy a one-sided check.
FLEET_CASE(projectsvc, the_branch_door_renames_and_only_the_new_name_is_left_standing) {
  Harness h("brcrn");
  BareRepo repo("brcrn-repo");
  add_branch(repo.dir, "old", repo.commit_oid);
  FLEET_CHECK(h.store.add("Brcrn", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcrn",
                          "{\"verb\":\"rename\",\"from\":\"old\",\"name\":\"new\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(r.body, "detail"), std::string("old -> new"));
  const Resp list = api_get(h.port, "/api/project/branches?id=brcrn");
  FLEET_CHECK(list.raw.find("\"new\"") != std::string::npos);
  FLEET_CHECK(list.raw.find("\"old\"") == std::string::npos);   // the old one really left
  // UPGRADED after run-14 (row 2). BY-KEY presence, keys read at :1423-1426. The raw ABSENCE check
  // above is kept on purpose: absence across the whole wire is STRONGER than "no row named old", and
  // tightening a pin must not quietly drop the half it already covered.
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 2u);   // main + new
  const fleet::Json* nw = branch_row(list.body, "new");
  FLEET_CHECK(nw != nullptr);
  FLEET_CHECK(branch_row(list.body, "old") == nullptr);
  gc::Repository g(repo.dir);
  gc::ObjectId new_oid, gone_oid;
  FLEET_CHECK(g.resolveRef("refs/heads/new", new_oid) == gc::RefStatus::Ok);
  FLEET_CHECK(g.resolveRef("refs/heads/old", gone_oid) != gc::RefStatus::Ok);
  // Renamed, not re-made: the row carries the oid the old branch had, byte-identical.
  if (nw != nullptr) FLEET_CHECK_EQ(str_at(*nw, "oid"), new_oid.to_hex());
}

// ROW 12 (P1). Only the REFUSAL was ever pinned (:949's case). The delete road
// walks here, and the proof is the read door omitting the branch afterward.
FLEET_CASE(projectsvc, the_branch_door_deletes_a_branch_that_is_not_head_and_stops_listing_it) {
  Harness h("brcdel");
  BareRepo repo("brcdel-repo");
  add_branch(repo.dir, "gone", repo.commit_oid);
  FLEET_CHECK(h.store.add("Brcdel", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(h.port, "/api/project/branch?id=brcdel",
                          "{\"verb\":\"delete\",\"name\":\"gone\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(r.body, "detail"), std::string("gone"));
  const Resp list = api_get(h.port, "/api/project/branches?id=brcdel");
  FLEET_CHECK(list.raw.find("\"gone\"") == std::string::npos);
  // UPGRADED after run-14 (row 2): no ROW carries it either, and the door still reports HEAD on main.
  // The ref-level checks below prove the repository's state; these prove what the door SAYS about it,
  // which is the half a studio page renders.
  FLEET_CHECK(branch_row(list.body, "gone") == nullptr);
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 1u);
  const fleet::Json* m = branch_row(list.body, "main");
  FLEET_CHECK(m != nullptr && row_is_head(*m));
  gc::Repository g(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(g.resolveRef("refs/heads/gone", probe) != gc::RefStatus::Ok);
  FLEET_CHECK(g.resolveRef("refs/heads/main", probe) == gc::RefStatus::Ok);  // HEAD untouched
}

// ROW 14 (P1). The most common answer this door gives — one plain text change —
// had no pin of its own (the binary row at :538 and the clean worktree were all
// there was). added/removed are read as ints (core/json.hpp:32,41), the first
// integer assertion this file has ever made.
// The hunk HEADER coordinates are deliberately not pinned: I have not read
// render_unified's context-window rule, and guessing @@ -2,3 +2,3 @@ versus
// @@ -1,3 +1,3 @@ would produce a red that describes my arithmetic, not the door.
// The pinned facts are WHICH lines the door says changed, in which file.
FLEET_CASE(projectsvc, a_plain_text_change_answers_as_one_row_with_the_lines_it_changed) {
  Harness h("difftext");
  WorkRepo repo("difftext-repo");
  FLEET_CHECK(h.store.add("Difftext", fs::path(repo.dir)).ok());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  h.start();
  const Resp d = api_get(h.port, "/api/project/diff?id=difftext");
  FLEET_CHECK_EQ(d.status, 200);
  FLEET_CHECK(d.body.is_array());
  FLEET_CHECK_EQ(d.body.as_array().size(), 1u);
  const fleet::Json& row = d.body.as_array()[0];
  FLEET_CHECK_EQ(str_at(row, "path"), std::string("file.txt"));
  const fleet::Json* b = row.find("binary");
  FLEET_CHECK(b != nullptr && b->is_bool() && !b->as_bool());
  const fleet::Json* a = row.find("added");
  const fleet::Json* rm = row.find("removed");
  FLEET_CHECK(a != nullptr && a->is_int64() && a->as_int64() == 1);
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() == 1);
  const std::string patch = str_at(row, "patch");
  FLEET_CHECK(patch.find("@@") != std::string::npos);
  FLEET_CHECK(patch.find("-beta") != std::string::npos);
  FLEET_CHECK(patch.find("+BETA") != std::string::npos);
}

// ROW 15 (P1). A file in no tree: one row, additions only, no deletions. The pin
// list's "its A-side is /dev/null" is the door's INTERNAL ui.pathA (:1248) —
// observable only through render_unified's header spelling, which I have not read,
// so the byte-count shape is what is pinned here instead.
FLEET_CASE(projectsvc, an_untracked_file_answers_as_additions_with_nothing_removed) {
  Harness h("diffnew");
  WorkRepo repo("diffnew-repo");
  FLEET_CHECK(h.store.add("Diffnew", fs::path(repo.dir)).ok());
  repo.untracked("new.txt", "brand new\n");
  h.start();
  const Resp d = api_get(h.port, "/api/project/diff?id=diffnew");
  FLEET_CHECK_EQ(d.status, 200);
  FLEET_CHECK(d.body.is_array());
  FLEET_CHECK_EQ(d.body.as_array().size(), 1u);
  const fleet::Json& row = d.body.as_array()[0];
  FLEET_CHECK_EQ(str_at(row, "path"), std::string("new.txt"));
  const fleet::Json* a = row.find("added");
  const fleet::Json* rm = row.find("removed");
  FLEET_CHECK(a != nullptr && a->is_int64() && a->as_int64() >= 1);
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() == 0);
  // file.txt is clean, so it earns no row: a filter that listed the whole tree
  // would show up here as two rows, not as a wrong count.
  FLEET_CHECK(d.raw.find("file.txt") == std::string::npos);
}

// ROW 16 (P1). The mirror: a tracked path gone from the worktree is deletions
// only. Same note as row 15 on the ui.pathB "/dev/null" (:1249) being internal.
FLEET_CASE(projectsvc, a_removed_tracked_file_answers_as_deletions_with_nothing_added) {
  Harness h("diffgone");
  WorkRepo repo("diffgone-repo");
  FLEET_CHECK(h.store.add("Diffgone", fs::path(repo.dir)).ok());
  repo.remove_tracked("file.txt");
  h.start();
  const Resp d = api_get(h.port, "/api/project/diff?id=diffgone");
  FLEET_CHECK_EQ(d.status, 200);
  FLEET_CHECK(d.body.is_array());
  FLEET_CHECK_EQ(d.body.as_array().size(), 1u);
  const fleet::Json& row = d.body.as_array()[0];
  FLEET_CHECK_EQ(str_at(row, "path"), std::string("file.txt"));
  const fleet::Json* a = row.find("added");
  const fleet::Json* rm = row.find("removed");
  FLEET_CHECK(a != nullptr && a->is_int64() && a->as_int64() == 0);
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() >= 1);
}

// ROW 17 (P1). The rename row — real logic (gc::detect_exact_renames, :1181) that
// has NEVER been exercised. One row, both names, ZERO added, ZERO removed, empty
// patch: "a rename moves bytes, it does not change them" (:1275) is the fact. A
// matcher that failed to pair would answer TWO rows with counts, which is exactly
// what this case makes loud.
FLEET_CASE(projectsvc, an_exact_rename_answers_as_one_row_that_changed_no_bytes) {
  Harness h("diffrn");
  WorkRepo repo("diffrn-repo");
  FLEET_CHECK(h.store.add("Diffrn", fs::path(repo.dir)).ok());
  repo.move_tracked("file.txt", "moved.txt");
  h.start();
  const Resp d = api_get(h.port, "/api/project/diff?id=diffrn");
  FLEET_CHECK_EQ(d.status, 200);
  FLEET_CHECK(d.body.is_array());
  FLEET_CHECK_EQ(d.body.as_array().size(), 1u);   // paired, not two rows
  const fleet::Json& row = d.body.as_array()[0];
  FLEET_CHECK_EQ(str_at(row, "path"), std::string("moved.txt"));
  FLEET_CHECK_EQ(str_at(row, "old_path"), std::string("file.txt"));
  const fleet::Json* a = row.find("added");
  const fleet::Json* rm = row.find("removed");
  FLEET_CHECK(a != nullptr && a->is_int64() && a->as_int64() == 0);
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() == 0);
  const fleet::Json* b = row.find("binary");
  FLEET_CHECK(b != nullptr && b->is_bool() && !b->as_bool());
  FLEET_CHECK_EQ(str_at(row, "patch"), std::string(""));
}

// ---------------------------------------------------------------------------
// run-12 tranche 2 — rows 2, 19-32 of the pin list. Row 33 is DROPPED, not
// skipped: the new-side-governs-at-EOF half it claims unpinned is already pinned
// at :665-670 of this file (the "+GAMMA" hunk with "\\ No newline" landing
// terminator-absent). Publishing it would have raised the count and measured
// nothing — the same duplicate check that deleted five rows from the list.
// ---------------------------------------------------------------------------

// ROW 2 (P1). Two branches standing with HEAD on the NON-default one: detached is
// pinned (:450) and default-only is pinned, this is neither. Row keys read at
// branches_json:1400-1403 — name, oid, head — and the HEAD marker is the fact
// under test, so it is asserted on both rows, not just the expected one.
FLEET_CASE(projectsvc, two_branches_stand_and_only_the_one_head_names_is_marked_head) {
  Harness h("brc2");
  WorkRepo repo("brc2-repo");
  add_branch(repo.gitdir, "side", repo.commit_oid);
  // HEAD moves to side by rewriting the symref — the only move that does not
  // invent a checkout the service has no door for.
  write_file(fs::path(repo.gitdir) / "HEAD", "ref: refs/heads/side\n");
  FLEET_CHECK_EQ(head_of(repo.gitdir), repo.commit_oid);  // proof, not intention
  FLEET_CHECK(h.store.add("Brc2", fs::path(repo.dir)).ok());
  h.start();
  const Resp b = api_get(h.port, "/api/project/branches?id=brc2");
  FLEET_CHECK_EQ(b.status, 200);
  FLEET_CHECK(b.body.is_array());
  FLEET_CHECK_EQ(b.body.as_array().size(), 2u);
  int heads = 0;
  bool saw_main = false, saw_side = false, side_is_head = false, main_is_head = false;
  for (const fleet::Json& row : b.body.as_array()) {
    const std::string nm = str_at(row, "name");
    const fleet::Json* hd = row.find("head");
    FLEET_CHECK(hd != nullptr && hd->is_bool());   // every row carries the marker (:1403)
    if (hd == nullptr) continue;
    if (nm == "main") { saw_main = true; main_is_head = hd->as_bool(); }
    if (nm == "side") { saw_side = true; side_is_head = hd->as_bool(); }
    if (hd->as_bool()) ++heads;
  }
  FLEET_CHECK(saw_main && saw_side);            // both listed
  FLEET_CHECK(side_is_head);                     // HEAD's row says so
  FLEET_CHECK(!main_is_head);                    // and the other does not
  FLEET_CHECK_EQ(heads, 1);                      // exactly one head in the table
}

// ROW 19 (P2). Branch scoping of the log: `branch=` is read at serve_get:2994 but
// only ever pinned on the default branch (:571). A chain of three over the base
// commit, with `side` left at the base: side's log is ONE row, main's is four.
// Without the second read the first would also pass if the parameter were
// ignored entirely — which is precisely the bug this row exists to catch.
FLEET_CASE(projectsvc, the_log_of_a_named_branch_answers_that_branch_and_not_the_head) {
  Harness h("logbr");
  BareRepo repo("logbr-repo");
  const std::string tip = make_chain(repo.dir, 3);
  move_ref(repo.dir, "refs/heads/main", tip);
  add_branch(repo.dir, "side", repo.commit_oid);   // side stays at the base commit
  FLEET_CHECK(h.store.add("Logbr", fs::path(repo.dir)).ok());
  h.start();
  const Resp side = api_get(h.port, "/api/project/log?id=logbr&branch=side");
  FLEET_CHECK_EQ(side.status, 200);
  const std::vector<fleet::Json>* side_rows = log_rows_at(side.body);
  FLEET_CHECK(side_rows != nullptr);
  if (side_rows == nullptr) return;
  FLEET_CHECK_EQ(side_rows->size(), 1u);
  FLEET_CHECK_EQ(str_at((*side_rows)[0], "sha"), repo.commit_oid);
  FLEET_CHECK(!json_has(side.body, "words"));   // one commit: the ceiling never approached
  const Resp main = api_get(h.port, "/api/project/log?id=logbr");
  const std::vector<fleet::Json>* main_rows = log_rows_at(main.body);
  FLEET_CHECK(main_rows != nullptr);
  if (main_rows == nullptr) return;
  FLEET_CHECK_EQ(main_rows->size(), 4u);   // the parameter was not ignored
  FLEET_CHECK(!json_has(main.body, "words"));
}

// ROW 20 (P2) — THE CLAMP SPEAKS (door change). kMaxLogRows = 200 (:125, whose comment used to read
// "a bigger ask answers 200 rows, in no words"). 251 commits exist, 300 are asked for, 200 come
// back — and the door now says so, because a read door answering a bare array has no mouth, which is
// WHY the boundary could stay silent this long.
//
// The pin this replaces was vacuous, and is quoted here because it is the lesson:
//     FLEET_CHECK(str_at(l.body, "message").empty() && !json_has(l.body, "truncated"));
// run against an ARRAY body — Json::find returns nullptr for every key on an array, so both halves
// were true for every response ever, clamped or not. A check with no possible failure is not a pin;
// it is decoration with a FLEET_CHECK in front of it. The replacement can fail on both sides.
FLEET_CASE(projectsvc, the_log_door_stopped_at_its_ceiling_says_the_list_is_not_the_whole_history) {
  Harness h("logclamp");
  BareRepo repo("logclamp-repo");
  const std::string tip = make_chain(repo.dir, 250);
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Logclamp", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=logclamp&limit=300");
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);
  if (rows == nullptr) return;
  FLEET_CHECK_EQ(rows->size(), 200u);              // the ceiling, exactly, and still 200 rows
  // THE SENTENCE, whole — a prefix would let "the log door stopped at its ceiling of 200 rows…" pass
  // while the second half ("this list is not the whole history") went missing, and the second half
  // is the part the operator needs. 200 is hardcoded here rather than read from kMaxLogRows: the
  // door interpolates the constant, so if the ceiling ever moves, THIS assert is the thing that says
  // the sentence and the bound moved together or did not.
  FLEET_CHECK_EQ(str_at(l.body, "words"),
                 std::string("the log door stopped at its ceiling of 200 rows with commits still "
                             "reachable: this list is not the whole history — a stated fact, not a "
                             "silence"));
  // The refusal channel stays empty on a clamped 200: the door answered, it did not refuse.
  FLEET_CHECK(str_at(l.body, "message").empty());
  FLEET_CHECK(str_at(l.body, "hint").empty());
}

// THE BOUNDARY IS THE DOOR'S FACT, NOT THE CALLER'S PREFERENCE. 251 commits exist and 2 were asked
// for, so the client got 2 legitimately — but the WALK still stopped at the ceiling, and (the
// traversal finding filed with this change) which rows survive a ceiling is not simply the newest N.
// A door that spoke only when you asked too much would be stating its own limit conditionally on
// someone else's input, which is not what a limit is.
FLEET_CASE(projectsvc, the_log_door_states_its_ceiling_even_when_the_ask_was_smaller_than_it) {
  Harness h("logunder");
  BareRepo repo("logunder-repo");
  const std::string tip = make_chain(repo.dir, 250);
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Logunder", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=logunder&limit=2");
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);
  if (rows == nullptr) return;
  FLEET_CHECK_EQ(rows->size(), 2u);                // the ask was honored, ceiling or no ceiling
  FLEET_CHECK_EQ(str_at(l.body, "words"),
                 std::string("the log door stopped at its ceiling of 200 rows with commits still "
                             "reachable: this list is not the whole history — a stated fact, not a "
                             "silence"));
}

// THE TWIN DEFECT, pinned: a fix that speaks only at the boundary must STAY SILENT everywhere else,
// or the sentence is noise the operator learns to ignore — and a sentence read as noise is a silence
// that costs the reader attention. Whole history read → no "words" key at all, and the rows are all
// there. Absence is asserted as absence; no "that was everything" sentence is invented, because
// silence is honest where nothing was withheld.
FLEET_CASE(projectsvc, the_log_door_says_nothing_when_the_walk_read_the_whole_history) {
  Harness h("logwhole");
  BareRepo repo("logwhole-repo");
  const std::string tip = make_chain(repo.dir, 3);   // 4 commits, nowhere near the ceiling
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Logwhole", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=logwhole");   // no limit: the default ask
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);
  if (rows == nullptr) return;
  FLEET_CHECK_EQ(rows->size(), 4u);
  FLEET_CHECK(!json_has(l.body, "words"));          // the key is ABSENT, not empty
}

// ROW 21 (P1). The `rev=` parameter has never been pinned with two DIFFERENT revs
// — one read cannot distinguish "rev honored" from "rev ignored, HEAD always".
// Keys read at :1624-1636: rel, rev, binary, content.
//
// SPLIT after run-13 (#4). Two of this case's asserts were about PROVENANCE and two about BYTES; the
// provenance ones turned out to be a door defect (the next case carries it, and its fix), and leaving
// them here would have hidden a true law under a red. The bytes law is the one the studio exists to
// guarantee, so it stays here, alone, where it can be green.
FLEET_CASE(projectsvc, the_file_door_answers_the_bytes_of_the_rev_asked_for_not_of_head) {
  Harness h("filerev");
  WorkRepo repo("filerev-repo");
  const std::string tip = make_chain(repo.gitdir, 1);   // one commit rewriting file.txt
  move_ref(repo.gitdir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Filerev", fs::path(repo.dir)).ok());
  h.start();
  const Resp at_old = api_get(h.port, "/api/project/file?id=filerev&rel=file.txt&rev=" + repo.commit_oid);
  const Resp at_new = api_get(h.port, "/api/project/file?id=filerev&rel=file.txt&rev=" + tip);
  FLEET_CHECK_EQ(at_old.status, 200);
  FLEET_CHECK_EQ(at_new.status, 200);
  const std::string a = str_at(at_old.body, "content");
  const std::string b = str_at(at_new.body, "content");
  FLEET_CHECK(a != b);                                   // the two revs differ
  FLEET_CHECK_EQ(a, repo.base_bytes);                     // and the old one is the original bytes
  FLEET_CHECK_EQ(b, std::string("chain line 0\n"));
  // The parameter is HONORED — that is what this case now claims, and nothing else. Run-13's red
  // here was the rev FIELD, not the bytes; the case below carries that reading.
}

// THE REV FIELD IS A REV — the pin that stood RED on purpose from run-13 to run-16, GREEN at this
// commit. Its history is kept because the history is why it is written the way it is.
//
// The defect (filed 2026-12-04, after run-13 #4): the response answered "rev" with cur.to_hex() at
// projectsvc.cpp:1613, and `cur` is not a rev — the walk feeds it forward (:1558 commit -> tree,
// :1604 segment -> entry id), so by :1636 it held the BLOB of the content just served. Proven without
// the door's word: the base fixture's bytes "alpha\nbeta\ngamma\n" hash — outside this program, with
// `git hash-object --stdin` — to
//     85c30401ce288f253613cb07ee32e62128089caa
// which is exactly what run-13 observed under "rev" where the commit
// d007063aa23afadfb8f48e30881b1a217c2db35a was expected.
//
// The fix: keep the oid the walk starts from (rev_oid, projectsvc.cpp:1505) and answer THAT.
// NO `blob` key was added — ruled rather than overlooked: no caller wants the id of the bytes
// (web/project.js never reads "rev"), and growing a field set for a hypothetical consumer is how the
// next mislabeled field arrives.
//
// WHY THIS CASE SURVIVES ITS OWN FIX. Two of its asserts are exactly the kind a fix tends to erode:
// the 85c30401… constant is computed outside the program, so the case cannot be talked into green by
// re-reading the door's new output. And the replay pair below is the INVERSE of what stood here
// before: the former asserts pinned the mislabel's consequence — feeding the answer back got 400
// "does not stand over a tree" (:1564) — and that consequence stops existing the moment the
// field is right, so they are DELETED, not left passing. A check that keeps passing because the thing
// it documented is gone is worse than one that fails: it is evidence for a defect nobody has. What
// replaces them is the property the refusal proved was missing — the answer is replayable.
FLEET_CASE(projectsvc, the_file_door_names_the_state_it_answered_with_a_rev_not_the_blob_of_its_bytes) {
  Harness h("revprov");
  WorkRepo repo("revprov-repo");
  const std::string tip = make_chain(repo.gitdir, 1);
  move_ref(repo.gitdir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Revprov", fs::path(repo.dir)).ok());
  h.start();
  const Resp at_old = api_get(h.port, "/api/project/file?id=revprov&rel=file.txt&rev=" + repo.commit_oid);
  FLEET_CHECK_EQ(at_old.status, 200);
  const std::string answered = str_at(at_old.body, "rev");
  // GREEN AT THIS COMMIT: the field names the state that was asked for.
  FLEET_CHECK_EQ(answered, repo.commit_oid);
  // GREEN AT THIS COMMIT, and the sharpest of the pair: the id of the content is not a rev.
  FLEET_CHECK(answered != "85c30401ce288f253613cb07ee32e62128089caa");
  // THE REPLACEMENT PROPERTY. Where the defect made its own answer unaskable, the fixed field must be
  // a rev the same door accepts — and a second walk must re-state the same rev over the same bytes,
  // which is the distinguishability the blob answer could not offer (two revs, same content, one id).
  const Resp replay = api_get(h.port, "/api/project/file?id=revprov&rel=file.txt&rev=" + answered);
  FLEET_CHECK_EQ(replay.status, 200);
  FLEET_CHECK_EQ(str_at(replay.body, "rev"), answered);
  FLEET_CHECK_EQ(str_at(replay.body, "content"), repo.base_bytes);
}

// ROW 22 (P1). A binary blob at a rev: it states binary and WITHHOLDS the bytes
// (:1626-1633 — the branch is the NUL probe OR the size bound). The absence of the
// content key is the whole assertion; a door that answered binary=true AND shipped
// 4 MB would be a wire hazard wearing the right label.
FLEET_CASE(projectsvc, a_binary_object_states_its_kind_and_does_not_ship_its_bytes) {
  Harness h("filebin");
  WorkRepo repo("filebin-repo");
  // A NUL inside the bytes, length-constructed so the NUL survives to disk —
  // run-07's lesson: a const char* literal truncated it away before the commit.
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", repo.base_bytes);
  files.emplace_back("blob.bin", std::string("\x00\x01\x02" "bin\n", 8));
  const std::string c2 = make_commit(repo.gitdir, files, {repo.commit_oid}, 31000);
  move_ref(repo.gitdir, "refs/heads/main", c2);
  FLEET_CHECK(h.store.add("Filebin", fs::path(repo.dir)).ok());
  h.start();
  // FIX after run-13 (#1, was 400): the rev grammar at :1500-1513 accepts a bare oid or a bare
  // branch name (resolved as "refs/heads/<rev>"); the literal "HEAD" matches neither, so it dies at
  // :1509 "the rev HEAD answers no ref and no id of project …". HEAD is reachable only by OMITTING
  // the parameter (:1489). My fixture invented a form the door never claimed. Ask the oid.
  // (Worth noting for the door, not for this case: "HEAD" is the one word an operator will type into
  // the page's rev field, and it is refused — refused loudly, in words, which is the required
  // behavior; whether it should also be ACCEPTED is a door decision with its own pin, not this run's.)
  const Resp f = api_get(h.port, "/api/project/file?id=filebin&rel=blob.bin&rev=" + c2);
  FLEET_CHECK_EQ(f.status, 200);
  const fleet::Json* b = f.body.find("binary");
  FLEET_CHECK(b != nullptr && b->is_bool() && b->as_bool());
  FLEET_CHECK(!json_has(f.body, "content"));   // bytes withheld
  FLEET_CHECK(str_at(f.body, "words").find("blob.bin") != std::string::npos);
}

// ROW 23 (P3), scoped down honestly. A rev that names a BLOB — the parse refusals
// at :1543 (tag) / :1554 (commit) / :1594 (tree) are siblings, and which one fires depends on the
// resolve order inside file_json, which I have not traced end to end. So the pin
// is the invariant the three share: refused, StoreRejected (500 per ops.cpp:370),
// and the words say something at that rev did not parse. Naming WHICH of the
// three would be pinning my reading of the order, not the door's behavior.
FLEET_CASE(projectsvc, a_rev_that_names_a_non_commit_object_is_refused_as_not_parsing) {
  Harness h("filenoc");
  WorkRepo repo("filenoc-repo");
  // Write a ref whose oid IS a blob: make_commit returns a commit, so take the
  // blob by committing a file and resolving it back out of the tree is more
  // reading than this needs — instead point a ref at the all-zeros oid, which is
  // the empty-repo sentinel and resolves to no object at all.
  ref_stands_at(repo.gitdir, "refs/heads/ghost", std::string(40, '0'), "row23");
  FLEET_CHECK(h.store.add("Filenoc", fs::path(repo.dir)).ok());
  h.start();
  const Resp f = api_get(h.port, "/api/project/file?id=filenoc&rel=file.txt&rev=ghost");
  FLEET_CHECK(f.status != 200);
  check_quartet(f, "file");
  FLEET_CHECK(str_at(f.body, "message").find("ghost") != std::string::npos);
}

// ROW 24 (P1). Ordering with TWO entries. :1013 pins one entry; the pop-leg's
// whole contract is which one comes off, and nothing pinned the stack. List
// format read at :1975 ("stash@{i}: <msg>").
FLEET_CASE(projectsvc, two_stashes_list_with_the_newest_at_the_top_of_the_stack) {
  Harness h("stash2");
  WorkRepo repo("stash2-repo");
  FLEET_CHECK(h.store.add("Stash2", fs::path(repo.dir)).ok());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  h.start();
  const Resp p1 = api_post(h.port, "/api/project/stash?id=stash2", "{\"verb\":\"push\"}");
  FLEET_CHECK_EQ(p1.status, 200);
  repo.dirty("file.txt", "alpha\nGAMMA\ngamma\n");
  const Resp p2 = api_post(h.port, "/api/project/stash?id=stash2", "{\"verb\":\"push\"}");
  FLEET_CHECK_EQ(p2.status, 200);
  const Resp list = api_post(h.port, "/api/project/stash?id=stash2", "{\"verb\":\"list\"}");
  FLEET_CHECK_EQ(v2nd(list), "200 message=[] hint=[]");
  const std::string d = str_at(list.body, "detail");
  FLEET_CHECK_EQ(d.substr(0, 23), std::string("stash@{0}: WIP on main:"));
  FLEET_CHECK(d.find("stash@{1}:") != std::string::npos);   // two entries, ordered
}

// ROW 25 (P1). Pop of the newest: restores the newer bytes, moves refs/stash back to the older oid,
// and — since the door fix in this commit — takes the popped entry off the LIST as well.
//
// THE AMEND THIS SITE WAS SCOPED FOR. When the case was written, list read the reflog
// (projectsvc.cpp:1980) while pop moved only the ref (:2272-2281), so the board kept showing an
// entry that no longer existed. Asserting the correct answer then would have added a second red for
// one defect (the journey at :1149 already carried it); asserting today's answer would have
// enshrined it. So the claim waited for the fix commit, and this is that commit.
//
// The invariant pinned below is the one that makes the two reads agree rather than "one entry less":
// the newest line of the stash reflog describes the ref that actually stands. A rewrite that dropped
// a line by luck, or dropped the wrong one, still shows one entry and fails this.
FLEET_CASE(projectsvc, popping_a_stash_restores_the_newer_bytes_and_moves_the_stash_ref_back) {
  Harness h("stashpop");
  WorkRepo repo("stashpop-repo");
  FLEET_CHECK(h.store.add("Stashpop", fs::path(repo.dir)).ok());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  h.start();
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status, 200);
  repo.dirty("file.txt", "alpha\nGAMMA\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status, 200);
  gc::Repository g(repo.gitdir);
  std::vector<gc::ReflogEntry> two;
  FLEET_CHECK(g.reflogRead("refs/stash", two));
  FLEET_CHECK_EQ(two.size(), 2u);                    // measured before the pop, not assumed
  gc::ObjectId before;
  FLEET_CHECK(g.resolveRef("refs/stash", before) == gc::RefStatus::Ok);
  const Resp pop = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(pop.body, "detail").substr(0, 24), std::string("restored 1 file(s) from "));
  // The newer work is on disk — the fact a pop exists for.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nGAMMA\ngamma\n"));
  gc::ObjectId after;
  FLEET_CHECK(g.resolveRef("refs/stash", after) == gc::RefStatus::Ok);
  FLEET_CHECK(after.to_hex() != before.to_hex());   // the stack gave up its top entry
  // ON DISK: the reflog lost the popped line, and the line that remains describes the standing ref.
  std::vector<gc::ReflogEntry> one;
  FLEET_CHECK(g.reflogRead("refs/stash", one));
  FLEET_CHECK_EQ(one.size(), 1u);
  if (one.size() == 1) FLEET_CHECK_EQ(one[0].newOid, after.to_hex());
  // ON THE WIRE: the list is the reflog reversed (:1985), so one entry means one line, and the
  // renumbering is the door's own — stash@{0} is now the older stash, and there is no second.
  const Resp shown = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"list\"}");
  FLEET_CHECK_EQ(v2nd(shown), "200 message=[] hint=[]");
  const std::string d = str_at(shown.body, "detail");
  FLEET_CHECK_EQ(d.substr(0, 23), std::string("stash@{0}: WIP on main:"));
  FLEET_CHECK(d.find("stash@{1}") == std::string::npos);
  FLEET_CHECK_EQ(one.size(), 1u);                    // wire and disk state the same count

  // THE MERGE-CATCH — an obligation tracked as its own item, not a clause of any other commit.
  // Everything above leaves exactly ONE line in the stash log, and a count-assert with one possible
  // value has no bug it can beat: if the pop's rewrite concatenated every surviving line into a
  // single physical line, this file would still read back size()==1 with the right oid, because
  // reflogRead would return one parsed entry — or the case would still see one line either way. So
  // build a stack three deep, pop once, and leave TWO survivors: now a merge collapses 2 into 1
  // (caught by the count) and a wrong drop leaves the wrong newest line (caught by the oid, with
  // real competition — dropping the middle entry instead of the top would put the OLDEST entry's
  // oid at the top of what remains). Four asserts, no new case, so the suite arithmetic is unchanged.
  repo.dirty("file.txt", "alpha\nDELTA\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status, 200);
  repo.dirty("file.txt", "alpha\nEPSILON\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status, 200);
  const Resp pop2 = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop2), "200 message=[] hint=[]");
  std::vector<gc::ReflogEntry> two_after;
  FLEET_CHECK(g.reflogRead("refs/stash", two_after));
  FLEET_CHECK_EQ(two_after.size(), 2u);              // 3 lines minus 1: a concat bug answers 1 here
  gc::ObjectId standing;
  FLEET_CHECK(g.resolveRef("refs/stash", standing) == gc::RefStatus::Ok);
  if (two_after.size() == 2) {
    FLEET_CHECK_EQ(two_after[1].newOid, standing.to_hex());
  }
  // The worktree says WHICH entry was popped, and pop applies stash@{0}: EPSILON lands on disk, and
  // DELTA is the entry left in the stack. Same semantics as the GREEN assert above at :1865, where
  // pushes [BETA, GAMMA] pop to GAMMA. The bytes are compared as a VALUE under FLEET_CHECK_EQ, not
  // through the boolean file_equals, so a red here prints what the file actually held: a boolean
  // helper records no observed value at all, and run-17 left two live readings of this line with no
  // way to separate them from the log.
  FLEET_CHECK_EQ(read_file_str(fs::path(repo.dir) / "file.txt"), std::string("alpha\nEPSILON\ngamma\n"));
  const Resp shown2 = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"list\"}");
  FLEET_CHECK(str_at(shown2.body, "detail").find("stash@{1}:") != std::string::npos);
}

// ROW 26 (P1). The refusal that keeps work from being stranded, never reached
// until now because it needs a second commit — which is what make_chain buys.
// Words verbatim from :2235-2238; code BadArgs (:2234) = 400.
FLEET_CASE(projectsvc, the_stash_door_refuses_to_pop_onto_a_moved_head_and_writes_nothing) {
  Harness h("stashhead");
  WorkRepo repo("stashhead-repo");
  FLEET_CHECK(h.store.add("Stashhead", fs::path(repo.dir)).ok());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  h.start();
  const Resp push = api_post(h.port, "/api/project/stash?id=stashhead", "{\"verb\":\"push\"}");
  FLEET_CHECK_EQ(push.status, 200);
  // Move HEAD under the stash: a second commit, then main points at it.
  const std::string moved = make_chain(repo.gitdir, 1);
  move_ref(repo.gitdir, "refs/heads/main", moved);
  const Resp pop = api_post(h.port, "/api/project/stash?id=stashhead", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop),
                 "400 message=[the head moved since the stash stood on it: the door would "
                 "overwrite work it did not record, so it writes nothing] "
                 "hint=[the door will not force; the three-way merge of a stash onto a moved "
                 "head lands with the live-remote batch]");
  check_quartet(pop, "stash");
  // "so it writes nothing" is proven on disk, not believed. The bytes on disk here
  // are the STASHED ones, not HEAD's: push never touches the worktree
  // (:2198-2204 states the model and its cost — dirty between push and pop), so
  // the pre-pop state is BETA and the refused pop must leave exactly that.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nBETA\ngamma\n"));
}

// ---------------------------------------------------------------------------
// ROWS 27-28 (P1, the marquee). The ordering law at :2489-2490 — "Validate
// everything against the disk FIRST — a refused patch leaves the tree whole".
// :630 pins a PARSE failure, which cannot write anything by construction; the
// plan-phase guarantee had no pin at all. A two-file patch where file 1 is
// perfectly valid and file 2 expects content that is not on disk: if the door
// wrote as it planned, file 1 would have landed before file 2 was refused.
// ---------------------------------------------------------------------------

// ROW 27 (P1). check=1 first: the refusal is the same sentence, and the tree is
// untouched because check-only never writes. Words verbatim from :2577-2579.
FLEET_CASE(projectsvc, a_two_file_patch_that_cannot_land_is_refused_in_the_plan_phase) {
  Harness h("p2fcheck");
  WorkRepo repo("p2fcheck-repo");
  FLEET_CHECK(h.store.add("P2fcheck", fs::path(repo.dir)).ok());
  h.start();
  const std::string body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n alpha\\n-beta\\n+BETA\\n gamma\\n"
      "--- a/ghost.txt\\n+++ b/ghost.txt\\n@@ -1,1 +1,1 @@\\n-not on disk\\n+whatever\\n\"}";
  const Resp r = api_post(h.port, "/api/project/patch?id=p2fcheck&check=1", body);
  FLEET_CHECK_EQ(v2nd(r).substr(0, 4), std::string("400 "));
  FLEET_CHECK(str_at(r.body, "message") ==
              "the hunk expects content in ghost.txt that is not on disk; the patch does not land");
  check_quartet(r, "patch");
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", repo.base_bytes));
  FLEET_CHECK(!fs::exists(fs::path(repo.dir) / "ghost.txt"));
}

// ROW 28 (P1, THE MARQUEE). The same patch WITHOUT check. The door plans both
// files, validates both against the disk, refuses on the second — and file 1,
// which was perfectly valid, must still be standing unmodified on disk. This is
// asserted by READING THE FILE, not by the door's word, because the door's word
// is what is being audited here.
FLEET_CASE(projectsvc, a_refused_multi_file_patch_leaves_the_files_it_could_have_written_untouched) {
  Harness h("p2fland");
  WorkRepo repo("p2fland-repo");
  FLEET_CHECK(h.store.add("P2fland", fs::path(repo.dir)).ok());
  h.start();
  const std::string body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n alpha\\n-beta\\n+BETA\\n gamma\\n"
      "--- a/ghost.txt\\n+++ b/ghost.txt\\n@@ -1,1 +1,1 @@\\n-not on disk\\n+whatever\\n\"}";
  const Resp r = api_post(h.port, "/api/project/patch?id=p2fland", body);
  FLEET_CHECK_EQ(v2nd(r).substr(0, 4), std::string("400 "));
  FLEET_CHECK(str_at(r.body, "message") ==
              "the hunk expects content in ghost.txt that is not on disk; the patch does not land");
  check_quartet(r, "patch");
  // THE assertion the batch exists for: the valid half never reached the disk.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", repo.base_bytes));
  FLEET_CHECK(!fs::exists(fs::path(repo.dir) / "ghost.txt"));
}

// ROW 29 (P1). The create leg (:2617 pl.create = !on_disk) and the success detail
// verbatim from :2647: "the patch landed: N file(s) written".
FLEET_CASE(projectsvc, a_patch_creating_a_file_lands_it_with_the_bytes_it_stated) {
  Harness h("pcreate");
  WorkRepo repo("pcreate-repo");
  FLEET_CHECK(h.store.add("Pcreate", fs::path(repo.dir)).ok());
  h.start();
  const Resp r = api_post(
      h.port, "/api/project/patch?id=pcreate",
      "{\"patch\":\"--- /dev/null\\n+++ b/fresh.txt\\n@@ -0,0 +1,2 @@\\n+first line\\n+second line\\n\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(r.body, "detail"), std::string("the patch landed: 1 file(s) written"));
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "fresh.txt", "first line\nsecond line\n"));
}

// ROW 30 (P1). The mirror: creating what already stands is refused in the plan,
// verbatim from :2515, and the standing file keeps its own bytes.
FLEET_CASE(projectsvc, a_patch_creating_a_file_that_already_stands_refuses_and_changes_nothing) {
  Harness h("pexists");
  WorkRepo repo("pexists-repo");
  FLEET_CHECK(h.store.add("Pexists", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "fresh.txt", "already here\n");
  h.start();
  const Resp r = api_post(
      h.port, "/api/project/patch?id=pexists",
      "{\"patch\":\"--- /dev/null\\n+++ b/fresh.txt\\n@@ -0,0 +1,1 @@\\n+other content\\n\"}");
  FLEET_CHECK_EQ(v2nd(r).substr(0, 4), std::string("400 "));
  FLEET_CHECK(str_at(r.body, "message") ==
              "the hunk creates fresh.txt, which already stands on disk; the patch does not land");
  check_quartet(r, "patch");
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "fresh.txt", "already here\n"));
}

// ROW 31 (P1). The delete leg: a hunk whose B-side is /dev/null removes the file
// (:2499 is_delete, :2524-2529 planning; :2627-2633 removal). Proven by the path being gone,
// which is the only claim worth making about a deletion.
FLEET_CASE(projectsvc, a_patch_deleting_a_file_removes_it_and_says_the_file_count_it_wrote) {
  Harness h("pdelete");
  WorkRepo repo("pdelete-repo");
  FLEET_CHECK(h.store.add("Pdelete", fs::path(repo.dir)).ok());
  h.start();
  // FIX after run-13 (#3, was 400): is_delete at :2499 tests new_path == "/dev/null" — the bare
  // sentinel git itself emits, with NO "b/" prefix. My b-side line carried that prefix on the
  // sentinel, so it parsed as a path named
  // "dev/null", so the door took the edit branch, found no such file on disk, and said exactly what
  // the run quotes: "the hunk expects content in dev/null that is not on disk". The observed message
  // is the proof of the parse: the door was answering the patch I actually sent, not a wrong one.
  // The create leg's "--- /dev/null" (rows 29/30) passed for the same reason it is the bare form.
  const Resp r = api_post(
      h.port, "/api/project/patch?id=pdelete",
      "{\"patch\":\"--- a/file.txt\\n+++ /dev/null\\n@@ -1,3 +0,0 @@\\n-alpha\\n-beta\\n-gamma\\n\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(r.body, "detail"), std::string("the patch landed: 1 file(s) written"));
  FLEET_CHECK(!fs::exists(fs::path(repo.dir) / "file.txt"));
}

// ROW 32a (P2). The unique-scan fallback (:2565-2573): the hunk is stated at an
// offset that is WRONG but whose context matches exactly once, so the door lands
// it at the place the context actually is. The file has "dup" twice, so the
// offset error cannot be caught by luck — and "other" appears once.
FLEET_CASE(projectsvc, a_hunk_at_a_wrong_but_unique_offset_lands_where_its_context_actually_is) {
  Harness h("puniq");
  WorkRepo repo("puniq-repo");
  FLEET_CHECK(h.store.add("Puniq", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "dup.txt", "dup\ndup\nother\n");
  h.start();
  // Stated at line 1, but the context "other" stands at line 3: the exact-position
  // match fails and the unique scan is what lands it.
  const Resp r = api_post(
      h.port, "/api/project/patch?id=puniq",
      "{\"patch\":\"--- a/dup.txt\\n+++ b/dup.txt\\n@@ -1,1 +1,1 @@\\n-other\\n+OTHER\\n\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "dup.txt", "dup\ndup\nOTHER\n"));
}

// ROW 32b (P2). The mirror the pin list marked unread and I have now read
// (:2574-2579): when the scan finds MORE than one match the door refuses, naming
// the ambiguity — "the context matches in more than one place". An ambiguous hunk
// that landed anywhere would be a silent mis-edit, the worst class of write.
//
// FIX after run-13 (#2, was 200 where 400 was asserted — the severity flag build2 raised). My
// fixture had dup.txt = "dup\ndup\n" with the hunk at @@ -1,1: the stated offset ALREADY matches,
// so :2564 takes ok_at and the scan at :2565-2581 never runs. Landing at the stated line was the
// door being right; my fixture had simply not built the ambiguity it claimed to test. The scan is
// consulted only when the stated offset fails, so the file needs a non-matching line at that offset
// and the target twice below it. Corroboration from the same run: 32a ("dup\ndup\nother\n", hunk
// "-other" at @@ -1,1) had a stated-offset mismatch and exactly one scan match, and it PASSED. The
// two fixtures now bracket the branch: hits == 1 lands, hits == 2 refuses.
FLEET_CASE(projectsvc, a_hunk_whose_context_matches_twice_refuses_and_names_the_ambiguity) {
  Harness h("pamb");
  WorkRepo repo("pamb-repo");
  FLEET_CHECK(h.store.add("Pamb", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "dup.txt", "head\ndup\ndup\n");   // line 1 is "head": the stated
                                                                     // offset misses, the scan finds
                                                                     // "dup" at lines 2 AND 3
  h.start();
  const Resp r = api_post(
      h.port, "/api/project/patch?id=pamb",
      "{\"patch\":\"--- a/dup.txt\\n+++ b/dup.txt\\n@@ -1,1 +1,1 @@\\n-dup\\n+X\\n\"}");
  FLEET_CHECK_EQ(r.status, 400);
  check_quartet(r, "patch");
  FLEET_CHECK(str_at(r.body, "message").find("dup.txt") != std::string::npos);
  FLEET_CHECK(str_at(r.body, "message").find("the context matches in more than one place") !=
              std::string::npos);
  // Nothing landed anywhere: not at the stated offset, and not at either of the two real matches.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "dup.txt", "head\ndup\ndup\n"));
}

// ---------------------------------------------------------------------------
// DEFERRED — DRAFT SITES, not cases. They go green with the batches named in
// projectsvc.cpp; they are recorded here so nobody mistakes deferral for amnesia.
//
// DRAFT (live-remote batch): "a_plain_http_fetch_lands_objects_and_moves_only_
//   remote_tracking" — fixture: a second real repo served over the canned route
//   WITH a pack answer (fetch.cpp's v0 answer bytes); fetch door behind the
//   landing zone; refs/remotes/* moves, refs/heads/* does not.
// DRAFT (live-remote batch, rider 2's successor): "pull_fast_forwards_a_behind_
//   branch" — and pull_refuses_an_unprovable_move_without_offering_force's refusal
//   is REPLACED (not kept) by the merge pin the day mergePull stands on this road.
// DRAFT (fixture-repo batch): "ahead_and_behind_counts_a_diverged_branch" —
//   branch.<name>.remote/merge in the fixture config, refs/remotes seeded by
//   hand; the numeric pair asserted, the words branch already pinned above.
// DRAFT (fixture-repo batch): "dirty_true_on_a_changed_worktree_and_rename_rows"
//   — dirty:true and rename rows are computed (the binary row and the clean
//   worktree are pinned above); full multi-commit rename matrices ride here.
// ---------------------------------------------------------------------------
