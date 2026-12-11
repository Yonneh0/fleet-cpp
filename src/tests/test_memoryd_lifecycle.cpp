// memoryd lifecycle / browse / trace — P14-2 unit tests (servers/memoryd_svc.*
// behind the three operator endpoints + fleet::auth's gate law over /api/*. The
// predicate itself admits exact /mcp, the /api/ PREFIX and the /git/ PREFIX
// (core/auth.cpp:187-191, the /git/ clause landed 2026-12-03); this TU exercises
// the /api/ half, which is where memoryd's own doors live.)
// Naming law: the design's pack row names this TU exactly
// (src/tests/test_memoryd_lifecycle.cpp); the TEST_SRCS wildcard (Makefile:8)
// registers it with zero build edits. Suite token `memdlc` (module + pack:
// fleet::memd's P14-2 surface; `memd` stays the P3 suite, `store` the P14-1
// fold suite — three tokens, no collision in the report).
//
// What this TU drives and why that IS the HTTP layer: src/servers/memoryd.cpp
// owns main() and is NEVER a fleet-test input (Makefile:14-15 law), so the
// route handlers are three-line shells over Service::browse_claims /
// browse_trace / lifecycle_op — the same reason the P3 suite drives the MCP
// tools through handle_rpc() with plain strings. The one piece of wire law this
// TU checks directly is the token gate, because it is a fleet::auth module
// function (pre_hook/needs_token), not socket code: a request to /api/* with no
// Bearer header must be answered before any handler runs.
//
// Case map (design §6 test_memoryd_lifecycle 1..16, then the ruled matrix):
//   1  ml_disable_excludes_recall            9  ml_browse_q_finds_disabled_recall_does_not
//   2  ml_disable_excludes_context          10  ml_trace_carries_quote_and_lineage
//   3  ml_enable_returns_to_both            11  ml_lifecycle_event_stamps_operator
//   4  ml_flag_stays_live_marked_review     12  ml_api_gate_answers_401_before_handler
//   5  ml_unflag_clears_mark_still_live     13  ml_model_disable_is_queued_not_applied
//   6  ml_drop_is_terminal_counted_t4       14  ml_status_reports_disabled_and_review
//   7  ml_claims_paging_and_total           15  ml_trace_provenance_is_null_not_fabricated
//   8  ml_claims_filter_tier_and_state      16  ml_pre_p14_store_browses_all_enabled
//   +  ml_disable_from_review_is_legal        (F1 RULED: live = enabled OR review)
//   +  ml_unflag_on_enabled_is_accept        (F3 RULED: idempotent, state unchanged)
//   +  ml_lifecycle_reject_matrix            (unknown action / non-live target / not-found)
//   +  ml_claims_param_rejections            (strict query law)
//   +  ml_trace_id_rejections                (grammar vs no-such-claim, distinct classes)
//
// Counted-cases law honored (test_memoryd.cpp:6-10): explicit counted
// assertions, no loop mints an assertion; FLEET_CHECK_EQ operands are named
// locals. Fixtures reuse the neighbours' approach verbatim (CWD-relative dirs,
// git-init'd store, zero wall-clock assumptions beyond the server's own stamp).

#include "servers/memoryd_svc.hpp"

#include "core/auth.hpp"
#include "core/bm25.hpp"
#include "core/http.hpp"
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

using fleet::Json;

Json obj(std::vector<Json::Pair> members) { return Json::make_object(std::move(members)); }
Json str(std::string s) { return Json::make_string(std::move(s)); }

void cleanup(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

SvcConfig make_cfg(const std::string& root, std::uint64_t queue_max) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = queue_max;
  return c;
}

// The store dir AS ITS OWN GIT REPO (the P3-OQ-06/07 ruling made memoryd the
// store's runtime committer): every lifecycle success path needs it.
bool init_store(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  if (ec)
    return false;
#if defined(_WIN32)
  return std::system(("git init \"" + root + "/store\" >nul 2>&1").c_str()) == 0;
#else
  return std::system(("git init '" + root + "/store' >/dev/null 2>&1").c_str()) == 0;
#endif
}

Json assert_args(const std::string& text, const std::string& scope, const std::string& ref,
                 const std::string& quote) {
  return obj({{"op", str("assert")},
              {"text", str(text)},
              {"scope", str(scope)},
              {"source", obj({{"kind", str("doc")}, {"ref", str(ref)}, {"quote", str(quote)}})}});
}

struct ToolReply {
  bool ran = false;
  bool is_error = false;
  std::string text;
  Json structured;
};

ToolReply call_tool_direct(Service& svc, const std::string& name, const Json& args) {
  ToolReply tr;
  Json out;
  svc.call_tool(name, args, out);
  if (!out.is_object())
    return tr;
  tr.ran = true;
  if (const Json* e = out.find("isError"); e && e->is_bool())
    tr.is_error = e->as_bool();
  if (const Json* c = out.find("content"); c && c->is_array() && c->size() > 0) {
    const Json& first = c->as_array()[0];
    if (const Json* t = first.find("text"); t && t->is_string())
      tr.text = t->as_string();
  }
  if (const Json* s = out.find("structuredContent"); s != nullptr)
    tr.structured = *s;
  return tr;
}

