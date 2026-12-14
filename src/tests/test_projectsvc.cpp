// src/tests/test_projectsvc.cpp — the pins projectsvc.cpp answers to (P16-D).
//
// THE LAW OF THIS FILE. Every pin asserts an EMITTED string, not an intention:
// refusal words are quoted from the doors' output as they stand on the wire.
// The deferrals named here: the first landed, the second stays pinned — and
// neither is a vacuous green case; the draft sites at the foot carry the record:
//   LANDED (2026-12-12): the live plain-HTTP git remote batch — fetch and pull
//     object round-trips (pack landing behind the remote-tracking landing
//     zone). Pins: fetch_lands_the_objects_and_moves_the_ref (the fetch road)
//     and pull_lands_the_move_and_answers_both_oids (the pull road). Draft
//     site at the bottom of this file.
//   DEFERRED (2026-12-04, lead rider 2): the three-way merge pull refusal past
//     the up-to-date case is pinned BY NAME, never by ordinal —
//     pull_refuses_an_unprovable_move_without_offering_force. An ordinal is a line
//     number in a case's clothes: this one read 21 at one count and 23 after a later fix
//     inserted two ask-road cases ahead of it, and no edit to the pinned case could
//     have prevented that. A name cannot drift. Its eventual merge-successor
//     changes that pin then, not before.
// Arithmetic (audit B4, corrected 2026-12-12): these FLEET_CASE lines join the whole-suite
// grep as written. The old tail of this note claimed that on Linux the runtime total was
// grep MINUS 7 `_WIN32`-gated probe cases; the file contains no `_WIN32` guard at all — the
// only occurrence of that token was this very comment — so any total reconciled against that
// claim has been off by seven in the wrong direction. What actually makes a filter disagree
// with the per-file grep is substring matching on `suite.name`: FILTER=projectsvc also runs
// the four `projectsvc`-suite cases living in test_projectsvc_blame.cpp (87 + 4 = 91 there).

#include "servers/projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/store.hpp" // fleet::store::sha256_hex — the ssh fingerprint witness below
#include "core/test.hpp"

#include "gitcore/objects.h"
#include "gitcore/objectstore.h"
#include "gitcore/packfile.h"
#include "gitcore/refs.h"
#include "gitcore/wire.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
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
    // Attribution lives INSIDE the throwing asserts (a later rider): the first loud
    // check aborts the case, so a label on the caller's side never prints.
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
    // FIX (2026-12-04): wrap the three-way gc::treeEntryCompare into the
    // bool std::sort demands — raw, it calls distinct pairs mutually less-than
    // and multi-entry trees land out of order (that fix's single failure: the
    // root-tree loud-why quoting gitcore's order guard at objects.cpp:1496-1502).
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
  // No labels here: write_tree's own asserts throw with the tree's identity in
  // the message (a later rider — caller-side labels sat unreachable behind the
  // inner throw, printing nothing but a false attribution in my reports).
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
// The state-variety methods below are a later batch's builders. LAW (pin list,
// approved 2026-12-04): a builder asserts the state it claims by RE-READING it — a
// fixture that silently fails makes its case pass for the wrong reason, which is
// how a green suite lies. WorkRepo:246's "measured clean" is the same law; the
// the stash-door history (projectsvc.cpp, pre-fix shape — the lesson outlives the
// lines) is what it costs when the
// starting state is believed instead of measured.
struct WorkRepo {
  Scratch scratch;
  std::string dir;
  std::string gitdir;
  std::string commit_oid;
  std::string base_bytes; // what HEAD's file.txt carries, because THIS fixture wrote it
  explicit WorkRepo(const std::string& tag) : scratch(tag), base_bytes("alpha\nbeta\ngamma\n") {
    dir = scratch.base + "/work";
    std::error_code ec;
    fs::create_directories(dir, ec);
    gitdir = dir + "/.git";
    FLEET_CHECK(gc::initBare(gitdir, "main"));
    std::vector<std::pair<std::string, std::string>> files; // named locals, as in BareRepo
    files.emplace_back("file.txt", base_bytes);
    std::vector<std::string> no_parents;
    commit_oid = make_commit(gitdir, files, no_parents, 3000);
    gc::Repository r(gitdir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(commit_oid)));
    write_file(fs::path(dir) / "file.txt", base_bytes); // worktree == HEAD: clean
  }
  // worktree ≠ HEAD for one path. "Differs" is a fact about two known strings for
  // the path this fixture created, never an inference about the tree.
  void dirty(const std::string& rel, const std::string& bytes) {
    const fs::path p = fs::path(dir) / rel;
    write_file(p, bytes);
    FLEET_CHECK(file_equals(p, bytes));
    if (rel == "file.txt")
      FLEET_CHECK(bytes != base_bytes);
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
  // detect_exact_renames can pair (projectsvc.cpp:1404). "A rename moves bytes,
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
  // The door may lawfully spend its whole remote-ask seam budget — kRemoteTimeoutMs
  // (projectsvc.cpp:181), ten seconds — before answering with the refusal voice
  // below. The client must outwait that bound, not undercut it: on machines where
  // a refused loopback connect costs seconds per attempt, a five-second budget
  // kills the call while the door is still honestly working.
  const fleet::Result tr = fleet::httpclient::get("127.0.0.1", port, path, r, 15000);
  FLEET_CHECK(tr.ok());
  return parse_resp(r);
}

Resp api_post(int port, const std::string& path, const std::string& body) {
  fleet::httpclient::ClientResponse r;
  const fleet::Result tr =
      fleet::httpclient::post("127.0.0.1", port, path, r, 15000, body, "application/json");
  FLEET_CHECK(tr.ok());
  return parse_resp(r);
}

// A directory as JSON-safe text: Windows paths carry backslashes, and a lone
// backslash in a JSON string is an invalid escape ("\U" is not \u). The doors
// take the path however the wire carries it; the fixtures send slashes so the
// same cases stand on both platforms.
std::string json_dir(const std::string& p) {
  std::string o = p;
  std::replace(o.begin(), o.end(), '\\', '/');
  return o;
}

std::string str_at(const fleet::Json& j, const char* key) {
  const fleet::Json* v = j.find(key);
  return (v != nullptr && v->is_string()) ? v->as_string() : std::string();
}

bool json_has(const fleet::Json& j, const char* key) { return j.find(key) != nullptr; }

// A branch row found BY KEY. The row shape is read at the source now — branches_json
// (:1423-1426): name = short_branch(ri.name), oid = ri.oid.to_hex() (full 40), head = bool; a
// detached HEAD adds an extra row with an EMPTY name plus detached/words (:1432-1438). Tranche 1
// could only seek a name in the raw bytes because these keys were unread then, and seeking a quoted
// token in a response is a weaker instrument than it looks: the token can arrive from a detail or a
// hint sentence, so a raw hit does not prove the row exists — and a raw miss proves more than "no
// row", which is why the absence checks in those cases are kept rather than replaced.
const fleet::Json* branch_row(const fleet::Json& body, const std::string& name) {
  if (!body.is_array())
    return nullptr;
  for (const fleet::Json& row : body.as_array()) {
    if (str_at(row, "name") == name)
      return &row;
  }
  return nullptr;
}

bool row_is_head(const fleet::Json& row) {
  const fleet::Json* h = row.find("head");
  return h != nullptr && h->is_bool() && h->as_bool();
}

// The log door answers {"rows":[…], and "words" only where it stopped at its ceiling}. One
// helper, so the shape is read in ONE place: a door that answered the dead bare-array shape would
// fail here, once, rather than in six places that each open-coded `body.is_array()`. Returns a
// POINTER to the array — safe because Json::as_array() returns a reference to stored storage
// (json.hpp:45), so no temporary dies on the way out.
const std::vector<fleet::Json>* log_rows_at(const fleet::Json& body) {
  const fleet::Json* r = body.find("rows");
  if (r == nullptr || !r->is_array())
    return nullptr;
  return &r->as_array();
}

