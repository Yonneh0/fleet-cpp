// src/tests/test_projectsvc_builds.cpp — the pins the phase-H build doors answer to.
//
// THE LAW OF THIS FILE (same as test_projectsvc.cpp and test_projectsvc_pulls.cpp):
// every pin asserts an EMITTED string or an EMITTED record, never an intention.
// A run record is only proven by the transcript the child actually wrote, the
// exit code the wait actually reaped, and the state the store actually saved.
// The store shape is spec §5.6/§7: <repo>/ols/builds.json, ols/builds-logs/
// <runid>.log, ols/worktrees/build-*, ols/builds-artifacts/<runid>/ — the same
// `ols/` rider issues and pulls wrote.
//
// Suite root: builds_ (case names via FLEET_CASE(builds, ...)).

#include "servers/projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/test.hpp"

#include "gitcore/objects.h"
#include "gitcore/refs.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace projsvc = fleet::projsvc;
namespace gc = ols::gitcore;

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/bld-" + tag) {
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

// One root commit over one file, written object-by-object through gitcore's
// own writers (looseObjectWrite / treeSerialize / commitSerialize — the same
// calls test_projectsvc_pulls.cpp's make_commit makes, only narrower: one
// file, no parents, no tag chain to carry).
std::string one_commit(const std::string& gitdir, const std::string& file,
                       const std::string& content, std::int64_t secs) {
  std::string why;
  gc::ObjectId blob_id;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Blob, content, blob_id, why))
    FLEET_CHECK(false);
  gc::TreeEntry e;
  e.name = file;
  e.mode = "100644";
  e.id = blob_id;
  gc::TreeObject t;
  t.entries.push_back(e);
  std::string tree_content;
  if (!gc::treeSerialize(t, tree_content, why))
    FLEET_CHECK(false);
  gc::ObjectId tree_id;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Tree, tree_content, tree_id, why))
    FLEET_CHECK(false);
  gc::CommitObject c;
  c.tree = tree_id;
  c.author = gc::Person{"Tester", "tester@fleet.invalid", secs, "+0000"};
  c.committer = c.author;
  c.message = "seed at " + std::to_string(secs);
  std::string commit_content;
  if (!gc::commitSerialize(c, commit_content, why))
    FLEET_CHECK(false);
  gc::ObjectId commit_id;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Commit, commit_content, commit_id,
                            why))
    FLEET_CHECK(false);
  return commit_id.to_hex();
}