// The machine channel of a successful memory_write — this TU's copy of the reader (the
// helpers here are anonymous-namespace, so each test TU carries its own). tool_text()
// (memoryd_svc.cpp:57-64) puts a HUMAN sentence in content[0].text and the id under
// structuredContent; the service states the law at memoryd_svc.cpp:2846-2851 ("observe
// the channel the writer actually answers on"). Measured on the run-02 tree 2026-12-04:
// text = "asserted c-670ed00e36 into events/events-2026-12-04.jsonl (event
// c-670ed00e35)" (78 chars, store::id_valid false per store.cpp:254-261) while
// structuredContent.claim_id = "c-670ed00e36" (12 chars, id_valid true). Every id in this
// file comes through here, which is why one wrong channel collapsed 19 cases at once.
std::string written_claim_id(const ToolReply& tr) {
  if (tr.structured.is_null())
    return {};
  const Json* cid = tr.structured.find("claim_id");
  if (cid == nullptr || !cid->is_string())
    return {};
  return cid->as_string();
}

std::string str_field(const Json& j, std::string_view key) {
  const Json* v = j.find(key);
  if (v && v->is_string())
    return v->as_string();
  return {};
}

std::uint64_t uint_field(const Json& j, std::string_view key) {
  const Json* v = j.find(key);
  if (v == nullptr)
    return 0;
  if (v->is_uint64())
    return v->as_uint64();
  if (v->is_int64())
    return static_cast<std::uint64_t>(v->as_int64());
  return 0;
}

std::size_t arr_size(const Json& j, std::string_view key) {
  const Json* v = j.find(key);
  return (v && v->is_array()) ? v->size() : 0;
}

std::string row_field(const Json& rows, std::size_t i, std::string_view key) {
  if (!rows.is_array() || i >= rows.size())
    return {};
  return str_field(rows.as_array()[i], key);
}

// ---- the three operator endpoints, called as the routes call them ----------

// POST /api/lifecycle body → (result, quartet-or-payload out).
Result do_lifecycle(Service& svc, const std::string& claim_id, const std::string& action,
                    const std::string& reason, Json& out) {
  const Json body =
      obj({{"claim_id", str(claim_id)}, {"action", str(action)}, {"reason", str(reason)}});
  return svc.lifecycle_op(body.dump(), out);
}

// GET /api/claims?<query>
Result do_claims(Service& svc, const std::string& query, Json& out) {
  return svc.browse_claims(query, out);
}

// The quartet code of an out object ("" when the payload is not a refusal).
std::string out_code(const Json& out) { return str_field(out, "code"); }

// One asserted claim, ready for lifecycle work: writes it and returns its id.
std::string seed_claim(Service& svc, const std::string& text, const std::string& scope) {
  const ToolReply w = call_tool_direct(svc, "memory_write",
                                       assert_args(text, scope, "file:lc.md", "quote for " + text));
  if (w.is_error)
    return {};
  return written_claim_id(w);
}

bool text_mentions(const std::string& hay, const std::string& needle) {
  return hay.find(needle) != std::string::npos;
}

bool text_lacks(const std::string& hay, const std::string& needle) {
  return hay.find(needle) == std::string::npos;
}

// Every event line the store holds (append order), for the durable-stamp pins.
std::vector<std::string> event_lines(const std::string& root) {
  store::ScanReport rep;
  fleet::store::scan_dir(root + "/store/events", false, rep);
  std::vector<std::string> out;
  for (const std::string& rel : rep.files) {
    std::vector<std::string> lines;
    if (!fleet::store::read_lines(root + "/store/events/" + rel, lines).ok())
      continue;
    for (const std::string& l : lines)
      out.push_back(l);
  }
  return out;
}

// The committed event for (claim_id, op), if any — read from DISK, so the pin
// is on what the store kept, not on a returned object.
bool find_event(const std::string& root, const std::string& claim_id, const std::string& op,
                Json& out_ev) {
  for (const std::string& l : event_lines(root)) {
    auto ev = Json::parse(l, nullptr);
    if (!ev || !ev->is_object())
      continue;
    if (str_field(*ev, "claim_id") == claim_id && str_field(*ev, "op") == op) {
      out_ev = *ev;
      return true;
    }
  }
  return false;
}

} // namespace

// ===========================================================================
// 1-6: the lifecycle applied at the operator path, proven through recall and
// context (design §3: the single live-guard is the mechanism being tested).
// ===========================================================================

FLEET_CASE(memdlc, disable_excludes_recall) {
  // §6-1: disable → the claim is gone from memory_recall, now, not after a
  // nightly drain (§8-1's binding rationale).
  const std::string root = "t_memdlc_dis_rec";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "quokka telemetry baseline", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  const ToolReply before =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("quokka telemetry")}}));
  const std::string hit = before.text;
  FLEET_CHECK(text_mentions(hit, claim));
  Json out;
  const Result r = do_lifecycle(svc, claim, "disable", "operator drill", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "disabled");
  const ToolReply after =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("quokka telemetry")}}));
  const std::string gone = after.text;
  FLEET_CHECK(text_lacks(gone, claim));
  cleanup(root);
}

FLEET_CASE(memdlc, disable_excludes_context) {
  // §6-2: the same disable also clears it out of the context block (both read
  // surfaces inherit the one bool — no filter fork to test twice).
  const std::string root = "t_memdlc_dis_ctx";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "context exclusion probe", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "disable", "drill", out).ok());
  const ToolReply c = call_tool_direct(svc, "memory_context", obj({}));
  const std::string block = c.text;
  FLEET_CHECK(text_lacks(block, claim));
  cleanup(root);
}

FLEET_CASE(memdlc, enable_returns_to_both) {
  // §6-3: the undo half of the pair — the claim is back in recall AND context
  // with its pre-disable content (the fold keeps it; nothing was rewritten).
  const std::string root = "t_memdlc_enable";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "restore me when ready", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "disable", "off", out).ok());
  const Result r = do_lifecycle(svc, claim, "enable", "back on", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "enabled");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("restore ready")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, claim));
  const ToolReply ctx = call_tool_direct(svc, "memory_context", obj({}));
  const std::string block = ctx.text;
  FLEET_CHECK(text_mentions(block, claim));
  cleanup(root);
}