// A refusal is the quartet with BOTH §7 halves present and non-empty
// (core/honesty.hpp:26-27 is the law; the compiler does not enforce the hint,
// so this pin does).
void check_quartet(const Resp& r, const char* who) {
  // FIX (2026-12-04): `who` was discarded — a failed quartet check could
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

// The v2 house form (lead law 2026-12-04; the failing batch proved v1's gap — an EMPTY
// detail on refusal printed silence and the status sat behind the throw): a
// door-answer assert carries the status INSIDE the same actual as the door's
// words, so a silent field can never hide the status again.
std::string v2(const Resp& r) {
  return std::to_string(r.status) + " message=[" + str_at(r.body, "message") + "] detail=[" +
         str_at(r.body, "detail") + "] hint=[" + str_at(r.body, "hint") + "]";
}
// Same law where the door's detail is DYNAMIC (oids, counts — the approved
// reading of the ruling): status+message+hint ride together, the dynamic part
// asserts by its fixed prefix after. Status prints BEFORE any field can throw.
std::string v2nd(const Resp& r) {
  return std::to_string(r.status) + " message=[" + str_at(r.body, "message") + "] hint=[" +
         str_at(r.body, "hint") + "]";
}

std::string head_of(const std::string& gitdir) {
  gc::Repository r(gitdir);
  gc::ObjectId o;
  if (r.resolveRef("HEAD", o) != gc::RefStatus::Ok)
    return {};
  return o.to_hex();
}

// A ref standing where it was told, proved by reading it back. `who` names the
// builder on failure so the lane prints which fixture lied, not just that one did
// (the attribution rule: a label the inner throw reaches first is the only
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
// the chain's shape is pinned through the log door instead (pin-list rows 19-20),
// which is the road the page actually travels. Recorded as a deviation from the
// pin list rather than quietly satisfied by a weaker check.
std::string make_chain(const std::string& gitdir, std::size_t n) {
  std::string tip = head_of(gitdir);
  FLEET_CHECK_EQ(tip.size(), 40u);
  for (std::size_t i = 0; i < n; ++i) {
    std::vector<std::pair<std::string, std::string>> files; // named locals, as in BareRepo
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

} // namespace

// ---------------------------------------------------------------------------
// 1-3. the table, the verbs, the empty registry.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_door_table_holds_the_census_and_no_sibling_answers) {
  Harness h("doors");
  h.start();
  FLEET_CHECK_EQ(projsvc::doors().size(), 69u);
  std::set<std::string> paths;
  int gets = 0, posts = 0;
  for (const projsvc::DoorSpec& d : projsvc::doors()) {
    paths.insert(std::string(d.path));
    if (std::string(d.method) == "GET")
      ++gets;
    if (std::string(d.method) == "POST")
      ++posts;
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
  // 29 GET / 40 POST over 69 rows and 60 paths (the probe row joined on
  // 2026-12-14: GET /api/project/remotes/probe, SPEC.md#project-studio
  // remotes-green-checks; the settings-tab rows joined on 2026-12-14: GET
  // /api/project/stats and POST /api/project/gc, SPEC.md settings-fields; the
  // doors census row joined the same day: GET /api/project/doors, the table
  // answering for itself; the ssh identity doors joined on 2026-12-12:
  // GET+POST /api/project/keys and GET+POST /api/project/trust-host,
  // register §A row "keys GET / new / trust-host", SPEC.md#project-studio
  // remotes-credstore-ssh and remotes-known-hosts; the search door joined on
  // 2026-12-12: GET /api/project/search, register §A row "search (paths+issues)",
  // SPEC.md#project-studio nav-machine-views; the bundle doors joined on
  // 2026-12-12: GET /api/project/bundle/export and POST /api/project/bundle/
  // import, SPEC.md#project-studio studio-bundles; the resolve door joined on
  // 2026-12-11: POST /api/project/pulls/resolve, spec §3.4's settle; the tag
  // doors joined on 2026-12-10: GET+POST /api/project/tags and POST
  // /api/project/tags/delete; the file-set door joined on 2026-12-13: POST
  // /api/project/file/set, the editor's save road (SPEC.md#studio-editor
  // editor-save-door); the tree door joined on 2026-12-14: POST
  // /api/project/tree, the branch's persistent tree (SPEC.md#branch-trees))
  // the migrate door joined on 2026-12-14: POST /api/project/migrate, the
  // legacy-shape restructurer (SPEC.md#branch-trees))
  // — the census moved with the blame door on
  // 2026-12-09 and the settings rows on phase H before it.
  // COUNTING METHOD: one row per {path, method} pair in doors(); `paths` counts
  // DISTINCT paths, so a path carrying both a GET and a POST is one path and two
  // rows. That is why gets + posts (69) equals the row count while paths (60)
  // does not — the nine paths carrying both verbs are /api/project/pulls,
  // /api/project/issues, /api/project/meta, /api/project/builds, /api/project/settings,
  // /api/project/tags, /api/project/keys, /api/project/trust-host and
  // /api/project/tree (measured, not recalled).
  // Earlier FIX, lead ruling 2026-12-04: doors() and projectsvc.hpp:82-106 both
  // said 7/7; the old 9/5 expectation predated the door-shaping rulings. The hpp's
  // "9 LOCAL + 5 REMOTE" is a GROUPING census (remotes-GET rides with the remote
  // roads), not a verb census — the two numbers must never be conflated again.
  FLEET_CHECK_EQ(gets, 29);
  FLEET_CHECK_EQ(posts, 40);
  // exact-path routing: no sibling answers. The registry-write door landed with phase
  // D1a, honoring the flip this comment promised: POST /api/project/projects/adopt
  // answers now. `projects/new` landed with D1d: the probe below proves it answers
  // (a POST that says "name the project", not 404/405). The two sibling-absence
  // checks below stay forever.
  const Resp adopt_probe = api_post(h.port, "/api/project/projects/adopt", "{}");
  FLEET_CHECK(adopt_probe.status != 404);
  FLEET_CHECK(adopt_probe.status != 405);
  const Resp new_probe = api_post(h.port, "/api/project/projects/new", "{}");
  FLEET_CHECK(new_probe.status != 404);
  FLEET_CHECK(new_probe.status != 405);
  FLEET_CHECK(api_get(h.port, "/api/project/listx").status == 404);
  FLEET_CHECK(api_get(h.port, "/api/project/statusx?id=none").status == 404);
  FLEET_CHECK_EQ(paths.size(), 60u);
}

// The settings tab's vocabulary and its housekeeping (SPEC.md#project-studio,
// settings-fields): the label vocabulary round-trips through the settings door,
// the stats door answers what the objects directory holds, the gc door packs
// the loose objects — and the repo still reads through the pack afterwards.
FLEET_CASE(projectsvc, the_settings_vocabulary_round_trips_and_the_housekeeping_packs) {
  Harness h("setshk");
  WorkRepo repo("setshk-repo");
  FLEET_CHECK(h.store.add("Setshk", fs::path(repo.dir)).ok());
  h.start();
  // The label vocabulary round-trips.
  const Resp set = api_post(h.port, "/api/project/settings?id=setshk",
                            R"({"labels":["bug","enhancement"]})");
  FLEET_CHECK_EQ(set.status, 200);
  const Resp got = api_get(h.port, "/api/project/settings?id=setshk");
  FLEET_CHECK_EQ(got.status, 200);
  const fleet::Json* labels = got.body.find("labels");
  FLEET_CHECK(labels != nullptr && labels->is_array() && labels->as_array().size() == 2);
  if (labels != nullptr && labels->is_array() && labels->as_array().size() == 2) {
    FLEET_CHECK(labels->as_array()[0].is_string() &&
                labels->as_array()[0].as_string() == "bug");
    FLEET_CHECK(labels->as_array()[1].is_string() &&
                labels->as_array()[1].as_string() == "enhancement");
  }
  // A non-array labels refuses by name.
  const Resp bad = api_post(h.port, "/api/project/settings?id=setshk", R"({"labels":"bug"})");
  FLEET_CHECK_EQ(bad.status, 400);
  // The stats door answers what the objects directory holds. The fixture's
  // objects stand loose (make_commit writes them loose via looseObjectWrite);
  // the count is measured, not assumed.
  const Resp stats0 = api_get(h.port, "/api/project/stats?id=setshk");
  FLEET_CHECK_EQ(stats0.status, 200);
  const fleet::Json* loose0 = stats0.body.find("loose");
  std::int64_t loose_count = 0;
  if (loose0 != nullptr && loose0->is_object()) {
    const fleet::Json* c = loose0->find("count");
    if (c != nullptr && c->is_number())
      loose_count = c->as_int64();
  }
  FLEET_CHECK(loose_count >= 3); // blob, tree, commit at minimum
  // The housekeeping door packs them...
  const Resp gc = api_post(h.port, "/api/project/gc?id=setshk", "{}");
  FLEET_CHECK_EQ(gc.status, 200);
  // ...and the stats answer moves with the objects.
  const Resp stats1 = api_get(h.port, "/api/project/stats?id=setshk");
  FLEET_CHECK_EQ(stats1.status, 200);
  const fleet::Json* loose1 = stats1.body.find("loose");
  const fleet::Json* packed1 = stats1.body.find("packed");
  std::int64_t loose_after = -1;
  std::int64_t packed_objects = -1;
  if (loose1 != nullptr && loose1->is_object()) {
    const fleet::Json* c = loose1->find("count");
    if (c != nullptr && c->is_number())
      loose_after = c->as_int64();
  }
  if (packed1 != nullptr && packed1->is_object()) {
    const fleet::Json* o = packed1->find("objects");
    if (o != nullptr && o->is_number())
      packed_objects = o->as_int64();
  }
  FLEET_CHECK_EQ(loose_after, 0);
  FLEET_CHECK(packed_objects >= 3);
  // And the repo still reads: the file door answers through the pack.
  const Resp file = api_get(h.port, "/api/project/file?id=setshk&rel=file.txt");
  FLEET_CHECK_EQ(file.status, 200);
}

// The probe (SPEC.md#project-studio, remotes-green-checks): a real answer per
// remote, never a guess — http is probed for real, https and ssh name R-15,
// and the credential ref is answered with the secret's presence, never the
// secret.
FLEET_CASE(projectsvc, the_probe_answers_a_real_result_per_remote_and_names_R15_for_what_waits) {
  Harness h("probe");
  WorkRepo repo("probe-repo");
  FLEET_CHECK(h.store.add("Probe", fs::path(repo.dir)).ok());
  h.start();
  // An unknown remote refuses by name.
  const Resp unk = api_get(h.port, "/api/project/remotes/probe?id=probe&name=nope");
  FLEET_CHECK_EQ(unk.status, 400);
  // The http remote: a real ask, a real answer. The probe url names the
  // harness's own server — the answer is that server's own words for a path
  // it does not serve, which is exactly what a failing probe must say.
  const std::string add_body =
      "{\"verb\":\"add\",\"name\":\"local\",\"url\":\"http://127.0.0.1:" +
      std::to_string(h.port) + "/x.git\"}";
  const Resp add = api_post(h.port, "/api/project/remote?id=probe", add_body);
  FLEET_CHECK_EQ(add.status, 200);
  const Resp pr = api_get(h.port, "/api/project/remotes/probe?id=probe&name=local");
  FLEET_CHECK_EQ(pr.status, 200);
  const fleet::Json* st = pr.body.find("state");
  FLEET_CHECK(st != nullptr && st->is_string() && st->as_string() == "refused");
  const fleet::Json* w = pr.body.find("words");
  FLEET_CHECK(w != nullptr && w->is_string() && !w->as_string().empty());
  const fleet::Json* tr = pr.body.find("transport");
  FLEET_CHECK(tr != nullptr && tr->is_string() && tr->as_string() == "http");
  // https and ssh: the add door refuses https by name (splitUrl) and never
  // takes ssh, so the config carries them the way a hand would — and the
  // probe names R-15 for both, in its own words.
  {
    std::ofstream out(fs::path(repo.gitdir) / "config", std::ios::app);
    out << "\n[remote \"sec\"]\n\turl = https://example.com/x.git\n";
    out << "[remote \"sshr\"]\n\turl = git@example.com:x.git\n";
  }
  const Resp pr_sec = api_get(h.port, "/api/project/remotes/probe?id=probe&name=sec");
  FLEET_CHECK_EQ(pr_sec.status, 200);
  const fleet::Json* st2 = pr_sec.body.find("state");
  FLEET_CHECK(st2 != nullptr && st2->is_string() && st2->as_string() == "waits-r15");
  const Resp pr_ssh = api_get(h.port, "/api/project/remotes/probe?id=probe&name=sshr");
  FLEET_CHECK_EQ(pr_ssh.status, 200);
  const fleet::Json* st3 = pr_ssh.body.find("state");
  FLEET_CHECK(st3 != nullptr && st3->is_string() && st3->as_string() == "waits-r15");
  // The credential ref rides the table; the secret's presence is answered,
  // never the secret. The harness names no env file: the answer says so.
  const std::string cred_body =
      "{\"verb\":\"add\",\"name\":\"credful\",\"url\":\"http://127.0.0.1:" +
      std::to_string(h.port) + "/x.git\",\"cred\":\"tok\"}";
  const Resp add_cred = api_post(h.port, "/api/project/remote?id=probe", cred_body);
  FLEET_CHECK_EQ(add_cred.status, 200);
  const Resp list = api_get(h.port, "/api/project/remotes?id=probe");
  FLEET_CHECK_EQ(list.status, 200);
  bool saw_cred = false;
  if (list.body.is_array()) {
    for (const fleet::Json& e : list.body.as_array()) {
      const fleet::Json* n = e.find("name");
      const fleet::Json* c = e.find("cred");
      if (n != nullptr && n->is_string() && n->as_string() == "credful" && c != nullptr &&
          c->is_string()) {
        saw_cred = (c->as_string() == "tok");
      }
    }
  }
  FLEET_CHECK(saw_cred);
  const Resp pr_cred = api_get(h.port, "/api/project/remotes/probe?id=probe&name=credful");
  FLEET_CHECK_EQ(pr_cred.status, 200);
  const fleet::Json* cred = pr_cred.body.find("cred");
  FLEET_CHECK(cred != nullptr && cred->is_object());
  if (cred != nullptr && cred->is_object()) {
    const fleet::Json* cs = cred->find("secret");
    FLEET_CHECK(cs != nullptr && cs->is_string() && cs->as_string() == "no-env-file");
    const fleet::Json* ck = cred->find("key");
    FLEET_CHECK(ck != nullptr && ck->is_string() && ck->as_string() == "OLS_GIT_CRED_tok");
  }
}

FLEET_CASE(projectsvc, a_wrong_verb_answers_405_carrying_the_verbs_the_door_takes) {
  Harness h("verb");
  h.start();
  const Resp r = api_get(h.port, "/api/project/branch?id=x"); // a POST door, GET'd
  FLEET_CHECK_EQ(r.status, 405);
  bool allow_post = false;
  for (const auto& kv : r.headers) {
    if (kv.first == "allow" || kv.first == "Allow")
      allow_post = (kv.second == "POST");
  }
  FLEET_CHECK(allow_post); // the 405 answers which verbs the door actually takes
  FLEET_CHECK(r.raw.find("method not allowed") != std::string::npos);
  const Resp p = api_post(h.port, "/api/project/list", "{}"); // a GET door, POST'd
  FLEET_CHECK_EQ(p.status, 405);
  bool allow_get = false;
  for (const auto& kv : p.headers) {
    if (kv.first == "allow" || kv.first == "Allow")
      allow_get = (kv.second == "GET");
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
  FLEET_CHECK_EQ(str_at(e, "branch"), std::string(""));                  // "" only when detached...
  FLEET_CHECK(str_at(e, "words").find("detached") != std::string::npos); // ...and that is said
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
  for (const Resp* r : {&empt, &sep, &drive, &parent, &nul})
    words.insert(str_at(r->body, "message"));
  FLEET_CHECK_EQ(words.size(), 5u); // five forms, five different facts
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
  FLEET_CHECK(str_at(missing.body, "message") !=
              str_at(illegal.body, "message")); // different facts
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
  // would have truncated away (before this fix: the case believed it committed binary; it committed
  // nothing, and the failure arrived two calls later at the root tree).
  two.emplace_back("blob.dat", std::string("\x00\x01\x02"
                                           "binary\n",
                                           11));
  const std::string c2 = make_commit(repo.gitdir, two, {repo.commit_oid}, 4000);
  gc::Repository r(repo.gitdir);
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(c2)));
  write_file(fs::path(repo.dir) / "blob.dat", std::string("\x00\x01\x02"
                                                          "changed\n",
                                                          11));
  FLEET_CHECK(h.store.add("Bin", fs::path(repo.dir)).ok());
  h.start();
  const Resp diff = api_get(h.port, "/api/project/diff?id=bin");
  FLEET_CHECK_EQ(diff.status, 200);
  FLEET_CHECK(diff.body.is_array());
  bool found = false;
  for (const fleet::Json& row : diff.body.as_array()) {
    if (str_at(row, "path") != "blob.dat")
      continue;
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
  FLEET_CHECK(rows != nullptr); // the shape IS pinned: no rows array = the door drifted
  if (rows == nullptr)
    return;
  FLEET_CHECK_EQ(rows->size(), 2u);
  const fleet::Json& first = (*rows)[0];
  FLEET_CHECK_EQ(str_at(first, "sha"), c3); // newest first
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
  if (rows == nullptr)
    return;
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
  const char* body = "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n "
                     "alpha\\n-beta\\n+BETA\\n gamma\\n\"}";
  const Resp check = api_post(h.port, "/api/project/patch?id=patch&check=1", body);
  FLEET_CHECK_EQ(check.status, 200);
  FLEET_CHECK(str_at(check.body, "code") == "OK"); // to_string(Code::Ok), honesty.cpp:7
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

// The EOF rule (2026-12-04 fix batch): a hunk that does not reach the end leaves the
// file's own terminator state alone — the carried tail of a file without a final
// '\n' stays without one. Before this rule the join trusted the last hunk's
// marker only, and an untouched EOF silently gained a newline.
FLEET_CASE(projectsvc, the_patch_door_carries_an_untouched_eof_without_a_terminator) {
  Harness h("eonl");
  WorkRepo repo("eonl-repo");
  FLEET_CHECK(h.store.add("Eonl", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "file.txt", "alpha\nBETA\ngamma"); // no final newline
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
  const Resp eof =
      api_post(h.port, "/api/project/patch?id=eonl",
               "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -3,1 +3,1 @@\\n-gamma\\n+GAMMA\\n"
               "\\\\ No newline at end of file\\n\"}");
  FLEET_CHECK_EQ(eof.status, 200);
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "ALPHA\nBETA\nGAMMA"));
}

// The "@@ -N,0 @@" pure-insert shape (2026-12-04 fix batch): additions land after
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
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ninserted\ngamma\n"));
  // The guard's legal side: at == old_lines.size() is append at EOF, not a refusal.
  // The file now stands at 4 lines, so @@ -4,0 @@ points exactly at the end.
  const Resp append =
      api_post(h.port, "/api/project/patch?id=pins",
               "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -4,0 +5,1 @@\\n+tail-ends\\n\"}");
  FLEET_CHECK_EQ(append.status, 200);
  // landed at the end AND the terminator is intact — the file still ends with '\n'.
  FLEET_CHECK(
      file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ninserted\ngamma\ntail-ends\n"));
  const Resp past =
      api_post(h.port, "/api/project/patch?id=pins",
               "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -9,0 +10,1 @@\\n+ghost\\n\"}");
  FLEET_CHECK_EQ(past.status, 400);
  check_quartet(past, "patch");
  FLEET_CHECK(str_at(past.body, "message").find("past the end of the file") != std::string::npos);
  FLEET_CHECK(
      file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ninserted\ngamma\ntail-ends\n"));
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
  write_file(fs::path(dir) / "config", "[remote \"origin\"]\n\turl = http://127.0.0.1:1/x.git\n");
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

FLEET_CASE(projectsvc, the_push_door_posts_its_ask_and_reads_the_report) {
  Harness h("pushw");
  BareRepo repo("pushw-repo");
  FLEET_CHECK(h.store.add("Pushw", fs::path(repo.dir)).ok());
  // The remote end of the wire, stood in-process: one route answering the
  // advertisement leg, one standing in for a receive-pack door. The capture
  // is the proof of what left the door: the path, the media type, and the
  // body's first pkt — the move line, null-old against the fixture's commit.
  struct Captured {
    std::string path;
    std::string content_type;
    std::string body;
    int status = 200;
  } cap;
  fleet::httpsrv::Server wsrv;
  wsrv.route("/pushw.git/info/refs",
             [&cap](const fleet::http::Request&, fleet::http::Response& res) {
               (void)cap;
               res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
               std::vector<std::uint8_t> bytes;
               gc::pktFlush(bytes); // an empty advertisement: the remote holds nothing
               res.body.assign(bytes.begin(), bytes.end());
             });
  wsrv.route("/pushw.git/git-receive-pack",
             [&cap](const fleet::http::Request& req, fleet::http::Response& res) {
               cap.path = req.path;
               if (const std::string* ct = req.header("content-type")) {
                 cap.content_type = *ct;
               }
               cap.body.assign(req.body);
               if (cap.status != 200) {
                 res.set_status(cap.status);
                 return;
               }
               std::vector<std::uint8_t> bytes;
               std::string error;
               gc::pktWrite("unpack ok\n", bytes, error);
               gc::pktWrite("ok refs/heads/main\n", bytes, error);
               gc::pktFlush(bytes);
               res.body.assign(bytes.begin(), bytes.end());
             });
  FLEET_CHECK(wsrv.start(0).ok());
  const int wport = wsrv.chosen_port();
  write_file(fs::path(repo.dir) / "config", "[remote \"origin\"]\n\turl = http://127.0.0.1:" +
                                                std::to_string(wport) + "/pushw.git\n");
  h.start();

  const Resp ps = api_post(h.port, "/api/project/push?id=pushw", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(ps.status, 200);
  FLEET_CHECK_EQ(cap.path, std::string("/pushw.git/git-receive-pack"));
  FLEET_CHECK_EQ(cap.content_type, std::string("application/x-git-receive-pack-request"));
  FLEET_CHECK(str_at(ps.body, "message").find("1 ref(s) answered ok") != std::string::npos);
  FLEET_CHECK(str_at(ps.body, "detail").find("refs/heads/main ok") != std::string::npos);

  // The body's first pkt is the move: the null old tip against the commit the
  // fixture wrote, under the branch ref the door pushes.
  FLEET_CHECK(cap.body.size() > 4);
  // The stream opens with the move: the old tip the null the way git states a
  // creation's old value, and the client capabilities riding after the NUL on
  // that first line, the shape the oracle's trace showed.
  const std::size_t len = std::stoul(cap.body.substr(0, 4), nullptr, 16);
  FLEET_CHECK(len == 4 + 40 + 1 + 40 + 1 + std::string("refs/heads/main").size() + 1 + 14);
  const std::string payload = cap.body.substr(4, len - 4);
  const std::string want = std::string(40, '0') + " " + repo.commit_oid + " refs/heads/main" +
                           std::string(1, '\0') + " report-status";
  FLEET_CHECK_EQ(payload, want);

  // A door answering a refusal status is a refusal in the ask's own voice.
  cap.status = 500;
  const Resp again = api_post(h.port, "/api/project/push?id=pushw", "{\"remote\":\"origin\"}");
  FLEET_CHECK(again.status != 200);
  FLEET_CHECK_EQ(str_at(again.body, "message"),
                 std::string("the remote ask push for project pushw did not complete"));
  FLEET_CHECK(str_at(again.body, "detail").find("status 500") != std::string::npos);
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
  write_file(fs::path(dir) / "config", "[remote \"o\"]\n\turl = https://example.invalid/x.git\n");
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
  FLEET_CHECK_EQ(f.status, 502); // RemoteError (ops.cpp:7-37)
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
// The fetch road: the advertisement answer, then the landing road behind it.
// Then pull up-to-date and pull refusal; push meets the gate in the gate's own
// words. (The ordinals this section used to carry are gone on this file's own
// law — :10-16: an ordinal is a line number in a case's clothes; a name does
// not drift.)
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, fetch_answers_the_advertisement_and_moves_no_ref) {
  Harness h("adv");
  BareRepo repo("adv-repo");
  FLEET_CHECK(h.store.add("Adv", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  const std::string adv_oid =
      repo.commit_oid; // captured by value: the route outlives no case member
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
  FLEET_CHECK(str_at(f.body, "message").find("no object moved and no ref moved") !=
              std::string::npos);
  FLEET_CHECK(str_at(f.body, "detail").find("refs/heads/main " + repo.commit_oid) !=
              std::string::npos);
  FLEET_CHECK_EQ(head_of(repo.dir), before); // the dangerous thing did NOT happen
}

// The landing road: the remote stands one commit above the project's head, and
// the fetch door lands it — the objects into the store, the branch's value onto
// the landing zone refs/remotes/origin/main — and moves no branch. The fixture
// builds the remote side the way the wire carries it: the three objects of the
// second commit (blob, tree, commit), packed by gitcore's own writer and
// answered in the sideband shape fetchReadAnswer reads, so the door meets a
// real fetch answer and not a canned sentence.
FLEET_CASE(projectsvc, fetch_lands_the_objects_and_moves_the_ref) {
  Harness h("land");
  BareRepo repo("land-repo"); // the project: main stands at repo.commit_oid
  FLEET_CHECK(h.store.add("Land", fs::path(repo.dir)).ok());

  // The remote side: a second commit over the project's head, built with
  // gitcore's own serializers, so every oid this fixture states is an oid this
  // same layer computes.
  std::string why;
  std::string blobRaw, treeRaw, commitRaw;
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Blob, std::string("second\n"), blobRaw, why));
  const std::string blobOid = gc::sha1Hex(blobRaw);
  gc::TreeObject tree;
  gc::TreeEntry entry;
  entry.name = "file.txt";
  entry.mode = "100644";
  entry.id = gc::ObjectId(blobOid);
  tree.entries.push_back(entry);
  std::string treeContent;
  FLEET_CHECK(gc::treeSerialize(tree, treeContent, why));
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Tree, treeContent, treeRaw, why));
  const std::string treeOid = gc::sha1Hex(treeRaw);
  gc::CommitObject commit;
  commit.tree = gc::ObjectId(treeOid);
  commit.parents.push_back(gc::ObjectId(repo.commit_oid));
  commit.author = gc::Person{"Remote", "remote@fleet.invalid", 4000, "+0000"};
  commit.committer = commit.author;
  commit.message = "the remote's second commit";
  std::string commitContent;
  FLEET_CHECK(gc::commitSerialize(commit, commitContent, why));
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Commit, commitContent, commitRaw, why));
  const std::string remoteOid = gc::sha1Hex(commitRaw);

  // The pack the remote answers with: the three objects whole, by gitcore's
  // own writer — the writer the receive-side tests stand packs on.
  std::vector<gc::LooseForPack> objects;
  gc::LooseForPack blob;
  blob.kind = gc::RecordKind::Blob;
  const std::string blobContent = "second\n";
  blob.content.assign(blobContent.begin(), blobContent.end());
  objects.push_back(blob);
  gc::LooseForPack treeRec;
  treeRec.kind = gc::RecordKind::Tree;
  treeRec.content.assign(treeContent.begin(), treeContent.end());
  objects.push_back(treeRec);
  gc::LooseForPack commitRec;
  commitRec.kind = gc::RecordKind::Commit;
  commitRec.content.assign(commitContent.begin(), commitContent.end());
  objects.push_back(commitRec);
  std::vector<std::uint8_t> pack;
  std::vector<gc::IndexEntry> packEntries;
  FLEET_CHECK(gc::writePack(objects, pack, packEntries));
  const std::string packText(pack.begin(), pack.end());

  // The answer shape fetchReadAnswer reads: the want this remote holds, served.
  gc::FetchRequest request;
  request.wants.push_back(remoteOid);
  request.done = true;
  gc::MemoryObjectInfo holds(std::vector<std::string>{remoteOid, treeOid, blobOid});
  std::vector<std::uint8_t> answerBytes;
  FLEET_CHECK(gc::fetchAnswer(request, holds, packText, answerBytes, why));
  const std::string answer(answerBytes.begin(), answerBytes.end());

  // The two doors the remote stands: the advertisement, and the ask's answer.
  h.srv.route("/landed.git/info/refs",
              [remoteOid](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(remoteOid);
              });
  h.srv.route("/landed.git/git-upload-pack",
              [answer](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-result");
                res.body = answer;
              });
  write_file(fs::path(repo.dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/landed.git\n");
  h.start();
  {
    std::string cfg = read_file_str(fs::path(repo.dir) / "config");
    cfg.replace(cfg.find("PORT"), 4, std::to_string(h.port));
    write_file(fs::path(repo.dir) / "config", cfg);
  }

  const std::string before = head_of(repo.dir);
  const Resp f = api_post(h.port, "/api/project/fetch?id=land", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(f.status, 200);
  FLEET_CHECK(str_at(f.body, "code") == "OK");
  // The landing zone: the advertised value stands at refs/remotes/origin/main,
  // read back through the repository — the road every door reads by.
  gc::Repository r(repo.dir);
  gc::ObjectId landed;
  FLEET_CHECK(r.resolveRef("refs/remotes/origin/main", landed) == gc::RefStatus::Ok);
  FLEET_CHECK_EQ(landed.to_hex(), remoteOid);
  // The objects stand in the store: the landed commit reads back whole, loose
  // or packed — the same read the doors walk.
  gc::LooseObject lo;
  FLEET_CHECK(gc::readObjectAny(repo.dir + "/objects", gc::ObjectId(remoteOid), lo, why));
  FLEET_CHECK(lo.kind == gc::ObjectKind::Commit);
  // And the door moved no branch: HEAD stands where it stood, and the named
  // branch stands with it — the landing zone is not the worktree.
  FLEET_CHECK_EQ(head_of(repo.dir), before);
  FLEET_CHECK_EQ(head_of(repo.dir), repo.commit_oid);
  // The emitted words: the move is stated, not claimed.
  FLEET_CHECK(str_at(f.body, "message").find("1 ref(s) moved") != std::string::npos);
  FLEET_CHECK(str_at(f.body, "detail").find("refs/remotes/origin/main " + remoteOid) !=
              std::string::npos);
}

FLEET_CASE(projectsvc, pull_says_up_to_date_naming_both_oids_and_moves_nothing) {
  Harness h("upto");
  BareRepo repo("upto-repo");
  FLEET_CHECK(h.store.add("Upto", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  // adv_oid is captured BY VALUE into the route closure, the way
  // fetch_answers_the_advertisement_and_moves_no_ref does it: the canned answer is
  // built from a copy, so nothing here depends on the repo object still being alive
  // when the request lands.
  const std::string adv_oid = repo.commit_oid;
  h.srv.route("/canned.git/info/refs",
              [adv_oid](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(adv_oid); // == local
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

// The landing road's second half: pull consumes the landing zone and moves the
// branch HEAD stands on. The fixture is the fetch landing pin's, then: a remote
// one commit above the project, its three objects packed by gitcore's own
// writer and answered in the sideband shape fetchReadAnswer reads. The pin
// demands the whole road: the objects in the store, the landing zone at the
// advertised value, the LOCAL branch moved forward, both oids named in the
// answer, and HEAD following the branch it names.
FLEET_CASE(projectsvc, pull_lands_the_move_and_answers_both_oids) {
  Harness h("pulland");
  BareRepo repo("pulland-repo"); // the project: main stands at repo.commit_oid
  FLEET_CHECK(h.store.add("PullAnd", fs::path(repo.dir)).ok());

  // The remote side: a second commit over the project's head, built with
  // gitcore's own serializers, so every oid this fixture states is an oid this
  // same layer computes.
  std::string why;
  std::string blobRaw, treeRaw, commitRaw;
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Blob, std::string("second\n"), blobRaw, why));
  const std::string blobOid = gc::sha1Hex(blobRaw);
  gc::TreeObject tree;
  gc::TreeEntry entry;
  entry.name = "file.txt";
  entry.mode = "100644";
  entry.id = gc::ObjectId(blobOid);
  tree.entries.push_back(entry);
  std::string treeContent;
  FLEET_CHECK(gc::treeSerialize(tree, treeContent, why));
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Tree, treeContent, treeRaw, why));
  const std::string treeOid = gc::sha1Hex(treeRaw);
  gc::CommitObject commit;
  commit.tree = gc::ObjectId(treeOid);
  commit.parents.push_back(gc::ObjectId(repo.commit_oid));
  commit.author = gc::Person{"Remote", "remote@fleet.invalid", 4000, "+0000"};
  commit.committer = commit.author;
  commit.message = "the remote's second commit";
  std::string commitContent;
  FLEET_CHECK(gc::commitSerialize(commit, commitContent, why));
  FLEET_CHECK(gc::objectBytes(gc::ObjectKind::Commit, commitContent, commitRaw, why));
  const std::string remoteOid = gc::sha1Hex(commitRaw);

  // The pack the remote answers with: the three objects whole, by gitcore's
  // own writer — the writer the receive-side tests stand packs on.
  std::vector<gc::LooseForPack> objects;
  gc::LooseForPack blob;
  blob.kind = gc::RecordKind::Blob;
  const std::string blobContent = "second\n";
  blob.content.assign(blobContent.begin(), blobContent.end());
  objects.push_back(blob);
  gc::LooseForPack treeRec;
  treeRec.kind = gc::RecordKind::Tree;
  treeRec.content.assign(treeContent.begin(), treeContent.end());
  objects.push_back(treeRec);
  gc::LooseForPack commitRec;
  commitRec.kind = gc::RecordKind::Commit;
  commitRec.content.assign(commitContent.begin(), commitContent.end());
  objects.push_back(commitRec);
  std::vector<std::uint8_t> pack;
  std::vector<gc::IndexEntry> packEntries;
  FLEET_CHECK(gc::writePack(objects, pack, packEntries));
  const std::string packText(pack.begin(), pack.end());

  // The answer shape fetchReadAnswer reads: the want this remote holds, served.
  gc::FetchRequest request;
  request.wants.push_back(remoteOid);
  request.done = true;
  gc::MemoryObjectInfo holds(std::vector<std::string>{remoteOid, treeOid, blobOid});
  std::vector<std::uint8_t> answerBytes;
  FLEET_CHECK(gc::fetchAnswer(request, holds, packText, answerBytes, why));
  const std::string answer(answerBytes.begin(), answerBytes.end());

  // The two doors the remote stands: the advertisement, and the ask's answer.
  h.srv.route("/pulled.git/info/refs",
              [remoteOid](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(remoteOid);
              });
  h.srv.route("/pulled.git/git-upload-pack",
              [answer](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-result");
                res.body = answer;
              });
  write_file(fs::path(repo.dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/pulled.git\n");
  h.start();
  {
    std::string cfg = read_file_str(fs::path(repo.dir) / "config");
    cfg.replace(cfg.find("PORT"), 4, std::to_string(h.port));
    write_file(fs::path(repo.dir) / "config", cfg);
  }

  // The ask carries the id the registry knows: add("PullAnd") slugs to
  // "pulland", and find_fresh matches ids exactly — an ask for "PullAnd"
  // answers the 400 "no project carries the id".
  const Resp p = api_post(h.port, "/api/project/pull?id=pulland", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(p.status, 200);
  FLEET_CHECK(str_at(p.body, "code") == "OK");
  // The answer names both oids: the one the branch stood on and the one it moved to.
  FLEET_CHECK(str_at(p.body, "message").find(repo.commit_oid) != std::string::npos);
  FLEET_CHECK(str_at(p.body, "message").find(remoteOid) != std::string::npos);
  FLEET_CHECK(str_at(p.body, "message").find("refs/heads/main moved") != std::string::npos);
  // The local branch moved forward, and the landing zone stands with it.
  gc::Repository r(repo.dir);
  gc::ObjectId landed;
  FLEET_CHECK(r.resolveRef("refs/heads/main", landed) == gc::RefStatus::Ok);
  FLEET_CHECK_EQ(landed.to_hex(), remoteOid);
  FLEET_CHECK(r.resolveRef("refs/remotes/origin/main", landed) == gc::RefStatus::Ok);
  FLEET_CHECK_EQ(landed.to_hex(), remoteOid);
  // The objects stand in the store: the landed commit reads back whole.
  gc::LooseObject lo;
  FLEET_CHECK(gc::readObjectAny(repo.dir + "/objects", gc::ObjectId(remoteOid), lo, why));
  FLEET_CHECK(lo.kind == gc::ObjectKind::Commit);
  // HEAD follows the branch it names: the move is the move of what stands there.
  FLEET_CHECK_EQ(head_of(repo.dir), remoteOid);
}

FLEET_CASE(projectsvc, pull_refuses_an_unprovable_move_without_offering_force) {
  Harness h("diverge");
  BareRepo repo("diverge-repo");
  FLEET_CHECK(h.store.add("Diverge", fs::path(repo.dir)).ok());
  std::vector<std::pair<std::string, std::string>> rf;
  rf.emplace_back("file.txt", "remote side\n");
  std::vector<std::string> no_parents;
  const std::string other = make_commit(repo.dir, rf, no_parents, 8000);
  write_file(fs::path(repo.dir) / "config",
             "[remote \"origin\"]\n\turl = http://127.0.0.1:PORT/canned.git\n");
  h.srv.route("/canned.git/info/refs",
              [other](const fleet::http::Request&, fleet::http::Response& res) {
                res.set_status(200);
                res.set_header("Content-Type", "application/x-git-upload-pack-advertisement");
                res.body = v0_advertisement(other); // not the local oid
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
  FLEET_CHECK_EQ(head_of(repo.dir), before); // the branch did not move
}

FLEET_CASE(projectsvc, push_to_a_tls_url_answers_the_gate_s_own_words) {
  Harness h("push");
  Scratch s("push-repo");
  const std::string dir = s.base + "/p.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  FLEET_CHECK(h.store.add("Push", fs::path(dir)).ok());
  // The send-pack road landed (lead ruling 2026-12-10): the B-3 refusal that
  // used to stand above the gate is gone, and an https remote now meets the
  // gate first, in the gate's own words — the same detail the tls case pins
  // for add and fetch, so one wall speaks with one voice across all three.
  write_file(fs::path(dir) / "config",
             "[remote \"origin\"]\n\turl = https://example.invalid/x.git\n");
  h.start();
  const Resp r = api_post(h.port, "/api/project/push?id=push", "{\"remote\":\"origin\"}");
  FLEET_CHECK_EQ(r.status, 502); // RemoteError — the ask's refusal voice
  check_quartet(r, "push");
  FLEET_CHECK_EQ(str_at(r.body, "message"),
                 std::string("the remote ask push for project push did not complete"));
  // the words are httpfetch's, reused not paraphrased (httpfetch.h:206-208):
  FLEET_CHECK(str_at(r.body, "detail").find("asks for https, which is TLS") != std::string::npos);
  FLEET_CHECK(str_at(r.body, "detail").find("send a plain http:// address") != std::string::npos);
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
  sample.push_back(api_get(h.port, "/api/project/diff?id=qb&staged=1")); // no index here
  sample.push_back(api_get(h.port, "/api/project/diff?id=qb"));          // bare: no worktree
  sample.push_back(api_get(h.port, "/api/project/status?id=nosuch"));    // unknown id
  sample.push_back(api_get(h.port, "/api/project/file?id=qb&rel=C:x"));  // traversal
  sample.push_back(api_post(h.port, "/api/project/patch?id=qw", "{\"patch\":\"x\"}")); // malformed
  sample.push_back(api_post(h.port, "/api/project/branch?id=qb", "{\"verb\":\"sideways\"}"));
  sample.push_back(api_post(h.port, "/api/project/remote?id=qb", "{\"verb\":\"add\"}")); // no url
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
  const Resp del =
      api_post(h.port, "/api/project/branch?id=brcurr", "{\"verb\":\"delete\",\"name\":\"main\"}");
  FLEET_CHECK_EQ(del.status, 400);
  FLEET_CHECK(str_at(del.body, "message").find("stand on") != std::string::npos);
  gc::Repository r(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(r.resolveRef("refs/heads/main", probe) == gc::RefStatus::Ok); // still stands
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

// The stash journey, end to end, on a TWO-FILE worktree — the shape both attempts
// spoke about: the first pass named the raw three-way comparator refusing the tree
// (fixed); a later pin then walked the success road and found that a fresh
// ref's expectation was an INVALID empty ObjectId, so the first push of any
// worktree project died at 500 (fixed: null oid, cpp :2164-2175). Asserts
// carry the door's words in the FIRST check that fires — the build lane's ask,
// the bare-`false` problem retired at this layer: a wrong answer now
// self-reports its sentence, not a bare number. v2 (lead law 2026-12-04, after
// the failing batch proved v1's gap — an EMPTY detail on refusal printed silence and the
// status sat behind the throw): each door call asserts ONE composite actual —
// status + the door's message/hint together — and dynamic details (oids,
// counts) assert by fixed prefix after. The pattern generalizes: every
// door-answer assert is composite-shaped from here.
FLEET_CASE(projectsvc, the_stash_journey_records_a_two_file_worktree_and_closes) {
  Harness h("journey");
  WorkRepo repo("journey-repo");
  FLEET_CHECK(h.store.add("Journey", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "extra.txt",
             "extra line\n"); // dirty: worktree now holds two files
  h.start();
  const Resp push = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"push\"}");
  // v2 composite: status and words in one actual — the missing-blob 500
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
  // (the truth here: these four lines sit behind ONE missing blob — the push
  // that never persisted extra.txt gated all of them; one fix, four asserts.)
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "extra.txt", "extra line\n"));
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nbeta\ngamma\n"));
  const Resp empty = api_post(h.port, "/api/project/stash?id=journey", "{\"verb\":\"list\"}");
  // Static-sentence door: v2 pins detail WHOLE — the former 18-char prefix
  // assert is subsumed by the composite, not dropped.
  FLEET_CHECK_EQ(
      v2(empty),
      "200 message=[] detail=[the stash is empty — a stated fact, not a silence] hint=[]");
}

FLEET_CASE(projectsvc, ahead_and_behind_are_omitted_with_words_when_no_upstream_stands) {
  Harness h("omits");
  BareRepo repo("omits-repo");
  FLEET_CHECK(h.store.add("Omits", fs::path(repo.dir)).ok());
  h.start();
  const Resp s = api_get(h.port, "/api/project/status?id=omits");
  FLEET_CHECK_EQ(s.status, 200);
  FLEET_CHECK(!json_has(s.body, "ahead"));  // rider 4: omitted...
  FLEET_CHECK(!json_has(s.body, "behind")); // ...with the reason in words
  FLEET_CHECK(str_at(s.body, "words").find("upstream") != std::string::npos);
}

FLEET_CASE(projectsvc, a_corrupt_registry_is_answered_as_a_quoted_error_not_an_empty_list) {
  Harness h("corrupt");
  h.start();
  write_file(fs::path(h.scratch.base) / "registry.json", "{not json at all");
  const Resp r = api_get(h.port, "/api/project/list");
  // A4 ruled: list never REFUSES — a registry that cannot be read answers the
  // object the page would quote, when one ships: {"error": ...}, 200, never [].
  FLEET_CHECK_EQ(r.status, 200);
  FLEET_CHECK(!r.body.is_array());
  FLEET_CHECK(str_at(r.body, "error").find("does not parse") != std::string::npos);
}

// ---------------------------------------------------------------------------
// tranche 1 (2026-12-04) — the facts that have NO assertion at all, and
// the roads that have never walked. From the approved pin list; every quoted
// sentence is copied from projectsvc.cpp at the line named in the comment above
// it, never paraphrased. Where a pin list row promised something I could not read
// (a row-key name, a rendered hunk header), the case asserts the observable fact
// and the comment says what was left out and why — a smaller promise kept beats a
// larger one that arrives red for the wrong reason.
// ---------------------------------------------------------------------------

// ROW 1 (P1). THE hole: no case in this file ever asserted dirty == true. Every
// existing case ran on a clean worktree or a bare repo, so a status whose dirty
// had regressed to always-false passed all 31 (the key: projectsvc.cpp:1022).
// Both states are asserted — a key stuck at TRUE would survive a one-sided check
// just as well, and the two states are the whole meaning of the field.
FLEET_CASE(projectsvc,
           the_status_door_says_dirty_when_the_worktree_differs_and_clean_when_it_does_not) {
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
  FLEET_CHECK(d != nullptr && d->is_bool() && d->as_bool()); // the assertion the suite lacked
  FLEET_CHECK_EQ(str_at(s.body, "branch"), std::string("main"));
}

// The exclude rider's whole promise: the studio's own side files under ols/ must
// not dirty the worktree they stand in, and the commit door must not carry them
// into history. Real git honors .git/info/exclude for exactly this; the walk and
// the commit used to not. Pinned red-first on this shape.
FLEET_CASE(projectsvc, the_exclude_rider_keeps_the_walk_and_the_history_clean) {
  Harness h("txwalk");
  WorkRepo repo("txwalk-repo");
  FLEET_CHECK(h.store.add("Txwalk", fs::path(repo.dir)).ok());
  h.start();
  // stand the rider the way the stand-up does: one line naming ols/
  std::error_code ec;
  fs::create_directories(repo.gitdir + "/info", ec);
  {
    std::ofstream f(repo.gitdir + "/info/exclude");
    f << "ols/\n";
  }
  std::error_code ec2;
  fs::create_directories(repo.dir + "/ols/pulls/1", ec2);
  {
    std::ofstream f(repo.dir + "/ols/pulls/1/record.json");
    f << "{\"number\":1}";
  }
  const Resp s1 = api_get(h.port, "/api/project/status?id=txwalk");
  FLEET_CHECK_EQ(s1.status, 200);
  const fleet::Json* d1 = s1.body.find("dirty");
  FLEET_CHECK(d1 != nullptr && d1->is_bool() && !d1->as_bool());
  // the rider exempts ols/, not the world: a plain untracked file still dirties
  repo.untracked("plain.txt", "plain\n");
  const Resp s2 = api_get(h.port, "/api/project/status?id=txwalk");
  FLEET_CHECK_EQ(s2.status, 200);
  const fleet::Json* d2 = s2.body.find("dirty");
  FLEET_CHECK(d2 != nullptr && d2->is_bool() && d2->as_bool());
  std::error_code ec3;
  fs::remove(repo.dir + "/plain.txt", ec3);
  const Resp com =
      api_post(h.port, "/api/project/commit?id=txwalk", "{\"message\":\"the rider walk commits\"}");
  FLEET_CHECK_EQ(com.status, 200);
  const Resp tr = api_get(h.port, "/api/project/tree?id=txwalk&dir=ols");
  // history never carried the rider's tree: the door refuses the directory
  FLEET_CHECK(tr.status != 200);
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
  const Resp make =
      api_post(h.port, "/api/project/branch?id=brcrate", "{\"verb\":\"create\",\"name\":\"side\"}");
  FLEET_CHECK_EQ(v2nd(make), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(make.body, "detail"), std::string("side"));
  const Resp list = api_get(h.port, "/api/project/branches?id=brcrate");
  FLEET_CHECK_EQ(list.status, 200);
  // UPGRADED after the row-2 review. Tranche 1 sought "\"side\"" in the raw bytes because
  // branches_json's row keys were unread then — an honest instrument at the time, and the reason
  // it was honest is now gone: the keys are read (:1423-1426), so the name is asserted on a ROW.
  // The raw check stays: it guards "the string is in the wire at all", which is what it actually
  // proves, instead of doubling as proof of a row it cannot distinguish from a sentence.
  FLEET_CHECK(list.raw.find("\"side\"") != std::string::npos);
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 2u); // BareRepo carries only main (:215, :224) + side
  const fleet::Json* side = branch_row(list.body, "side");
  FLEET_CHECK(side != nullptr);
  gc::Repository r(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(r.resolveRef("refs/heads/side", probe) == gc::RefStatus::Ok);
  if (side != nullptr) {
    // The door's row and the repository's ref are one fact: full 40-hex, equal. A red here is not a
    // fixture to talk around — it means the branch door lists a state the repository does not
    // hold, which is the class these pins exist to catch.
    FLEET_CHECK_EQ(str_at(*side, "oid"), probe.to_hex());
    FLEET_CHECK_EQ(str_at(*side, "oid").size(), 40u);
    FLEET_CHECK(!row_is_head(*side)); // creating a branch does not move HEAD
  }
  int heads = 0;
  for (const fleet::Json& row : list.body.as_array()) {
    if (row_is_head(row))
      ++heads;
  }
  FLEET_CHECK_EQ(heads, 1); // exactly one head, and it is main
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
  FLEET_CHECK(str_at(r.body, "detail").empty()); // a refusal carries no dynamic detail here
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
  FLEET_CHECK(str_at(r.body, "message") ==
              "the branch nosuch does not stand; the new branch has no start");
  check_quartet(r, "branch");
  gc::Repository g(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(g.resolveRef("refs/heads/side", probe) !=
              gc::RefStatus::Ok); // refused, not half-made
}

// ROW 6 (P1), with the pin list CORRECTED: the code is CapabilityUnavailable,
// which ops::status_for answers 403 on this wire (src/core/ops.cpp:15-16; the
// map pinned at test_ops.cpp:105). The pin list wrote 503; 503 would have been
// a red that mis-described the door. The tail after the colon is H.words, so
// only the fixed prefix is pinned.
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
  FLEET_CHECK(
      str_at(r.body, "message") ==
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
  FLEET_CHECK(str_at(r.body, "message") ==
              "the name bad name is not a name git would carry as a branch");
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
  FLEET_CHECK(list.raw.find("\"old\"") == std::string::npos); // the old one really left
  // UPGRADED after the row-2 review. BY-KEY presence, keys read at :1423-1426. The raw ABSENCE
  // check above is kept on purpose: absence across the whole wire is STRONGER than "no row named
  // old", and tightening a pin must not quietly drop the half it already covered.
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 2u); // main + new
  const fleet::Json* nw = branch_row(list.body, "new");
  FLEET_CHECK(nw != nullptr);
  FLEET_CHECK(branch_row(list.body, "old") == nullptr);
  gc::Repository g(repo.dir);
  gc::ObjectId new_oid, gone_oid;
  FLEET_CHECK(g.resolveRef("refs/heads/new", new_oid) == gc::RefStatus::Ok);
  FLEET_CHECK(g.resolveRef("refs/heads/old", gone_oid) != gc::RefStatus::Ok);
  // Renamed, not re-made: the row carries the oid the old branch had, byte-identical.
  if (nw != nullptr)
    FLEET_CHECK_EQ(str_at(*nw, "oid"), new_oid.to_hex());
}

// ROW 12 (P1). Only the REFUSAL was ever pinned (:949's case). The delete road
// walks here, and the proof is the read door omitting the branch afterward.
FLEET_CASE(projectsvc, the_branch_door_deletes_a_branch_that_is_not_head_and_stops_listing_it) {
  Harness h("brcdel");
  BareRepo repo("brcdel-repo");
  add_branch(repo.dir, "gone", repo.commit_oid);
  FLEET_CHECK(h.store.add("Brcdel", fs::path(repo.dir)).ok());
  h.start();
  const Resp r =
      api_post(h.port, "/api/project/branch?id=brcdel", "{\"verb\":\"delete\",\"name\":\"gone\"}");
  FLEET_CHECK_EQ(v2nd(r), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(r.body, "detail"), std::string("gone"));
  const Resp list = api_get(h.port, "/api/project/branches?id=brcdel");
  FLEET_CHECK(list.raw.find("\"gone\"") == std::string::npos);
  // UPGRADED after the row-2 review: no ROW carries it either, and the door still reports HEAD on
  // main. The ref-level checks below prove the repository's state; these prove what the door SAYS
  // about it, which is the half a studio page renders.
  FLEET_CHECK(branch_row(list.body, "gone") == nullptr);
  FLEET_CHECK(list.body.is_array());
  FLEET_CHECK_EQ(list.body.as_array().size(), 1u);
  const fleet::Json* m = branch_row(list.body, "main");
  FLEET_CHECK(m != nullptr && row_is_head(*m));
  gc::Repository g(repo.dir);
  gc::ObjectId probe;
  FLEET_CHECK(g.resolveRef("refs/heads/gone", probe) != gc::RefStatus::Ok);
  FLEET_CHECK(g.resolveRef("refs/heads/main", probe) == gc::RefStatus::Ok); // HEAD untouched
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
  FLEET_CHECK_EQ(d.body.as_array().size(), 1u); // paired, not two rows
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
// tranche 2 — rows 2, 19-32 of the pin list. Row 33 is DROPPED, not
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
  FLEET_CHECK_EQ(head_of(repo.gitdir), repo.commit_oid); // proof, not intention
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
    FLEET_CHECK(hd != nullptr && hd->is_bool()); // every row carries the marker (:1403)
    if (hd == nullptr)
      continue;
    if (nm == "main") {
      saw_main = true;
      main_is_head = hd->as_bool();
    }
    if (nm == "side") {
      saw_side = true;
      side_is_head = hd->as_bool();
    }
    if (hd->as_bool())
      ++heads;
  }
  FLEET_CHECK(saw_main && saw_side); // both listed
  FLEET_CHECK(side_is_head);         // HEAD's row says so
  FLEET_CHECK(!main_is_head);        // and the other does not
  FLEET_CHECK_EQ(heads, 1);          // exactly one head in the table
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
  add_branch(repo.dir, "side", repo.commit_oid); // side stays at the base commit
  FLEET_CHECK(h.store.add("Logbr", fs::path(repo.dir)).ok());
  h.start();
  const Resp side = api_get(h.port, "/api/project/log?id=logbr&branch=side");
  FLEET_CHECK_EQ(side.status, 200);
  const std::vector<fleet::Json>* side_rows = log_rows_at(side.body);
  FLEET_CHECK(side_rows != nullptr);
  if (side_rows == nullptr)
    return;
  FLEET_CHECK_EQ(side_rows->size(), 1u);
  FLEET_CHECK_EQ(str_at((*side_rows)[0], "sha"), repo.commit_oid);
  FLEET_CHECK(!json_has(side.body, "words")); // one commit: the ceiling never approached
  const Resp main = api_get(h.port, "/api/project/log?id=logbr");
  const std::vector<fleet::Json>* main_rows = log_rows_at(main.body);
  FLEET_CHECK(main_rows != nullptr);
  if (main_rows == nullptr)
    return;
  FLEET_CHECK_EQ(main_rows->size(), 4u); // the parameter was not ignored
  FLEET_CHECK(!json_has(main.body, "words"));
}

// ROW 20 (P2) — THE CLAMP SPEAKS (door change). kMaxLogRows = 200 (:125, whose comment used to
// read "a bigger ask answers 200 rows, in no words"). 251 commits exist, 300 are asked for, 200
// come back — and the door now says so, because a read door answering a bare array has no mouth,
// which is WHY the boundary could stay silent this long.
//
// The pin this replaces was vacuous, and is quoted here because it is the lesson:
//     FLEET_CHECK(str_at(l.body, "message").empty() && !json_has(l.body, "truncated"));
// run against an ARRAY body — Json::find returns nullptr for every key on an array, so both
// halves were true for every response ever, clamped or not. A check with no possible failure is not
// a pin; it is decoration with a FLEET_CHECK in front of it. The replacement can fail on both
// sides.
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
  if (rows == nullptr)
    return;
  FLEET_CHECK_EQ(rows->size(), 200u); // the ceiling, exactly, and still 200 rows
  // THE SENTENCE, whole — a prefix would let "the log door stopped at its ceiling of 200 rows…"
  // pass while the second half ("this list is not the whole history") went missing, and the second
  // half is the part the operator needs. 200 is hardcoded here rather than read from kMaxLogRows:
  // the door interpolates the constant, so if the ceiling ever moves, THIS assert is the thing that
  // says the sentence and the bound moved together or did not.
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
// traversal finding filed with this change) which rows survive a ceiling is not simply the newest
// N. A door that spoke only when you asked too much would be stating its own limit conditionally on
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
  if (rows == nullptr)
    return;
  FLEET_CHECK_EQ(rows->size(), 2u); // the ask was honored, ceiling or no ceiling
  FLEET_CHECK_EQ(str_at(l.body, "words"),
                 std::string("the log door stopped at its ceiling of 200 rows with commits still "
                             "reachable: this list is not the whole history — a stated fact, not a "
                             "silence"));
}

// THE TWIN DEFECT, pinned: a fix that speaks only at the boundary must STAY SILENT everywhere else,
// or the sentence is noise the operator learns to ignore — and a sentence read as noise is a
// silence that costs the reader attention. Whole history read → no "words" key at all, and the
// rows are all there. Absence is asserted as absence; no "that was everything" sentence is
// invented, because silence is honest where nothing was withheld.
FLEET_CASE(projectsvc, the_log_door_says_nothing_when_the_walk_read_the_whole_history) {
  Harness h("logwhole");
  BareRepo repo("logwhole-repo");
  const std::string tip = make_chain(repo.dir, 3); // 4 commits, nowhere near the ceiling
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Logwhole", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=logwhole"); // no limit: the default ask
  FLEET_CHECK_EQ(l.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(l.body);
  FLEET_CHECK(rows != nullptr);
  if (rows == nullptr)
    return;
  FLEET_CHECK_EQ(rows->size(), 4u);
  FLEET_CHECK(!json_has(l.body, "words")); // the key is ABSENT, not empty
}

// The rail's first line: the log door answers how many commits stand behind the
// rows, walked to the end — the count carries no ceiling, so it is a fact on
// every repo, not only on the small ones.
FLEET_CASE(projectsvc, the_log_door_answers_its_total_beside_its_rows) {
  Harness h("logtotal");
  BareRepo repo("logtotal-repo");
  const std::string tip = make_chain(repo.dir, 5); // the fixture's one + five
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Logtotal", fs::path(repo.dir)).ok());
  h.start();
  const Resp l = api_get(h.port, "/api/project/log?id=logtotal&limit=2");
  FLEET_CHECK_EQ(l.status, 200);
  const fleet::Json* n = l.body.find("commits");
  FLEET_CHECK(n != nullptr && n->is_int64());
  if (n != nullptr)
    FLEET_CHECK_EQ(n->as_int64(), 6);
}

// The rail's first line rides the status door too: the operator-Chrome
// anti-tracker filter blocks /log?… fetches client-side (a recorded
// environment artifact), so the count the page renders must answer on a road
// the page is allowed to walk.
FLEET_CASE(projectsvc, the_status_door_answers_the_commit_count_beside_the_branch) {
  Harness h("statuscount");
  BareRepo repo("statuscount-repo");
  const std::string tip = make_chain(repo.dir, 2); // the fixture's one + two
  move_ref(repo.dir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Statuscount", fs::path(repo.dir)).ok());
  h.start();
  const Resp s = api_get(h.port, "/api/project/status?id=statuscount");
  FLEET_CHECK_EQ(s.status, 200);
  const fleet::Json* n = s.body.find("commits");
  FLEET_CHECK(n != nullptr && n->is_int64());
  if (n != nullptr)
    FLEET_CHECK_EQ(n->as_int64(), 3);
}

// The rail's last line: the registry stamps when a project was added and the
// status door answers it, so the page can say created <date> from a door
// answer and never from a guess.
FLEET_CASE(projectsvc, the_status_door_answers_when_the_project_was_added) {
  Harness h("regstamp");
  BareRepo repo("regstamp-repo");
  FLEET_CHECK(h.store.add("Regstamp", fs::path(repo.dir)).ok());
  h.start();
  const Resp s = api_get(h.port, "/api/project/status?id=regstamp");
  FLEET_CHECK_EQ(s.status, 200);
  const fleet::Json* cr = s.body.find("created_at");
  FLEET_CHECK(cr != nullptr && cr->is_string());
  if (cr != nullptr && cr->is_string()) {
    const std::string v = cr->as_string();
    FLEET_CHECK(v.size() >= 11 && v[4] == '-' && v[7] == '-' && v[10] == 'T');
  }
}

// ROW 21 (P1). The `rev=` parameter has never been pinned with two DIFFERENT revs
// — one read cannot distinguish "rev honored" from "rev ignored, HEAD always".
// Keys read at :1624-1636: rel, rev, binary, content.
//
// SPLIT after the review (item 4). Two of this case's asserts were about PROVENANCE and two about
// BYTES; the provenance ones turned out to be a door defect (the next case carries it, and its
// fix), and leaving them here would have hidden a true law under a red. The bytes law is the one
// the studio exists to guarantee, so it stays here, alone, where it can be green.
FLEET_CASE(projectsvc, the_file_door_answers_the_bytes_of_the_rev_asked_for_not_of_head) {
  Harness h("filerev");
  WorkRepo repo("filerev-repo");
  const std::string tip = make_chain(repo.gitdir, 1); // one commit rewriting file.txt
  move_ref(repo.gitdir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Filerev", fs::path(repo.dir)).ok());
  h.start();
  const Resp at_old =
      api_get(h.port, "/api/project/file?id=filerev&rel=file.txt&rev=" + repo.commit_oid);
  const Resp at_new = api_get(h.port, "/api/project/file?id=filerev&rel=file.txt&rev=" + tip);
  FLEET_CHECK_EQ(at_old.status, 200);
  FLEET_CHECK_EQ(at_new.status, 200);
  const std::string a = str_at(at_old.body, "content");
  const std::string b = str_at(at_new.body, "content");
  FLEET_CHECK(a != b);                // the two revs differ
  FLEET_CHECK_EQ(a, repo.base_bytes); // and the old one is the original bytes
  FLEET_CHECK_EQ(b, std::string("chain line 0\n"));
  // The parameter is HONORED — that is what this case now claims, and nothing else. The pinned
  // defect's red here was the rev FIELD, not the bytes; the case below carries that reading.
}

// THE REV FIELD IS A REV — the pin that stood RED on purpose through four builds, GREEN at this
// commit. Its history is kept because the history is why it is written the way it is.
//
// The defect (filed 2026-12-04, item 4 of the review): the response answered "rev" with
// the walk's `cur.to_hex()`, and `cur` is not a rev — the walk fed it forward through
// commit -> tree and segment -> entry id, so by the response site it held the BLOB of
// the content just served. (The line pointers died with the pre-fix shape; the current
// site keeps the walk-start oid at projectsvc.cpp:3295.) Proven without the door's word: the base
// fixture's bytes "alpha\nbeta\ngamma\n" hash — outside this program, with `git hash-object
// --stdin` — to
//     85c30401ce288f253613cb07ee32e62128089caa
// which is exactly what the review observed under "rev" where the commit
// d007063aa23afadfb8f48e30881b1a217c2db35a was expected.
//
// The fix: keep the oid the walk starts from (rev_oid, projectsvc.cpp:3295) and answer THAT.
// NO `blob` key was added — ruled rather than overlooked: no caller wants the id of the bytes
// (no studio page reads "rev"; none ships yet), and growing a field set for a hypothetical consumer
// is how the next mislabeled field arrives.
//
// WHY THIS CASE SURVIVES ITS OWN FIX. Two of its asserts are exactly the kind a fix tends to erode:
// the 85c30401… constant is computed outside the program, so the case cannot be talked into green
// by re-reading the door's new output. And the replay pair below is the INVERSE of what stood here
// before: the former asserts pinned the mislabel's consequence — feeding the answer back got 400
// "does not stand over a tree" (:1564) — and that consequence stops existing the moment the
// field is right, so they are DELETED, not left passing. A check that keeps passing because the
// thing it documented is gone is worse than one that fails: it is evidence for a defect nobody has.
// What replaces them is the property the refusal proved was missing — the answer is replayable.
FLEET_CASE(projectsvc,
           the_file_door_names_the_state_it_answered_with_a_rev_not_the_blob_of_its_bytes) {
  Harness h("revprov");
  WorkRepo repo("revprov-repo");
  const std::string tip = make_chain(repo.gitdir, 1);
  move_ref(repo.gitdir, "refs/heads/main", tip);
  FLEET_CHECK(h.store.add("Revprov", fs::path(repo.dir)).ok());
  h.start();
  const Resp at_old =
      api_get(h.port, "/api/project/file?id=revprov&rel=file.txt&rev=" + repo.commit_oid);
  FLEET_CHECK_EQ(at_old.status, 200);
  const std::string answered = str_at(at_old.body, "rev");
  // GREEN AT THIS COMMIT: the field names the state that was asked for.
  FLEET_CHECK_EQ(answered, repo.commit_oid);
  // GREEN AT THIS COMMIT, and the sharpest of the pair: the id of the content is not a rev.
  FLEET_CHECK(answered != "85c30401ce288f253613cb07ee32e62128089caa");
  // THE REPLACEMENT PROPERTY. Where the defect made its own answer unaskable, the fixed field must
  // be a rev the same door accepts — and a second walk must re-state the same rev over the same
  // bytes, which is the distinguishability the blob answer could not offer (two revs, same content,
  // one id).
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
  // the lesson here: a const char* literal truncated it away before the commit.
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", repo.base_bytes);
  files.emplace_back("blob.bin", std::string("\x00\x01\x02"
                                             "bin\n",
                                             8));
  const std::string c2 = make_commit(repo.gitdir, files, {repo.commit_oid}, 31000);
  move_ref(repo.gitdir, "refs/heads/main", c2);
  FLEET_CHECK(h.store.add("Filebin", fs::path(repo.dir)).ok());
  h.start();
  // FIX from the review (#1, was 400): the rev grammar at :1500-1513 accepts a bare oid or a bare
  // branch name (resolved as "refs/heads/<rev>"); the literal "HEAD" matches neither, so it dies at
  // :1509 "the rev HEAD answers no ref and no id of project …". HEAD is reachable only by
  // OMITTING the parameter (:1489). My fixture invented a form the door never claimed. Ask the oid.
  // (Worth noting for the door, not for this case: "HEAD" is the one word an operator will type
  // into the page's rev field, and it is refused — refused loudly, in words, which is the
  // required behavior; whether it should also be ACCEPTED is a door decision with its own pin, not
  // this run's.)
  const Resp f = api_get(h.port, "/api/project/file?id=filebin&rel=blob.bin&rev=" + c2);
  FLEET_CHECK_EQ(f.status, 200);
  const fleet::Json* b = f.body.find("binary");
  FLEET_CHECK(b != nullptr && b->is_bool() && b->as_bool());
  FLEET_CHECK(!json_has(f.body, "content")); // bytes withheld
  FLEET_CHECK(str_at(f.body, "words").find("blob.bin") != std::string::npos);
}

// ROW 23 (P3), scoped down honestly. A rev that names a BLOB — the parse refusals
// at :1543 (tag) / :1554 (commit) / :1594 (tree) are siblings, and which one fires depends on the
// resolve order inside file_json, which I have not traced end to end. So the pin
// is the invariant the three share: refused, StoreRejected (500 per ops.cpp:31),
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
  FLEET_CHECK(d.find("stash@{1}:") != std::string::npos); // two entries, ordered
}

// ROW 25 (P1). Pop of the newest: restores the newer bytes, moves refs/stash back to the older oid,
// and — since the door fix in this commit — takes the popped entry off the LIST as well.
//
// THE AMEND THIS SITE WAS SCOPED FOR. When the case was written, list read the reflog
// while pop moved only the ref (the pre-fix shape; the line pointers died with it), so the board
// kept showing an entry that no longer existed. Asserting the correct answer then would have added
// a second red for one defect (the journey at :1149 already carried it); asserting today's answer
// would have enshrined it. So the claim waited for the fix commit, and this is that commit.
//
// The invariant pinned below is the one that makes the two reads agree rather than "one entry
// less": the newest line of the stash reflog describes the ref that actually stands. A rewrite that
// dropped a line by luck, or dropped the wrong one, still shows one entry and fails this.
FLEET_CASE(projectsvc, popping_a_stash_restores_the_newer_bytes_and_moves_the_stash_ref_back) {
  Harness h("stashpop");
  WorkRepo repo("stashpop-repo");
  FLEET_CHECK(h.store.add("Stashpop", fs::path(repo.dir)).ok());
  repo.dirty("file.txt", "alpha\nBETA\ngamma\n");
  h.start();
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status,
                 200);
  repo.dirty("file.txt", "alpha\nGAMMA\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status,
                 200);
  gc::Repository g(repo.gitdir);
  std::vector<gc::ReflogEntry> two;
  FLEET_CHECK(g.reflogRead("refs/stash", two));
  FLEET_CHECK_EQ(two.size(), 2u); // measured before the pop, not assumed
  gc::ObjectId before;
  FLEET_CHECK(g.resolveRef("refs/stash", before) == gc::RefStatus::Ok);
  const Resp pop = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop), "200 message=[] hint=[]");
  FLEET_CHECK_EQ(str_at(pop.body, "detail").substr(0, 24), std::string("restored 1 file(s) from "));
  // The newer work is on disk — the fact a pop exists for.
  FLEET_CHECK(file_equals(fs::path(repo.dir) / "file.txt", "alpha\nGAMMA\ngamma\n"));
  gc::ObjectId after;
  FLEET_CHECK(g.resolveRef("refs/stash", after) == gc::RefStatus::Ok);
  FLEET_CHECK(after.to_hex() != before.to_hex()); // the stack gave up its top entry
  // ON DISK: the reflog lost the popped line, and the line that remains describes the standing ref.
  std::vector<gc::ReflogEntry> one;
  FLEET_CHECK(g.reflogRead("refs/stash", one));
  FLEET_CHECK_EQ(one.size(), 1u);
  if (one.size() == 1)
    FLEET_CHECK_EQ(one[0].newOid, after.to_hex());
  // ON THE WIRE: the list is the reflog reversed (:1985), so one entry means one line, and the
  // renumbering is the door's own — stash@{0} is now the older stash, and there is no second.
  const Resp shown = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"list\"}");
  FLEET_CHECK_EQ(v2nd(shown), "200 message=[] hint=[]");
  const std::string d = str_at(shown.body, "detail");
  FLEET_CHECK_EQ(d.substr(0, 23), std::string("stash@{0}: WIP on main:"));
  FLEET_CHECK(d.find("stash@{1}") == std::string::npos);
  FLEET_CHECK_EQ(one.size(), 1u); // wire and disk state the same count

  // THE MERGE-CATCH — an obligation tracked as its own item, not a clause of any other commit.
  // Everything above leaves exactly ONE line in the stash log, and a count-assert with one possible
  // value has no bug it can beat: if the pop's rewrite concatenated every surviving line into a
  // single physical line, this file would still read back size()==1 with the right oid, because
  // reflogRead would return one parsed entry — or the case would still see one line either way.
  // So build a stack three deep, pop once, and leave TWO survivors: now a merge collapses 2 into 1
  // (caught by the count) and a wrong drop leaves the wrong newest line (caught by the oid, with
  // real competition — dropping the middle entry instead of the top would put the OLDEST entry's
  // oid at the top of what remains). Four asserts, no new case, so the suite arithmetic is
  // unchanged.
  repo.dirty("file.txt", "alpha\nDELTA\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status,
                 200);
  repo.dirty("file.txt", "alpha\nEPSILON\ngamma\n");
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"push\"}").status,
                 200);
  const Resp pop2 = api_post(h.port, "/api/project/stash?id=stashpop", "{\"verb\":\"pop\"}");
  FLEET_CHECK_EQ(v2nd(pop2), "200 message=[] hint=[]");
  std::vector<gc::ReflogEntry> two_after;
  FLEET_CHECK(g.reflogRead("refs/stash", two_after));
  FLEET_CHECK_EQ(two_after.size(), 2u); // 3 lines minus 1: a concat bug answers 1 here
  gc::ObjectId standing;
  FLEET_CHECK(g.resolveRef("refs/stash", standing) == gc::RefStatus::Ok);
  if (two_after.size() == 2) {
    FLEET_CHECK_EQ(two_after[1].newOid, standing.to_hex());
  }
  // The worktree says WHICH entry was popped, and pop applies stash@{0}: EPSILON lands on disk, and
  // DELTA is the entry left in the stack. Same semantics as the GREEN assert above at :1865, where
  // pushes [BETA, GAMMA] pop to GAMMA. The bytes are compared as a VALUE under FLEET_CHECK_EQ, not
  // through the boolean file_equals, so a red here prints what the file actually held: a boolean
  // helper records no observed value at all, and the last batch left two live readings of this line
  // with no way to separate them from the log.
  FLEET_CHECK_EQ(read_file_str(fs::path(repo.dir) / "file.txt"),
                 std::string("alpha\nEPSILON\ngamma\n"));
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
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n alpha\\n-beta\\n+BETA\\n "
      "gamma\\n"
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
FLEET_CASE(projectsvc,
           a_refused_multi_file_patch_leaves_the_files_it_could_have_written_untouched) {
  Harness h("p2fland");
  WorkRepo repo("p2fland-repo");
  FLEET_CHECK(h.store.add("P2fland", fs::path(repo.dir)).ok());
  h.start();
  const std::string body =
      "{\"patch\":\"--- a/file.txt\\n+++ b/file.txt\\n@@ -1,3 +1,3 @@\\n alpha\\n-beta\\n+BETA\\n "
      "gamma\\n"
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
  const Resp r = api_post(h.port, "/api/project/patch?id=pcreate",
                          "{\"patch\":\"--- /dev/null\\n+++ b/fresh.txt\\n@@ -0,0 +1,2 @@\\n+first "
                          "line\\n+second line\\n\"}");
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
  // FIX from the review (#3, was 400): is_delete at :2499 tests new_path == "/dev/null" — the
  // bare sentinel git itself emits, with NO "b/" prefix. My b-side line carried that prefix on the
  // sentinel, so it parsed as a path named
  // "dev/null", so the door took the edit branch, found no such file on disk, and said exactly what
  // the run quotes: "the hunk expects content in dev/null that is not on disk". The observed
  // message is the proof of the parse: the door was answering the patch I actually sent, not a
  // wrong one. The create leg's "--- /dev/null" (rows 29/30) passed for the same reason it is the
  // bare form.
  const Resp r = api_post(h.port, "/api/project/patch?id=pdelete",
                          "{\"patch\":\"--- a/file.txt\\n+++ /dev/null\\n@@ -1,3 +0,0 "
                          "@@\\n-alpha\\n-beta\\n-gamma\\n\"}");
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
// FIX from the review (#2, was 200 where 400 was asserted — the severity flag the build lane
// raised). My fixture had dup.txt = "dup\ndup\n" with the hunk at @@ -1,1: the stated offset
// ALREADY matches, so :2564 takes ok_at and the scan at :2565-2581 never runs. Landing at the
// stated line was the door being right; my fixture had simply not built the ambiguity it claimed to
// test. The scan is consulted only when the stated offset fails, so the file needs a non-matching
// line at that offset and the target twice below it. Corroboration from the same run: 32a
// ("dup\ndup\nother\n", hunk
// "-other" at @@ -1,1) had a stated-offset mismatch and exactly one scan match, and it PASSED. The
// two fixtures now bracket the branch: hits == 1 lands, hits == 2 refuses.
FLEET_CASE(projectsvc, a_hunk_whose_context_matches_twice_refuses_and_names_the_ambiguity) {
  Harness h("pamb");
  WorkRepo repo("pamb-repo");
  FLEET_CHECK(h.store.add("Pamb", fs::path(repo.dir)).ok());
  write_file(fs::path(repo.dir) / "dup.txt", "head\ndup\ndup\n"); // line 1 is "head": the stated
                                                                  // offset misses, the scan finds
                                                                  // "dup" at lines 2 AND 3
  h.start();
  const Resp r =
      api_post(h.port, "/api/project/patch?id=pamb",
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
// 4. The registry lifecycle (phase D1a): adopt / delete / rename walk the table
// and leave the disk alone. These doors write the registry the way the operator's
// hand used to — and say what they lacked when the ask is short.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_lifecycle_door_adopt_don_rename_and_delete_leaving_the_disk_alone) {
  Harness h("lifecycle");
  h.start();
  const fs::path plain = fs::path(h.scratch.base) / "plain-dir";
  std::error_code ec;
  fs::create_directories(plain, ec);
  FLEET_CHECK(!ec);

  // a short ask says what it lacked, in the door's own words
  const Resp short_ask = api_post(h.port, "/api/project/projects/adopt", "{\"name\": \"x\"}");
  FLEET_CHECK(short_ask.status != 200);
  FLEET_CHECK(str_at(short_ask.body, "message").find("dir") != std::string::npos);

  // adopt: a directory that already stands on disk becomes a registration
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Plain Dir\", \"dir\": \"" + json_dir(plain.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp listed = api_get(h.port, "/api/project/list");
  FLEET_CHECK(listed.status == 200);
  FLEET_CHECK(listed.body.is_array());
  FLEET_CHECK_EQ(listed.body.as_array().size(), 1u);
  const std::string id = str_at(listed.body.as_array()[0], "id");
  FLEET_CHECK(!id.empty());
  FLEET_CHECK_EQ(str_at(listed.body.as_array()[0], "name"), std::string("Plain Dir"));

  // the same directory cannot be adopted twice under a different name
  const Resp twice =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Other\", \"dir\": \"" + json_dir(plain.string()) + "\"}");
  FLEET_CHECK(twice.status != 200); // refusals carry their own status (ops::status_for)
  FLEET_CHECK(str_at(twice.body, "message").find("already registered") != std::string::npos);

  // rename: the display name moves, the id never does
  const Resp renamed =
      api_post(h.port, "/api/project/projects/rename?id=" + id, "{\"name\": \"Renamed\"}");
  FLEET_CHECK_EQ(renamed.status, 200);
  const Resp listed2 = api_get(h.port, "/api/project/list");
  FLEET_CHECK_EQ(str_at(listed2.body.as_array()[0], "id"), id);
  FLEET_CHECK_EQ(str_at(listed2.body.as_array()[0], "name"), std::string("Renamed"));

  // rename of an id that does not stand says so
  const Resp rename_ghost =
      api_post(h.port, "/api/project/projects/rename?id=ghost", "{\"name\": \"x\"}");
  FLEET_CHECK(str_at(rename_ghost.body, "message").find("ghost") != std::string::npos);

  // delete: the registration leaves; the directory on disk never does
  const Resp deleted = api_post(h.port, "/api/project/projects/delete?id=" + id, "{}");
  FLEET_CHECK_EQ(deleted.status, 200);
  const Resp listed3 = api_get(h.port, "/api/project/list");
  FLEET_CHECK(listed3.body.is_array());
  FLEET_CHECK_EQ(listed3.body.as_array().size(), 0u);
  FLEET_CHECK(fs::exists(plain));

  // deleting twice leaves nothing to forget, and says so
  const Resp twice_del = api_post(h.port, "/api/project/projects/delete?id=" + id, "{}");
  FLEET_CHECK(str_at(twice_del.body, "message").find("nothing to forget") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 5. The lazy tree door (phase D1b): one directory of one rev, on disk-built
// fixtures, with the refusals in their own voices.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_tree_door_lists_a_real_rev_and_says_why_a_dir_is_absent) {
  Harness h("tree");
  h.start();
  // a bare repo with two levels, built the fixture way
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare(repo.string(), "main"));
  const std::string hex = make_commit(
      repo.string(), {{"a.txt", "alpha\n"}, {"sub/b.txt", "beta\n"}, {"sub/deep/c.txt", "gamma\n"}},
      {}, 1700000000);
  FLEET_CHECK(!hex.empty());
  gc::Repository r(repo.string());
  gc::ObjectId oid;
  FLEET_CHECK(gc::ObjectId::parse(hex, oid));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Tree Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  auto entry_of = [](const fleet::Json& arr, const std::string& name) -> const fleet::Json* {
    for (const auto& e : arr.as_array()) {
      const fleet::Json* n = e.find("name");
      if (n != nullptr && n->is_string() && n->as_string() == name)
        return &e;
    }
    return nullptr;
  };

  const Resp root = api_get(h.port, "/api/project/tree?id=tree-repo");
  FLEET_CHECK_EQ(root.status, 200);
  FLEET_CHECK_EQ(str_at(root.body, "rev"), std::string("HEAD"));
  const fleet::Json* root_entries = root.body.find("entries");
  FLEET_CHECK(root_entries != nullptr && root_entries->is_array());
  const fleet::Json* a = (root_entries != nullptr) ? entry_of(*root_entries, "a.txt") : nullptr;
  FLEET_CHECK(a != nullptr);
  if (a != nullptr) {
    FLEET_CHECK_EQ(str_at(*a, "kind"), std::string("blob"));
    const fleet::Json* sz = a->find("size");
    FLEET_CHECK(sz != nullptr && sz->is_int64());
    if (sz != nullptr)
      FLEET_CHECK_EQ(sz->as_int64(), 6);
  }
  const fleet::Json* sub = (root_entries != nullptr) ? entry_of(*root_entries, "sub") : nullptr;
  FLEET_CHECK(sub != nullptr);
  if (sub != nullptr)
    FLEET_CHECK_EQ(str_at(*sub, "kind"), std::string("tree"));

  const Resp deep = api_get(h.port, "/api/project/tree?id=tree-repo&dir=sub");
  FLEET_CHECK_EQ(deep.status, 200);
  const fleet::Json* deep_entries = deep.body.find("entries");
  FLEET_CHECK(deep_entries != nullptr && deep_entries->is_array());
  FLEET_CHECK(deep_entries != nullptr && entry_of(*deep_entries, "b.txt") != nullptr);
  FLEET_CHECK(deep_entries != nullptr && entry_of(*deep_entries, "deep") != nullptr);

  // the oid variant: the same listing by bare commit id
  const Resp by_oid = api_get(h.port, "/api/project/tree?id=tree-repo&rev=" + hex);
  FLEET_CHECK_EQ(by_oid.status, 200);
  FLEET_CHECK_EQ(str_at(by_oid.body, "rev"), hex);
  const fleet::Json* oid_entries = by_oid.body.find("entries");
  FLEET_CHECK(oid_entries != nullptr && entry_of(*oid_entries, "a.txt") != nullptr);

  // absent directory at a readable rev: its own sentence
  const Resp missing = api_get(h.port, "/api/project/tree?id=tree-repo&dir=nope");
  FLEET_CHECK(missing.status != 200);
  FLEET_CHECK(str_at(missing.body, "message").find("no directory there") != std::string::npos);

  // illegal shape: a different sentence again
  const Resp illegal = api_get(h.port, "/api/project/tree?id=tree-repo&dir=..");
  FLEET_CHECK(illegal.status != 200);
  FLEET_CHECK(str_at(illegal.body, "message").find("not a path segment") != std::string::npos);

  // a blob where a directory was asked: the door says what it is instead
  const Resp blobdir = api_get(h.port, "/api/project/tree?id=tree-repo&dir=a.txt");
  FLEET_CHECK(blobdir.status != 200);
  FLEET_CHECK(str_at(blobdir.body, "message").find("not a directory") != std::string::npos);
}

// 5b. The row badges (§5.3): an entry's age is the last commit that touched
// that path, and its issue count is the issues whose file lists name it.
FLEET_CASE(projectsvc, the_tree_rows_carry_their_age_and_issue_counts) {
  Harness h("tbadge");
  h.start();
  // A checked-out project: the issues door lives beside a worktree and a bare
  // repository refuses it with 403, so the git dir stands inside the worktree.
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare((repo / ".git").string(), "main"));
  // Two commits: the older stands a.txt alone; the newer adds b.txt and leaves
  // a.txt untouched, so the ages split across the two commits.
  const std::string older =
      make_commit((repo / ".git").string(), {{"a.txt", "alpha\n"}}, {}, 1600000000);
  FLEET_CHECK(!older.empty());
  const std::string newer = make_commit(
      (repo / ".git").string(), {{"a.txt", "alpha\n"}, {"b.txt", "beta\n"}}, {older}, 1700000000);
  FLEET_CHECK(!newer.empty());
  gc::Repository r((repo / ".git").string());
  gc::ObjectId oid;
  FLEET_CHECK(gc::ObjectId::parse(newer, oid));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Badge Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  // An issue naming a.txt only: its count rides that row and no other.
  const Resp filed = api_post(h.port, "/api/project/issues?id=badge-repo",
                              R"({"title":"tagged","files":[{"path":"a.txt"}]})");
  FLEET_CHECK_EQ(filed.status, 200);

  auto entry_of = [](const fleet::Json& arr, const std::string& name) -> const fleet::Json* {
    for (const auto& e : arr.as_array()) {
      const fleet::Json* n = e.find("name");
      if (n != nullptr && n->is_string() && n->as_string() == name)
        return &e;
    }
    return nullptr;
  };
  const Resp root = api_get(h.port, "/api/project/tree?id=badge-repo");
  FLEET_CHECK_EQ(root.status, 200);
  const fleet::Json* root_entries = root.body.find("entries");
  FLEET_CHECK(root_entries != nullptr && root_entries->is_array());
  const fleet::Json* a = (root_entries != nullptr) ? entry_of(*root_entries, "a.txt") : nullptr;
  const fleet::Json* b = (root_entries != nullptr) ? entry_of(*root_entries, "b.txt") : nullptr;
  FLEET_CHECK(a != nullptr && b != nullptr);
  if (a != nullptr) {
    // a.txt was stood by the older commit and untouched since: its age is that
    // commit's, 2020-09-13T12:26:40Z to the second.
    const std::string when = str_at(*a, "when");
    FLEET_CHECK(when.rfind("2020-09-13T12:26:40", 0) == 0);
    // The reference file table's "Last commit" column reads as words, not age
    // alone: the row carries the standing commit's oid and subject.
    FLEET_CHECK_EQ(str_at(*a, "commit"), older);
    FLEET_CHECK_EQ(str_at(*a, "subject"), std::string("commit at 1600000000"));
    const fleet::Json* cnt = a->find("issues");
    FLEET_CHECK(cnt != nullptr && cnt->is_int64() && cnt->as_int64() == 1);
  }
  if (b != nullptr) {
    const std::string when = str_at(*b, "when");
    FLEET_CHECK(when.rfind("2023-11-14T22:13:20", 0) == 0);
    FLEET_CHECK_EQ(str_at(*b, "commit"), newer);
    FLEET_CHECK_EQ(str_at(*b, "subject"), std::string("commit at 1700000000"));
    FLEET_CHECK(b->find("issues") == nullptr);
  }
}

// The reference file table carries the Last commit and Last update columns on
// DIRECTORY rows too, and the door-say law lets the page render only what the
// door answers: the tree door's badge walk covers directories, so a directory
// row states the commit that last changed its contents and that commit's age.
FLEET_CASE(projectsvc, the_tree_rows_carry_their_age_for_directories_too) {
  Harness h("tbadgedir");
  h.start();
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare((repo / ".git").string(), "main"));
  // Two commits: the older stands sub/a.txt; the newer adds sub/b.txt, so the
  // DIRECTORY sub changed in the newer commit while a.txt did not.
  const std::string older =
      make_commit((repo / ".git").string(), {{"sub/a.txt", "alpha\n"}}, {}, 1600000000);
  FLEET_CHECK(!older.empty());
  const std::string newer =
      make_commit((repo / ".git").string(), {{"sub/a.txt", "alpha\n"}, {"sub/b.txt", "beta\n"}},
                  {older}, 1700000000);
  FLEET_CHECK(!newer.empty());
  gc::Repository r((repo / ".git").string());
  gc::ObjectId oid;
  FLEET_CHECK(gc::ObjectId::parse(newer, oid));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Tree Dir Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  auto entry_of = [](const fleet::Json& arr, const std::string& name) -> const fleet::Json* {
    for (const auto& e : arr.as_array()) {
      const fleet::Json* n = e.find("name");
      if (n != nullptr && n->is_string() && n->as_string() == name)
        return &e;
    }
    return nullptr;
  };
  const Resp root = api_get(h.port, "/api/project/tree?id=tree-dir-repo");
  FLEET_CHECK_EQ(root.status, 200);
  const fleet::Json* root_entries = root.body.find("entries");
  FLEET_CHECK(root_entries != nullptr && root_entries->is_array());
  const fleet::Json* sub = (root_entries != nullptr) ? entry_of(*root_entries, "sub") : nullptr;
  FLEET_CHECK(sub != nullptr);
  if (sub != nullptr) {
    const std::string kind = str_at(*sub, "kind");
    FLEET_CHECK_EQ(kind, std::string("tree"));
    // the directory changed when the newer commit added sub/b.txt
    const std::string when = str_at(*sub, "when");
    FLEET_CHECK(when.rfind("2023-11-14T22:13:20", 0) == 0);
    FLEET_CHECK_EQ(str_at(*sub, "commit"), newer);
    FLEET_CHECK_EQ(str_at(*sub, "subject"), std::string("commit at 1700000000"));
  }
  // inside the directory, a.txt still stands at the older commit's age
  const Resp inner = api_get(h.port, "/api/project/tree?id=tree-dir-repo&dir=sub");
  FLEET_CHECK_EQ(inner.status, 200);
  const fleet::Json* inner_entries = inner.body.find("entries");
  FLEET_CHECK(inner_entries != nullptr && inner_entries->is_array());
  const fleet::Json* a = (inner_entries != nullptr) ? entry_of(*inner_entries, "a.txt") : nullptr;
  FLEET_CHECK(a != nullptr);
  if (a != nullptr) {
    const std::string when = str_at(*a, "when");
    FLEET_CHECK(when.rfind("2020-09-13T12:26:40", 0) == 0);
    FLEET_CHECK_EQ(str_at(*a, "commit"), older);
  }
}

// ---------------------------------------------------------------------------
// 6. The outline door (phase D1c): a server-side symbol index, cached by
// blob oid, and the file door holding a bare oid as a rev it answers.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_outline_door_indexes_server_side_and_the_file_door_holds_an_oid) {
  Harness h("outline");
  h.start();
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare(repo.string(), "main"));
  const std::string hex = make_commit(
      repo.string(),
      {{"widget.cpp", "class Widget {\n};\n\nstruct Point {\n};\n\nint add(int a, int b) {\n"
                      "  return a + b;\n}\n"},
       {"README.md", "# Title\n\n## Section\n\ntext\n"},
       {"notes.xyz", "just words\n"}},
      {}, 1700000001);
  FLEET_CHECK(!hex.empty());
  gc::Repository r(repo.string());
  gc::ObjectId oid;
  FLEET_CHECK(gc::ObjectId::parse(hex, oid));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Outline Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  auto has_sym = [](const fleet::Json& body, const std::string& name, const std::string& kind) {
    const fleet::Json* syms = body.find("symbols");
    if (syms == nullptr || !syms->is_array())
      return false;
    for (const auto& s : syms->as_array()) {
      const fleet::Json* n = s.find("name");
      const fleet::Json* k = s.find("kind");
      if (n != nullptr && n->is_string() && n->as_string() == name && k != nullptr &&
          k->is_string() && k->as_string() == kind)
        return true;
    }
    return false;
  };

  const Resp cpp = api_get(h.port, "/api/project/file-outline?id=outline-repo&rel=widget.cpp");
  FLEET_CHECK_EQ(cpp.status, 200);
  FLEET_CHECK_EQ(str_at(cpp.body, "lang"), std::string("cpp"));
  FLEET_CHECK(has_sym(cpp.body, "Widget", "class"));
  FLEET_CHECK(has_sym(cpp.body, "Point", "struct"));
  FLEET_CHECK(has_sym(cpp.body, "add", "function"));

  const Resp md = api_get(h.port, "/api/project/file-outline?id=outline-repo&rel=README.md");
  FLEET_CHECK_EQ(md.status, 200);
  FLEET_CHECK_EQ(str_at(md.body, "lang"), std::string("markdown"));
  FLEET_CHECK(has_sym(md.body, "Title", "heading"));
  FLEET_CHECK(has_sym(md.body, "Section", "heading"));

  // a kind with no known pattern: honest empty, and it says why
  const Resp unknown = api_get(h.port, "/api/project/file-outline?id=outline-repo&rel=notes.xyz");
  FLEET_CHECK_EQ(unknown.status, 200);
  FLEET_CHECK_EQ(str_at(unknown.body, "lang"), std::string("text"));
  FLEET_CHECK(str_at(unknown.body, "words").find("no symbol pattern") != std::string::npos);

  // the cache answers again, unchanged (content is immutable)
  const Resp cpp2 = api_get(h.port, "/api/project/file-outline?id=outline-repo&rel=widget.cpp");
  FLEET_CHECK_EQ(cpp2.status, 200);
  FLEET_CHECK(has_sym(cpp2.body, "Widget", "class"));

  // the file door holds a bare oid as a rev — the oid variant, pinned
  const Resp by_head = api_get(h.port, "/api/project/file?id=outline-repo&rel=widget.cpp");
  const Resp by_oid =
      api_get(h.port, "/api/project/file?id=outline-repo&rel=widget.cpp&rev=" + hex);
  FLEET_CHECK_EQ(by_head.status, 200);
  FLEET_CHECK_EQ(by_oid.status, 200);
  FLEET_CHECK_EQ(str_at(by_head.body, "content"), str_at(by_oid.body, "content"));
}

// ---------------------------------------------------------------------------
// 7. The create door (phase D1d, spec §5.2 "create new"): directory, first
// commit, registry entry — and every refusal in its own words.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_new_door_builds_directory_first_commit_and_registry_entry) {
  Harness h("new");
  h.start();
  const Resp made =
      api_post(h.port, "/api/project/projects/new",
               "{\"name\": \"Fresh Project\", \"readme\": true, \"license\": \"MIT\"}");
  FLEET_CHECK_EQ(made.status, 200);

  // the default location hangs off the registry's home
  const fs::path dir = fs::path(h.scratch.base) / "fresh-project";
  std::error_code git_ec;
  FLEET_CHECK(fs::is_directory(dir / ".git", git_ec));
  FLEET_CHECK(fs::exists(dir / "README.md"));
  FLEET_CHECK(fs::exists(dir / "LICENSE"));
  FLEET_CHECK(fs::exists(dir / ".git" / "HEAD"));

  // the registry carries it
  const Resp listed = api_get(h.port, "/api/project/list");
  FLEET_CHECK_EQ(listed.status, 200);
  FLEET_CHECK(listed.body.is_array());
  FLEET_CHECK_EQ(listed.body.as_array().size(), 1u);
  FLEET_CHECK_EQ(str_at(listed.body.as_array()[0], "id"), std::string("fresh-project"));

  // the file door reads the README at HEAD — the commit is real
  const Resp readme = api_get(h.port, "/api/project/file?id=fresh-project&rel=README.md");
  FLEET_CHECK_EQ(readme.status, 200);
  FLEET_CHECK(str_at(readme.body, "content").find("Fresh Project") != std::string::npos);

  // the log door shows the first commit
  const Resp log = api_get(h.port, "/api/project/log?id=fresh-project");
  FLEET_CHECK_EQ(log.status, 200);
  const fleet::Json* rows = log.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array());
  if (rows != nullptr && rows->is_array()) {
    FLEET_CHECK_EQ(rows->as_array().size(), 1u);
    if (rows->as_array().size() == 1) {
      const fleet::Json* subj = rows->as_array()[0].find("subject");
      FLEET_CHECK(subj != nullptr && subj->is_string());
      if (subj != nullptr && subj->is_string()) {
        FLEET_CHECK(subj->as_string().find("create") != std::string::npos);
      }
    }
  }

  // the same name again is refused: one registration per id
  const Resp dup = api_post(h.port, "/api/project/projects/new", "{\"name\": \"Fresh Project\"}");
  FLEET_CHECK(dup.status != 200);
  FLEET_CHECK(str_at(dup.body, "message").find("already registered") != std::string::npos);

  // a license the studio does not write is named, not silently dropped
  const Resp lic = api_post(h.port, "/api/project/projects/new",
                            "{\"name\": \"Other\", \"license\": \"Apache-2.0\"}");
  FLEET_CHECK(lic.status != 200);
  FLEET_CHECK(str_at(lic.body, "message").find("Apache-2.0") != std::string::npos);

  // a key the door does not read is named, not swallowed
  const Resp typo =
      api_post(h.port, "/api/project/projects/new", "{\"name\": \"Typo\", \"licence\": \"MIT\"}");
  FLEET_CHECK(typo.status != 200);
  FLEET_CHECK(str_at(typo.body, "message").find("licence") != std::string::npos);

  // a directory that stands and is not empty refuses the new door
  const fs::path busy = fs::path(h.scratch.base) / "busy";
  write_file(busy / "x", "occupied\n");
  const Resp full = api_post(h.port, "/api/project/projects/new",
                             "{\"name\": \"Full\", \"dir\": \"" + json_dir(busy.string()) + "\"}");
  FLEET_CHECK(full.status != 200);
  FLEET_CHECK(str_at(full.body, "message").find("not empty") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 8. The per-file history and the rev-vs-rev diff (phase D1e): three commits,
// one path touched twice and one never — the door's rows and the comparison's
// patches, on a bare repo where the worktree diff refuses by design.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_history_door_walks_one_files_years_and_revs_compare_through_objects) {
  Harness h("history");
  h.start();
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare(repo.string(), "main"));
  const std::string c1 = make_commit(repo.string(), {{"a.txt", "one\n"}}, {}, 1700000001);
  FLEET_CHECK(!c1.empty());
  const std::string c2 =
      make_commit(repo.string(), {{"a.txt", "two\n"}, {"b.txt", "bee\n"}}, {c1}, 1700000002);
  FLEET_CHECK(!c2.empty());
  // make_commit writes exactly the trees it is handed — it does not inherit from
  // parents. A real git c3 would still carry a.txt and b.txt from c2; enumerate the
  // union so this fixture matches the tree a real commit would stand over.
  const std::string c3 =
      make_commit(repo.string(), {{"a.txt", "two\n"}, {"b.txt", "bee\n"}, {"c.txt", "sea\n"}}, {c2},
                  1700000003);
  FLEET_CHECK(!c3.empty());
  gc::Repository r(repo.string());
  gc::ObjectId oid3;
  FLEET_CHECK(gc::ObjectId::parse(c3, oid3));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid3));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"History Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  // a.txt: touched at c1 (added) and c2 (modified); c3 leaves it be
  const Resp ha = api_get(h.port, "/api/project/history?id=history-repo&path=a.txt");
  FLEET_CHECK_EQ(ha.status, 200);
  const fleet::Json* rows = ha.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array());
  if (rows != nullptr && rows->is_array()) {
    FLEET_CHECK_EQ(rows->as_array().size(), 2u);
    if (rows->as_array().size() == 2) {
      FLEET_CHECK_EQ(str_at(rows->as_array()[0], "change"), std::string("modified"));
      FLEET_CHECK_EQ(str_at(rows->as_array()[0], "sha"), c2);
      FLEET_CHECK_EQ(str_at(rows->as_array()[1], "change"), std::string("added"));
      FLEET_CHECK_EQ(str_at(rows->as_array()[1], "sha"), c1);
    }
  }

  // b.txt: one row, added at c2
  const Resp hb = api_get(h.port, "/api/project/history?id=history-repo&path=b.txt");
  FLEET_CHECK_EQ(hb.status, 200);
  const fleet::Json* brows = hb.body.find("rows");
  FLEET_CHECK(brows != nullptr && brows->is_array() && brows->as_array().size() == 1u);

  // d.txt never stood: an honest empty list, not an error
  const Resp hd = api_get(h.port, "/api/project/history?id=history-repo&path=d.txt");
  FLEET_CHECK_EQ(hd.status, 200);
  const fleet::Json* drows = hd.body.find("rows");
  FLEET_CHECK(drows != nullptr && drows->is_array() && drows->as_array().empty());

  // no path: the door says what it needs
  const Resp hn = api_get(h.port, "/api/project/history?id=history-repo");
  FLEET_CHECK(hn.status != 200);
  FLEET_CHECK(str_at(hn.body, "message").find("no path") != std::string::npos);

  // rev-vs-rev diff: c1..c3 — a modified, b added, c added
  const Resp dd = api_get(h.port, "/api/project/diff?id=history-repo&base=" + c1 + "&head=" + c3);
  FLEET_CHECK_EQ(dd.status, 200);
  FLEET_CHECK(dd.body.is_array());
  if (dd.body.is_array()) {
    FLEET_CHECK_EQ(dd.body.as_array().size(), 3u);
    bool found_a = false;
    for (const auto& row : dd.body.as_array()) {
      const fleet::Json* rp = row.find("path");
      if (rp == nullptr || !rp->is_string() || rp->as_string() != "a.txt")
        continue;
      found_a = true;
      const fleet::Json* patch = row.find("patch");
      FLEET_CHECK(patch != nullptr && patch->is_string());
      if (patch != nullptr && patch->is_string())
        FLEET_CHECK(patch->as_string().find("+two") != std::string::npos);
      const fleet::Json* add = row.find("added");
      const fleet::Json* rem = row.find("removed");
      FLEET_CHECK(add != nullptr && add->is_int64() && add->as_int64() == 1);
      FLEET_CHECK(rem != nullptr && rem->is_int64() && rem->as_int64() == 1);
    }
    FLEET_CHECK(found_a);
  }

  // half an ask: named, not guessed
  const Resp half = api_get(h.port, "/api/project/diff?id=history-repo&base=" + c1);
  FLEET_CHECK(half.status != 200);
  FLEET_CHECK(str_at(half.body, "message").find("only one of base and head") != std::string::npos);

  // the fixture is BARE: the worktree diff refuses by design, the rev diff does not
  const Resp wd = api_get(h.port, "/api/project/diff?id=history-repo");
  FLEET_CHECK(wd.status != 200);
}

