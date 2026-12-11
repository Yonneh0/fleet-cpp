// memoryd — P3 boundary fixtures (suite token `memd`, second TU of the pinned
// `src/tests/test_memoryd*.cpp` convention; TEST_SRCS is a wildcard, so this
// file joins the same fleet-test binary with no Makefile edit).
//
// WHY A SECOND TU (disclosed, never silent): the two fixture debts this pack
// settles (notification-204 honesty, QUEUE_FULL at the exact bound) are pure
// ADDITIONS — no existing case needed changing. Editing src/tests/
// test_memoryd.cpp (2f0025a80223/1220L) would have meant re-transmitting 1220
// verified lines to add ~120; a new TU under the same pinned name pattern
// carries zero risk to those 48 existing cases and is picked up by the same
// wildcard the P3 lane relied on. Fixtures live in their own anonymous
// namespace with `t_memdb_*` roots, so no collision with test_memoryd.cpp's
// `t_memd_*` dirs is possible.
//
// What these cases pin (and what the existing suite already covers):
//   * test_memoryd.cpp rpc_notification_204 — the happy path (one absent-id
//     envelope → 204). The DEBT was the boundary around it: when does an
//     envelope NOT get a 204? An explicit `"id":null` and an `"id":0` are both
//     REQUESTS (jsonrpc.cpp: `has_id` is set whenever the member is present,
//     and 0 is a legal JSON-RPC id), and a body that fails to PARSE must never
//     be swallowed into a silent 204 — that would turn a broken client into an
//     unobservable success, the exact thing §7's "no unobserved result is ever
//     reported" forbids.
//   * test_memoryd.cpp queue_full_refusal — max=1, one push, one refusal,
//     depth unchanged. The DEBT was the boundary itself: the last legal slot,
//     the on-disk file being untouched (not just the in-memory depth), the
//     refusal message naming the bound, recovery after a drain, and the
//     zero-slot config never creating the queue file at all.
//
// Law sources, verbatim: "returns true with out_is_notification for a
// notification (HTTP 204, no body)" (memoryd_svc.hpp:193-194, control
// precedent control_server.cpp:404-407 + http.hpp 204 law); "depth() >= max =>
// Code::QueueFull refusal, NOTHING written (validate-before-side-effect;
// "QUEUE_FULL is the refusal code", §7 L194)" (memoryd_svc.hpp:129-131).
// Honesty quartet law (§7 L191-192) and the zero-getenv law apply unchanged.
//
// Counted-cases law honored: explicit counted assertions, no assertion minted
// inside a loop; FLEET_CHECK_EQ operands are named locals, never a
// reference-returning chain and never a scoped enum (no operator<< on
// fleet::Code — the code is asserted with FLEET_CHECK(r.code == …)).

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

// ---- fixture helpers (builders only: no assertions inside loops) ----------

void cleanup_boundary(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

// Same fixture law as test_memoryd.cpp: the store dir is its own git repo
// (memoryd is the runtime committer), output discarded.
bool init_store_boundary(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  if (ec) return false;
#if defined(_WIN32)
  return std::system(("git init \"" + root + "/store\" >nul 2>&1").c_str()) == 0;
#else
  return std::system(("git init '" + root + "/store' >/dev/null 2>&1").c_str()) == 0;
#endif
}

SvcConfig make_cfg_boundary(const std::string& root, std::uint64_t queue_max) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = queue_max;
  return c;
}

QueueEntry entry_of(const std::string& kind, const std::string& claim_id) {
  QueueEntry e;
  e.kind = kind;
  e.claim_id = claim_id;
  e.actor = "model";
  e.ts = "2026-12-02T04:00:00Z";
  return e;
}

// ---- the 204 boundary ------------------------------------------------------