FLEET_CASE(memdlc, flag_stays_live_marked_review) {
  // §6-4 + §5: a flagged claim stays in recall and context (visible-but-inert)
  // and the browse surface calls it "review".
  const std::string root = "t_memdlc_flag";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "flagged but active", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  const Result r = do_lifecycle(svc, claim, "flag", "suspect wording", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "review");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("flagged active")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, claim)); // inert to recall: still there
  const ToolReply ctx = call_tool_direct(svc, "memory_context", obj({}));
  const std::string block = ctx.text;
  FLEET_CHECK(text_mentions(block, claim));
  Json browsed;
  FLEET_CHECK(do_claims(svc, "state=review", browsed).ok());
  const std::size_t n = arr_size(browsed, "rows");
  FLEET_CHECK_EQ(n, 1u);
  const std::string row_id = row_field(*browsed.find("rows"), 0, "claim_id");
  FLEET_CHECK_EQ(row_id, claim);
  cleanup(root);
}

FLEET_CASE(memdlc, unflag_clears_mark_still_live) {
  // §6-5: unflag clears the mark; the claim was never excluded at any point.
  const std::string root = "t_memdlc_unflag";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "marked then cleared", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "flag", "look at this", out).ok());
  const Result r = do_lifecycle(svc, claim, "unflag", "checked, fine", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "enabled");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("marked cleared")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, claim));
  Json browsed;
  FLEET_CHECK(do_claims(svc, "state=review", browsed).ok());
  const std::size_t n = arr_size(browsed, "rows");
  FLEET_CHECK_EQ(n, 0u); // no review rows left
  cleanup(root);
}

FLEET_CASE(memdlc, browse_row_separates_never_touched_from_unflagged) {
  // D-11 ruling: `state` alone cannot separate a never-flagged claim from one
  // that was flagged and cleared; the browse row carries the distinction in
  // ts_lifecycle ("" = no lifecycle op ever touched it) and in actor under the
  // same law. Pinned so the ruling cannot drift silently.
  const std::string root = "t_memdlc_d11";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "untouched then touched and cleared", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json browsed;
  FLEET_CHECK(do_claims(svc, "", browsed).ok());
  FLEET_CHECK_EQ(arr_size(browsed, "rows"), 1u);
  FLEET_CHECK_EQ(row_field(*browsed.find("rows"), 0, "state"), "enabled");
  FLEET_CHECK_EQ(row_field(*browsed.find("rows"), 0, "actor"), "");
  FLEET_CHECK_EQ(row_field(*browsed.find("rows"), 0, "ts_lifecycle"), "");
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "flag", "look at this", out).ok());
  FLEET_CHECK(do_lifecycle(svc, claim, "unflag", "checked, fine", out).ok());
  FLEET_CHECK(do_claims(svc, "", browsed).ok());
  FLEET_CHECK_EQ(row_field(*browsed.find("rows"), 0, "state"), "enabled");
  FLEET_CHECK_EQ(row_field(*browsed.find("rows"), 0, "actor"), "operator");
  FLEET_CHECK(!row_field(*browsed.find("rows"), 0, "ts_lifecycle").empty());
  cleanup(root);
}

FLEET_CASE(memdlc, drop_is_terminal_counted_t4) {
  // §6-6: drop = the existing terminal retire. Excluded everywhere, counted
  // T4, and NOT reversible in place (neither a second drop nor an enable).
  const std::string root = "t_memdlc_drop";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "drop this one for good", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  const Result r = do_lifecycle(svc, claim, "drop", "wrong and superseded", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "dropped");
  const std::string ev_op = str_field(out, "op");
  FLEET_CHECK_EQ(ev_op, "retire"); // §1b: DROP rides retire, no new durable op
  const ToolReply rec = call_tool_direct(svc, "memory_recall", obj({{"query", str("drop good")}}));
  const std::string gone = rec.text;
  FLEET_CHECK(text_lacks(gone, claim));
  const Json st = svc.status_json();
  const Json* tiers = st.find("tiers");
  FLEET_CHECK(tiers != nullptr);
  const std::uint64_t t4 = uint_field(*tiers, "t4");
  FLEET_CHECK_EQ(t4, 1u);
  const std::uint64_t t3 = uint_field(*tiers, "t3");
  FLEET_CHECK_EQ(t3, 0u); // the census law is untouched by P14
  // Terminal: both re-opens refuse.
  FLEET_CHECK(!do_lifecycle(svc, claim, "drop", "again", out).ok());
  FLEET_CHECK(!do_lifecycle(svc, claim, "enable", "come back", out).ok());
  cleanup(root);
}

// ===========================================================================
// 7-9: the browse surface (paging, filters, and the two-index isolation).
// ===========================================================================

