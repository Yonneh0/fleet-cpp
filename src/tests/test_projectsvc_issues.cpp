// src/tests/test_projectsvc_issues.cpp — the pins the phase-E issues doors answer to.
//
// THE LAW OF THIS FILE (same as test_projectsvc.cpp): every pin asserts an EMITTED
// string or an EMITTED record, never an intention. Refusal words are quoted as the
// doors speak them on the wire. The store shape is spec §6 (SPEC.md#project-studio):
// <repo>/ols/issues/issue-<12hex>-<8hex>.json, and the exclude rider
// (`ols/` in .git/info/exclude) is pinned here too — the studio's side files must
// never dirty the worktree they stand in.
//
// Suite root: t_projiss_ (case names via FLEET_CASE(projiss, ...)).

#include "servers/projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/test.hpp"

#include "gitcore/refs.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace projsvc = fleet::projsvc;

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/piss-" + tag) {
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

// A checked-out studio repository: worktree at <dir>, git dir at <dir>/.git.
// The issues doors need .git/HEAD to stand (layout_of), never a commit; the
// fixture still writes one blob out so file= filters have something real to tag.
struct Repo {
  Scratch scratch;
  std::string dir;
  explicit Repo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/work";
    std::error_code ec;
    fs::create_directories(dir, ec);
    FLEET_CHECK(!ec);
    FLEET_CHECK(ols::gitcore::initBare(dir + "/.git", "main"));
    write_file(fs::path(dir) / "file.txt", "alpha\nbeta\n");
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
  // The registry rewrite is the only place the id is minted; read it back.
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

// Strip the query from a door answer for the refusals that speak paths only.
std::string msg_of(const Resp& r) {
  const fleet::Json* jm = r.body.find("message");
  return (jm != nullptr && jm->is_string()) ? jm->as_string() : std::string();
}

std::string code_of(const Resp& r) {
  const fleet::Json* jc = r.body.find("code");
  return (jc != nullptr && jc->is_string()) ? jc->as_string() : std::string();
}

// A quartet field by name, empty when absent or not a string.
std::string field_of(const Resp& r, const char* key) {
  const fleet::Json* j = r.body.find(key);
  return (j != nullptr && j->is_string()) ? j->as_string() : std::string();
}

// The house refusal-quartet pin, mirrored from test_projectsvc.cpp's check_quartet
// (that file, :440). The helper is TU-local there, so it is not reachable from this
// file; the same shape is carried here instead (R-29: a status-only assert behind
// shared pre-parsing proves only that something refused). A refusal answers the
// quartet with code, message and hint all present and non-empty — honesty.hpp:27-28
// makes message + hint the law, detail rides optional and is not pinned empty here.
void refusal_quartet(const Resp& r, const char* who) {
  const std::string w(who);
  FLEET_CHECK_EQ(r.body.is_object() ? "object: " + w : "NOT-object: " + w, "object: " + w);
  FLEET_CHECK_EQ(field_of(r, "code").empty() ? "EMPTY code for " + w : "code: " + w, "code: " + w);
  FLEET_CHECK_EQ(field_of(r, "message").empty() ? "EMPTY message for " + w : "message: " + w,
                 "message: " + w);
  FLEET_CHECK_EQ(field_of(r, "hint").empty() ? "EMPTY hint for " + w : "hint: " + w, "hint: " + w);
}

// ---------------------------------------------------------------------------
// Cases.
// ---------------------------------------------------------------------------

FLEET_CASE(projiss, new_files_the_record_and_the_list_shows_it_first) {
  Harness h("new");
  Repo r("new-repo");
  const std::string id = add_project(h, r.dir, "Issues New");
  h.start();
  const Resp made = api_post(h.port, "/api/project/issues?id=" + id,
                             R"({"title":"first thing","body":"the body","severity":"bug"})");
  FLEET_CHECK_EQ(made.status, 200);
  FLEET_CHECK_EQ(code_of(made), "OK");
  FLEET_CHECK(msg_of(made).find("filed issue-") == 0);
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  FLEET_CHECK_EQ(list.status, 200);
  const fleet::Json* jl = list.body.find("issues");
  FLEET_CHECK(jl != nullptr && jl->is_array());
  FLEET_CHECK_EQ(jl->as_array().size(), 1u);
  const fleet::Json* jt = jl->as_array()[0].find("title");
  FLEET_CHECK(jt != nullptr && jt->is_string() && jt->as_string() == "first thing");
  // The record stands on disk where the contract says: <repo>/ols/issues/.
  const std::string iid = jl->as_array()[0].find("id")->as_string();
  FLEET_CHECK_EQ(iid.size(), 27u);
  FLEET_CHECK_EQ(iid.compare(0, 6, "issue-"), 0);
  FLEET_CHECK(fs::is_regular_file(fs::path(r.dir) / "ols" / "issues" / (iid + ".json")));
}

FLEET_CASE(projiss, the_exclude_rider_stands_once_and_names_ols) {
  Harness h("excl");
  Repo r("excl-repo");
  const std::string id = add_project(h, r.dir, "Excl");
  h.start();
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"one"})").status,
                 200);
  FLEET_CHECK_EQ(api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"two"})").status,
                 200);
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

