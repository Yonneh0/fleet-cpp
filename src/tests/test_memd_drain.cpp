// src/tests/test_memd_drain.cpp — the D1 ingest-queue drain (PLAN §5b, RQ-5
// recommendation (ii): "wire it, test it, and stop — the next question is
// empirical, not a design fork. Cases assert that a drained queue's depth
// actually decreases").
//
// WHY A THIRD memd TU (disclosed, never silent): the drain had ZERO cases when it
// landed — commit 8e754bb added the wiring and the runtime log line, and named the
// semantics as still blocked by RQ-5. So this pack is the first time the D1 law is
// asserted at all. Fixture roots are `t_memdd_*`, which cannot collide with
// test_memoryd.cpp's `t_memd_*` or test_memoryd_boundary.cpp's `t_memdb_*`.
//
// What is asserted, in the plan's own words:
//   * prefix replay in order, stop at the FIRST entry that cannot be applied;
//   * ONLY the applied prefix is removed — an entry is never dropped because it
//     was not applied, and a bad head stays visible;
//   * depth actually decreases by exactly what was applied (the plan's acceptance
//     test for the fix), and the queue file on disk agrees with depth();
//   * every call answers with its measurement — a drain that applied nothing says
//     attempted/applied/depth_after and names where it stopped. The zero-batch
//     call is the case that used to answer `null` (the silent-success shape).
//
// The semantic question this pack deliberately does NOT settle — "is re-applying a
// queued claim the right move?" — is RQ-5 and stays open (RULING 9: "model output
// may never re-enter a writer without a ruling"). Nothing here asserts that a
// replayed claim must or must not be deduplicated against the live store.
//
// Counted-cases law honored: explicit assertions, none minted inside a loop;
// JSON numbers are read through as_uint64() and compared to named locals.

#include "servers/memoryd_svc.hpp"

#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdint>
#include <cstdio> // std::fopen - the open handle that forces the rename refusal
#include <cstdlib>
#ifndef _WIN32
#include <unistd.h> // geteuid - the refusal case below skips when it runs as uid 0
#endif
#include <filesystem>
#include <string>
#include <vector>

namespace fsx = std::filesystem;

