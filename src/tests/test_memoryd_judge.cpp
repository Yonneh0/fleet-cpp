// src/tests/test_memoryd_judge.cpp — the judge half of the drain (PLAN item 4).
//
// The drain's ingest half applies `claim` (through memory_write, the store) and
// `session_delta` (the sessions side-table). research_note / fuel are the
// extraction lane's, and that lane is the judge (P4). This pack pins the judge
// half of the drain: a drained extraction-lane entry REACHES the judge, the
// judge RUNS on it, and the answer it produces is the measured absence — no
// runner window stands in this process, so no verdict is invented (G9: "judge
// verdicts queue and drain; nothing is ever faked") and the entry stays queued
// for the judge window. The prefix law is unchanged by the handoff: stop at the
// first entry the drain cannot apply, apply NOTHING behind it, remove NOTHING,
// and name the reason.
//
// Fixture roots are `t_memjudge_*`, which cannot collide with the other memd
// packs' roots (test_memd_drain.cpp `t_memdd_*`, test_memd_sessions.cpp
// `t_memsess_*`, test_memoryd.cpp `t_memd_*`, test_memoryd_boundary.cpp
// `t_memdb_*`).
//
// Case count: 2, counted by anchoring on the registration syntax (^FLEET_CASE)
// — a comment naming a count is not a registration. Suite name `memjudge` is
// checked against every existing suite name: no existing suite contains it and
// it contains none of theirs, so `FILTER=memjudge` matches exactly these cases
// (a zero-match filter is a FAILURE, never a pass).

#include "servers/memoryd_svc.hpp"

#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace fsx = std::filesystem;