FLEET_CASE(memd, notif_204_boundary) {
  const std::string root = "t_memdb_notif";
  cleanup_boundary(root);
  FLEET_CHECK(init_store_boundary(root));
  Service svc(make_cfg_boundary(root, 8));
  FLEET_CHECK(svc.init().ok());

  // (a) An absent id is a notification: 204, and NO body — even for a method
  // name the service knows nothing about (the route must not dispatch first).
  std::string out_a;
  bool notif_a = false;
  FLEET_CHECK(svc.handle_rpc(
      "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}", out_a,
      notif_a));
  FLEET_CHECK(notif_a);
  FLEET_CHECK(out_a.empty());

  // (b) The same with a KNOWN method name: still no response payload. A
  // client that omits id gets silence, not a pong it did not ask for.
  std::string out_b;
  bool notif_b = false;
  FLEET_CHECK(svc.handle_rpc("{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}", out_b,
                             notif_b));
  FLEET_CHECK(notif_b);
  FLEET_CHECK(out_b.empty());

  // (c) `"id":null` is PRESENT, so this is a REQUEST (jsonrpc.cpp sets has_id
  // for any id member): it must get a real response, never a silent 204.
  std::string out_c;
  bool notif_c = true;
  FLEET_CHECK(svc.handle_rpc(
      "{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}", out_c, notif_c));
  FLEET_CHECK(!notif_c);
  FLEET_CHECK(!out_c.empty());
  const auto doc_c = Json::parse(out_c, nullptr);
  FLEET_CHECK(doc_c.has_value());
  FLEET_CHECK(doc_c->find("error") == nullptr);
  const Json* res_c = doc_c->find("result");
  FLEET_CHECK(res_c != nullptr);
  const Json* id_c = doc_c->find("id");
  FLEET_CHECK(id_c != nullptr);
  FLEET_CHECK(id_c->is_null());

  // (d) `"id":0` — the falsy-number trap: 0 is a legal JSON-RPC id, so this is
  // a request too. A truthiness test on the id would answer 204 and drop the
  // reply; the measured truth is a response carrying id 0.
  std::string out_d;
  bool notif_d = true;
  FLEET_CHECK(svc.handle_rpc(
      "{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"ping\"}", out_d, notif_d));
  FLEET_CHECK(!notif_d);
  FLEET_CHECK(!out_d.empty());
  const auto doc_d = Json::parse(out_d, nullptr);
  FLEET_CHECK(doc_d.has_value());
  const Json* id_d = doc_d->find("id");
  FLEET_CHECK(id_d != nullptr);
  FLEET_CHECK(id_d->is_number());
  const double id_num = id_d->as_double();
  FLEET_CHECK_EQ(id_num, 0.0);

  // (e) An unparseable body is NOT a notification: the client must see the
  // -32700 error object (a 204 here would be an unobserved failure).
  std::string out_e;
  bool notif_e = true;
  FLEET_CHECK(svc.handle_rpc("{\"jsonrpc\":", out_e, notif_e));
  FLEET_CHECK(!notif_e);
  FLEET_CHECK(!out_e.empty());
  const auto doc_e = Json::parse(out_e, nullptr);
  FLEET_CHECK(doc_e.has_value());
  int64_t code_e = 0;
  const Json* err_e = doc_e->find("error");
  FLEET_CHECK(err_e != nullptr);
  const Json* code_j = err_e->find("code");
  FLEET_CHECK(code_j != nullptr);
  FLEET_CHECK(code_j->is_int64());
  code_e = code_j->as_int64();
  FLEET_CHECK_EQ(code_e, -32700);
  cleanup_boundary(root);
}

// ---- the QUEUE_FULL boundary ----------------------------------------------

FLEET_CASE(memd, queue_full_boundary) {
  const std::string root = "t_memdb_qbound";
  cleanup_boundary(root);
  Queue q;
  FLEET_CHECK(q.load(root + "/state", 2).ok());
  FLEET_CHECK_EQ(q.max(), 2u);
  const std::string qpath = root + "/state/pending.jsonl";

  // The last legal slot fills the bound exactly.
  const Result p1 = q.push(entry_of("demote", "c-1000000000"));
  FLEET_CHECK(p1.ok());
  const Result p2 = q.push(entry_of("retire", "c-2000000000"));
  FLEET_CHECK(p2.ok());
  FLEET_CHECK_EQ(q.depth(), 2u);

  // One past the bound: refused, with the bound named in the message, and the
  // FILE untouched — the law says NOTHING written, which is a disk claim, not
  // only an in-memory one.
  const Result p3 = q.push(entry_of("fuel", ""));
  FLEET_CHECK(!p3.ok());
  FLEET_CHECK(p3.code == fleet::Code::QueueFull);
  const std::string p3msg = p3.message;
  FLEET_CHECK(p3msg.find("(2 entries)") != std::string::npos);
  const std::string hint3 = p3.hint;
  FLEET_CHECK(hint3.find("nothing was queued") != std::string::npos);
  std::vector<std::string> disk_lines;
  const Result rl = store::read_lines(qpath, disk_lines);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(disk_lines.size(), 2u);  // still exactly the two accepted ones
  FLEET_CHECK_EQ(q.depth(), 2u);

  // Recovery at the boundary: draining a slot makes exactly one slot legal
  // again (the bound is a bound on depth, not a one-shot latch).
  std::vector<QueueEntry> drained;
  const Result d = q.drain_and_rewrite(1, drained);
  FLEET_CHECK(d.ok());
  FLEET_CHECK_EQ(drained.size(), 1u);
  FLEET_CHECK_EQ(q.depth(), 1u);
  const Result p4 = q.push(entry_of("verdict", "c-3000000000"));
  FLEET_CHECK(p4.ok());
  FLEET_CHECK_EQ(q.depth(), 2u);
  const Result p5 = q.push(entry_of("fuel", ""));
  FLEET_CHECK(!p5.ok());
  FLEET_CHECK(p5.code == fleet::Code::QueueFull);

  // A fresh load sees the same depth the refusals left behind (crash-honest).
  Queue q2;
  FLEET_CHECK(q2.load(root + "/state", 2).ok());
  FLEET_CHECK_EQ(q2.depth(), 2u);
  cleanup_boundary(root);
}

FLEET_CASE(memd, queue_full_zero_slot_never_creates_file) {
  // queue_max = 0 is the degenerate bound (a config typo, not a policy): the
  // first push refuses, and validate-before-side-effect means the queue FILE
  // is not even created — a refused write leaves no trace behind.
  const std::string root = "t_memdb_qzero";
  cleanup_boundary(root);
  Queue q;
  FLEET_CHECK(q.load(root + "/state", 0).ok());
  FLEET_CHECK_EQ(q.depth(), 0u);
  const Result p = q.push(entry_of("demote", "c-4000000000"));
  FLEET_CHECK(!p.ok());
  FLEET_CHECK(p.code == fleet::Code::QueueFull);
  std::error_code ec;
  FLEET_CHECK(!fsx::exists(root + "/state/pending.jsonl", ec));
  FLEET_CHECK(!fsx::exists(root + "/state", ec));
  cleanup_boundary(root);
}

}  // namespace
}  // namespace fleet::memd