FLEET_CASE(projiss, state_filter_excludes_closed_and_all_returns_both) {
  Harness h("state");
  Repo r("state-repo");
  const std::string id = add_project(h, r.dir, "State");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"open one"})");
  const Resp made = api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"doomed"})");
  const fleet::Json* jl0 = made.body.find("issues"); // new answers the quartet, not rows
  FLEET_CHECK(jl0 == nullptr);
  // Find the doomed id through the list, then close it.
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  std::string doomed;
  for (const fleet::Json& e : list.body.find("issues")->as_array()) {
    const fleet::Json* tt = e.find("title");
    if (tt != nullptr && tt->is_string() && tt->as_string() == "doomed") {
      doomed = e.find("id")->as_string();
    }
  }
  FLEET_CHECK(!doomed.empty());
  FLEET_CHECK_EQ(
      api_post(h.port, "/api/project/issues/close?id=" + id + "&issue=" + doomed, "{}").status,
      200);
  const Resp open_only = api_get(h.port, "/api/project/issues?id=" + id + "&state=open");
  FLEET_CHECK_EQ(open_only.body.find("issues")->as_array().size(), 1u);
  const Resp closed_only = api_get(h.port, "/api/project/issues?id=" + id + "&state=closed");
  FLEET_CHECK_EQ(closed_only.body.find("issues")->as_array().size(), 1u);
  const Resp both = api_get(h.port, "/api/project/issues?id=" + id + "&state=all");
  FLEET_CHECK_EQ(both.body.find("issues")->as_array().size(), 2u);
  const Resp bad_state = api_get(h.port, "/api/project/issues?id=" + id + "&state=maybe");
  FLEET_CHECK_EQ(bad_state.status, 400);
  refusal_quartet(bad_state, "bad-state");
  FLEET_CHECK_EQ(msg_of(bad_state),
                 std::string("the state ask \"maybe\" is not open, closed or all"));
}

FLEET_CASE(projiss, file_filter_matches_only_issues_tagged_with_that_path) {
  Harness h("ffile");
  Repo r("ffile-repo");
  const std::string id = add_project(h, r.dir, "FF");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id,
           R"({"title":"tagged","files":[{"path":"file.txt","line":2}]})");
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"untagged"})");
  const Resp hit = api_get(h.port, "/api/project/issues?id=" + id + "&file=file.txt");
  FLEET_CHECK_EQ(hit.body.find("issues")->as_array().size(), 1u);
  FLEET_CHECK(hit.body.find("issues")->as_array()[0].find("title")->as_string() == "tagged");
  const Resp miss = api_get(h.port, "/api/project/issues?id=" + id + "&file=other.txt");
  FLEET_CHECK_EQ(miss.body.find("issues")->as_array().size(), 0u);
}

FLEET_CASE(projiss, compact_rows_carry_only_the_machine_fields) {
  Harness h("compact");
  Repo r("compact-repo");
  const std::string id = add_project(h, r.dir, "Compact");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id,
           R"({"title":"row","severity":"want","files":[{"path":"a.txt"}]})");
  const Resp c = api_get(h.port, "/api/project/issues?id=" + id + "&compact=1");
  const fleet::Json& row = c.body.find("issues")->as_array()[0];
  // The pinned shape: exactly id/title/state/severity/files, nothing else.
  int keys = 0;
  for (const fleet::Json::Pair& kv : row.members()) {
    ++keys;
    FLEET_CHECK(kv.key == "id" || kv.key == "title" || kv.key == "state" || kv.key == "severity" ||
                kv.key == "files");
  }
  FLEET_CHECK_EQ(keys, 5);
}