FLEET_CASE(memdlc, claims_paging_and_total) {
  // §6-7: `total` is the FULL filtered count and the slice honors page/size,
  // in (scope, claim_id) order (the fold's emit order mirrored).
  const std::string root = "t_memdlc_paging";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string a = seed_claim(svc, "paging alpha one", "fleet");
  const std::string b = seed_claim(svc, "paging beta two", "fleet");
  const std::string c = seed_claim(svc, "paging gamma three", "prefs");
  FLEET_CHECK(fleet::store::id_valid(a));
  FLEET_CHECK(fleet::store::id_valid(b));
  FLEET_CHECK(fleet::store::id_valid(c));
  Json p1;
  FLEET_CHECK(do_claims(svc, "page=1&size=2", p1).ok());
  const std::uint64_t total = uint_field(p1, "total");
  FLEET_CHECK_EQ(total, 3u);
  const std::size_t n1 = arr_size(p1, "rows");
  FLEET_CHECK_EQ(n1, 2u);
  Json p2;
  FLEET_CHECK(do_claims(svc, "page=2&size=2", p2).ok());
  const std::size_t n2 = arr_size(p2, "rows");
  FLEET_CHECK_EQ(n2, 1u);
  // Order: prefs sorts after fleet, and within a scope claim_id ascends.
  const std::string first_scope = row_field(*p1.find("rows"), 0, "scope");
  FLEET_CHECK_EQ(first_scope, "fleet");
  const std::string last_scope = row_field(*p2.find("rows"), 0, "scope");
  FLEET_CHECK_EQ(last_scope, "prefs");
  const std::string s0 = row_field(*p1.find("rows"), 0, "claim_id");
  const std::string s1 = row_field(*p1.find("rows"), 1, "claim_id");
  FLEET_CHECK(s0 < s1); // sorted within the scope, deterministically
  // A page past the end is empty, not an error (total stays the truth).
  Json p9;
  FLEET_CHECK(do_claims(svc, "page=9&size=2", p9).ok());
  const std::size_t n9 = arr_size(p9, "rows");
  FLEET_CHECK_EQ(n9, 0u);
  const std::uint64_t total9 = uint_field(p9, "total");
  FLEET_CHECK_EQ(total9, 3u);
  cleanup(root);
}

FLEET_CASE(memdlc, claims_filter_tier_and_state) {
  // §6-8: tier AND state combine. Tier is derived exactly like the status
  // census (actor-keyed) with dropped = t4.
  const std::string root = "t_memdlc_filter";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string kept = seed_claim(svc, "kept live claim", "fleet");
  const std::string off = seed_claim(svc, "disabled live claim", "prefs");
  const std::string gone = seed_claim(svc, "dropped claim here", "fleet");
  FLEET_CHECK(fleet::store::id_valid(kept));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, off, "disable", "off", out).ok());
  FLEET_CHECK(do_lifecycle(svc, gone, "drop", "gone", out).ok());
  Json only_disabled;
  FLEET_CHECK(do_claims(svc, "state=disabled", only_disabled).ok());
  const std::size_t nd = arr_size(only_disabled, "rows");
  FLEET_CHECK_EQ(nd, 1u);
  const std::string d_id = row_field(*only_disabled.find("rows"), 0, "claim_id");
  FLEET_CHECK_EQ(d_id, off);
  Json only_t4;
  FLEET_CHECK(do_claims(svc, "tier=t4", only_t4).ok());
  const std::size_t n4 = arr_size(only_t4, "rows");
  FLEET_CHECK_EQ(n4, 1u);
  const std::string t4_id = row_field(*only_t4.find("rows"), 0, "claim_id");
  FLEET_CHECK_EQ(t4_id, gone);
  // AND-combination: the disabled claim is t1 (model asserted it).
  Json t1_disabled;
  FLEET_CHECK(do_claims(svc, "tier=t1&state=disabled", t1_disabled).ok());
  const std::size_t ntd = arr_size(t1_disabled, "rows");
  FLEET_CHECK_EQ(ntd, 1u);
  // t4 AND enabled is empty by construction (a dropped claim is never enabled).
  Json t4_enabled;
  FLEET_CHECK(do_claims(svc, "tier=t4&state=enabled", t4_enabled).ok());
  const std::size_t n4e = arr_size(t4_enabled, "rows");
  FLEET_CHECK_EQ(n4e, 0u);
  // scope filter on top.
  Json prefsonly;
  FLEET_CHECK(do_claims(svc, "scope=prefs", prefsonly).ok());
  const std::size_t np = arr_size(prefsonly, "rows");
  FLEET_CHECK_EQ(np, 1u);
  cleanup(root);
}

FLEET_CASE(memdlc, browse_q_finds_disabled_recall_does_not) {
  // §6-9 — THE index-isolation proof (§8-3): with the SAME query text, the
  // browse index returns the disabled claim and memory_recall returns nothing.
  // The live corpus is never widened, so exclusion survives the browser.
  const std::string root = "t_memdlc_isolate";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "wombat telemetry offline drill", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "disable", "hide from recall", out).ok());
  Json browsed;
  FLEET_CHECK(do_claims(svc, "q=wombat+telemetry", browsed).ok());
  const std::string mode = str_field(browsed, "mode");
  FLEET_CHECK_EQ(mode, "bm25");
  const std::size_t nb = arr_size(browsed, "rows");
  FLEET_CHECK_EQ(nb, 1u);
  const std::string b_id = row_field(*browsed.find("rows"), 0, "claim_id");
  FLEET_CHECK_EQ(b_id, claim);
  const std::string b_state = row_field(*browsed.find("rows"), 0, "state");
  FLEET_CHECK_EQ(b_state, "disabled");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("wombat telemetry")}}));
  const std::string gone = rec.text;
  FLEET_CHECK(text_lacks(gone, claim)); // the live index never saw it
  // And the dropped state is searchable too (the browser covers ALL tiers).
  FLEET_CHECK(do_lifecycle(svc, claim, "enable", "back", out).ok());
  FLEET_CHECK(do_lifecycle(svc, claim, "drop", "done with it", out).ok());
  Json dropped_hit;
  FLEET_CHECK(do_claims(svc, "q=wombat", dropped_hit).ok());
  const std::size_t n_d = arr_size(dropped_hit, "rows");
  FLEET_CHECK_EQ(n_d, 1u);
  const std::string d_state = row_field(*dropped_hit.find("rows"), 0, "state");
  FLEET_CHECK_EQ(d_state, "dropped");
  cleanup(root);
}