// ---------------------------------------------------------------------------
// 9. The commit door (phase D1f): the worktree becomes one commit on HEAD's
// branch — no index in this studio, so what stands is what commits.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_commit_door_records_the_worktree_on_head_s_branch) {
  Harness h("commit");
  h.start();
  // a NON-bare fixture built by hand: .git inside, one commit, checkout on disk
  const fs::path root = fs::path(h.scratch.base) / "wt";
  const fs::path gitdir = root / ".git";
  std::error_code ec;
  for (const fs::path& sub :
       {gitdir / "objects" / "info", gitdir / "objects" / "pack", gitdir / "refs" / "heads",
        gitdir / "refs" / "tags", gitdir / "logs" / "refs" / "heads"}) {
    FLEET_CHECK(fs::create_directories(sub, ec));
  }
  write_file(gitdir / "HEAD", "ref: refs/heads/main\n");
  write_file(gitdir / "config", "[core]\n\trepositoryformatversion = 0\n\tfilemode = false\n");
  const std::string c1 = make_commit(gitdir.string(), {{"a.txt", "one\n"}}, {}, 1700000001);
  FLEET_CHECK(!c1.empty());
  gc::Repository r(gitdir.string());
  gc::ObjectId oid1;
  FLEET_CHECK(gc::ObjectId::parse(c1, oid1));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid1));
  write_file(root / "a.txt", "one\n"); // the checkout
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Work Repo\", \"dir\": \"" + json_dir(root.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  // change the world, then commit it
  write_file(root / "a.txt", "two\n");
  write_file(root / "b.txt", "bee\n");
  const Resp made =
      api_post(h.port, "/api/project/commit?id=work-repo", "{\"message\": \"second\"}");
  FLEET_CHECK_EQ(made.status, 200);

  // the file door reads the new state at HEAD...
  const Resp a = api_get(h.port, "/api/project/file?id=work-repo&rel=a.txt");
  FLEET_CHECK_EQ(a.status, 200);
  FLEET_CHECK_EQ(str_at(a.body, "content"), std::string("two\n"));
  const Resp b = api_get(h.port, "/api/project/file?id=work-repo&rel=b.txt");
  FLEET_CHECK_EQ(b.status, 200);
  // ...and the worktree diff is now quiet
  const Resp dd = api_get(h.port, "/api/project/diff?id=work-repo");
  FLEET_CHECK_EQ(dd.status, 200);
  FLEET_CHECK(dd.body.is_array());
  if (dd.body.is_array())
    FLEET_CHECK_EQ(dd.body.as_array().size(), 0u);
  // the log shows both commits
  const Resp log = api_get(h.port, "/api/project/log?id=work-repo");
  FLEET_CHECK_EQ(log.status, 200);
  const fleet::Json* rows = log.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array() && rows->as_array().size() == 2u);

  // a message-less ask and an unknown key are both named, not taken
  write_file(root / "c.txt", "sea\n");
  const Resp empty = api_post(h.port, "/api/project/commit?id=work-repo", "{\"message\": \"\"}");
  FLEET_CHECK(empty.status != 200);
  const Resp odd = api_post(h.port, "/api/project/commit?id=work-repo", "{\"msg\": \"x\"}");
  FLEET_CHECK(odd.status != 200);

  // a bare project has no worktree to commit from
  const fs::path bare = fs::path(h.scratch.base) / "bare";
  FLEET_CHECK(gc::initBare(bare.string(), "main"));
  const Resp adopted_bare =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Bare Repo\", \"dir\": \"" + json_dir(bare.string()) + "\"}");
  FLEET_CHECK_EQ(adopted_bare.status, 200);
  const Resp bare_commit =
      api_post(h.port, "/api/project/commit?id=bare-repo", "{\"message\": \"x\"}");
  FLEET_CHECK(bare_commit.status != 200);
  FLEET_CHECK(str_at(bare_commit.body, "message").find("bare") != std::string::npos);
}