// A BARE studio repo: the gitdir IS the project dir, exactly how the board's
// own projects stand (spec D-4). The builds doors materialize their worktrees
// under ols/worktrees/ through gitcore, so a bare repo is the real case, not
// an edge.
struct BareRepo {
  Scratch scratch;
  std::string dir; // the bare gitdir itself
  std::string main_oid;
  explicit BareRepo(const std::string& tag) : scratch(tag) {
    dir = scratch.base + "/bare.git";
    std::error_code ec;
    fs::create_directories(dir, ec);
    FLEET_CHECK(gc::initBare(dir, "main"));
    main_oid = one_commit(dir, "file.txt", "alpha\nbeta\ngamma\n", 3000);
    gc::Repository r(dir);
    FLEET_CHECK(r.writeLooseRef("refs/heads/main", gc::ObjectId(main_oid)));
    gc::ObjectId back;
    FLEET_CHECK(r.resolveRef("refs/heads/main", back) == gc::RefStatus::Ok);
    FLEET_CHECK(back.to_hex() == main_oid);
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

// Add one definition; the case pinning the add asserts on the answer itself.
Resp add_def(int port, const std::string& id, const std::string& body) {
  return api_post(port, "/api/project/builds?id=" + id, body);
}

// Run one definition and hand back the job id the 202 carries.
std::string run_def(int port, const std::string& id, const std::string& name,
                    const std::string& ref = "main") {
  std::string body = "{\"name\":\"" + name + "\"";
  if (!ref.empty())
    body += ",\"ref\":\"" + ref + "\"";
  body += "}";
  const Resp r = api_post(port, "/api/project/builds/run?id=" + id, body);
  FLEET_CHECK_EQ(r.status, 202);
  FLEET_CHECK_EQ(str_at(r.body, "state"),
                 "queued"); // the 202 answer itself, before any thread moves
  const std::string job = str_at(r.body, "job_id");
  FLEET_CHECK(job.rfind("build-", 0) == 0);
  return job;
}

// Poll run/get until the record leaves the named states (or the budget runs
// out) and hand back the state it settled at.
std::string wait_state(int port, const std::string& id, const std::string& run_id,
                       const std::string& not_states, int budget_ms) {
  const auto t0 = std::chrono::steady_clock::now();
  std::string state;
  while (
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count() < budget_ms) {
    const Resp r = api_get(port, "/api/project/builds/run/get?id=" + id + "&run=" + run_id);
    if (r.status == 200) {
      const fleet::Json* jr = r.body.find("run");
      if (jr != nullptr && jr->is_object()) {
        state = str_at(*jr, "state");
        if (not_states.find(state) == std::string::npos)
          return state;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return state;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. the run door answers the house job shape, and the record it starts proves
//    it: 202, a job_id in the build- shape, the head oid the run materialized,
//    and a transcript the child really wrote.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_run_door_answers_202_with_the_job_shape_and_the_record_proves_it) {
  Harness h("shape");
  h.start();
  BareRepo repo("shape");
  const std::string id = add_project(h, repo.dir, "builds-shape");
  const Resp added =
      add_def(h.port, id, R"({"verb":"add","name":"hello","command":"echo hello-builds"})");
  FLEET_CHECK_EQ(added.status, 200);
  FLEET_CHECK_EQ(code_of(added), "OK");
  const std::string job = run_def(h.port, id, "hello");
  const Resp first = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  FLEET_CHECK_EQ(first.status, 200);
  // The state right after the 202 is a race (the runner may have moved it on);
  // the record's stable fields are what the first read pins.
  const fleet::Json* jr = first.body.find("run");
  FLEET_CHECK(jr != nullptr && jr->is_object());
  FLEET_CHECK_EQ(str_at(*jr, "def"), "hello");
  FLEET_CHECK_EQ(str_at(*jr, "head_oid"), repo.main_oid);
  FLEET_CHECK_EQ(str_at(*jr, "ref"), "main");
  FLEET_CHECK(!str_at(*jr, "log").empty());
  const std::string settled = wait_state(h.port, id, job, "queued,running", 15000);
  FLEET_CHECK_EQ(settled, "done");
  const Resp after = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  FLEET_CHECK_EQ(after.status, 200);
  const fleet::Json* ar = after.body.find("run");
  FLEET_CHECK(ar != nullptr && ar->is_object());
  FLEET_CHECK_EQ(str_at(*ar, "state"), "done");
  FLEET_CHECK_EQ(int_at(*ar, "exit"), 0);
  FLEET_CHECK(int_at(*ar, "duration_ms") >= 0);
  FLEET_CHECK(!str_at(*ar, "finished_at").empty());
  FLEET_CHECK(after.raw.find("hello-builds") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 2. a non-zero exit is FAILED, not done: the record carries the code the
//    child actually reaped.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, a_nonzero_exit_marks_the_run_failed_and_carries_the_code) {
  Harness h("failed");
  h.start();
  BareRepo repo("failed");
  const std::string id = add_project(h, repo.dir, "builds-failed");
  FLEET_CHECK_EQ(add_def(h.port, id, R"({"verb":"add","name":"bad","command":"exit 3"})").status,
                 200);
  const std::string job = run_def(h.port, id, "bad");
  const std::string settled = wait_state(h.port, id, job, "queued,running", 15000);
  FLEET_CHECK_EQ(settled, "failed");
  const Resp r = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  const fleet::Json* jr = r.body.find("run");
  FLEET_CHECK(jr != nullptr);
  FLEET_CHECK_EQ(int_at(*jr, "exit"), 3);
}

// ---------------------------------------------------------------------------
// 3. the wall answers TIMEOUT: a run that outlives its timeout_s is killed
//    and recorded as such, not left running and not called done.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_timeout_wall_marks_the_run_timeout) {
  Harness h("timeout");
  h.start();
  BareRepo repo("timeout");
  const std::string id = add_project(h, repo.dir, "builds-timeout");
  FLEET_CHECK_EQ(
      add_def(h.port, id, R"({"verb":"add","name":"slow","command":"sleep 30","timeout_s":1})")
          .status,
      200);
  const std::string job = run_def(h.port, id, "slow");
  const std::string settled = wait_state(h.port, id, job, "queued,running", 12000);
  FLEET_CHECK_EQ(settled, "timeout");
}

// ---------------------------------------------------------------------------
// 4. the kill door ends a RUNNING run: the record says killed, and the same
//    door on an ended run refuses by naming the fact.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_kill_door_ends_a_running_run_and_refuses_an_ended_one) {
  Harness h("kill");
  h.start();
  BareRepo repo("kill");
  const std::string id = add_project(h, repo.dir, "builds-kill");
  FLEET_CHECK_EQ(
      add_def(h.port, id, R"({"verb":"add","name":"nap","command":"sleep 30","timeout_s":60})")
          .status,
      200);
  const std::string job = run_def(h.port, id, "nap");
  const std::string running = wait_state(h.port, id, job, "queued", 8000);
  FLEET_CHECK_EQ(running, "running");
  const Resp killed =
      api_post(h.port, "/api/project/builds/run/kill?id=" + id + "&run=" + job, "{}");
  FLEET_CHECK_EQ(killed.status, 200);
  FLEET_CHECK_EQ(code_of(killed), "OK");
  const std::string settled = wait_state(h.port, id, job, "queued,running", 8000);
  FLEET_CHECK_EQ(settled, "killed");
  const Resp again =
      api_post(h.port, "/api/project/builds/run/kill?id=" + id + "&run=" + job, "{}");
  FLEET_CHECK(quartet_ok(again));
  FLEET_CHECK(again.raw.find("not in flight") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 5. the name law refuses out loud: every bad name answers the quartet, and
//    the wire carries the name that was refused.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_name_law_refuses_by_name) {
  Harness h("names");
  h.start();
  BareRepo repo("names");
  const std::string id = add_project(h, repo.dir, "builds-names");
  const std::vector<std::string> bad = {"a/b",  "..", "-lead", "sp ace", std::string(65, 'x'),
                                        "qu?ot"};
  for (const std::string& name : bad) {
    const std::string body = R"({"verb":"add","name":")" + name + R"(","command":"echo x"})";
    const Resp r = add_def(h.port, id, body);
    FLEET_CHECK(quartet_ok(r));
    FLEET_CHECK(r.raw.find("not a build name") != std::string::npos);
  }
  const Resp empty = add_def(h.port, id, R"({"verb":"add","command":"echo x"})");
  FLEET_CHECK(quartet_ok(empty));
  FLEET_CHECK(empty.raw.find("no name") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 6. unknown fields are named, not swallowed; parallel-on-reuse refuses with
//    the spec's words.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, unknown_fields_are_named_and_parallel_on_reuse_refuses) {
  Harness h("shape");
  h.start();
  BareRepo repo("shape");
  const std::string id = add_project(h, repo.dir, "builds-shape2");
  const Resp bogus =
      add_def(h.port, id, R"({"verb":"add","name":"b1","command":"echo x","bogus":1})");
  FLEET_CHECK(quartet_ok(bogus));
  FLEET_CHECK(bogus.raw.find("bogus") != std::string::npos);
  const Resp par = add_def(
      h.port, id,
      R"({"verb":"add","name":"b2","command":"echo x","parallel":true,"worktree":"reuse"})");
  FLEET_CHECK(quartet_ok(par));
  FLEET_CHECK(par.raw.find("parallel") != std::string::npos);
  const Resp badverb = add_def(h.port, id, R"({"verb":"frobnicate","name":"b3"})");
  FLEET_CHECK(quartet_ok(badverb));
  FLEET_CHECK(badverb.raw.find("frobnicate") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 7. the env law: a key no .env carries refuses BY NAME, and once the .env
//    stands, the value rides to the child without ever echoing into the
//    record. The child sees its key under BOTH shells' syntax: the runner
//    hands env rows to the child as an lpEnvironment block (projectsvc.cpp:8991-9002)
//    that never rides the cmd.exe line (:9010), so the Windows branch asks for
//    %TOKEN% where the POSIX branch asks for $TOKEN — the ride law is the pin,
//    the spelling is the platform's. (The `set`-statement fold this note once
//    described was removed: cmd expanded %TOKEN% at parse time, before the same
//    line's `set` ran.)
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_env_law_refuses_by_name_and_then_rides_to_the_child) {
  Harness h("env");
  h.start();
  BareRepo repo("env");
  const std::string id = add_project(h, repo.dir, "builds-env");
#if defined(_WIN32)
  const std::string ask = "echo %TOKEN%";
#else
  const std::string ask = "echo $TOKEN";
#endif
  FLEET_CHECK_EQ(add_def(h.port, id,
                         R"({"verb":"add","name":"ee","command":")" + ask +
                             R"(","env":[{"var":"TOKEN","envKey":"MISSING_KEY_XYZ"}]})")
                     .status,
                 200);
  const Resp refused =
      api_post(h.port, "/api/project/builds/run?id=" + id, R"({"name":"ee","ref":"main"})");
  FLEET_CHECK(refused.status != 200 && refused.status != 202);
  FLEET_CHECK(refused.raw.find("MISSING_KEY_XYZ") != std::string::npos);
  write_file(fs::path(repo.dir) / ".env", "MISSING_KEY_XYZ=carrier-pigeon\n");
  const std::string job = run_def(h.port, id, "ee");
  const std::string settled = wait_state(h.port, id, job, "queued,running", 15000);
  FLEET_CHECK_EQ(settled, "done");
  const Resp r = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  FLEET_CHECK(r.raw.find("carrier-pigeon") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 8. the runs list filters by def and state, and the since-offset read hands
//    back exactly the tail the byte count names.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, runs_filter_and_the_since_offset_read) {
  Harness h("runs");
  h.start();
  BareRepo repo("runs");
  const std::string id = add_project(h, repo.dir, "builds-runs");
  FLEET_CHECK_EQ(
      add_def(h.port, id, R"({"verb":"add","name":"lf","command":"echo line-one"})").status, 200);
  const std::string job = run_def(h.port, id, "lf");
  FLEET_CHECK_EQ(wait_state(h.port, id, job, "queued,running", 15000), "done");
  const Resp both = api_get(h.port, "/api/project/builds/runs?id=" + id + "&def=lf&state=done");
  FLEET_CHECK_EQ(both.status, 200);
  FLEET_CHECK(int_at(both.body, "matched") >= 1);
  const Resp none = api_get(h.port, "/api/project/builds/runs?id=" + id + "&def=lf&state=nope");
  FLEET_CHECK_EQ(int_at(none.body, "matched"), 0);
  const Resp full = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  const std::string log_all = str_at(full.body, "log");
  FLEET_CHECK(!log_all.empty());
  const std::size_t cut = log_all.size() - 3;
  const Resp tail = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job +
                                        "&since=" + std::to_string(cut));
  FLEET_CHECK_EQ(str_at(tail.body, "log"), log_all.substr(cut));
  FLEET_CHECK_EQ(int_at(tail.body, "log_offset"), static_cast<std::int64_t>(cut));
}

// ---------------------------------------------------------------------------
// 9. the definition surface: get answers the whole definition with its runs,
//    remove takes it, and every ask after the removal refuses BY NAME.
// ---------------------------------------------------------------------------
FLEET_CASE(builds, the_definition_surface_gets_answers_and_removes_taken) {
  Harness h("defs");
  h.start();
  BareRepo repo("defs");
  const std::string id = add_project(h, repo.dir, "builds-defs");
  FLEET_CHECK_EQ(
      add_def(h.port, id, R"({"verb":"add","name":"wd","command":"echo wd","timeout_s":5})").status,
      200);
  const Resp got = api_get(h.port, "/api/project/builds/get?id=" + id + "&name=wd");
  FLEET_CHECK_EQ(got.status, 200);
  const fleet::Json* jd = got.body.find("definition");
  FLEET_CHECK(jd != nullptr && jd->is_object());
  FLEET_CHECK_EQ(str_at(*jd, "command"), "echo wd");
  FLEET_CHECK_EQ(int_at(*jd, "timeout_s"), 5);
  const Resp upd = add_def(h.port, id, R"({"verb":"update","name":"wd","timeout_s":9})");
  FLEET_CHECK_EQ(upd.status, 200);
  const Resp got2 = api_get(h.port, "/api/project/builds/get?id=" + id + "&name=wd");
  FLEET_CHECK_EQ(int_at(*got2.body.find("definition"), "timeout_s"), 9);
  const Resp gone =
      api_post(h.port, "/api/project/builds?id=" + id, R"({"verb":"remove","name":"wd"})");
  FLEET_CHECK_EQ(gone.status, 200);
  const Resp after = api_get(h.port, "/api/project/builds/get?id=" + id + "&name=wd");
  FLEET_CHECK(after.status != 200);
  FLEET_CHECK(after.raw.find("wd") != std::string::npos);
  const Resp run_ghost =
      api_post(h.port, "/api/project/builds/run?id=" + id, R"({"name":"ghost","ref":"main"})");
  FLEET_CHECK(run_ghost.status != 200 && run_ghost.status != 202);
  FLEET_CHECK(run_ghost.raw.find("ghost") != std::string::npos);
}

// ===========================================================================
// B3-U3 build-door thread hygiene. These pins live in their own suite
// (`buildhygiene`) so the hygiene contract is separately filterable and cannot
// collide with the `builds` door-behaviour suite above (FILTER=builds never
// reaches them, FILTER=buildhygiene never reaches `builds`). The harness above
// is reused as-is.
// ===========================================================================

// ---------------------------------------------------------------------------
// 1. the run-record shape is whole. This is the regression guard for the
//    thread-hygiene change: tracked-and-joined runners must not drop a field
//    the record wire promises. Predicted GREEN from birth — the shape already
//    stands; the pin exists so the change cannot silently alter it.
// ---------------------------------------------------------------------------
FLEET_CASE(buildhygiene, the_run_record_shape_is_whole_so_tracked_runners_cannot_drop_a_field) {
  Harness h("shapeguard");
  h.start();
  BareRepo repo("shapeguard");
  const std::string id = add_project(h, repo.dir, "builds-shapeguard");
  FLEET_CHECK_EQ(
      add_def(h.port, id, R"({"verb":"add","name":"hello","command":"echo hi"})").status, 200);
  const std::string job = run_def(h.port, id, "hello");
  const std::string settled = wait_state(h.port, id, job, "queued,running", 15000);
  FLEET_CHECK_EQ(settled, "done");
  const Resp r = api_get(h.port, "/api/project/builds/run/get?id=" + id + "&run=" + job);
  FLEET_CHECK_EQ(r.status, 200);
  const fleet::Json* jr = r.body.find("run");
  FLEET_CHECK(jr != nullptr && jr->is_object());
  FLEET_CHECK_EQ(str_at(*jr, "id"), job);
  FLEET_CHECK_EQ(str_at(*jr, "def"), "hello");
  FLEET_CHECK_EQ(str_at(*jr, "head_oid"), repo.main_oid);
  FLEET_CHECK_EQ(str_at(*jr, "ref"), "main");
  FLEET_CHECK_EQ(str_at(*jr, "state"), "done");
  FLEET_CHECK_EQ(int_at(*jr, "exit"), 0);
  FLEET_CHECK(int_at(*jr, "duration_ms") >= 0);
  FLEET_CHECK(!str_at(*jr, "started_at").empty());
  FLEET_CHECK(!str_at(*jr, "finished_at").empty());
  FLEET_CHECK(!str_at(*jr, "log").empty());
  const fleet::Json* ja = jr->find("artifacts");
  FLEET_CHECK(ja != nullptr && ja->is_array());
  const fleet::Json* jtr = jr->find("truncated");
  FLEET_CHECK(jtr != nullptr && jtr->is_bool());
}

// ---------------------------------------------------------------------------
// 2. the cross-project ceiling refuses with a worded QueueFull. Fill the
//    ceiling with parallel+fresh runs that hold their slots (sleep), then one
//    ask past it must be refused — not queued — with the house quartet, the
//    QUEUE_FULL code, 503, and a message that names the ceiling. RED until the
//    cap lands (the over-cap ask is answered 202 today), GREEN after.
// ---------------------------------------------------------------------------
FLEET_CASE(buildhygiene, the_live_build_ceiling_refuses_with_a_worded_queue_full) {
  Harness h("cap");
  h.start();
  BareRepo repo("cap");
  const std::string id = add_project(h, repo.dir, "builds-cap");
  // parallel+fresh so the fills run beside one another (the per-project run_mu
  // would otherwise serialise them and stretch the case); sleep holds each slot.
  FLEET_CHECK_EQ(add_def(h.port, id,
                         R"({"verb":"add","name":"nap","command":"sleep 2","parallel":true})")
                     .status,
                 200);
  for (std::int32_t i = 0; i < projsvc::kBuildsLiveCap; ++i) {
    const std::string job = run_def(h.port, id, "nap"); // asserts 202 + queued
    FLEET_CHECK(!job.empty());
  }
  // The ask one past the ceiling: refused, worded, QUEUE_FULL, 503.
  const Resp over =
      api_post(h.port, "/api/project/builds/run?id=" + id, R"({"name":"nap","ref":"main"})");
  FLEET_CHECK(over.status != 200 && over.status != 202); // refused, not queued
  FLEET_CHECK(quartet_ok(over)); // code/message/detail/hint all present
  FLEET_CHECK_EQ(code_of(over), "QUEUE_FULL");
  FLEET_CHECK_EQ(over.status, 503);
  // B7f pin hardening (suggestion 5): lock the FULL worded shape, not just the word
  // "ceiling" — the ceiling clause, the live-count clause, and the emitted count
  // digit must all be present, so a future edit cannot drop the live count.
  const std::string over_msg = msg_of(over);
  FLEET_CHECK(over_msg.find("ceiling") != std::string::npos);                   // names the ceiling
  FLEET_CHECK(over_msg.find("live") != std::string::npos);                      // names the live runs
  FLEET_CHECK(over_msg.find_first_of("0123456789") != std::string::npos);       // emits the count
}