// ===========================================================================
// 10, 15: TRACE — evidence with the quote, the lineage chain, and the
// provenance slot that must NOT be fabricated.
// ===========================================================================

FLEET_CASE(memdlc, trace_carries_quote_and_lineage) {
  // §6-10: the quote the old read path dropped is here, and the chain of
  // events for the claim is rendered in order with its reasons.
  const std::string root = "t_memdlc_trace";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "traced evidence claim", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "flag", "verify wording", out).ok());
  FLEET_CHECK(do_lifecycle(svc, claim, "disable", "parking it", out).ok());
  Json tr;
  FLEET_CHECK(svc.browse_trace("claim_id=" + claim, tr).ok());
  const std::string src = str_field(*tr.find("source"), "quote");
  FLEET_CHECK_EQ(src, "quote for traced evidence claim");
  const std::string ref = str_field(*tr.find("source"), "ref");
  FLEET_CHECK_EQ(ref, "file:lc.md");
  const std::string state = str_field(tr, "state");
  FLEET_CHECK_EQ(state, "disabled");
  const std::size_t n = arr_size(tr, "lineage");
  FLEET_CHECK_EQ(n, 3u); // assert + flag + disable, in (ts,id) order
  const std::string op0 = row_field(*tr.find("lineage"), 0, "op");
  FLEET_CHECK_EQ(op0, "assert");
  const std::string op2 = row_field(*tr.find("lineage"), 2, "op");
  FLEET_CHECK_EQ(op2, "disable");
  const std::string reason2 = row_field(*tr.find("lineage"), 2, "reason");
  FLEET_CHECK_EQ(reason2, "parking it");
  // The trace keeps the quote at full, unlike the list rows (§2a vs §4a).
  const Json* quote_in_row = nullptr;
  Json browsed;
  FLEET_CHECK(do_claims(svc, "", browsed).ok());
  const Json* rows = browsed.find("rows");
  FLEET_CHECK(rows != nullptr && rows->is_array() && rows->size() == 1u);
  const Json* src_row = rows->as_array()[0].find("source");
  FLEET_CHECK(src_row != nullptr);
  quote_in_row = src_row->find("quote");
  FLEET_CHECK(quote_in_row == nullptr); // list level: kind+ref only
  cleanup(root);
}

FLEET_CASE(memdlc, trace_provenance_is_null_not_fabricated) {
  // §6-15 + §8-4: the reserved provenance slot renders honest nulls. Nothing
  // here may invent a session/turn/env_sha linkage.
  const std::string root = "t_memdlc_prov";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "provenance absent claim", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json tr;
  FLEET_CHECK(svc.browse_trace("claim_id=" + claim, tr).ok());
  const Json* prov = tr.find("provenance");
  FLEET_CHECK(prov != nullptr && prov->is_object());
  const Json* session = prov->find("session");
  const Json* turn = prov->find("turn");
  const Json* env = prov->find("env_sha");
  FLEET_CHECK(session != nullptr && session->is_null());
  FLEET_CHECK(turn != nullptr && turn->is_null());
  FLEET_CHECK(env != nullptr && env->is_null());
  cleanup(root);
}

// ===========================================================================
// 11-14: the durable stamp, the gate, the model's propose-only path, and the
// two honest /status counts.
// ===========================================================================

FLEET_CASE(memdlc, lifecycle_event_stamps_operator) {
  // §6-11: the committed event carries actor=operator (the who-clicked stamp),
  // source.kind=operator, and the reason as the mandatory quote. Read from disk.
  const std::string root = "t_memdlc_actor";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "operator stamped claim", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "disable", "operator says so", out).ok());
  Json ev;
  FLEET_CHECK(find_event(root, claim, "disable", ev));
  const std::string actor = str_field(ev, "actor");
  FLEET_CHECK_EQ(actor, "operator");
  const std::string text = str_field(ev, "text");
  FLEET_CHECK_EQ(text, "operator says so");
  const std::string kind = str_field(*ev.find("source"), "kind");
  FLEET_CHECK_EQ(kind, "operator");
  const std::string quote = str_field(*ev.find("source"), "quote");
  FLEET_CHECK_EQ(quote, "operator says so");
  const std::string sref = str_field(*ev.find("source"), "ref");
  FLEET_CHECK_EQ(sref, "api:/api/lifecycle");
  // The claim's own assert event is still model-stamped (single writer, two
  // actor vocabularies — the OQ-22 law intact).
  Json assert_ev;
  FLEET_CHECK(find_event(root, claim, "assert", assert_ev));
  const std::string a_actor = str_field(assert_ev, "actor");
  FLEET_CHECK_EQ(a_actor, "model");
  cleanup(root);
}