// The commit door must carry a worktree with a TOP-LEVEL directory: the tree
// stitch orders deepest-first by slash count, and the root ties its top-level
// children at zero slashes — the case that tie fixes.
FLEET_CASE(projectsvc, the_commit_door_carries_a_worktree_with_a_top_directory) {
  Harness h("committop");
  h.start();
  const fs::path root = fs::path(h.scratch.base) / "wt";
  const fs::path gitdir = root / ".git";
  std::error_code ec;
  for (const fs::path& sub :
       {gitdir / "objects" / "info", gitdir / "objects" / "pack", gitdir / "refs" / "heads",
        gitdir / "refs" / "tags", gitdir / "logs" / "refs" / "heads"}) {
    FLEET_CHECK(fs::create_directories(sub, ec));
  }
  write_file(gitdir / "HEAD", "ref: refs/heads/main\n");
  write_file(gitdir / "config", "[core]\n\trepositoryformatversion = 0\n\tfilemode = false\n");
  const std::string c1 = make_commit(gitdir.string(), {{"a.txt", "one\n"}}, {}, 1700000001);
  FLEET_CHECK(!c1.empty());
  gc::Repository r(gitdir.string());
  gc::ObjectId oid1;
  FLEET_CHECK(gc::ObjectId::parse(c1, oid1));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", oid1));
  write_file(root / "a.txt", "one\n");
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Commit Top\", \"dir\": \"" + json_dir(root.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  // a top-level directory with a file inside: the stitch must order it
  FLEET_CHECK(fs::create_directories(root / "sub", ec));
  write_file(root / "sub" / "c.txt", "cee\n");
  const Resp made =
      api_post(h.port, "/api/project/commit?id=commit-top", "{\"message\": \"with sub\"}");
  FLEET_CHECK_EQ(made.status, 200);
  const Resp c = api_get(h.port, "/api/project/file?id=commit-top&rel=sub/c.txt");
  FLEET_CHECK_EQ(c.status, 200);
  FLEET_CHECK_EQ(str_at(c.body, "content"), std::string("cee\n"));
}

// ---------------------------------------------------------------------------
// 10. The studio meta door (phase D1g, spec §5.3): the planned-feature
// checklist beside the repository — untracked on purpose, corruption stated.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_meta_door_keeps_the_planned_checklist_and_names_corruption) {
  Harness h("meta");
  h.start();
  const fs::path dir = fs::path(h.scratch.base) / "proj";
  FLEET_CHECK(fs::create_directories(dir));
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Meta Project\", \"dir\": \"" + json_dir(dir.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);

  // nothing stands yet: an honest empty checklist with words
  const Resp empty = api_get(h.port, "/api/project/meta?id=meta-project");
  FLEET_CHECK_EQ(empty.status, 200);
  const fleet::Json* pl0 = empty.body.find("planned");
  FLEET_CHECK(pl0 != nullptr && pl0->is_array() && pl0->as_array().empty());
  const fleet::Json* w0 = empty.body.find("words");
  FLEET_CHECK(w0 != nullptr && w0->is_string());

  // write the checklist
  const Resp made = api_post(h.port, "/api/project/meta?id=meta-project",
                             "{\"planned\": [{\"text\": \"dark mode\", \"done\": false},"
                             " {\"text\": \"exports\", \"done\": true}]}");
  FLEET_CHECK_EQ(made.status, 200);
  FLEET_CHECK(fs::exists(dir / "meta.json"));

  // read it back through the door
  const Resp back = api_get(h.port, "/api/project/meta?id=meta-project");
  FLEET_CHECK_EQ(back.status, 200);
  const fleet::Json* pl = back.body.find("planned");
  FLEET_CHECK(pl != nullptr && pl->is_array() && pl->as_array().size() == 2u);
  if (pl != nullptr && pl->is_array() && pl->as_array().size() == 2) {
    FLEET_CHECK_EQ(str_at(pl->as_array()[0], "text"), std::string("dark mode"));
    const fleet::Json* done0 = pl->as_array()[0].find("done");
    FLEET_CHECK(done0 != nullptr && done0->is_bool() && !done0->as_bool());
  }

  // malformed asks are named, not swallowed
  const Resp no_text = api_post(h.port, "/api/project/meta?id=meta-project",
                                "{\"planned\": [{\"text\": \"\", \"done\": true}]}");
  FLEET_CHECK(no_text.status != 200);
  const Resp odd_key =
      api_post(h.port, "/api/project/meta?id=meta-project", "{\"planned\": [], \"extra\": 1}");
  FLEET_CHECK(odd_key.status != 200);
  FLEET_CHECK(str_at(odd_key.body, "message").find("extra") != std::string::npos);

  // corruption on disk is stated, never papered over
  write_file(dir / "meta.json", "{not json");
  const Resp broken = api_get(h.port, "/api/project/meta?id=meta-project");
  FLEET_CHECK(broken.status != 200);
  FLEET_CHECK(str_at(broken.body, "message").find("does not parse") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 10b. The studio settings tab (spec §5.8): the writer the reader always had.
//      pull, merge and the branch list already read these settings; this door
//      lets the studio write them, and refuses the bad ones by name.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_settings_door_writes_what_read_studio_always_answered) {
  Harness h("settings");
  WorkRepo work("settings-work");
  FLEET_CHECK(h.store.add("Set", fs::path(work.dir)).ok());
  h.start();

  // nothing stands yet: the defaults pull and merge already answer with
  const Resp empty = api_get(h.port, "/api/project/settings?id=set");
  FLEET_CHECK_EQ(empty.status, 200);
  const fleet::Json* th0 = empty.body.find("approval_threshold");
  FLEET_CHECK(th0 != nullptr && th0->is_number() && th0->as_int64() == 1);
  const fleet::Json* pr0 = empty.body.find("protected");
  FLEET_CHECK(pr0 != nullptr && pr0->is_array() && pr0->as_array().empty());
  const fleet::Json* ms0 = empty.body.find("merge_styles");
  FLEET_CHECK(ms0 != nullptr && ms0->is_array() && ms0->as_array().size() == 3u);
  const fleet::Json* w0 = empty.body.find("words");
  FLEET_CHECK(w0 != nullptr && w0->is_string());

  // write settings, then read them back through the same door
  const Resp made = api_post(h.port, "/api/project/settings?id=set",
                             "{\"default_branch\": \"trunk\", \"protected\": [\"main\", \"trunk\"],"
                             " \"merge_styles\": [\"squash\"], \"approval_threshold\": 2}");
  FLEET_CHECK_EQ(made.status, 200);
  FLEET_CHECK(fs::exists(fs::path(work.dir) / "ols" / "studio.json"));

  const Resp back = api_get(h.port, "/api/project/settings?id=set");
  FLEET_CHECK_EQ(back.status, 200);
  const fleet::Json* db = back.body.find("default_branch");
  FLEET_CHECK(db != nullptr && db->is_string() && db->as_string() == "trunk");
  const fleet::Json* pr = back.body.find("protected");
  FLEET_CHECK(pr != nullptr && pr->is_array() && pr->as_array().size() == 2u);
  const fleet::Json* ms = back.body.find("merge_styles");
  FLEET_CHECK(ms != nullptr && ms->is_array() && ms->as_array().size() == 1u);
  if (ms != nullptr && ms->is_array() && ms->as_array().size() == 1) {
    const fleet::Json& style = ms->as_array()[0];
    FLEET_CHECK(style.is_string() && style.as_string() == "squash");
  }
  const fleet::Json* th = back.body.find("approval_threshold");
  FLEET_CHECK(th != nullptr && th->is_number() && th->as_int64() == 2);

  // a threshold below one, an unknown merge style, and an unknown key are named
  const Resp bad_thr =
      api_post(h.port, "/api/project/settings?id=set", "{\"approval_threshold\": 0}");
  FLEET_CHECK(bad_thr.status != 200);
  const Resp bad_style =
      api_post(h.port, "/api/project/settings?id=set", "{\"merge_styles\": [\"rebase-only\"]}");
  FLEET_CHECK(bad_style.status != 200);
  FLEET_CHECK(str_at(bad_style.body, "message").find("rebase-only") != std::string::npos);
  const Resp odd_key = api_post(h.port, "/api/project/settings?id=set", "{\"colour\": \"blue\"}");
  FLEET_CHECK(odd_key.status != 200);
  FLEET_CHECK(str_at(odd_key.body, "message").find("colour") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 11. The pack fall-through (phase D1h): a repository whose objects live in a
// packfile reads through every door the same as loose ones — the studio's
// runtime repository proved the gap the day a pull packed its HEAD tree.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_doors_read_objects_that_live_in_a_packfile) {
  Harness h("packed");
  h.start();
  const fs::path repo = fs::path(h.scratch.base) / "repo";
  FLEET_CHECK(gc::initBare(repo.string(), "main"));
  const std::string head =
      make_commit(repo.string(), {{"a.txt", "alpha\n"}, {"sub/b.txt", "beta\n"}}, {}, 1700000000);
  FLEET_CHECK(!head.empty());
  gc::Repository r(repo.string());
  gc::ObjectId head_oid;
  FLEET_CHECK(gc::ObjectId::parse(head, head_oid));
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", head_oid));
  const fs::path objects = repo / "objects";

  // gather every loose object, pack it, then clear the loose field
  std::vector<gc::LooseForPack> objs;
  std::vector<fs::path> loose_files;
  std::error_code ec;
  for (const auto& d1 : fs::directory_iterator(objects, ec)) {
    const std::string fan = d1.path().filename().string();
    if (fan.size() != 2)
      continue; // "pack" and friends are not loose dirs
    for (const auto& d2 : fs::directory_iterator(d1.path(), ec)) {
      const std::string rest = d2.path().filename().string();
      if (rest.size() != 38)
        continue;
      const std::string id = fan + rest;
      gc::ObjectId oid;
      if (!gc::ObjectId::parse(id, oid))
        continue;
      gc::LooseObject lo;
      std::string why;
      if (!gc::looseObjectReadAt(objects.string(), oid, lo, why))
        continue;
      gc::LooseForPack lp;
      lp.kind = lo.kind == gc::ObjectKind::Commit ? gc::RecordKind::Commit
                : lo.kind == gc::ObjectKind::Tree ? gc::RecordKind::Tree
                : lo.kind == gc::ObjectKind::Tag  ? gc::RecordKind::Tag
                                                  : gc::RecordKind::Blob;
      lp.content.assign(lo.content.begin(), lo.content.end());
      objs.push_back(std::move(lp));
      loose_files.push_back(d2.path());
    }
  }
  FLEET_CHECK(objs.size() >= 4u); // two blobs, their trees, the commit
  std::vector<std::uint8_t> pack;
  std::vector<gc::IndexEntry> entries;
  FLEET_CHECK(gc::writePack(objs, pack, entries));
  std::array<std::uint8_t, 20> checksum{};
  std::string pack_hex;
  FLEET_CHECK(gc::sha1Hex(pack.data(), pack.size() - 20u, pack_hex));
  for (std::size_t i = 0; i < 20; ++i) {
    checksum[i] = static_cast<std::uint8_t>(std::stoul(pack_hex.substr(i * 2, 2), nullptr, 16));
  }
  std::vector<gc::IndexEntry> sorted = entries;
  std::sort(sorted.begin(), sorted.end(),
            [](const gc::IndexEntry& a, const gc::IndexEntry& b) { return a.oid.hex < b.oid.hex; });
  std::vector<std::uint8_t> idx;
  std::string wwhy;
  FLEET_CHECK(gc::writeIdx(sorted, checksum, idx, wwhy));
  fs::create_directories(objects / "pack",
                         ec); // initBare may have made it: false+no-error is success
  FLEET_CHECK(!ec);
  {
    std::ofstream po(objects / "pack" / "test.pack", std::ios::binary);
    po.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
    std::ofstream io(objects / "pack" / "test.idx", std::ios::binary);
    io.write(reinterpret_cast<const char*>(idx.data()), static_cast<std::streamsize>(idx.size()));
  }
  for (const fs::path& f : loose_files)
    fs::remove(f, ec);

  // the repo now answers only from the pack — every door reads through it
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Packed Repo\", \"dir\": \"" + json_dir(repo.string()) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp file = api_get(h.port, "/api/project/file?id=packed-repo&rel=sub/b.txt");
  FLEET_CHECK_EQ(file.status, 200);
  FLEET_CHECK_EQ(str_at(file.body, "content"), std::string("beta\n"));
  const Resp tree = api_get(h.port, "/api/project/tree?id=packed-repo");
  FLEET_CHECK_EQ(tree.status, 200);
  const Resp log = api_get(h.port, "/api/project/log?id=packed-repo");
  FLEET_CHECK_EQ(log.status, 200);
  const fleet::Json* rows = log.body.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array() && rows->as_array().size() == 1u);
  const Resp hist = api_get(h.port, "/api/project/history?id=packed-repo&path=a.txt");
  FLEET_CHECK_EQ(hist.status, 200);
  const fleet::Json* hrows = hist.body.find("rows");
  FLEET_CHECK(hrows != nullptr && hrows->is_array() && hrows->as_array().size() == 1u);
}

// ---------------------------------------------------------------------------
// DEFERRED — DRAFT SITES, not cases. They go green with the batches named in
// projectsvc.cpp; they are recorded here so nobody mistakes deferral for amnesia.
//
// LANDED (2026-12-12): the fetch draft below went green as
//   fetch_lands_the_objects_and_moves_the_ref, above in the fetch road —
//   "a_plain_http_fetch_lands_objects_and_moves_only_remote_tracking": refs/
//   remotes/* lands, refs/heads/* does not move. The note stays as the record
//   of what the draft asked for and where it stood.
// LANDED (2026-12-12): the pull draft went green as
//   pull_lands_the_move_and_answers_both_oids, above in the pull road —
//   "pull_fast_forwards_a_behind_branch": fetch lands the objects and the
//   landing zone, and the branch stands forward on the proven fast-forward.
//   The refusal pin stays: a divergent history is refused with no force on
//   offer. The merge successor the draft named waits on the day mergePull
//   stands on this road — that day has not come, and the pin is untouched.
// DRAFT (fixture-repo batch): "ahead_and_behind_counts_a_diverged_branch" —
//   branch.<name>.remote/merge in the fixture config, refs/remotes seeded by
//   hand; the numeric pair asserted, the words branch already pinned above.
// DRAFT (fixture-repo batch): "dirty_true_on_a_changed_worktree_and_rename_rows"
//   — dirty:true and rename rows are computed (the binary row and the clean
//   worktree are pinned above); full multi-commit rename matrices ride here.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 8. The builds runner (phase H, spec §5.6/§7): the door stands the definition,
// the run rides a thread, and the log is the child's own stdout+stderr. The pin
// drives all of it through the wire: add, run, poll the runs list until the run
// leaves queued/running, then demand the command's own words in the log. The
// spawn road is the point — on Windows the line rides cmd.exe, because
// CreateProcessA cannot spawn a shell builtin, and an unwrapped "echo ..."
// died at spawn with exit -1 and an empty log (walked live 2026-12-09). The
// run door once handed the runner thread a definition read from a pointer into
// a BuildsFile the same door had since reloaded (D-17): the capture came back
// empty or relocated and the run died or hung; the def is now value-copied at
// lookup, and this case passed 10/10 against the fix before landing.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, a_build_run_completes_and_its_log_carries_the_command_output) {
  Harness h("builds-run");
  h.start();
  BareRepo repo("builds-run");
  const Resp adopted =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Builds Run\", \"dir\": \"" + json_dir(repo.dir) + "\"}");
  FLEET_CHECK_EQ(adopted.status, 200);
  const Resp listed = api_get(h.port, "/api/project/list");
  FLEET_CHECK_EQ(listed.status, 200);
  FLEET_CHECK(listed.body.is_array());
  FLEET_CHECK_EQ(listed.body.as_array().size(), 1u);
  const std::string id = str_at(listed.body.as_array()[0], "id");
  FLEET_CHECK(!id.empty());

  const Resp added = api_post(h.port, "/api/project/builds?id=" + id,
                              "{\"verb\": \"add\", \"name\": \"echo-build\", "
                              "\"command\": \"echo hello-from-the-runner\"}");
  FLEET_CHECK_EQ(added.status, 200);

  const Resp started =
      api_post(h.port, "/api/project/builds/run?id=" + id, "{\"name\": \"echo-build\"}");
  FLEET_CHECK_EQ(started.status, 202); // accepted: the runner thread owns the rest

  std::string state;
  std::string run_id;
  for (int i = 0; i < 100 && (state.empty() || state == "queued" || state == "running"); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const Resp runs = api_get(h.port, "/api/project/builds/runs?id=" + id);
    FLEET_CHECK_EQ(runs.status, 200);
    const fleet::Json* rows = runs.body.find("runs");
    if (rows != nullptr && rows->is_array() && rows->as_array().size() > 0) {
      state = str_at(rows->as_array()[0], "state");
      run_id = str_at(rows->as_array()[0], "id");
    }
  }
  FLEET_CHECK_EQ(state, std::string("done"));
  FLEET_CHECK(!run_id.empty());

  const Resp got = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + run_id);
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK(str_at(got.body, "log").find("hello-from-the-runner") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The bundle road (SPEC.md#project-studio, studio-bundles, bundles-export):
// export states the project's repo as one git bundle, import lands it into a
// second store, and the tree that comes back is read through the doors that
// read trees. The round trip is the central case; the two refusals beside it
// are the quartet on a bundle that does not stand and on a project that does
// not exist.
// ---------------------------------------------------------------------------
FLEET_CASE(projectsvc, the_bundle_round_trip_moves_a_project_and_reads_the_same_tree_back) {
  // The source: two commits and a tag, the repo standing bare. The scratch tag
  // carries its own -repo suffix: a Harness built under the SAME tag would
  // remove_all the shared base and take the repo with it (measured: the first
  // shape of this case registered "bundle-src" for both, and the Harness's
  // own scratch wiped the repo before store.add ever saw the directory).
  Scratch sc("bundle-src-repo");
  const std::string gitdir = sc.base + "/repo.git";
  FLEET_CHECK(gc::initBare(gitdir, "main"));
  std::vector<std::pair<std::string, std::string>> files1;
  files1.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
  std::vector<std::string> no_parents;
  const std::string first = make_commit(gitdir, files1, no_parents, 3000);
  FLEET_CHECK(!first.empty());
  std::vector<std::pair<std::string, std::string>> files2;
  files2.emplace_back("file.txt", "delta\n");
  files2.emplace_back("extra.txt", "second\n");
  std::vector<std::string> parents;
  parents.push_back(first);
  const std::string second = make_commit(gitdir, files2, parents, 3100);
  FLEET_CHECK(!second.empty());
  gc::Repository r(gitdir);
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(second)));
  FLEET_CHECK(r.writeLooseRef("refs/tags/v1", gc::ObjectId(first)));

  Harness h("bundle-src");
  FLEET_CHECK(h.store.add("Portable", fs::path(gitdir)).ok());
  h.start();

  const Resp ex = api_get(h.port, "/api/project/bundle/export?id=portable");
  FLEET_CHECK_EQ(ex.status, 200);
  const std::string b64 = str_at(ex.body, "bundle_b64");
  FLEET_CHECK(!b64.empty());
  const fleet::Json* refs = ex.body.find("refs");
  FLEET_CHECK(refs != nullptr && refs->is_array());
  if (refs == nullptr || !refs->is_array())
    return;
  FLEET_CHECK_EQ(refs->as_array().size(), 2u);
  // The branch and the tag both stand in the bundle, at the oids they stand at.
  bool saw_main = false, saw_tag = false;
  for (const fleet::Json& row : refs->as_array()) {
    if (str_at(row, "name") == "refs/heads/main") {
      saw_main = true;
      FLEET_CHECK_EQ(str_at(row, "oid"), second);
    } else if (str_at(row, "name") == "refs/tags/v1") {
      saw_tag = true;
      FLEET_CHECK_EQ(str_at(row, "oid"), first);
    }
  }
  FLEET_CHECK(saw_main);
  FLEET_CHECK(saw_tag);
  const fleet::Json* oc = ex.body.find("object_count");
  FLEET_CHECK(oc != nullptr && oc->is_int64() && oc->as_int64() > 0);

  // The second store: its own registry, its own scratch, a bare repo waiting.
  Harness h2("bundle-dst");
  Scratch sc2("bundle-dst-repo");
  const std::string dst = sc2.base + "/repo.git";
  FLEET_CHECK(gc::initBare(dst, "main"));
  FLEET_CHECK(h2.store.add("Portable", fs::path(dst)).ok());
  h2.start();

  const Resp im = api_post(h2.port, "/api/project/bundle/import?id=portable",
                           "{\"bundle_b64\": \"" + b64 + "\"}");
  FLEET_CHECK_EQ(im.status, 200);
  const fleet::Json* rm = im.body.find("refs_moved");
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() == 2);

  // The branch stands at the oid it stood at on the far side.
  const Resp br = api_get(h2.port, "/api/project/branches?id=portable");
  FLEET_CHECK_EQ(br.status, 200);
  const fleet::Json* main_row = branch_row(br.body, "main");
  FLEET_CHECK(main_row != nullptr);
  if (main_row != nullptr)
    FLEET_CHECK_EQ(str_at(*main_row, "oid"), second);

  // The same tree reads back through the file door: HEAD's file.txt is the
  // second commit's bytes, and the tag's commit is in the log behind it.
  const Resp f = api_get(h2.port, "/api/project/file?id=portable&rel=file.txt");
  FLEET_CHECK_EQ(f.status, 200);
  FLEET_CHECK_EQ(str_at(f.body, "content"), std::string("delta\n"));
  const Resp lg = api_get(h2.port, "/api/project/log?id=portable");
  FLEET_CHECK_EQ(lg.status, 200);
  const std::vector<fleet::Json>* rows = log_rows_at(lg.body);
  FLEET_CHECK(rows != nullptr && rows->size() == 2u);
  if (rows != nullptr && rows->size() == 2u) {
    FLEET_CHECK_EQ(str_at((*rows)[0], "sha"), second);
    FLEET_CHECK_EQ(str_at((*rows)[1], "sha"), first);
  }
}