FLEET_CASE(projiss, get_returns_the_full_record_with_body_comments_and_links) {
  Harness h("full");
  Repo r("full-repo");
  const std::string id = add_project(h, r.dir, "Full");
  h.start();
  api_post(
      h.port, "/api/project/issues?id=" + id,
      R"({"title":"whole","body":"deep","files":[{"path":"a.txt","line":3,"commit":"abc123"}],"labels":["ui"]})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + iid,
           R"({"body":"a word"})");
  api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + iid,
           R"({"prs":[4],"commits":["deadbeef"]})");
  const Resp got = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" + iid);
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK(got.body.find("body")->as_string() == "deep");
  FLEET_CHECK_EQ(got.body.find("comments")->as_array().size(), 1u);
  FLEET_CHECK(got.body.find("comments")->as_array()[0].find("body")->as_string() == "a word");
  const fleet::Json& links = *got.body.find("links");
  FLEET_CHECK_EQ(links.find("prs")->as_array().size(), 1u);
  FLEET_CHECK_EQ(links.find("commits")->as_array().size(), 1u);
  FLEET_CHECK(got.body.find("labels")->as_array()[0].as_string() == "ui");
  FLEET_CHECK_EQ(got.body.find("files")->as_array()[0].find("line")->as_int64(), 3);
}

FLEET_CASE(projiss, edit_changes_fields_and_state_refuses_by_key_name) {
  Harness h("edit");
  Repo r("edit-repo");
  const std::string id = add_project(h, r.dir, "Edit");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"old title"})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  const Resp e1 = api_post(h.port, "/api/project/issues/edit?id=" + id + "&issue=" + iid,
                           R"({"title":"new title","severity":"blocker"})");
  FLEET_CHECK_EQ(e1.status, 200);
  FLEET_CHECK(msg_of(e1).find("edited " + iid) != std::string::npos);
  const Resp e2 = api_post(h.port, "/api/project/issues/edit?id=" + id + "&issue=" + iid,
                           R"({"state":"closed"})");
  FLEET_CHECK_EQ(e2.status, 400);
  refusal_quartet(e2, "edit-state-key");
  FLEET_CHECK_EQ(
      msg_of(e2),
      std::string("the edit ask carries a key (state) this door does not read; it reads title, "
                  "body, severity, files and labels, and state moves only through close/reopen"));
  const Resp after = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" + iid);
  FLEET_CHECK(after.body.find("title")->as_string() == "new title");
  FLEET_CHECK(after.body.find("severity")->as_string() == "blocker");
  FLEET_CHECK(after.body.find("state")->as_string() == "open");
}

FLEET_CASE(projiss, comment_appends_in_order_and_counts) {
  Harness h("cmt");
  Repo r("cmt-repo");
  const std::string id = add_project(h, r.dir, "Cmt");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"talk"})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + iid, R"({"body":"first"})");
  api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + iid,
           R"({"body":"second"})");
  const Resp got = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" + iid);
  const std::vector<fleet::Json>& cs = got.body.find("comments")->as_array();
  FLEET_CHECK_EQ(cs.size(), 2u);
  FLEET_CHECK(cs[0].find("body")->as_string() == "first");
  FLEET_CHECK(cs[1].find("body")->as_string() == "second");
  FLEET_CHECK_EQ(got.body.find("comments_count")->as_int64(), 2);
}

FLEET_CASE(projiss, comment_refuses_empty_and_over_cap_by_name) {
  Harness h("cmtcap");
  Repo r("cmtcap-repo");
  const std::string id = add_project(h, r.dir, "CmtCap");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"cap"})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  const Resp empty =
      api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + iid, R"({"body":""})");
  FLEET_CHECK_EQ(empty.status, 400);
  refusal_quartet(empty, "empty-comment");
  FLEET_CHECK_EQ(msg_of(empty), std::string("the comment body is empty; a comment says something"));
  std::string big(16385, 'x');
  const std::string ask = R"({"body":")" + big + R"("})";
  const Resp over = api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + iid, ask);
  FLEET_CHECK_EQ(over.status, 400);
  refusal_quartet(over, "over-cap-comment");
  FLEET_CHECK_EQ(msg_of(over), std::string("the comment is 16385 chars; the ceiling is 16384"));
}