FLEET_CASE(memdlc, api_gate_answers_401_before_handler) {
  // §6-12: /api/* is covered by the LANDED gate — a request with no token is
  // answered 401 by the module pre_hook, and the accepted set is the "/api/" prefix plus
  // the "/git/" prefix plus exact "/mcp" (core/auth.cpp:187-191). Zero new auth code in
  // P14-2, and this case is the proof rather than an assumption.
  const auto gate = fleet::auth::pre_hook("s3cret-operator-token");
  fleet::http::Request rq;
  rq.method = "POST";
  rq.path = "/api/lifecycle";
  const auto denied = gate(rq);
  FLEET_CHECK(denied.has_value());
  const int denied_status = denied->status;
  FLEET_CHECK_EQ(denied_status, 401);
  rq.headers.push_back({"authorization", "Bearer s3cret-operator-token"});
  const auto allowed = gate(rq);
  FLEET_CHECK(!allowed.has_value());
  // The prefix law the routes rely on — read straight from the module.
  FLEET_CHECK(fleet::auth::needs_token("/api/claims"));
  FLEET_CHECK(fleet::auth::needs_token("/api/trace"));
  FLEET_CHECK(fleet::auth::needs_token("/api/lifecycle"));
  const bool status_needs = fleet::auth::needs_token("/status");
  FLEET_CHECK(!status_needs); // /status still rides memoryd's path map (unchanged)
  const bool root_needs = fleet::auth::needs_token("/");
  FLEET_CHECK(!root_needs);
  cleanup("t_memdlc_gate_unused");
}

FLEET_CASE(memdlc, model_disable_is_queued_not_applied) {
  // §6-13 + §2c: a model may PROPOSE disable (and flag). Queue entry, no
  // event, the claim stays live — the demote/retire precedent, not a fork.
  const std::string root = "t_memdlc_queued";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "model would disable this", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  const ToolReply d = call_tool_direct(svc, "memory_write",
                                       obj({{"op", str("disable")}, {"claim_id", str(claim)}}));
  FLEET_CHECK(!d.is_error);
  const std::string text = d.text;
  FLEET_CHECK(text_mentions(text, "queued"));
  // Applied? No: still recallable, still live, no disable event, one queue line.
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("model disable")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, claim));
  Json ev;
  FLEET_CHECK(!find_event(root, claim, "disable", ev));
  std::vector<std::string> qlines;
  FLEET_CHECK(fleet::store::read_lines(root + "/state/pending.jsonl", qlines).ok());
  const std::size_t qn = qlines.size();
  FLEET_CHECK_EQ(qn, 1u);
  // flag proposes the same way; enable/unflag stay operator-only.
  const ToolReply f =
      call_tool_direct(svc, "memory_write", obj({{"op", str("flag")}, {"claim_id", str(claim)}}));
  FLEET_CHECK(!f.is_error);
  const ToolReply e =
      call_tool_direct(svc, "memory_write", obj({{"op", str("enable")}, {"claim_id", str(claim)}}));
  FLEET_CHECK(e.is_error);
  const ToolReply u =
      call_tool_direct(svc, "memory_write", obj({{"op", str("unflag")}, {"claim_id", str(claim)}}));
  FLEET_CHECK(u.is_error);
  // The queue file holds exactly the two PROPOSED actions: the refused enable
  // and unflag add nothing (a refusal never queues).
  std::vector<std::string> qlines2;
  FLEET_CHECK(fleet::store::read_lines(root + "/state/pending.jsonl", qlines2).ok());
  const std::size_t qn2 = qlines2.size();
  FLEET_CHECK_EQ(qn2, 2u);
  FLEET_CHECK(!find_event(root, claim, "flag", ev));
  cleanup(root);
}

FLEET_CASE(memdlc, status_reports_disabled_and_review) {
  // §6-14: /status gains EXACTLY the two honest counts (and t1 drops by the
  // disabled claim, because the census still counts live rows).
  const std::string root = "t_memdlc_status";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string a = seed_claim(svc, "status first claim", "fleet");
  const std::string b = seed_claim(svc, "status second claim", "fleet");
  const std::string c = seed_claim(svc, "status third claim", "fleet");
  FLEET_CHECK(fleet::store::id_valid(a));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, a, "disable", "off", out).ok());
  FLEET_CHECK(do_lifecycle(svc, b, "flag", "marked", out).ok());
  const Json st = svc.status_json();
  const Json* tiers = st.find("tiers");
  FLEET_CHECK(tiers != nullptr);
  const std::uint64_t dis = uint_field(*tiers, "disabled");
  const std::uint64_t rev = uint_field(*tiers, "review");
  const std::uint64_t t1 = uint_field(*tiers, "t1");
  const std::uint64_t t4 = uint_field(*tiers, "t4");
  FLEET_CHECK_EQ(dis, 1u);
  FLEET_CHECK_EQ(rev, 1u);
  FLEET_CHECK_EQ(t1, 2u); // live rows only: b (review, still live) and c
  FLEET_CHECK_EQ(t4, 0u);
  // The flagged one is still counted live (review keeps live — visible-inert).
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("status second")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, b));
  cleanup(root);
}

// ===========================================================================
// 16 + the ruled matrix (F1, F3) and the strict-parameter refusals.
// ===========================================================================

FLEET_CASE(memdlc, pre_p14_store_browses_all_enabled) {
  // §6-16: a store with NO lifecycle events — written by the pre-P14 path and
  // re-read by a FRESH Service — browses as all-enabled. Zero migration, seen
  // through the API rather than argued.
  const std::string root = "t_memdlc_compat";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  {
    Service svc(make_cfg(root, 10));
    FLEET_CHECK(svc.init().ok());
    const std::string a = seed_claim(svc, "legacy fact one", "fleet");
    const std::string b = seed_claim(svc, "legacy fact two", "prefs");
    FLEET_CHECK(fleet::store::id_valid(a));
    FLEET_CHECK(fleet::store::id_valid(b));
  }
  Service fresh(make_cfg(root, 10));
  FLEET_CHECK(fresh.init().ok());
  Json browsed;
  FLEET_CHECK(do_claims(fresh, "", browsed).ok());
  const std::uint64_t total = uint_field(browsed, "total");
  FLEET_CHECK_EQ(total, 2u);
  const std::string st0 = row_field(*browsed.find("rows"), 0, "state");
  const std::string st1 = row_field(*browsed.find("rows"), 1, "state");
  FLEET_CHECK_EQ(st0, "enabled");
  FLEET_CHECK_EQ(st1, "enabled");
  const Json st = fresh.status_json();
  const Json* tiers = st.find("tiers");
  FLEET_CHECK(tiers != nullptr);
  const std::uint64_t dis = uint_field(*tiers, "disabled");
  const std::uint64_t rev = uint_field(*tiers, "review");
  FLEET_CHECK_EQ(dis, 0u);
  FLEET_CHECK_EQ(rev, 0u);
  // A pre-P14 store also refuses nothing on read: recall still serves it.
  const ToolReply rec =
      call_tool_direct(fresh, "memory_recall", obj({{"query", str("legacy fact")}}));
  const std::size_t n = arr_size(rec.structured, "results");
  FLEET_CHECK_EQ(n, 2u);
  cleanup(root);
}