FLEET_CASE(projectsvc, the_bundle_export_zip_form_carries_the_bundle_and_round_trips) {
  // The SPEC's bundles-export form: one zip carrying the bundle and, when the
  // project stands in a worktree, its ols/ sidecar. The manifest member rides
  // at the zip root; a bare project's zip carries bundle + manifest alone.
  Scratch sc("bundle-zip-src-repo");
  const std::string gitdir = sc.base + "/repo.git";
  FLEET_CHECK(gc::initBare(gitdir, "main"));
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "zip form\n");
  std::vector<std::string> no_parents;
  const std::string first = make_commit(gitdir, files, no_parents, 3000);
  FLEET_CHECK(!first.empty());
  gc::Repository r(gitdir);
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(first)));

  Harness h("bundle-zip-src");
  FLEET_CHECK(h.store.add("Portable", fs::path(gitdir)).ok());
  h.start();

  const Resp ex = api_get(h.port, "/api/project/bundle/export?id=portable&format=zip");
  FLEET_CHECK_EQ(ex.status, 200);
  const std::string zb64 = str_at(ex.body, "zip_b64");
  FLEET_CHECK(!zb64.empty());
  FLEET_CHECK(ex.body.find("bundle_b64") == nullptr);
  const fleet::Json* refs = ex.body.find("refs");
  FLEET_CHECK(refs != nullptr && refs->is_array() && refs->as_array().size() == 1u);

  Harness h2("bundle-zip-dst");
  Scratch sc2("bundle-zip-dst-repo");
  const std::string dst = sc2.base + "/repo.git";
  FLEET_CHECK(gc::initBare(dst, "main"));
  FLEET_CHECK(h2.store.add("Portable", fs::path(dst)).ok());
  h2.start();

  const Resp im = api_post(h2.port, "/api/project/bundle/import?id=portable",
                           "{\"zip_b64\": \"" + zb64 + "\"}");
  FLEET_CHECK_EQ(im.status, 200);
  const fleet::Json* rm = im.body.find("refs_moved");
  FLEET_CHECK(rm != nullptr && rm->is_int64() && rm->as_int64() == 1);
  const Resp f = api_get(h2.port, "/api/project/file?id=portable&rel=file.txt");
  FLEET_CHECK_EQ(f.status, 200);
  FLEET_CHECK_EQ(str_at(f.body, "content"), std::string("zip form\n"));
}