namespace fleet::memd {
namespace {

// ---- fixture helpers (builders only) --------------------------------------

void cleanup_drain(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

#if defined(_WIN32)
constexpr const char* kDevNullD = "nul";
#else
constexpr const char* kDevNullD = "/dev/null";
#endif

bool init_store_drain(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  if (ec)
    return false;
  return std::system(
             (std::string("git init \"") + root + "/store\" >" + kDevNullD + " 2>&1").c_str()) == 0;
}

SvcConfig make_drain_cfg(const std::string& root, std::uint64_t queue_max) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = queue_max;
  return c;
}

Json dobj(std::vector<Json::Pair> m) { return Json::make_object(std::move(m)); }
Json dstr(std::string s) { return Json::make_string(std::move(s)); }

Json claim_payload(const std::string& claim_id, const std::string& text) {
  return dobj({{"claim_id", dstr(claim_id)},
               {"text", dstr(text)},
               {"scope", dstr("fleet")},
               {"source", dobj({{"kind", dstr("doc")},
                                {"ref", dstr("t-drain.md")},
                                {"quote", dstr("the quote law needs a quote")}})}});
}

Json ingest_body(const std::string& kind, const std::string& actor, const Json& payload) {
  return dobj({{"kind", dstr(kind)}, {"actor", dstr(actor)}, {"payload", payload}});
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

// Restores a directory's mode on EVERY exit path, to the mode it had BEFORE the force
// armed this guard — captured at construction, never hard-coded. The checks in this
// suite THROW (src/core/test.hpp:59-65), so a plain "chmod back" line written after the
// assertions does not run when one of them fails — and a scratch dir left at 0500 cannot
// be walked or removed, so the NEXT run's cleanup fails and the case dies at its first
// ingest for a reason unrelated to what it tests. Measured the hard way on the NUC
// 2026-12-04: a build chain killed mid-case left t_memdd_rename_refused/state at
// dr-x------ and the case began failing at svc.ingest. Measured a second time
// 2026-12-12: the 07:33 root gate-full run aborted the case mid-flight and left the
// queue dir behind for the next non-root run to die on. The destructor runs during
// unwinding — every exit path from the force to the end of the case passes through it —
// so the tree is walkable again either way; its error_code is ignored on purpose — a
// failed restore is strictly worse news than whatever is already unwinding. The case
// body additionally re-stats the dir after the last assertion and pins the mode back to
// the captured one, so a force that left it elsewhere fails loudly here instead of
// leaking into the next run.
struct DirWriteRestore {
  std::string dir;
  fsx::perms before; // the mode captured before the force; restored on every exit path
  std::error_code ec;
  ~DirWriteRestore() { fsx::permissions(dir, before, ec); }
};

// The claim id a successful memory_write returned: §4 L105 "success RETURNS claim_id" —
// but the id rides structuredContent.claim_id, NOT content[0].text, which carries a human
// sentence. Measured on the run-02 tree 2026-12-04: text = "asserted c-670ed00e36 into
// events/events-2026-12-04.jsonl (event c-670ed00e35)" — 78 chars, and store::id_valid
// (store.cpp:254-261) wants exactly `c-` + 10 hex — while the same reply's
// structuredContent.claim_id = "c-670ed00e36", 12 chars, valid. The service recorded this
// exact mistake in its own queue path (memoryd_svc.cpp:2846-2851): reading the top level
// "made applied stay 0 forever, so the queue never drained... Observe the channel the
// writer actually answers on". This file's first reader took the prose, so op=flag was
// handed a sentence, the service refused it (memoryd_svc.cpp:1400-1404), the queue stayed
// empty, and the drain case below measured attempted=0 against an expected 1.
std::string written_claim_id(const Json& out) {
  const Json* sc = out.find("structuredContent");
  if (sc == nullptr || !sc->is_object())
    return "";
  const Json* cid = sc->find("claim_id");
  if (cid == nullptr || !cid->is_string())
    return "";
  return cid->as_string();
}

Json write_assert_args(const std::string& text) {
  return dobj({{"op", dstr("assert")},
               {"text", dstr(text)},
               {"scope", dstr("fleet")},
               {"source", dobj({{"kind", dstr("doc")},
                                {"ref", dstr("t-drain.md")},
                                {"quote", dstr("the quote law needs a quote")}})}});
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

// ---- the drain's measurement ---------------------------------------------

FLEET_CASE(memd, drain_zero_batch_answers_with_its_measurement) {
  // The bug class: a call that applied nothing used to answer `null` — the caller
  // (memoryd's own startup drain) printed that as the whole story.
  const std::string root = "t_memdd_zero_batch";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const Result r = svc.drain_pending(0, out);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(out.is_object());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 0u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK(!field_s(out, "stopped_at").empty());
  cleanup_drain(root);
}

FLEET_CASE(memd, drain_empty_queue_reports_the_empty_measurement) {
  const std::string root = "t_memdd_empty_queue";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const Result r = svc.drain_pending(64, out);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 0u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 0u);
  FLEET_CHECK(out.find("stopped_at") != nullptr);
  cleanup_drain(root);
}

// ---- replay, stop-at-first-failure, and what gets removed -----------------

FLEET_CASE(memd, drain_replays_queued_claims_and_depth_drops_exactly) {
  // The plan's acceptance test for the fix: a drained queue's depth ACTUALLY
  // decreases — and the file on disk agrees, not just the in-memory counter.
  const std::string root = "t_memdd_replay_two";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing_out;
  FLEET_CHECK(
      svc.ingest(ingest_body("claim", "t-fleet", claim_payload("c-aaaa000001", "drained claim one"))
                     .dump(),
                 ing_out)
          .ok());
  FLEET_CHECK(
      svc.ingest(ingest_body("claim", "t-fleet", claim_payload("c-aaaa000002", "drained claim two"))
                     .dump(),
                 ing_out)
          .ok());
  FLEET_CHECK_EQ(live_depth(svc), 2u);
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 2u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 2u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 0u);
  FLEET_CHECK_EQ(live_depth(svc), 0u);
  std::vector<std::string> lines;
  FLEET_CHECK(queue_file_lines(root, lines));
  FLEET_CHECK_EQ(lines.size(), 0u);
  // The service's own reported depth agrees with the queue's counter, and both
  // claims really landed - the drain is not a deletion service.
  FLEET_CHECK_EQ(live_depth(svc), 0u);
  const Json st = svc.status_json();
  const Json* tiers = st.find("tiers");
  FLEET_CHECK(tiers != nullptr);
  FLEET_CHECK_EQ(field_u(*tiers, "t1"), 2u);
  cleanup_drain(root);
}

FLEET_CASE(memd, drain_stops_at_the_first_entry_it_cannot_apply) {
  // [SF-2 2026-12-06 migration] This case used to pin session_delta at the head
  // as the no-consumer shape ("the drain's only consumer is claim"). SF-2 gave
  // session_delta a consumer — the sessions-table apply in drain_pending — so
  // the live no-consumer head is research_note/fuel: the extraction lane (P4)
  // still owns those, and that lane is the judge. The law asserted is
  // unchanged: stop at the first entry that cannot be applied, apply NOTHING
  // behind it, remove NOTHING, and name the reason.
  const std::string root = "t_memdd_stop_head";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing_out;
  FLEET_CHECK(svc.ingest(ingest_body("research_note", "t-fleet",
                                     dobj({{"text", dstr("a note with no consumer yet")}}))
                             .dump(),
                         ing_out)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("claim", "t-fleet",
                                     claim_payload("c-bbbb000001", "claim behind a note"))
                             .dump(),
                         ing_out)
                  .ok());
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 2u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 2u);
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("research_note") != std::string::npos);
  FLEET_CHECK_EQ(live_depth(svc), 2u);
  cleanup_drain(root);
}