FLEET_CASE(projiss, close_and_reopen_flip_state_and_refuse_the_redo_by_name) {
  Harness h("flip");
  Repo r("flip-repo");
  const std::string id = add_project(h, r.dir, "Flip");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"flip me"})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  const Resp c1 = api_post(h.port, "/api/project/issues/close?id=" + id + "&issue=" + iid, "{}");
  FLEET_CHECK_EQ(c1.status, 200);
  FLEET_CHECK(msg_of(c1).find("closed " + iid) != std::string::npos);
  const Resp c2 = api_post(h.port, "/api/project/issues/close?id=" + id + "&issue=" + iid, "{}");
  FLEET_CHECK_EQ(c2.status, 400);
  refusal_quartet(c2, "close-again");
  FLEET_CHECK_EQ(msg_of(c2), std::string("issue " + iid +
                                         " is already closed; closing what is closed says "
                                         "nothing new"));
  const Resp r1 = api_post(h.port, "/api/project/issues/reopen?id=" + id + "&issue=" + iid, "{}");
  FLEET_CHECK_EQ(r1.status, 200);
  const Resp r2 = api_post(h.port, "/api/project/issues/reopen?id=" + id + "&issue=" + iid, "{}");
  FLEET_CHECK_EQ(r2.status, 400);
  refusal_quartet(r2, "reopen-again");
  FLEET_CHECK_EQ(
      msg_of(r2),
      std::string("issue " + iid + " is already open; reopening what is open says nothing new"));
}

FLEET_CASE(projiss, link_dedupes_and_refuses_bad_shape_by_name) {
  Harness h("link");
  Repo r("link-repo");
  const std::string id = add_project(h, r.dir, "Link");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"linked"})");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string iid = list.body.find("issues")->as_array()[0].find("id")->as_string();
  api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + iid,
           R"({"prs":[7],"commits":["abcdef1"]})");
  const Resp again =
      api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + iid, R"({"prs":[7]})");
  FLEET_CHECK_EQ(again.status, 200);
  FLEET_CHECK(msg_of(again).find("nothing changed") != std::string::npos);
  const Resp got = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" + iid);
  FLEET_CHECK_EQ(got.body.find("links")->find("prs")->as_array().size(), 1u);
  const Resp bad =
      api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + iid, R"({"prs":[0]})");
  FLEET_CHECK_EQ(bad.status, 400);
  refusal_quartet(bad, "link-pr-zero");
  FLEET_CHECK_EQ(msg_of(bad), std::string("prs[0] must be at least 1"));
  const Resp badhex = api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + iid,
                               R"({"commits":["zzz"]})");
  FLEET_CHECK_EQ(badhex.status, 400);
  refusal_quartet(badhex, "link-commit-badhex");
  FLEET_CHECK_EQ(msg_of(badhex), std::string("commits[0] must be 4..40 hex chars"));
}

FLEET_CASE(projiss, bad_severity_and_bad_paths_are_refused_by_field_name) {
  Harness h("bad");
  Repo r("bad-repo");
  const std::string id = add_project(h, r.dir, "Bad");
  h.start();
  const Resp sev =
      api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"x","severity":"urgent"})");
  FLEET_CHECK_EQ(sev.status, 400);
  refusal_quartet(sev, "bad-severity");
  FLEET_CHECK_EQ(msg_of(sev), std::string("severity \"urgent\" is not note, bug, want or blocker"));
  const Resp abs = api_post(h.port, "/api/project/issues?id=" + id,
                            R"({"title":"x","files":[{"path":"/etc/passwd"}]})");
  FLEET_CHECK_EQ(abs.status, 400);
  refusal_quartet(abs, "absolute-path");
  FLEET_CHECK_EQ(msg_of(abs), std::string("files[0].path must be a repo-relative path: no leading "
                                          "separator, no \"..\" segment, no drive letter"));
  const Resp dotdot = api_post(h.port, "/api/project/issues?id=" + id,
                               R"({"title":"x","files":[{"path":"../escape"}]})");
  FLEET_CHECK_EQ(dotdot.status, 400);
  refusal_quartet(dotdot, "dotdot-path");
  FLEET_CHECK_EQ(msg_of(dotdot),
                 std::string("files[0].path must be a repo-relative path: no leading "
                             "separator, no \"..\" segment, no drive letter"));
  const Resp drive = api_post(h.port, "/api/project/issues?id=" + id,
                              R"({"title":"x","files":[{"path":"C:\\x"}]})");
  FLEET_CHECK_EQ(drive.status, 400);
  refusal_quartet(drive, "drive-path");
  FLEET_CHECK_EQ(msg_of(drive),
                 std::string("files[0].path must be a repo-relative path: no leading "
                             "separator, no \"..\" segment, no drive letter"));
  const Resp zero = api_post(h.port, "/api/project/issues?id=" + id,
                             R"({"title":"x","files":[{"path":"f","line":0}]})");
  FLEET_CHECK_EQ(zero.status, 400);
  refusal_quartet(zero, "zero-line");
  FLEET_CHECK_EQ(msg_of(zero),
                 std::string("files[0].line must be at least 1; line 0 is not a line"));
}