FLEET_CASE(memdlc, disable_from_review_is_legal) {
  // Ruled F1 (the lead's ruling on the P14-1 flag): a live target is enabled
  // OR review, so the review row's Disable button is the truth — and the fold
  // accepts it (the event lands, the state becomes disabled).
  const std::string root = "t_memdlc_f1";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "review then disable", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, claim, "flag", "mark it", out).ok());
  const Result r = do_lifecycle(svc, claim, "disable", "from review", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "disabled");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("review disable")}}));
  const std::string gone = rec.text;
  FLEET_CHECK(text_lacks(gone, claim));
  // enable restores it (the review mark is not resurrected — enabled again).
  FLEET_CHECK(do_lifecycle(svc, claim, "enable", "back in", out).ok());
  const std::string back = str_field(out, "state");
  FLEET_CHECK_EQ(back, "enabled");
  cleanup(root);
}

FLEET_CASE(memdlc, unflag_on_enabled_is_accept) {
  // Ruled F3: unflag on an ENABLED claim is an idempotent ACCEPT — a record of
  // the click, the state unchanged, the claim never excluded.
  const std::string root = "t_memdlc_f3";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string claim = seed_claim(svc, "unflag without a mark", "fleet");
  FLEET_CHECK(fleet::store::id_valid(claim));
  Json out;
  const Result r = do_lifecycle(svc, claim, "unflag", "clearing nothing", out);
  FLEET_CHECK(r.ok());
  const std::string state = str_field(out, "state");
  FLEET_CHECK_EQ(state, "enabled");
  Json ev;
  FLEET_CHECK(find_event(root, claim, "unflag", ev)); // the click IS recorded
  const std::string actor = str_field(ev, "actor");
  FLEET_CHECK_EQ(actor, "operator");
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("unflag without")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, claim)); // and it stayed live throughout
  cleanup(root);
}

FLEET_CASE(memdlc, lifecycle_reject_matrix) {
  // The honest-error matrix at the request boundary: unknown action, malformed
  // and unknown claim_id, non-live targets (each state separately), an empty
  // reason, an unknown field, and a non-object body. Every refusal is the
  // quartet; nothing lands (the store-side fold law is mirrored here).
  const std::string root = "t_memdlc_matrix";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  const std::string live_claim = seed_claim(svc, "matrix live claim", "fleet");
  const std::string off_claim = seed_claim(svc, "matrix disabled claim", "fleet");
  const std::string dead_claim = seed_claim(svc, "matrix dropped claim", "fleet");
  FLEET_CHECK(fleet::store::id_valid(live_claim));
  Json out;
  FLEET_CHECK(do_lifecycle(svc, off_claim, "disable", "off", out).ok());
  FLEET_CHECK(do_lifecycle(svc, dead_claim, "drop", "gone", out).ok());

  const Result unknown_action = do_lifecycle(svc, live_claim, "broadcast", "x", out);
  FLEET_CHECK(!unknown_action.ok());
  const std::string c1 = out_code(out);
  FLEET_CHECK_EQ(c1, "BAD_ARGS");

  const Result bad_id =
      svc.lifecycle_op("{\"claim_id\":\"not-an-id\",\"action\":\"disable\",\"reason\":\"x\"}", out);
  FLEET_CHECK(!bad_id.ok());
  const std::string c2 = out_code(out);
  FLEET_CHECK_EQ(c2, "BAD_ARGS");

  Json nf;
  const Result not_found = do_lifecycle(svc, "c-0000000000", "disable", "x", nf);
  FLEET_CHECK(!not_found.ok());
  const std::string nf_code = out_code(nf);
  const std::string nf_msg = str_field(nf, "message");
  FLEET_CHECK_EQ(nf_code, "BAD_ARGS");
  FLEET_CHECK(text_mentions(nf_msg, "no claim with that id"));

  const Result twice = do_lifecycle(svc, off_claim, "disable", "again", out);
  FLEET_CHECK(!twice.ok());
  const std::string msg_twice = str_field(out, "message");
  FLEET_CHECK(text_mentions(msg_twice, "already disabled"));

  const Result enable_live = do_lifecycle(svc, live_claim, "enable", "not off", out);
  FLEET_CHECK(!enable_live.ok());
  const std::string msg_en = str_field(out, "message");
  FLEET_CHECK(text_mentions(msg_en, "not disabled"));

  const Result flag_disabled = do_lifecycle(svc, off_claim, "flag", "on a parked claim", out);
  FLEET_CHECK(!flag_disabled.ok());
  const std::string msg_fd = str_field(out, "message");
  FLEET_CHECK(text_mentions(msg_fd, "disabled"));

  const Result unflag_disabled = do_lifecycle(svc, off_claim, "unflag", "on a parked claim", out);
  FLEET_CHECK(!unflag_disabled.ok());

  const Result flag_dropped = do_lifecycle(svc, dead_claim, "flag", "on a corpse", out);
  FLEET_CHECK(!flag_dropped.ok());
  const std::string msg_fdrop = str_field(out, "message");
  FLEET_CHECK(text_mentions(msg_fdrop, "dropped"));

  const Result drop_dropped = do_lifecycle(svc, dead_claim, "drop", "twice", out);
  FLEET_CHECK(!drop_dropped.ok());
  // DROP of a DISABLED claim refuses too: the fold law is that only a live
  // claim goes to T4 (flagged for the lead — the design's §5 button table).
  const Result drop_disabled = do_lifecycle(svc, off_claim, "drop", "parked then gone", out);
  FLEET_CHECK(!drop_disabled.ok());
  const std::string msg_dd = str_field(out, "message");
  FLEET_CHECK(text_mentions(msg_dd, "disabled"));

  const Result empty_reason = do_lifecycle(svc, live_claim, "disable", "   ", out);
  FLEET_CHECK(!empty_reason.ok());

  const Result unknown_field = svc.lifecycle_op(
      "{\"claim_id\":\"c-0000000000\",\"action\":\"disable\",\"reason\":\"x\",\"actor\":\"x\"}",
      out);
  FLEET_CHECK(!unknown_field.ok());

  const Result not_object = svc.lifecycle_op("[1,2,3]", out);
  FLEET_CHECK(!not_object.ok());

  // None of the refusals changed the live claim: it is still recallable.
  const ToolReply rec =
      call_tool_direct(svc, "memory_recall", obj({{"query", str("matrix live")}}));
  const std::string hit = rec.text;
  FLEET_CHECK(text_mentions(hit, live_claim));
  cleanup(root);
}