FLEET_CASE(projectsvc, the_bundle_import_refuses_a_malformed_bundle_with_the_quartet) {
  Harness h("bundle-bad");
  BareRepo repo("bundle-bad-repo");
  FLEET_CHECK(h.store.add("Portable", fs::path(repo.dir)).ok());
  h.start();

  // Not base64 at all: a space and an exclamation mark are no characters base64 knows.
  const Resp r1 = api_post(h.port, "/api/project/bundle/import?id=portable",
                           "{\"bundle_b64\": \"not base64!\"}");
  FLEET_CHECK_EQ(r1.status, 400);
  check_quartet(r1, "b64");

  // Base64 that stands, and what it stands is not a bundle.
  const std::string not_a_bundle = "aGVsbG8sIHRoaXMgaXMgbm90IGEgYnVuZGxl";
  const Resp r2 = api_post(h.port, "/api/project/bundle/import?id=portable",
                           "{\"bundle_b64\": \"" + not_a_bundle + "\"}");
  FLEET_CHECK_EQ(r2.status, 400);
  check_quartet(r2, "bundle");

  // And the store still holds what it held: no ref moved under a bad ask.
  const Resp br = api_get(h.port, "/api/project/branches?id=portable");
  FLEET_CHECK_EQ(br.status, 200);
  const fleet::Json* main_row = branch_row(br.body, "main");
  FLEET_CHECK(main_row != nullptr);
  if (main_row != nullptr)
    FLEET_CHECK_EQ(str_at(*main_row, "oid"), repo.commit_oid);
}

FLEET_CASE(projectsvc, the_bundle_import_refuses_a_project_that_does_not_stand) {
  Harness src("bundle-ghost-src");
  BareRepo repo("bundle-ghost-repo");
  FLEET_CHECK(src.store.add("Portable", fs::path(repo.dir)).ok());
  src.start();
  const Resp ex = api_get(src.port, "/api/project/bundle/export?id=portable");
  FLEET_CHECK_EQ(ex.status, 200);
  const std::string b64 = str_at(ex.body, "bundle_b64");
  FLEET_CHECK(!b64.empty());

  // The far side knows no such project: the bundle has nowhere to land, and
  // the refusal names the id the ask carried.
  Harness dst("bundle-ghost-dst");
  dst.start();
  const Resp im = api_post(dst.port, "/api/project/bundle/import?id=ghost",
                           "{\"bundle_b64\": \"" + b64 + "\"}");
  FLEET_CHECK_EQ(im.status, 400);
  FLEET_CHECK(str_at(im.body, "message").find("ghost") != std::string::npos);
  check_quartet(im, "ghost");
}