FLEET_CASE(memd, drain_never_removes_more_than_it_applied) {
  // The entry-class defect this drain exists to end, asserted directly: an
  // un-applied entry in the MIDDLE must not be dropped, and the entries that
  // remain must still be the tail in order. One applied, two kept, depth exactly
  // two — and the file on disk holds exactly those two envelopes.
  const std::string root = "t_memdd_partial_prefix";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing_out;
  FLEET_CHECK(svc.ingest(ingest_body("claim", "t-fleet",
                                     claim_payload("c-cccc000001", "first claim applies"))
                             .dump(),
                         ing_out)
                  .ok());
  FLEET_CHECK(
      svc.ingest(ingest_body("claim", "t-fleet",
                             dobj({{"claim_id", dstr("c-cccc000002")}, {"scope", dstr("fleet")}}))
                     .dump(),
                 ing_out)
          .ok());
  FLEET_CHECK(
      svc.ingest(ingest_body("claim", "t-fleet", claim_payload("c-cccc000003", "third claim waits"))
                     .dump(),
                 ing_out)
          .ok());
  FLEET_CHECK_EQ(live_depth(svc), 3u);
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 3u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 1u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 2u);
  FLEET_CHECK_EQ(live_depth(svc), 2u);
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("memory_write did not answer") != std::string::npos);
  std::vector<std::string> lines;
  FLEET_CHECK(queue_file_lines(root, lines));
  FLEET_CHECK_EQ(lines.size(), 2u);
  cleanup_drain(root);
}

// ---- the /ingest kind law as it meets the fuel envelope (TASK B audit) ----------------