FLEET_CASE(projiss, empty_title_and_overlong_labels_are_refused) {
  Harness h("lab");
  Repo r("lab-repo");
  const std::string id = add_project(h, r.dir, "Lab");
  h.start();
  const Resp t0 = api_post(h.port, "/api/project/issues?id=" + id, R"({"title":""})");
  FLEET_CHECK_EQ(t0.status, 400);
  refusal_quartet(t0, "empty-title");
  FLEET_CHECK_EQ(msg_of(t0), std::string("the title must be 1..200 chars; this ask's is 0"));
  const Resp t1 = api_post(h.port, "/api/project/issues?id=" + id,
                           R"({"title":"many","labels":["a","b","c","d","e","f","g","h","i"]})");
  FLEET_CHECK_EQ(t1.status, 400);
  refusal_quartet(t1, "nine-labels");
  FLEET_CHECK_EQ(msg_of(t1),
                 std::string("labels carries more than 8 entries; the studio holds eight"));
  // Escaped string, not raw: the raw spelling of this join once closed on ")
  // instead of )" and carried the C++ source itself into the body (the byte
  // dump showed it). Plain escapes leave no delimiter frontiers to misread.
  // The label value is a quoted string: its opening quote belongs to the LEFT
  // join and its closing quote to the RIGHT. Without them the array holds bare
  // z's, the body never parses as JSON, and the door answers the parse error
  // instead of the 1..40 refusal this pin names.
  const Resp t2 = api_post(h.port, "/api/project/issues?id=" + id,
                           std::string("{\"title\":\"longlabel\",\"labels\":[\"") +
                               std::string(41, 'z') + "\"]}");
  FLEET_CHECK_EQ(t2.status, 400);
  refusal_quartet(t2, "long-label");
  FLEET_CHECK_EQ(msg_of(t2), std::string("labels[0] must be 1..40 chars"));
}

FLEET_CASE(projiss, unknown_issue_and_unknown_project_refuse_in_the_house_voice) {
  Harness h("unk");
  Repo r("unk-repo");
  const std::string id = add_project(h, r.dir, "Unk");
  h.start();
  const std::string ghost = "issue-000000000000-00000000";
  const Resp g = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" + ghost);
  FLEET_CHECK_EQ(g.status, 400);
  refusal_quartet(g, "unknown-issue");
  FLEET_CHECK_EQ(msg_of(g), std::string("no issue carries the id " + ghost +
                                        "; this project holds no such record"));
  const Resp n = api_post(h.port, "/api/project/issues?id=nope", R"({"title":"x"})");
  FLEET_CHECK_EQ(n.status, 400);
  refusal_quartet(n, "unknown-project");
  FLEET_CHECK_EQ(msg_of(n),
                 std::string("no project carries the id nope; this machine does not know it"));
  const Resp badshape = api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=not-an-id");
  FLEET_CHECK_EQ(badshape.status, 400);
  refusal_quartet(badshape, "bad-issue-shape");
  FLEET_CHECK_EQ(msg_of(badshape),
                 std::string("the issue id \"not-an-id\" is not the shape issue-<12hex>-<8hex>"));
}

FLEET_CASE(projiss, records_survive_a_fresh_store_over_the_same_registry) {
  Harness h("persist");
  Repo r("persist-repo");
  const std::string id = add_project(h, r.dir, "Persist");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"kept"})");
  {
    // A second Store over the same registry file: the record is on disk, not in memory.
    projsvc::Store again(projsvc::Store::Paths{fs::path(h.scratch.base) / "registry.json"});
    std::string err;
    const fleet::Json j = again.issues_json(id, "all", "", false, 0, err);
    FLEET_CHECK(err.empty());
    FLEET_CHECK_EQ(j.find("issues")->as_array().size(), 1u);
    FLEET_CHECK(j.find("issues")->as_array()[0].find("title")->as_string() == "kept");
  }
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  FLEET_CHECK_EQ(list.body.find("issues")->as_array().size(), 1u);
}