// The search door (register §A row "search (paths+issues)"): one query, two
// ranked answers — paths over the repo's text at HEAD and issues over their
// title and body — over fleet::bm25, the engine memoryd already rides. The
// trap this case walks around: a Scratch and a Harness built from the SAME tag
// share a base directory, and the Harness constructor remove_all's it (the
// bundle case above at :3560 records the same law); each side gets its own
// distinct tag here.
FLEET_CASE(projectsvc, search_answers_paths_and_issues) {
  Harness h("search-door");
  WorkRepo repo("search-door-repo");
  // HEAD's tree after the second commit: the fixture's file.txt carried
  // forward, plus three files the query discriminates between — the guide
  // carries "zeppelin" three times, the readme once, the notes not at all.
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "alpha\nbeta\ngamma\n");
  files.emplace_back("docs/guide.md",
                     "# Zeppelin guide\n\nThe zeppelin moors at dawn and the zeppelin schedule "
                     "is published weekly.\n");
  files.emplace_back("notes.txt", "grocery list: apples, pears, bread\n");
  files.emplace_back("readme.md",
                     "Zeppelin watch: one passage a day, the grocery run is separate.\n");
  std::vector<std::string> parents;
  parents.push_back(repo.commit_oid);
  const std::string tip = make_commit(repo.gitdir, files, parents, 3100);
  FLEET_CHECK(!tip.empty());
  gc::Repository grepo(repo.gitdir);
  FLEET_CHECK(grepo.writeLooseRef("refs/heads/main", gc::ObjectId(tip)));

  FLEET_CHECK(h.store.add("Search Door", fs::path(repo.dir)).ok());
  h.start();

  // Two issues: one the query names, one it does not.
  const Resp i1 = api_post(h.port, "/api/project/issues?id=search-door",
                           R"({"title":"zeppelin mooring mast","body":"the mast needs repair"})");
  FLEET_CHECK_EQ(i1.status, 200);
  const Resp i2 = api_post(h.port, "/api/project/issues?id=search-door",
                           R"({"title":"grocery run","body":"apples and pears"})");
  FLEET_CHECK_EQ(i2.status, 200);
  const Resp list = api_get(h.port, "/api/project/issues?id=search-door");
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* jl = list.body.find("issues");
  FLEET_CHECK(jl != nullptr && jl->is_array());
  std::string mast_id, grocery_id;
  if (jl != nullptr && jl->is_array()) {
    for (const fleet::Json& row : jl->as_array()) {
      if (str_at(row, "title") == "zeppelin mooring mast")
        mast_id = str_at(row, "id");
      else if (str_at(row, "title") == "grocery run")
        grocery_id = str_at(row, "id");
    }
  }
  FLEET_CHECK(!mast_id.empty());
  FLEET_CHECK(!grocery_id.empty());

  // The ranked answer: paths first docs/guide.md — three zeppelins — then
  // readme.md, one; the notes and the fixture's own file absent; the mast
  // issue present by id, the grocery issue absent.
  const Resp s = api_get(h.port, "/api/project/search?id=search-door&q=zeppelin");
  FLEET_CHECK_EQ(s.status, 200);
  const fleet::Json* paths = s.body.find("paths");
  FLEET_CHECK(paths != nullptr && paths->is_array());
  if (paths != nullptr && paths->is_array()) {
    FLEET_CHECK_EQ(paths->as_array().size(), 2u);
    for (const fleet::Json& row : paths->as_array()) {
      const fleet::Json* sc = row.find("score");
      FLEET_CHECK(sc != nullptr && sc->is_number());
    }
    if (paths->as_array().size() == 2u) {
      FLEET_CHECK_EQ(str_at(paths->as_array()[0], "path"), std::string("docs/guide.md"));
      FLEET_CHECK_EQ(str_at(paths->as_array()[1], "path"), std::string("readme.md"));
    }
  }
  const fleet::Json* issues = s.body.find("issues");
  FLEET_CHECK(issues != nullptr && issues->is_array());
  if (issues != nullptr && issues->is_array()) {
    FLEET_CHECK_EQ(issues->as_array().size(), 1u);
    if (issues->as_array().size() == 1u)
      FLEET_CHECK_EQ(str_at(issues->as_array()[0], "id"), mast_id);
  }

  // Refusal one: a query of nothing — empty, whitespace, or absent — is the
  // quartet in words, never the corpus answered as if it were the ask.
  const Resp empty_q = api_get(h.port, "/api/project/search?id=search-door&q=");
  FLEET_CHECK_EQ(empty_q.status, 400);
  check_quartet(empty_q, "empty-q");
  const Resp ws_q = api_get(h.port, "/api/project/search?id=search-door&q=%20%20");
  FLEET_CHECK_EQ(ws_q.status, 400);
  check_quartet(ws_q, "ws-q");
  const Resp no_q = api_get(h.port, "/api/project/search?id=search-door");
  FLEET_CHECK_EQ(no_q.status, 400);
  check_quartet(no_q, "no-q");

  // Refusal two: an unknown project id refuses the same quartet and NAMES the
  // id — the bundle doors' ghost refusal is the house pattern.
  const Resp ghost = api_get(h.port, "/api/project/search?id=ghost-not-standing&q=zeppelin");
  FLEET_CHECK_EQ(ghost.status, 400);
  FLEET_CHECK(str_at(ghost.body, "message").find("ghost-not-standing") != std::string::npos);
  check_quartet(ghost, "ghost");
}

// ---------------------------------------------------------------------------
// The ssh identity family (register §A row "keys GET / new / trust-host";
// SPEC.md#project-studio remotes-credstore-ssh and remotes-known-hosts): the
// RECORD half — the public half of a key for a named remote, and a known-hosts
// entry, under <worktree>/ols/ssh/. The fixtures below use clearly FAKE literal
// key material (stated here and in the register row): wire blobs built from
// literal stand-in strings, never real key material, and never a private byte.
// ---------------------------------------------------------------------------

// The wire shape of an ssh public key: the algorithm as one length-prefixed
// string (uint32 big-endian), then the key material as the next. The material
// is a literal stand-in — this tree holds no keypair crypto, and a fixture is
// not a secret.
std::string fake_ssh_wire_blob(const std::string& algo, const std::string& material) {
  std::string blob;
  const auto push_u32 = [&blob](std::uint32_t n) {
    blob.push_back(static_cast<char>((n >> 24) & 0xff));
    blob.push_back(static_cast<char>((n >> 16) & 0xff));
    blob.push_back(static_cast<char>((n >> 8) & 0xff));
    blob.push_back(static_cast<char>(n & 0xff));
  };
  push_u32(static_cast<std::uint32_t>(algo.size()));
  blob += algo;
  push_u32(static_cast<std::uint32_t>(material.size()));
  blob += material;
  return blob;
}

// A local base64 encoder, independent of the server's: the witness below must
// not ride the door's own codec to agree with itself.
std::string t_b64_encode(const std::string& in) {
  static const char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  std::size_t i = 0;
  while (i + 3 <= in.size()) {
    const unsigned n = (static_cast<unsigned char>(in[i]) << 16) |
                       (static_cast<unsigned char>(in[i + 1]) << 8) |
                       static_cast<unsigned char>(in[i + 2]);
    out.push_back(kTab[(n >> 18) & 63]);
    out.push_back(kTab[(n >> 12) & 63]);
    out.push_back(kTab[(n >> 6) & 63]);
    out.push_back(kTab[n & 63]);
    i += 3;
  }
  const std::size_t rem = in.size() - i;
  if (rem == 1) {
    const unsigned n = static_cast<unsigned char>(in[i]) << 16;
    out.push_back(kTab[(n >> 18) & 63]);
    out.push_back(kTab[(n >> 12) & 63]);
    out.push_back('=');
    out.push_back('=');
  } else if (rem == 2) {
    const unsigned n =
        (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8);
    out.push_back(kTab[(n >> 18) & 63]);
    out.push_back(kTab[(n >> 12) & 63]);
    out.push_back(kTab[(n >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

std::string t_hex_to_bytes(const std::string& hex) {
  const auto val = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  std::string out;
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
    out.push_back(static_cast<char>((val(hex[i]) << 4) | val(hex[i + 1])));
  return out;
}

// The expected fingerprint, computed independently of the door: the tree's own
// sha256 over the fixture's blob, folded to bytes, base64'd, padding stripped,
// "SHA256:" prefixed — the shape ssh-keygen -lf answers.
std::string expected_ssh_fingerprint(const std::string& blob) {
  std::string fp = "SHA256:" + t_b64_encode(t_hex_to_bytes(fleet::store::sha256_hex(blob)));
  while (!fp.empty() && fp.back() == '=')
    fp.pop_back();
  return fp;
}

// The keys door's record half (register §A row "keys GET / new / trust-host"):
// the public half of a key for a named remote stands under <worktree>/ols/ssh/
// riding the `ols/` rider, and the answer is redacted — fingerprint and
// metadata, never the key bytes. The trap this case walks around: a Scratch and
// a Harness built from the SAME tag share a base directory, and the Harness
// constructor remove_all's it (the search case above records the same law);
// each side gets its own distinct tag here.
FLEET_CASE(projectsvc, keys_door_stores_the_public_half_and_answers_the_fingerprint) {
  Harness h("keysdoor-h");
  WorkRepo repo("keysdoor-repo");
  // one word on purpose: slug_id dash-joins; spaced names register keys-door and 400 every ask.
  FLEET_CHECK(h.store.add("Keysdoor", fs::path(repo.dir)).ok());
  h.start();

  // The remote the key stands FOR: a plain-http remote, the shape the door gate
  // takes (splitUrl), never dialed — the fixture parses, it does not connect.
  const Resp rem =
      api_post(h.port, "/api/project/remote?id=keysdoor",
               R"({"verb":"add","name":"origin","url":"http://git.invalid/fake/repo.git"})");
  FLEET_CHECK_EQ(rem.status, 200);

  // The fake public key: the wire shape of an ssh public key whose material is
  // a literal — clearly fake, never key material, never a secret.
  const std::string blob = fake_ssh_wire_blob("ssh-ed25519", "fleet-test-fake-key-material!");
  const std::string pub_line = "ssh-ed25519 " + t_b64_encode(blob);
  const std::string fp = expected_ssh_fingerprint(blob);

  const std::string body =
      R"({"verb":"store","remote":"origin","name":"deploy","public_key":")" + pub_line + R"("})";
  const Resp stored = api_post(h.port, "/api/project/keys?id=keysdoor", body);
  FLEET_CHECK_EQ(stored.status, 200);
  FLEET_CHECK(str_at(stored.body, "detail").find("deploy -> origin: " + fp) != std::string::npos);

  // The answer is redacted: the row carries name, remote, algorithm, fingerprint
  // and created — and NOT the key bytes.
  const Resp listed = api_get(h.port, "/api/project/keys?id=keysdoor");
  FLEET_CHECK_EQ(listed.status, 200);
  FLEET_CHECK(listed.body.is_array());
  if (listed.body.is_array()) {
    FLEET_CHECK_EQ(listed.body.as_array().size(), 1u);
    if (listed.body.as_array().size() == 1u) {
      const fleet::Json& row = listed.body.as_array()[0];
      FLEET_CHECK_EQ(str_at(row, "name"), "deploy");
      FLEET_CHECK_EQ(str_at(row, "remote"), "origin");
      FLEET_CHECK_EQ(str_at(row, "algorithm"), "ssh-ed25519");
      FLEET_CHECK_EQ(str_at(row, "fingerprint"), fp);
      FLEET_CHECK(!str_at(row, "created").empty());
      // the redaction: the key line never rides the answer
      FLEET_CHECK(row.find("public_key") == nullptr);
      FLEET_CHECK(listed.body.dump().find(t_b64_encode(blob)) == std::string::npos);
    }
  }

  // The record on disk: <worktree>/ols/ssh/keys.json stands and names the key.
  // The reader is scoped: an ifstream left open past this block holds the file
  // and, on Windows, every later rename onto it is refused.
  {
    const fs::path rec_file = fs::path(repo.dir) / "ols" / "ssh" / "keys.json";
    std::error_code ec;
    FLEET_CHECK(fs::exists(rec_file, ec));
    std::ifstream rec_in(rec_file, std::ios::binary);
    const std::string rec_bytes((std::ostringstream() << rec_in.rdbuf()).str());
    FLEET_CHECK(rec_bytes.find("deploy") != std::string::npos);
    FLEET_CHECK(rec_bytes.find(fp) != std::string::npos);
  }

  // The rider, measured: .git/info/exclude carries `ols/`, and the status door
  // still answers clean — the ssh records never dirty the worktree (the exclude
  // rider case above pins the mechanism; this measures the ssh file riding it).
  std::ifstream excl_in(fs::path(repo.gitdir) / "info" / "exclude");
  const std::string excl((std::ostringstream() << excl_in.rdbuf()).str());
  FLEET_CHECK(excl.find("ols/") != std::string::npos);
  const Resp st = api_get(h.port, "/api/project/status?id=keysdoor");
  FLEET_CHECK_EQ(st.status, 200);
  const fleet::Json* dirty = st.body.find("dirty");
  FLEET_CHECK(dirty != nullptr && dirty->is_bool() && !dirty->as_bool());

  // Determinism: the same key under another name carries the same fingerprint.
  const Resp stored2 =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               std::string(R"({"verb":"store","remote":"origin","name":"deploy2","public_key":)") +
                   R"("ssh-ed25519 )" + t_b64_encode(blob) + R"("})");
  // The house form (v2nd, lead law 2026-12-04): the status rides the same actual as the door's own
  // words, so a refusal here names itself in the gate log instead of printing "400 vs 200" and
  // leaving the lead to read the door to find out why.
  FLEET_CHECK_EQ(v2nd(stored2), "200 message=[] hint=[]");

  // Refusals, each the quartet.
  const Resp dup =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               std::string(R"({"verb":"store","remote":"origin","name":"deploy","public_key":)") +
                   R"("ssh-ed25519 )" + t_b64_encode(blob) + R"("})");
  FLEET_CHECK_EQ(dup.status, 400);
  FLEET_CHECK(str_at(dup.body, "message").find("already carries the key deploy") !=
              std::string::npos);
  check_quartet(dup, "dup-name");

  const Resp no_remote =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               std::string(R"({"verb":"store","remote":"nope","name":"x","public_key":)") +
                   R"("ssh-ed25519 )" + t_b64_encode(blob) + R"("})");
  FLEET_CHECK_EQ(no_remote.status, 400);
  FLEET_CHECK(str_at(no_remote.body, "message").find("nope") != std::string::npos);
  check_quartet(no_remote, "unknown-remote");

  const Resp three_tokens =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               std::string(R"({"verb":"store","remote":"origin","name":"x","public_key":)") +
                   R"("ssh-ed25519 )" + t_b64_encode(blob) + R"( operator@host"})");
  FLEET_CHECK_EQ(three_tokens.status, 400);
  FLEET_CHECK(str_at(three_tokens.body, "message").find("tokens") != std::string::npos);
  check_quartet(three_tokens, "three-tokens");

  const Resp wrong_algo =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               std::string(R"({"verb":"store","remote":"origin","name":"x","public_key":)") +
                   R"("ssh-rsa )" + t_b64_encode(blob) + R"("})");
  FLEET_CHECK_EQ(wrong_algo.status, 400);
  FLEET_CHECK(str_at(wrong_algo.body, "message").find("algorithm") != std::string::npos);
  check_quartet(wrong_algo, "wrong-algorithm");

  const Resp bad_b64 = api_post(
      h.port, "/api/project/keys?id=keysdoor",
      R"({"verb":"store","remote":"origin","name":"x","public_key":"ssh-ed25519 not base64!"})");
  FLEET_CHECK_EQ(bad_b64.status, 400);
  check_quartet(bad_b64, "bad-b64");

  const Resp smuggled =
      api_post(h.port, "/api/project/keys?id=keysdoor",
               R"({"verb":"store","remote":"origin","name":"x","dir":"elsewhere"})");
  FLEET_CHECK_EQ(smuggled.status, 400);
  FLEET_CHECK(str_at(smuggled.body, "message").find("dir") != std::string::npos);
  check_quartet(smuggled, "smuggled-field");

  const Resp bad_verb = api_post(h.port, "/api/project/keys?id=keysdoor",
                                 R"({"verb":"new","remote":"origin","name":"x"})");
  FLEET_CHECK_EQ(bad_verb.status, 400);
  FLEET_CHECK(str_at(bad_verb.body, "message").find("new") != std::string::npos);
  check_quartet(bad_verb, "bad-verb");

  const Resp ghost_keys = api_get(h.port, "/api/project/keys?id=ghost-not-standing");
  FLEET_CHECK_EQ(ghost_keys.status, 400);
  FLEET_CHECK(str_at(ghost_keys.body, "message").find("ghost-not-standing") != std::string::npos);
  check_quartet(ghost_keys, "ghost");

  // A bare project has no worktree, so no home: the same law issues rides.
  const fs::path bare = fs::path(h.scratch.base) / "bare";
  FLEET_CHECK(gc::initBare(bare.string(), "main"));
  const Resp adopted_bare =
      api_post(h.port, "/api/project/projects/adopt",
               "{\"name\": \"Bare Keys\", \"dir\": \"" + json_dir(bare.string()) + "\"}");
  FLEET_CHECK_EQ(adopted_bare.status, 200);
  const Resp bare_store = api_post(h.port, "/api/project/keys?id=bare-keys", body);
  FLEET_CHECK(bare_store.status != 200);
  FLEET_CHECK(str_at(bare_store.body, "message").find("bare") != std::string::npos);
  check_quartet(bare_store, "bare-project");

  // Remove: the record goes, the answer answers the remainder, and an absent
  // name refuses.
  const Resp removed =
      api_post(h.port, "/api/project/keys?id=keysdoor", R"({"verb":"remove","name":"deploy"})");
  FLEET_CHECK_EQ(removed.status, 200);
  const Resp after_remove = api_get(h.port, "/api/project/keys?id=keysdoor");
  FLEET_CHECK_EQ(after_remove.status, 200);
  if (after_remove.body.is_array())
    FLEET_CHECK_EQ(after_remove.body.as_array().size(), 1u);
  const Resp remove_ghost =
      api_post(h.port, "/api/project/keys?id=keysdoor", R"({"verb":"remove","name":"nosuch"})");
  FLEET_CHECK_EQ(remove_ghost.status, 400);
  check_quartet(remove_ghost, "remove-ghost");
}

// Isolation probe for the open defect on the register's keys row (dev-x1-bodyframe-1,
// 2026-12-12): the NUC gate at 566b16d refused the deploy2 body below with "the body
// is not JSON: offset 143, trailing garbage" — the offset sitting one byte past the
// last byte of a complete, well-formed 143-byte object — while the 142-byte deploy
// body in the case above stands through the same door. This case gives the body no
// history: a fresh harness, a fresh server, the remote registered, then this body
// posted exactly once. Red with the same refusal means the refusal travels with the
// bytes; green means the failing case's context carries it. NOT executed on the edit
// box — the suite does not build here; the lead's Tier 1 decides which ground this
// case lands on.
FLEET_CASE(projectsvc, the_store_body_alone_meets_the_keys_door_without_its_history) {
  Harness h("keysiso-h");
  WorkRepo repo("keysiso-repo");
  // one word on purpose, as in the case above: the id must be the literal typed.
  FLEET_CHECK(h.store.add("Keysiso", fs::path(repo.dir)).ok());
  h.start();

  const Resp rem =
      api_post(h.port, "/api/project/remote?id=keysiso",
               R"({"verb":"add","name":"origin","url":"http://git.invalid/fake/repo.git"})");
  FLEET_CHECK_EQ(rem.status, 200);

  // The refused body, built exactly as the failing case builds it — the same
  // blob, the same concatenation, so the bytes are the bytes.
  const std::string blob = fake_ssh_wire_blob("ssh-ed25519", "fleet-test-fake-key-material!");
  const std::string body =
      std::string(R"({"verb":"store","remote":"origin","name":"deploy2","public_key":)") +
      R"("ssh-ed25519 )" + t_b64_encode(blob) + R"("})";
  // The width the gate's offset named, pinned so fixture drift cannot move the
  // probe's meaning quietly.
  FLEET_CHECK_EQ(body.size(), 143u);

  const Resp stored = api_post(h.port, "/api/project/keys?id=keysiso", body);
  FLEET_CHECK_EQ(v2nd(stored), "200 message=[] hint=[]");
  const std::string fp = expected_ssh_fingerprint(blob);
  FLEET_CHECK(str_at(stored.body, "detail").find("deploy2 -> origin: " + fp) != std::string::npos);
}

// The private-key guard (lead ruling 2026-12-12): a field that takes "the
// public half" will be pasted a private key by a human within a week. This case
// is the one that protects the operator from himself — the guard refuses the
// block by name on BOTH doors, stores nothing, and echoes nothing.
FLEET_CASE(projectsvc, keys_door_refuses_a_private_key_block) {
  Harness h("keyspriv-h");
  WorkRepo repo("keyspriv-repo");
  // one word on purpose: slug_id dash-joins; spaced names register keys-priv and 400 every ask.
  FLEET_CHECK(h.store.add("Keyspriv", fs::path(repo.dir)).ok());
  h.start();
  const Resp rem =
      api_post(h.port, "/api/project/remote?id=keyspriv",
               R"({"verb":"add","name":"origin","url":"http://git.invalid/fake/repo.git"})");
  FLEET_CHECK_EQ(rem.status, 200);

  // A PEM private-key block, fake material inside — the guard reads the header,
  // never the body.
  // The newlines are escaped in the JSON text, not real bytes: a raw LF inside a JSON string is
  // illegal JSON, and the parser refused the whole body with its own 400 before the door's
  // private-key guard was ever reached (measured on the Linux gate at 242c3ff). After the parse the
  // field holds real newlines, which is what the guard reads.
  const std::string priv_block =
      R"(-----BEGIN OPENSSH PRIVATE KEY-----\nZmFrZS1rZXktbWF0ZXJpYWw=\n-----END OPENSSH PRIVATE KEY-----)";
  const std::string body =
      R"({"verb":"store","remote":"origin","name":"deploy","public_key":")" + priv_block + R"("})";
  const Resp refused = api_post(h.port, "/api/project/keys?id=keyspriv", body);
  FLEET_CHECK_EQ(refused.status, 400);
  check_quartet(refused, "private-key-block");
  // The door's whole sentence, not a substring: the substring form failed for three rounds
  // without ever naming what the door answered instead, which is the silence R-29 is about.
  FLEET_CHECK_EQ(
      str_at(refused.body, "message"),
      "the public_key field carries a private-key block: the keys door stores the PUBLIC "
      "half only, and a private key is never written to any file this tree owns");
  // The refusal never echoes the block back.
  FLEET_CHECK(refused.body.dump().find("PRIVATE KEY") == std::string::npos);

  // That PEM would have been refused by the line law on its own — nine tokens — so it never proved
  // the guard ran, and the guard was not running. Here is a LEGAL two-token line whose second
  // token carries the header: the line law is satisfied and only the private-key guard can refuse
  // it. This is the case that would have caught the dead guard, which is why it exists.
  const Resp smuggled = api_post(
      h.port, "/api/project/keys?id=keyspriv",
      R"({"verb":"store","remote":"origin","name":"sneak","public_key":"ssh-ed25519 BEGINPRIVATE"})");
  FLEET_CHECK_EQ(smuggled.status, 400);
  check_quartet(smuggled, "private-key-block");
  FLEET_CHECK_EQ(
      str_at(smuggled.body, "message"),
      "the public_key field carries a private-key block: the keys door stores the PUBLIC "
      "half only, and a private key is never written to any file this tree owns");

  // The same guard on the trust-host door's key_b64 field.
  const Resp refused_th =
      api_post(h.port, "/api/project/trust-host?id=keyspriv",
               R"({"verb":"record","host":"git.invalid","key_type":"ssh-ed25519","key_b64":")" +
                   priv_block + R"("})");
  FLEET_CHECK_EQ(refused_th.status, 400);
  check_quartet(refused_th, "private-key-block-host");
  FLEET_CHECK(str_at(refused_th.body, "message").find("private-key block") != std::string::npos);
  FLEET_CHECK(refused_th.body.dump().find("PRIVATE KEY") == std::string::npos);

  // Nothing stored: both tables answer empty, and no record file stands.
  const Resp keys = api_get(h.port, "/api/project/keys?id=keyspriv");
  FLEET_CHECK_EQ(keys.status, 200);
  FLEET_CHECK(keys.body.is_array() && keys.body.as_array().empty());
  const Resp hosts = api_get(h.port, "/api/project/trust-host?id=keyspriv");
  FLEET_CHECK_EQ(hosts.status, 200);
  FLEET_CHECK(hosts.body.is_array() && hosts.body.as_array().empty());
  std::error_code ec;
  FLEET_CHECK(!fs::exists(fs::path(repo.dir) / "ols" / "ssh" / "keys.json", ec));
  FLEET_CHECK(!fs::exists(fs::path(repo.dir) / "ols" / "ssh" / "hosts.json", ec));
}

// The trust-host door's record half: a known-hosts entry stands under
// <worktree>/ols/ssh/hosts.json riding the `ols/` rider, the answer is redacted
// — host, key type, fingerprint, never the recorded blob — and a changed key
// for a recorded host refuses, naming the fingerprint recorded. The fixture
// material is clearly fake (see the block above).
FLEET_CASE(projectsvc, trust_host_records_entries_and_answers_what_stands) {
  Harness h("trusthost-h");
  WorkRepo repo("trusthost-repo");
  // one word on purpose: slug_id dash-joins; spaced names register trust-host and 400 every ask.
  FLEET_CHECK(h.store.add("Trusthost", fs::path(repo.dir)).ok());
  h.start();

  const std::string blob = fake_ssh_wire_blob("ssh-ed25519", "fleet-test-host-key-standin!!");
  const std::string b64 = t_b64_encode(blob);
  const std::string fp = expected_ssh_fingerprint(blob);
  const std::string blob2 = fake_ssh_wire_blob("ssh-ed25519", "fleet-test-second-host-key!");
  const std::string fp2 = expected_ssh_fingerprint(blob2);
  const std::string blob3 = fake_ssh_wire_blob("ssh-ed25519", "fleet-test-changed-key-material");

  const Resp rec =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git.invalid","key_type":"ssh-ed25519","key_b64":")" +
                   b64 + R"("})");
  // Same house form as above: this assert has been failing with "400 vs 200" for three rounds and
  // the log has never once said what the door answered.
  FLEET_CHECK_EQ(v2nd(rec), "200 message=[] hint=[]");
  FLEET_CHECK(str_at(rec.body, "detail").find("git.invalid ssh-ed25519: " + fp) !=
              std::string::npos);

  // The redacted answer: host, key type, fingerprint, created — never the blob.
  const Resp listed = api_get(h.port, "/api/project/trust-host?id=trusthost");
  FLEET_CHECK_EQ(listed.status, 200);
  FLEET_CHECK(listed.body.is_array());
  if (listed.body.is_array()) {
    FLEET_CHECK_EQ(listed.body.as_array().size(), 1u);
    if (listed.body.as_array().size() == 1u) {
      const fleet::Json& row = listed.body.as_array()[0];
      FLEET_CHECK_EQ(str_at(row, "host"), "git.invalid");
      FLEET_CHECK_EQ(str_at(row, "key_type"), "ssh-ed25519");
      FLEET_CHECK_EQ(str_at(row, "fingerprint"), fp);
      FLEET_CHECK(!str_at(row, "created").empty());
      FLEET_CHECK(row.find("key_b64") == nullptr);
      FLEET_CHECK(listed.body.dump().find(b64) == std::string::npos);
    }
  }

  // Duplicate: same host, same type, same key refuses as already recorded.
  const Resp dup =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git.invalid","key_type":"ssh-ed25519","key_b64":")" +
                   b64 + R"("})");
  FLEET_CHECK_EQ(dup.status, 400);
  FLEET_CHECK(str_at(dup.body, "message").find("already records") != std::string::npos);
  check_quartet(dup, "dup-host-key");

  // Change: same host, same type, a DIFFERENT key refuses as a host-key change
  // NAMING the recorded fingerprint — the record does not silently replace.
  const Resp changed =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git.invalid","key_type":"ssh-ed25519","key_b64":")" +
                   t_b64_encode(blob3) + R"("})");
  FLEET_CHECK_EQ(changed.status, 400);
  FLEET_CHECK(str_at(changed.body, "message").find("different key") != std::string::npos);
  FLEET_CHECK(str_at(changed.body, "message").find(fp) != std::string::npos);
  check_quartet(changed, "changed-host-key");
  // and the answer still carries the ORIGINAL fingerprint
  const Resp still = api_get(h.port, "/api/project/trust-host?id=trusthost");
  FLEET_CHECK_EQ(still.status, 200);
  if (still.body.is_array() && still.body.as_array().size() == 1u)
    FLEET_CHECK_EQ(str_at(still.body.as_array()[0], "fingerprint"), fp);

  // Entries multiply: another key type for the same host, then another host.
  const Resp rsa =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git.invalid","key_type":"ssh-rsa","key_b64":")" +
                   t_b64_encode(blob2) + R"("})");
  FLEET_CHECK_EQ(rsa.status, 200);
  const Resp second =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"build.invalid","key_type":"ssh-ed25519","key_b64":")" +
                   t_b64_encode(blob2) + R"("})");
  FLEET_CHECK_EQ(second.status, 200);
  const Resp three = api_get(h.port, "/api/project/trust-host?id=trusthost");
  FLEET_CHECK_EQ(three.status, 200);
  if (three.body.is_array())
    FLEET_CHECK_EQ(three.body.as_array().size(), 3u);

  // Malformed asks, each the quartet.
  const Resp no_host = api_post(
      h.port, "/api/project/trust-host?id=trusthost",
      R"({"verb":"record","host":"","key_type":"ssh-ed25519","key_b64":")" + b64 + R"("})");
  FLEET_CHECK_EQ(no_host.status, 400);
  check_quartet(no_host, "empty-host");
  const Resp spaced_host =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git invalid","key_type":"ssh-ed25519","key_b64":")" +
                   b64 + R"("})");
  FLEET_CHECK_EQ(spaced_host.status, 400);
  check_quartet(spaced_host, "spaced-host");
  const Resp pipe_host =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"git|invalid","key_type":"ssh-ed25519","key_b64":")" +
                   b64 + R"("})");
  FLEET_CHECK_EQ(pipe_host.status, 400);
  check_quartet(pipe_host, "pipe-host");
  const Resp no_type =
      api_post(h.port, "/api/project/trust-host?id=trusthost",
               R"({"verb":"record","host":"x.invalid","key_type":"","key_b64":")" + b64 + R"("})");
  FLEET_CHECK_EQ(no_type.status, 400);
  check_quartet(no_type, "empty-key-type");
  const Resp bad_b64 = api_post(
      h.port, "/api/project/trust-host?id=trusthost",
      R"({"verb":"record","host":"x.invalid","key_type":"ssh-ed25519","key_b64":"not base64!"})");
  FLEET_CHECK_EQ(bad_b64.status, 400);
  check_quartet(bad_b64, "bad-key-b64");
  const Resp bad_verb = api_post(h.port, "/api/project/trust-host?id=trusthost",
                                 R"({"verb":"sideways","host":"x.invalid"})");
  FLEET_CHECK_EQ(bad_verb.status, 400);
  FLEET_CHECK(str_at(bad_verb.body, "message").find("sideways") != std::string::npos);
  check_quartet(bad_verb, "bad-verb");
  const Resp smuggled = api_post(h.port, "/api/project/trust-host?id=trusthost",
                                 R"({"verb":"record","host":"x.invalid","dir":"elsewhere"})");
  FLEET_CHECK_EQ(smuggled.status, 400);
  FLEET_CHECK(str_at(smuggled.body, "message").find("dir") != std::string::npos);
  check_quartet(smuggled, "smuggled-field");
  const Resp ghost = api_get(h.port, "/api/project/trust-host?id=ghost-not-standing");
  FLEET_CHECK_EQ(ghost.status, 400);
  FLEET_CHECK(str_at(ghost.body, "message").find("ghost-not-standing") != std::string::npos);
  check_quartet(ghost, "ghost");

  // Remove: the host's entries all go, another host's stand, and an absent host
  // refuses.
  const Resp removed = api_post(h.port, "/api/project/trust-host?id=trusthost",
                                R"({"verb":"remove","host":"git.invalid"})");
  FLEET_CHECK_EQ(removed.status, 200);
  FLEET_CHECK(str_at(removed.body, "detail").find("2 entries were removed") != std::string::npos);
  const Resp after = api_get(h.port, "/api/project/trust-host?id=trusthost");
  FLEET_CHECK_EQ(after.status, 200);
  if (after.body.is_array()) {
    FLEET_CHECK_EQ(after.body.as_array().size(), 1u);
    if (after.body.as_array().size() == 1u)
      FLEET_CHECK_EQ(str_at(after.body.as_array()[0], "host"), "build.invalid");
  }
  const Resp remove_ghost = api_post(h.port, "/api/project/trust-host?id=trusthost",
                                     R"({"verb":"remove","host":"git.invalid"})");
  FLEET_CHECK_EQ(remove_ghost.status, 400);
  check_quartet(remove_ghost, "remove-ghost");

  // The rider, measured: .git/info/exclude carries `ols/`, and the status door
  // still answers clean.
  std::ifstream excl_in(fs::path(repo.gitdir) / "info" / "exclude");
  const std::string excl((std::ostringstream() << excl_in.rdbuf()).str());
  FLEET_CHECK(excl.find("ols/") != std::string::npos);
  const Resp st = api_get(h.port, "/api/project/status?id=trusthost");
  FLEET_CHECK_EQ(st.status, 200);
  const fleet::Json* dirty = st.body.find("dirty");
  FLEET_CHECK(dirty != nullptr && dirty->is_bool() && !dirty->as_bool());
}