FLEET_CASE(memd, fuel_text_over_the_schema_bound_is_refused_before_anything_is_queued) {
  // The core/ingest builder measures only its own line bound (65536), so a 17 KiB text
  // reaches here. The queue is the authority for the per-kind text law:
  // memoryd_svc.cpp:2202-2207 compares payload.text against
  // schema.max_text_bytes (store.hpp:84, 16384) and refuses by name. Asserted here: the
  // refusal, the number it names, and that the queue is untouched - validation before side effect.
  const std::string root = "t_memdd_fuel_big_text";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const Result r = svc.ingest(
      ingest_body("fuel", "t-fleet", dobj({{"text", dstr(std::string(17 * 1024, 'x'))}})).dump(),
      out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(live_depth(svc), 0u);
  const std::string msg = field_s(out, "message");
  FLEET_CHECK(msg.find("16384") != std::string::npos);
  FLEET_CHECK(msg.find("fuel") != std::string::npos);
  // 16 KiB is the same shape at the other side of the bound: accepted, and one item.
  Json ok_out;
  FLEET_CHECK(
      svc.ingest(ingest_body("fuel", "t-fleet", dobj({{"text", dstr(std::string(16 * 1024, 'y'))}}))
                     .dump(),
                 ok_out)
          .ok());
  FLEET_CHECK_EQ(live_depth(svc), 1u);
  cleanup_drain(root);
}

FLEET_CASE(memd, fuel_same_sha_across_two_sessions_is_one_item) {
  // MEASURED law, and the honest answer to "is the dedup key collision-free for the
  // session field?": it is not. The key is (kind, payload.sha) - queue_.has_payload_string
  // at memoryd_svc.cpp:2013 (session_delta) and :2066 (fuel) - so the same fuel posted
  // under two different sessions is ONE item: the second push is refused and only the
  // first envelope stands. Whether the session label belongs in that key is a ruling
  // (it changes what a retry means), not something to decide quietly in a consumer.
  // Without a sha nothing is keyed at all, so two sessions DO get their own items -
  // which is exactly the "not idempotent" the hpp documents for that case.
  const std::string root = "t_memdd_fuel_two_sessions";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  const auto fuel_body = [&](const std::string& text, const std::string& sha,
                             const std::string& session) {
    std::vector<Json::Pair> p{{"text", dstr(text)}};
    if (!sha.empty())
      p.push_back({"sha", dstr(sha)});
    if (!session.empty())
      p.push_back({"session", dstr(session)});
    return ingest_body("fuel", "t-fleet", dobj(std::move(p)));
  };
  Json one;
  FLEET_CHECK(svc.ingest(fuel_body("same fuel", "a0b1c2d3e4f5", "sess-one").dump(), one).ok());
  FLEET_CHECK_EQ(live_depth(svc), 1u);
  Json two;
  const Result again = svc.ingest(fuel_body("same fuel", "a0b1c2d3e4f5", "sess-two").dump(), two);
  FLEET_CHECK(!again.ok());
  FLEET_CHECK_EQ(live_depth(svc), 1u); // the second session was NOT queued
  FLEET_CHECK(field_s(two, "detail").find("a0b1c2d3e4f5") != std::string::npos);
  // no sha: nothing is keyed, so both sessions do get their own item
  Json three;
  FLEET_CHECK(svc.ingest(fuel_body("no digest", "", "sess-three").dump(), three).ok());
  Json four;
  FLEET_CHECK(svc.ingest(fuel_body("no digest", "", "sess-four").dump(), four).ok());
  FLEET_CHECK_EQ(live_depth(svc), 3u);
  cleanup_drain(root);
}

FLEET_CASE(memd, drain_native_rule_head_is_not_applied) {
  // The other producer of a head the drain cannot consume is memoryd ITSELF:
  // memory_write op=flag queues kind="flag" with a null payload ("a model may not
  // flag directly", §4 L105 - rules apply it). That entry must stop the batch and
  // stay at the head. A drain that dropped it would answer "applied 0" and look
  // like success while the operator's queued action is gone.
  const std::string root = "t_memdd_rule_head";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  // The claim has to be LIVE before op=flag will queue anything, and its id is
  // machine-minted - so the fixture asserts it through the tool and reads the id
  // back from the reply, it never assumes what the mint returned.
  Json wout;
  svc.call_tool("memory_write", write_assert_args("claim to be flagged"), wout);
  const std::string cid = written_claim_id(wout);
  FLEET_CHECK(!cid.empty());
  Json wout2;
  svc.call_tool("memory_write", dobj({{"op", dstr("flag")}, {"claim_id", dstr(cid)}}), wout2);
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 1u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 0u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 1u);
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("flag") != std::string::npos);
  FLEET_CHECK_EQ(live_depth(svc), 1u);
  cleanup_drain(root);
}

// ---- TASK D: memory and the file agree under every rewrite failure ---------