FLEET_CASE(projiss, a_corrupt_stored_file_is_named_never_swallowed) {
  Harness h("corrupt");
  Repo r("corrupt-repo");
  const std::string id = add_project(h, r.dir, "Corrupt");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id, R"({"title":"fine"})");
  write_file(fs::path(r.dir) / "ols" / "issues" / "issue-ffffffffffff-ffffffff.json", "{not json");
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  FLEET_CHECK_EQ(list.status, 200);
  FLEET_CHECK_EQ(list.body.find("issues")->as_array().size(), 1u);
  const fleet::Json* jw = list.body.find("words");
  FLEET_CHECK(jw != nullptr && jw->is_string());
  FLEET_CHECK(jw->as_string().find("issue-ffffffffffff-ffffffff.json") != std::string::npos);
}

FLEET_CASE(projiss, every_mutation_answers_the_quartet_with_ok_and_a_sentence) {
  Harness h("quartet");
  Repo r("quartet-repo");
  const std::string id = add_project(h, r.dir, "Quartet");
  h.start();
  const Resp made = api_post(
      h.port, "/api/project/issues?id=" + id,
      R"({"title":"one","body":"b","severity":"note","files":[{"path":"file.txt"}],"labels":["t"]})");
  FLEET_CHECK_EQ(made.status, 200);
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  const std::string idv = list.body.find("issues")->as_array()[0].find("id")->as_string();
  const Resp e =
      api_post(h.port, "/api/project/issues/edit?id=" + id + "&issue=" + idv, R"({"title":"two"})");
  const Resp c =
      api_post(h.port, "/api/project/issues/comment?id=" + id + "&issue=" + idv, R"({"body":"c"})");
  const Resp cl = api_post(h.port, "/api/project/issues/close?id=" + id + "&issue=" + idv, "{}");
  const Resp ro = api_post(h.port, "/api/project/issues/reopen?id=" + id + "&issue=" + idv, "{}");
  const Resp lk =
      api_post(h.port, "/api/project/issues/link?id=" + id + "&issue=" + idv, R"({"prs":[1]})");
  const Resp resp[] = {made, e, c, cl, ro, lk};
  for (const Resp& r2 : resp) {
    FLEET_CHECK_EQ(r2.status, 200);
    FLEET_CHECK(code_of(r2) == "OK");
    FLEET_CHECK(!msg_of(r2).empty());
    FLEET_CHECK(r2.body.find("hint") != nullptr); // the quartet's four words, always
  }
}

FLEET_CASE(projiss, an_issue_whose_tagged_path_stood_no_longer_still_lists) {
  Harness h("orphan");
  Repo r("orphan-repo");
  const std::string id = add_project(h, r.dir, "Orphan");
  h.start();
  api_post(h.port, "/api/project/issues?id=" + id,
           R"({"title":"ghost path","files":[{"path":"file.txt"}]})");
  std::error_code ec;
  fs::remove(fs::path(r.dir) / "file.txt", ec);
  FLEET_CHECK(!ec);
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  FLEET_CHECK_EQ(list.body.find("issues")->as_array().size(), 1u);
  const Resp got =
      api_get(h.port, "/api/project/issues/get?id=" + id + "&issue=" +
                          list.body.find("issues")->as_array()[0].find("id")->as_string());
  FLEET_CHECK_EQ(got.status, 200);
  FLEET_CHECK(got.body.find("files")->as_array()[0].find("path")->as_string() == "file.txt");
}

FLEET_CASE(projiss, a_bare_project_refuses_issues_in_its_own_words) {
  Scratch base("bare");
  const std::string bare = base.base + "/bare.git";
  FLEET_CHECK(ols::gitcore::initBare(bare, "main"));
  Harness h("bareh");
  const std::string id = add_project(h, bare, "Bare");
  h.start();
  const Resp list = api_get(h.port, "/api/project/issues?id=" + id);
  // CapabilityUnavailable speaks 403 (ops.cpp status_for), not the 400 of a
  // bad ask: the project is known, the layout simply cannot host issues.
  FLEET_CHECK_EQ(list.status, 403);
  FLEET_CHECK(msg_of(list).find("stands bare") != std::string::npos);
}

} // namespace