namespace fleet::memd {
namespace {

// ---- fixture helpers (builders only) --------------------------------------

void cleanup_judge(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

#if defined(_WIN32)
constexpr const char* kDevNullJ = "nul";
#else
constexpr const char* kDevNullJ = "/dev/null";
#endif

bool init_store_judge(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  if (ec)
    return false;
  return std::system(
             (std::string("git init \"") + root + "/store\" >" + kDevNullJ + " 2>&1").c_str()) == 0;
}

SvcConfig make_judge_cfg(const std::string& root, std::uint64_t queue_max) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = queue_max;
  return c;
}

Json jobj(std::vector<Json::Pair> m) { return Json::make_object(std::move(m)); }
Json jstr(std::string s) { return Json::make_string(std::move(s)); }

Json ingest_body(const std::string& kind, const std::string& actor, const Json& payload) {
  return jobj({{"kind", jstr(kind)}, {"actor", jstr(actor)}, {"payload", payload}});
}

// Read one field of the drain's own measurement. A missing field is a fixture
// failure, so it is asserted as an int compare against a value that cannot occur.
std::uint64_t field_u(const Json& out, const std::string& key) {
  const Json* f = out.find(key);
  if (!f || !f->is_number())
    return 0xFFFFFFFFu;
  return static_cast<std::uint64_t>(f->as_uint64());
}

std::string field_s(const Json& out, const std::string& key) {
  const Json* f = out.find(key);
  if (!f)
    return "<missing>";
  if (f->is_null())
    return "";
  if (!f->is_string())
    return "<not-a-string>";
  return f->as_string();
}

// A bool field that is missing or not a bool reads as `fallback`, so the case
// fails loudly instead of dereferencing null.
bool field_bool(const Json& j, const std::string& key, bool fallback) {
  const Json* f = j.find(key);
  if (!f || !f->is_bool())
    return fallback;
  return f->as_bool();
}

// The queue file is the truth of what is queued; depth() is a claim about it.
bool queue_file_lines(const std::string& root, std::vector<std::string>& lines) {
  return fleet::store::read_lines(root + "/state/pending.jsonl", lines).ok();
}

// The depth as the service reports it (the same channel the /status card and the
// board read), so the test never reaches a private member.
std::uint64_t live_depth(Service& svc) {
  const Json st = svc.status_json();
  const Json* q = st.find("queue");
  if (!q)
    return 0xFFFFFFFFull;
  return field_u(*q, "depth");
}

// ---- the judge half's measurement -----------------------------------------

FLEET_CASE(memjudge, the_judge_runs_on_a_drained_event) {
  // The live no-consumer head, pinned at the judge: research_note reaches the
  // judge, the judge RUNS on it, and the answer it produces is the measured
  // absence — no runner window stands, so nothing is judged and no verdict is
  // invented. The entry stays queued for the judge window and stopped_at names
  // the judge's answer; the prefix law is unchanged (nothing applied behind the
  // judged head, nothing removed).
  const std::string root = "t_memjudge_note";
  cleanup_judge(root);
  FLEET_CHECK(init_store_judge(root));
  Service svc(make_judge_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing_out;
  FLEET_CHECK(svc.ingest(ingest_body("research_note", "t-fleet",
                                     jobj({{"text", jstr("a note the judge must answer")}}))
                             .dump(),
                         ing_out)
                  .ok());
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  // The drained event REACHED the judge: the answer carries the judge's
  // measurement, not the old dead-end that only named the kind.
  const Json* j = out.find("judge");
  FLEET_CHECK(j != nullptr);
  FLEET_CHECK(j->is_object());
  FLEET_CHECK(field_s(*j, "kind") == "research_note");
  // The judge RAN on it.
  FLEET_CHECK(field_bool(*j, "ran", false));
  // And its answer is the measured absence: nothing was judged — no runner
  // window stands — and the verdict says so in words. No byte is invented.
  FLEET_CHECK(!field_bool(*j, "judged", true));
  const std::string verdict = field_s(*j, "verdict");
  FLEET_CHECK(verdict.find("no runner") != std::string::npos);
  // The prefix law holds under the judge handoff: nothing applied, the entry
  // stays queued and visible, and stopped_at names the judge and its verdict.
  FLEET_CHECK_EQ(field_u(out, "attempted"), 1u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 1u);
  FLEET_CHECK_EQ(live_depth(svc), 1u);
  std::vector<std::string> lines;
  FLEET_CHECK(queue_file_lines(root, lines));
  FLEET_CHECK_EQ(lines.size(), 1u);
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("research_note") != std::string::npos);
  FLEET_CHECK(why.find("judge") != std::string::npos);
  FLEET_CHECK(why.find(verdict) != std::string::npos);
  cleanup_judge(root);
}

FLEET_CASE(memjudge, the_judge_runs_on_a_drained_fuel_entry) {
  // fuel is the other extraction-lane kind /ingest accepts, and the hpp names
  // the judge as the one that would produce verdict ("fuel | verdict were the
  // P3-OQ-04 staged-vocab names ... the P4 judge would be one"). The same
  // judge handoff must reach it: the drain must not leave fuel at a "no
  // consumer" dead-end while research_note gets the judge. Same laws: the
  // judge runs, its answer is the measured absence, the entry stays queued.
  const std::string root = "t_memjudge_fuel";
  cleanup_judge(root);
  FLEET_CHECK(init_store_judge(root));
  Service svc(make_judge_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing_out;
  FLEET_CHECK(
      svc.ingest(ingest_body("fuel", "t-fleet", jobj({{"text", jstr("fuel bytes for the judge")}}))
                     .dump(),
                 ing_out)
          .ok());
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  const Json* j = out.find("judge");
  FLEET_CHECK(j != nullptr);
  FLEET_CHECK(j->is_object());
  FLEET_CHECK(field_s(*j, "kind") == "fuel");
  FLEET_CHECK(field_bool(*j, "ran", false));
  FLEET_CHECK(!field_bool(*j, "judged", true));
  const std::string verdict = field_s(*j, "verdict");
  FLEET_CHECK(verdict.find("no runner") != std::string::npos);
  FLEET_CHECK_EQ(field_u(out, "attempted"), 1u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 1u);
  FLEET_CHECK_EQ(live_depth(svc), 1u);
  std::vector<std::string> lines;
  FLEET_CHECK(queue_file_lines(root, lines));
  FLEET_CHECK_EQ(lines.size(), 1u);
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("fuel") != std::string::npos);
  FLEET_CHECK(why.find("judge") != std::string::npos);
  FLEET_CHECK(why.find(verdict) != std::string::npos);
  cleanup_judge(root);
}

} // namespace
} // namespace fleet::memd