FLEET_CASE(memd, a_refused_rewrite_leaves_the_queue_whole_on_both_sides) {
#ifndef _WIN32
  // The POSIX force below binds an UNPRIVILEGED uid only: root carries CAP_DAC_OVERRIDE
  // and every refusal the force exists to produce is waved through. Measured 2026-12-12:
  // a root gate-full answered depth_after 0 where the law says 2 — a false red for a
  // defect that did not exist. Under uid 0 the premise cannot be bound, so the case
  // signals the skip with its named reason: the runner records "status": "skip" on the
  // case line, counts it apart from pass and fail, and the run carrying it is not ok.
  // A skip is NOT a pass in either direction — the case is never softened into a weaker
  // assertion to keep a green count, and the JSON no longer has to stay quiet about a
  // case it did not run.
  if (geteuid() == 0)
    throw fleet::CaseSkip("uid 0 carries CAP_DAC_OVERRIDE - the chmod-0500 force cannot bind "
                          "root, the refusal premise is unbindable here; a skip is not a pass");
#endif
  // The defect: drain_and_rewrite (memoryd_svc.cpp, the erase above the temp+rename)
  // mutated entries_ BEFORE the rewrite, so a refused rename answered "the original
  // file is untouched" while memory had already dropped those entries - depth() and
  // the on-disk line count disagreed, and the next drain re-removed from that false
  // state. The fix rolls the erase back on every path that is not the rename; this
  // case FORCES a rename failure and asserts the AGREEMENT, not a string.
  //
  // THE FORCE IS PLATFORM-SPECIFIC; the assertions under it are not, and not one of them
  // is guarded. WINDOWS (the mechanism this case was written with, per its own original
  // comment — NOT re-measured by me, because nothing compiles on X1): the queue file is
  // held open with std::fopen(path, "rb") while the rewrite runs, and Windows refuses to
  // rename a destination that is in use (ERROR_ACCESS_DENIED). POSIX: a held reader is
  // worth nothing — rename(2) succeeds over a file another descriptor has open — and that
  // is exactly how this case died on the NUC on 2026-12-04: the queue advanced,
  // depth_after answered 0 where the law says 2, and the disagreement the case exists to
  // catch went invisible. POSIX forces it at the directory instead, and it has to fail at
  // the RENAME rather than at the temp open, because the tail of this case pins that the
  // temp the operator is pointed at really exists: a temp is written first, the queue dir
  // is then chmod'd 0500, and the rewrite — which writes path + ".tmp" in that same dir
  // (memoryd_svc.cpp:418) and renames into it at :446 — opens the EXISTING temp fine
  // (creating needs dir write permission; opening an existing file does not) and fails
  // the rename with EACCES. That is the one refusal path where bytes were written and not
  // committed (memoryd_svc.cpp:447-453: putBack(), then "the temp file remains for
  // inspection"), which is what this case is about. Measured on the NUC before writing
  // this: open-existing-temp inside a 0500 dir OK; rename into it -> "Permission denied
  // (os error 13)". A DIRECTORY at the queue path stays rejected for the original reason:
  // load() fails first, so the queue would never be live to drain.
  const std::string root = "t_memdd_rename_refused";
  cleanup_drain(root);
  FLEET_CHECK(init_store_drain(root));
  Service svc(make_drain_cfg(root, 16));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("claim", "t-fleet",
                                     claim_payload("c-aaaa000007", "still queued after a refusal"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("claim", "t-fleet",
                                     claim_payload("c-aaaa000008", "the queue file is the truth"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK_EQ(live_depth(svc), 2u);
  const std::string qpath = root + "/state/pending.jsonl";
#ifdef _WIN32
  // Windows force: hold the destination open, and the rename into it refuses.
  FILE* hold = std::fopen(qpath.c_str(), "rb");
  FLEET_CHECK(hold != nullptr);
#else
  // POSIX force: seed the temp FIRST, then take write permission away from the queue
  // DIRECTORY — so the rewrite opens an existing file (allowed without dir write
  // permission), writes its bytes, and is refused at the rename with EACCES. Refusing at
  // the temp open instead would leave no temp and silently skip the path under test.
  const std::string qdir = root + "/state";
  std::error_code fec;
  FILE* seed = std::fopen((qpath + ".tmp").c_str(), "wb");
  FLEET_CHECK(seed != nullptr);
  std::fclose(seed);
  // The mode the dir has BEFORE the force, captured while it is still the mode the
  // service made: the guard below and the pin at the end of this case restore what
  // WAS, not a hard-coded guess.
  const fsx::file_status qdir_before = fsx::status(qdir, fec);
  FLEET_CHECK(!static_cast<bool>(fec));
  fsx::permissions(qdir, fsx::perms::owner_read | fsx::perms::owner_exec, fec);
  FLEET_CHECK(!static_cast<bool>(fec));
  // Armed only now: before this the dir was always writable, and from here every exit
  // path — assertion throw included — unwinds through this guard back to qdir_before.
  DirWriteRestore restore{qdir, qdir_before.permissions(), {}};
#endif
  Json out;
  FLEET_CHECK(svc.drain_pending(16, out).ok()); // the drain still answers its measurement
  FLEET_CHECK_EQ(field_u(out, "attempted"), 2u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 2u);     // the two writes DID land in the store
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 2u); // the QUEUE did not advance
  // and the reason is in the answer now, not dropped by the caller:
  const std::string why = field_s(out, "stopped_at");
  FLEET_CHECK(why.find("queue not advanced") != std::string::npos);
  // THE AGREEMENT - the point of the case. memory's depth and the on-disk line
  // count are the same number, and both are still the whole queue.
  std::vector<std::string> lines;
  FLEET_CHECK(queue_file_lines(root, lines));
  FLEET_CHECK_EQ(lines.size(), 2u);
  FLEET_CHECK(live_depth(svc) == static_cast<std::uint64_t>(lines.size()));
  // the temp the refusal points the operator at is really where it says:
  std::error_code ec;
  FLEET_CHECK(fsx::exists(qpath + ".tmp", ec));
  FLEET_CHECK(!static_cast<bool>(ec));
  // Which refusal was it? Both refusures leave depth at 2 and both answer "queue not
  // advanced", so the case could sit green on the temp-OPEN path — one that writes
  // nothing and exercises none of the rollback it exists for. The temp distinguishes them.
  // Same truth on both platforms, so this check is not guarded.
  std::string tmp_head;
  FILE* tf = std::fopen((qpath + ".tmp").c_str(), "rb");
  FLEET_CHECK(tf != nullptr);
  if (tf != nullptr) {
    int ch = 0;
    while ((ch = std::fgetc(tf)) != EOF && ch != '\n')
      tmp_head.push_back(static_cast<char>(ch));
    std::fclose(tf);
  }
  // And the seed marker must be GONE. Truncation happens only if the service itself
  // opened the temp for write, so an absent marker proves the rewrite got PAST the open
  // and was refused after it — the path this case exists for; a refusal at the open would
  // leave my seed sitting in the file. Zero bytes in the temp is CORRECT here, not a
  // failure: the rewrite writes the REMAINING queue and both entries drained, so there is
  // nothing left to write. (The first version of this check demanded a non-empty temp and
  // went red for exactly that reason on 2026-12-04 - 730/4 - which is what proved, in
  // turn, that the open had succeeded and only the rename was refused.)
  FLEET_CHECK(tmp_head != "fixture");

#ifdef _WIN32
  std::fclose(hold); // release the forcing; the next drain commits
#else
  // Restore before cleanup walks the tree — and PIN that the mode is back to what it
  // was, so a force that left the dir elsewhere fails HERE, loudly, instead of leaking
  // into the next run's cleanup (the 2026-12-12 07:33 root run did exactly that). The
  // guard above already restored on every throw path; this is the normal-path proof.
  fsx::permissions(qdir, qdir_before.permissions(), fec); // restore before cleanup walks the tree
  FLEET_CHECK(!static_cast<bool>(fec));
  const fsx::file_status qdir_now = fsx::status(qdir, fec);
  FLEET_CHECK(!static_cast<bool>(fec));
  FLEET_CHECK_EQ(static_cast<unsigned>(qdir_now.permissions()),
                 static_cast<unsigned>(qdir_before.permissions()));
#endif
  cleanup_drain(root);
}

} // namespace
} // namespace fleet::memd