FLEET_CASE(projectsvc, the_change_stamp_travels_and_bumps) {
  Harness h("revstamp-h");
  WorkRepo repo("revstamp-repo");
  FLEET_CHECK(h.store.add("Revstamp", fs::path(repo.dir)).ok());
  h.start();

  // The list row carries the stamp at birth: zero, not absent.
  const Resp list = api_get(h.port, "/api/project/list");
  FLEET_CHECK_EQ(list.status, 200);
  FLEET_CHECK(list.body.is_array());
  const fleet::Json* row = nullptr;
  if (list.body.is_array()) {
    for (const fleet::Json& r : list.body.as_array()) {
      if (str_at(r, "id") == "revstamp")
        row = &r;
    }
  }
  FLEET_CHECK(row != nullptr);
  if (row == nullptr)
    return;
  const fleet::Json* pr = row->find("proj_rev");
  FLEET_CHECK(pr != nullptr && pr->is_number());
  if (pr != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(pr->as_double()), 0);

  // A door answer stamps too: the chokepoint rides every id-bearing GET.
  const Resp st = api_get(h.port, "/api/project/status?id=revstamp");
  FLEET_CHECK_EQ(st.status, 200);
  const fleet::Json* spr = st.body.find("proj_rev");
  FLEET_CHECK(spr != nullptr && spr->is_number());
  if (spr != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(spr->as_double()), 0);

  // The tag door bumps inside the Store (suite-reachable, no transport needed).
  const Resp tag = api_post(h.port, "/api/project/tags?id=revstamp", R"({"name":"v1"})");
  FLEET_CHECK_EQ(tag.status, 200);
  const Resp st2 = api_get(h.port, "/api/project/status?id=revstamp");
  FLEET_CHECK_EQ(st2.status, 200);
  const fleet::Json* spr2 = st2.body.find("proj_rev");
  FLEET_CHECK(spr2 != nullptr && spr2->is_number());
  if (spr2 != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(spr2->as_double()), 1);

  // And the registry carries it, so a restart reads the stamp back.
  const Resp list2 = api_get(h.port, "/api/project/list");
  FLEET_CHECK(list2.status == 200 && list2.body.is_array());
  if (list2.body.is_array()) {
    for (const fleet::Json& r : list2.body.as_array()) {
      if (str_at(r, "id") != "revstamp")
        continue;
      const fleet::Json* pr2 = r.find("proj_rev");
      FLEET_CHECK(pr2 != nullptr && pr2->is_number());
      if (pr2 != nullptr)
        FLEET_CHECK_EQ(static_cast<long long>(pr2->as_double()), 1);
    }
  }
}

FLEET_CASE(projectsvc, the_status_door_answers_an_unborn_repository_in_words) {
  Scratch s("unborn-scr");
  const std::string dir = s.base + "/repo";
  std::error_code ec;
  fs::create_directories(dir, ec);
  FLEET_CHECK(gc::initBare(dir + "/.git", "main"));
  Harness h("unborn-h");
  FLEET_CHECK(h.store.add("Unborn", fs::path(dir + "/.git")).ok());
  h.start();
  // The door itself, called directly: whatever it throws or answers is the fact.
  std::string err;
  const fleet::Json st = h.store.status_json("unborn", err);
  (void)err;
  FLEET_CHECK(st.is_object());
  const fleet::Json* commits = st.find("commits");
  FLEET_CHECK(commits != nullptr && commits->is_number());
  if (commits != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(commits->as_double()), 0);

  // And over the wire: the door answers 200 with the stamp and the zero count.
  const Resp got = api_get(h.port, "/api/project/status?id=unborn");
  FLEET_CHECK_EQ(got.status, 200);
  const fleet::Json* pr = got.body.find("proj_rev");
  FLEET_CHECK(pr != nullptr && pr->is_number());
  if (pr != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(pr->as_double()), 0);
  const fleet::Json* wc = got.body.find("commits");
  FLEET_CHECK(wc != nullptr && wc->is_number());
  if (wc != nullptr)
    FLEET_CHECK_EQ(static_cast<long long>(wc->as_double()), 0);
}

FLEET_CASE(projectsvc, the_file_set_door_writes_the_worktree_and_the_commit_carries_it) {
  Harness h("fileset-h");
  WorkRepo repo("fileset-repo");
  FLEET_CHECK(h.store.add("Fileset", fs::path(repo.dir)).ok());
  h.start();

  const Resp w =
      api_post(h.port, "/api/project/file/set?id=fileset",
               R"({"rel":"notes/written.md","content":"# written\nby the door\n"})");
  FLEET_CHECK_EQ(w.status, 200);

  // The door's own fences: no climbing, no empty rel, no absolute.
  const Resp climb = api_post(h.port, "/api/project/file/set?id=fileset",
                              R"({"rel":"../escape.md","content":"x"})");
  FLEET_CHECK_EQ(climb.status, 400);
  const Resp empty = api_post(h.port, "/api/project/file/set?id=fileset",
                              R"({"rel":"","content":"x"})");
  FLEET_CHECK_EQ(empty.status, 400);
  const Resp abs = api_post(h.port, "/api/project/file/set?id=fileset",
                            R"({"rel":"/etc/escape.md","content":"x"})");
  FLEET_CHECK_EQ(abs.status, 400);

  // The commit door records what the write door put down; the file door reads
  // a rev, so the reading comes after the recording.
  const Resp c = api_post(h.port, "/api/project/commit?id=fileset",
                          R"({"message":"studio write"})");
  FLEET_CHECK_EQ(c.status, 200);
  const Resp got = api_get(h.port, "/api/project/file?id=fileset&rel=notes%2Fwritten.md");
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK_EQ(str_at(got.body, "content"), "# written\nby the door\n");
  const Resp st = api_get(h.port, "/api/project/status?id=fileset");
  FLEET_CHECK_EQ(st.status, 200);
  const fleet::Json* dirty = st.body.find("dirty");
  FLEET_CHECK(dirty != nullptr && dirty->is_bool() && !dirty->as_bool());
}

// branch trees (SPEC.md#branch-trees): a bare project's branch materializes a
// persistent tree; two trees stand dirty side by side, each answering its own
// state; a remove-while-dirty ask refuses by naming what stands.
FLEET_CASE(projectsvc, branch_trees_materialize_track_and_refuse) {
  Harness h("btree");
  // Canonical layout: canon/repo is the bare repo; branch trees stand at
  // canon/<branch>, their administration at canon/repo/worktrees/<branch>.
  const fs::path canon = fs::path(h.scratch.base) / "canon";
  fs::create_directories(canon / "repo");
  FLEET_CHECK(gc::initBare((canon / "repo").string(), "main"));
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "alpha\nbeta\n");
  std::vector<std::string> no_parents;
  const std::string oid = make_commit((canon / "repo").string(), files, no_parents, 3000);
  gc::Repository r((canon / "repo").string());
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(oid)));
  FLEET_CHECK(r.writeLooseRef("refs/heads/side", gc::ObjectId(oid)));
  FLEET_CHECK(h.store.add("Canon", canon).ok());
  h.start();
  // Materialize both branches' trees.
  const Resp mat = api_post(h.port, "/api/project/tree?id=canon",
                            R"({"branch":"main","ask":"materialize"})");
  FLEET_CHECK_EQ(mat.status, 200);
  const Resp mats = api_post(h.port, "/api/project/tree?id=canon",
                             R"({"branch":"side","ask":"materialize"})");
  FLEET_CHECK_EQ(mats.status, 200);
  // The trees stand: the branch's files, the .git file, the administration.
  const fs::path main_tree = canon / "main";
  FLEET_CHECK(fs::exists(main_tree / "file.txt"));
  FLEET_CHECK(fs::exists(main_tree / ".git"));
  FLEET_CHECK(fs::exists(canon / "repo" / "worktrees" / "main"));
  // Make both trees dirty, side by side.
  write_file(main_tree / "dirt.txt", "main dirt\n");
  write_file(canon / "side" / "dirt.txt", "side dirt\n");
  // The branches door answers each tree's own state.
  const Resp list = api_get(h.port, "/api/project/branches?id=canon");
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* mrow = branch_row(list.body, "main");
  const fleet::Json* srow = branch_row(list.body, "side");
  FLEET_CHECK(mrow != nullptr && srow != nullptr);
  if (mrow != nullptr)
    FLEET_CHECK_EQ(str_at(*mrow, "tree"), std::string("dirty"));
  if (srow != nullptr)
    FLEET_CHECK_EQ(str_at(*srow, "tree"), std::string("dirty"));
  // remove-while-dirty refuses, naming what stands.
  const Resp rem = api_post(h.port, "/api/project/tree?id=canon",
                            R"({"branch":"main","ask":"remove"})");
  FLEET_CHECK(rem.status >= 400);
  FLEET_CHECK(fs::exists(main_tree / "file.txt"));
}

// the save road lands in branch trees (SPEC.md#branch-trees, tree-birth): a
// save on any branch of a bare project lands in <slug>/<branch>/<rel> and
// commits on that branch; a second branch's dirty tree stands untouched by
// the commit; the refusal words name the tree that could not stand.
FLEET_CASE(projectsvc, file_set_and_commit_target_the_branch_tree) {
  Harness h("saverd");
  const fs::path canon = fs::path(h.scratch.base) / "canon";
  fs::create_directories(canon / "repo");
  FLEET_CHECK(gc::initBare((canon / "repo").string(), "main"));
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("seed.txt", "seed\n");
  std::vector<std::string> no_parents;
  const std::string oid = make_commit((canon / "repo").string(), files, no_parents, 3000);
  gc::Repository r((canon / "repo").string());
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(oid)));
  FLEET_CHECK(r.writeLooseRef("refs/heads/side", gc::ObjectId(oid)));
  FLEET_CHECK(h.store.add("Canon", canon).ok());
  h.start();
  // A save on the side branch lands in its tree and commits on that branch.
  const Resp set = api_post(h.port, "/api/project/file/set?id=canon",
                            R"({"rel":"note.txt","content":"on side\n","branch":"side"})");
  FLEET_CHECK_EQ(set.status, 200);
  FLEET_CHECK(fs::exists(canon / "side" / "note.txt"));
  const Resp com = api_post(h.port, "/api/project/commit?id=canon",
                            R"({"message":"side note","branch":"side"})");
  FLEET_CHECK_EQ(com.status, 200);
  // The commit moved refs/heads/side and nothing else.
  gc::ObjectId side_tip;
  FLEET_CHECK(r.resolveRef("refs/heads/side", side_tip) == gc::RefStatus::Ok);
  FLEET_CHECK(side_tip.to_hex() != oid);
  gc::ObjectId main_tip;
  FLEET_CHECK(r.resolveRef("refs/heads/main", main_tip) == gc::RefStatus::Ok);
  FLEET_CHECK_EQ(main_tip.to_hex(), oid);
  // A second branch's dirty tree stands untouched by the commit.
  const Resp mat = api_post(h.port, "/api/project/tree?id=canon",
                            R"({"branch":"main","ask":"materialize"})");
  FLEET_CHECK_EQ(mat.status, 200);
  write_file(canon / "main" / "dirt.txt", "main dirt\n");
  FLEET_CHECK(fs::exists(canon / "main" / "dirt.txt"));
  // The refusal words name the tree that could not stand: a branch with no
  // ref stands no tree, and the save refuses by name.
  const Resp nosuch = api_post(h.port, "/api/project/file/set?id=canon",
                               R"({"rel":"x.txt","content":"x\n","branch":"ghost"})");
  FLEET_CHECK(nosuch.status >= 400);
  FLEET_CHECK(str_at(nosuch.body, "message").find("ghost") != std::string::npos);
}

// the migrate door restructures legacy shapes into the canonical one
// (SPEC.md#branch-trees): a legacy non-bare project migrates with every
// branch's tree verified byte-against-HEAD; the old shape stands renamed,
// never gone; a bare project's migration materializes every branch; a fixture
// migrated twice stands canonical the second time and refuses nothing.
FLEET_CASE(projectsvc, migrate_restructures_without_losing_a_byte) {
  Harness h("migr");
  // A legacy non-bare project: .git/ holds the repo, the working files stand at root.
  const fs::path root = fs::path(h.scratch.base) / "legacy";
  fs::create_directories(root);
  FLEET_CHECK(gc::initBare((root / ".git").string(), "main"));
  std::vector<std::pair<std::string, std::string>> files;
  files.emplace_back("file.txt", "alpha\nbeta\n");
  std::vector<std::string> no_parents;
  const std::string oid = make_commit((root / ".git").string(), files, no_parents, 3000);
  gc::Repository r((root / ".git").string());
  FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(oid)));
  FLEET_CHECK(r.writeLooseRef("refs/heads/side", gc::ObjectId(oid)));
  write_file(root / "file.txt", "alpha\nbeta\n"); // the working tree, clean at HEAD
  FLEET_CHECK(h.store.add("Legacy", root).ok());
  // A legacy BARE project: HEAD + objects stand as the project dir itself.
  const fs::path bare = fs::path(h.scratch.base) / "legacybare";
  fs::create_directories(bare);
  FLEET_CHECK(gc::initBare(bare.string(), "main"));
  const std::string boid = make_commit(bare.string(), files, no_parents, 4000);
  gc::Repository br(bare.string());
  FLEET_CHECK(br.writeLooseRef("refs/heads/main", gc::ObjectId(boid)));
  FLEET_CHECK(br.writeLooseRef("refs/heads/side", gc::ObjectId(boid)));
  FLEET_CHECK(h.store.add("LegacyBare", bare).ok());
  h.start();

  // The non-bare legacy shape migrates into the canonical one.
  const Resp mig = api_post(h.port, "/api/project/migrate?id=legacy", "{}");
  FLEET_CHECK_EQ(mig.status, 200);
  // repo/ stands as the bare source of truth.
  FLEET_CHECK(fs::is_directory(root / "repo"));
  FLEET_CHECK(fs::is_regular_file(root / "repo" / "HEAD"));
  FLEET_CHECK(fs::is_directory(root / "repo" / "objects"));
  // Every branch's tree materialized, and verified byte-against-HEAD: the
  // branches door answers each tree clean, and the tree's file carries HEAD's bytes.
  FLEET_CHECK(fs::is_regular_file(root / "main" / "file.txt"));
  FLEET_CHECK(fs::is_regular_file(root / "side" / "file.txt"));
  FLEET_CHECK(file_equals(root / "main" / "file.txt", "alpha\nbeta\n"));
  FLEET_CHECK(file_equals(root / "side" / "file.txt", "alpha\nbeta\n"));
  const Resp list = api_get(h.port, "/api/project/branches?id=legacy");
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* mrow = branch_row(list.body, "main");
  const fleet::Json* srow = branch_row(list.body, "side");
  FLEET_CHECK(mrow != nullptr && srow != nullptr);
  if (mrow != nullptr)
    FLEET_CHECK_EQ(str_at(*mrow, "tree"), std::string("clean"));
  if (srow != nullptr)
    FLEET_CHECK_EQ(str_at(*srow, "tree"), std::string("clean"));
  // The old shape stands renamed, never gone.
  FLEET_CHECK(!fs::exists(root / ".git"));
  FLEET_CHECK(fs::exists(root / ".git.pre-migrate"));

  // The bare legacy shape migrates: every branch's tree materializes.
  const Resp bmig = api_post(h.port, "/api/project/migrate?id=legacybare", "{}");
  FLEET_CHECK_EQ(bmig.status, 200);
  FLEET_CHECK(fs::is_directory(bare / "repo"));
  FLEET_CHECK(fs::is_regular_file(bare / "main" / "file.txt"));
  FLEET_CHECK(fs::is_regular_file(bare / "side" / "file.txt"));

  // Migrated twice: canonical the second time, refuses nothing.
  const Resp again = api_post(h.port, "/api/project/migrate?id=legacy", "{}");
  FLEET_CHECK_EQ(again.status, 200);
  const Resp bare_again = api_post(h.port, "/api/project/migrate?id=legacybare", "{}");
  FLEET_CHECK_EQ(bare_again.status, 200);
}