FLEET_CASE(memdlc, claims_param_rejections) {
  // The strict query law on the browse surface: unknown key, duplicate key,
  // non-numeric page/size, out-of-range size, unknown tier/state words. Each
  // refusal names the accepted set so a client can fix it without guessing.
  const std::string root = "t_memdlc_params";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  FLEET_CHECK(fleet::store::id_valid(seed_claim(svc, "params probe claim", "fleet")));
  Json out;
  FLEET_CHECK(!do_claims(svc, "bogus=1", out).ok());
  const std::string m1 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m1, "unknown query key"));
  FLEET_CHECK(!do_claims(svc, "tier=t1&tier=t4", out).ok());
  const std::string m2 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m2, "duplicate"));
  FLEET_CHECK(!do_claims(svc, "page=0", out).ok());
  FLEET_CHECK(!do_claims(svc, "page=x", out).ok());
  FLEET_CHECK(!do_claims(svc, "size=0", out).ok());
  FLEET_CHECK(!do_claims(svc, "size=999999", out).ok());
  const std::string m3 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m3, "size"));
  FLEET_CHECK(!do_claims(svc, "tier=t9", out).ok());
  FLEET_CHECK(!do_claims(svc, "state=bogus", out).ok());
  const std::string m4 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m4, "state"));
  // An empty q is a scan, not an error (§2a).
  FLEET_CHECK(do_claims(svc, "q=", out).ok());
  const std::string mode = str_field(out, "mode");
  FLEET_CHECK_EQ(mode, "scan");
  cleanup(root);
}

FLEET_CASE(memdlc, trace_id_rejections) {
  // Grammar vs existence are DIFFERENT classes: a malformed id is refused as a
  // bad argument, a well-formed unknown one as "no claim with that id".
  const std::string root = "t_memdlc_traceid";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  Json out;
  FLEET_CHECK(!svc.browse_trace("", out).ok());
  const std::string m0 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m0, "claim_id"));
  FLEET_CHECK(!svc.browse_trace("claim_id=c-zz-zz", out).ok());
  const std::string m1 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m1, "claim_id must match"));
  FLEET_CHECK(!svc.browse_trace("claim_id=c-0000000000", out).ok());
  const std::string m2 = str_field(out, "message");
  FLEET_CHECK(text_mentions(m2, "no claim with that id"));
  FLEET_CHECK(!svc.browse_trace("claim_id=c-0000000000&extra=1", out).ok());
  FLEET_CHECK(!svc.browse_trace("claim_id=c-0000000000&claim_id=c-1111111111", out).ok());
  cleanup(root);
}

// Every trace refusal answers the house quartet — code as the machine key,
// detail and hint present even when empty. The door-say law wants the words
// back, never a bare status line (defect D-9's shape law: refusals are quartets
// on every door; the status line carries request validity, not verdict flavor).
FLEET_CASE(memdlc, trace_rejections_answer_the_house_quartet) {
  const std::string root = "t_memdlc_traceq";
  cleanup(root);
  FLEET_CHECK(init_store(root));
  Service svc(make_cfg(root, 10));
  FLEET_CHECK(svc.init().ok());
  Json out;
  FLEET_CHECK(!svc.browse_trace("claim_id=c-0000000000", out).ok());
  FLEET_CHECK(out.is_object());
  const Json* code = out.find("code");
  const Json* message = out.find("message");
  const Json* detail = out.find("detail");
  const Json* hint = out.find("hint");
  FLEET_CHECK(code != nullptr && code->is_string());
  FLEET_CHECK(message != nullptr && message->is_string());
  FLEET_CHECK(detail != nullptr && detail->is_string());
  FLEET_CHECK(hint != nullptr && hint->is_string());
  FLEET_CHECK_EQ(str_field(out, "code"), std::string("BAD_ARGS"));
  cleanup(root);
}

} // namespace fleet::memd
