// fleetcore memory store — P14-1 store lifecycle ops (fold semantics for
// disable|enable and flag|unflag; DROP rides the existing retire).
//
// NEW TU per the design spec §7 pack P14-1 (src/core/store.{hpp,cpp} + this
// file). The Makefile TEST_SRCS wildcard registers it — no Makefile edit, no
// new link target (Makefile:8 law, honored by every P2/P12 neighbour).
//
// Counted-cases law (test_memoryctl.cpp:6-10): every FLEET_CASE body carries
// explicit counted assertions; helper loops build fixtures only and never mint
// one. The CASE COUNT is never pinned in this file — the run measures it
// (design-count 12 here is the spec's §6 label; the suite total belongs to
// fleet-test's "totals", never to a comment).
//
// Wording law (test_memoryctl.cpp:15-17): the why-strings in collect_*/fold
// are the machine contract; tests pin FRAGMENTS of that wording.
//
// Coverage map (answers §6's numbered inventory of the store half, in order):
//   1 lc_disable_excludes_from_views · 2 lc_enable_restores_roundtrip ·
//   3 lc_flag_keeps_live_context · 4 lc_unflag_clears_mark ·
//   5 lc_retire_terminal_drop · 6 lc_disable_enable_bytes_identical ·
//   7 lc_backcompat_pre_p14_identical (the zero-migration proof; its two
//     shas are MEASURED by the out-of-band base-binary probe
//     proof/lc_probe.cpp — see proof/notes.md for provenance) ·
//   8 lc_disable_nonlive_refused · 9 lc_enable_not_disabled_refused ·
//   10 lc_flag_dropped_refused · 11 lc_op_grammar_new_ops_accepted ·
//   12 lc_new_op_full_validate_gate.
//
// Harness traps honored (test.hpp:35-58 + test_memoryctl.cpp:11-13): FLEET_CASE
// identifiers only; FLEET_CHECK_EQ operands are named locals only; no scoped-
// enum operand (no operator<< on fleet::Code) — code comparisons use
// FLEET_CHECK(r.code == Code::...).
//
// Byte-identity law under test: the golden gate. A fold that sees NO new op
// must emit byte-for-byte what HEAD af54604 emits, and the reversible pairs
// must return a store to the exact bytes it had at rest (no residue). Both are
// proven by comparing full fold dumps (path + bytes for every emitted file),
// never by counting lines.

#include "core/store.hpp"
#include "core/test.hpp"

#include <set>
#include <string>
#include <vector>

namespace fleet::store {

// ---- fixture helpers (builders only: no assertions inside loops) -----------

static std::string g_seed_claim(int n) {
  // deterministic ids for fixtures: 10 hex of sha256, always id_valid
  // (test_memoryctl.cpp:47-51 law — same seeds, same derivations).
  const std::string h = sha256_hex("seed:" + std::to_string(n));
  return "c-" + h.substr(2, 10);
}

static std::string mk_ev(const std::string& id, const std::string& op,
                        const std::string& cid, const std::string& ts,
                        const std::string& scope, const std::string& text,
                        const std::string& kind, const std::string& ref,
                        const std::string& quote) {
  std::vector<fleet::Json::Pair> src;
  src.push_back({"kind", fleet::Json::make_string(kind)});
  src.push_back({"ref", fleet::Json::make_string(ref)});
  src.push_back({"quote", fleet::Json::make_string(quote)});
  std::vector<fleet::Json::Pair> m;
  m.push_back({"id", fleet::Json::make_string(id)});
  m.push_back({"op", fleet::Json::make_string(op)});
  m.push_back({"claim_id", fleet::Json::make_string(cid)});
  m.push_back({"ts", fleet::Json::make_string(ts)});
  m.push_back({"scope", fleet::Json::make_string(scope)});
  m.push_back({"actor", fleet::Json::make_string("operator")});
  m.push_back({"text", fleet::Json::make_string(text)});
  m.push_back({"source", fleet::Json::make_object(std::move(src))});
  return fleet::Json::make_object(std::move(m)).dump();
}

static std::string join_lines(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& l : lines) {
    out += l;
    out += "\n";
  }
  return out;
}

// A fold's ENTIRE output as one comparable string: path + bytes per emitted
// file, in emit order. Two stores are byte-identical iff these strings are —
// the same truth test fold_check uses (per-file sha256), stated in one value.
static std::string fold_dump(const std::vector<FoldFile>& files) {
  std::string out;
  for (const FoldFile& f : files) {
    out += f.path;
    out += "|";
    out += f.bytes;
    out += "\n";
  }
  return out;
}

// The pre-P14 corpus: ONLY the ops that existed at HEAD af54604 (assert,
// amend, note, demote, retire). Built with the same helper the out-of-band
// base-binary probe uses (proof/lc_probe.cpp), and pinned by its joined-bytes
// sha256 so the test corpus provably equals the probe's corpus.
static std::vector<std::string> pre_p14_fixture() {
  return {
      mk_ev(g_seed_claim(400), "assert", g_seed_claim(401),
            "2026-12-02T04:00:00Z", "fleet", "pre-p14 claim A", "doc", "file:a",
            "quoted A"),
      mk_ev(g_seed_claim(402), "amend", g_seed_claim(401),
            "2026-12-02T04:01:00Z", "fleet", "pre-p14 claim A amended", "doc",
            "file:a", "quoted A2"),
      mk_ev(g_seed_claim(403), "assert", g_seed_claim(404),
            "2026-12-02T04:02:00Z", "prefs", "pre-p14 claim B", "doc", "file:b",
            "quoted B"),
      mk_ev(g_seed_claim(405), "note", g_seed_claim(404),
            "2026-12-02T04:03:00Z", "prefs", "an annotation about B", "doc",
            "file:b", "quoted B2"),
      mk_ev(g_seed_claim(406), "demote", g_seed_claim(404),
            "2026-12-02T04:04:00Z", "prefs", "the demotion of B", "doc",
            "file:b", "quoted B3"),
      mk_ev(g_seed_claim(407), "assert", g_seed_claim(408),
            "2026-12-02T04:05:00Z", "fleet", "pre-p14 claim C", "doc", "file:c",
            "quoted C"),
      mk_ev(g_seed_claim(409), "retire", g_seed_claim(408),
            "2026-12-02T04:06:00Z", "fleet", "the retirement of C", "doc",
            "file:c", "quoted C4"),
  };
}

static std::string sha_of_fold(const std::vector<std::string>& evs) {
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  if (!r.ok()) return std::string("REFUSED:") + r.message;
  return sha256_hex(fold_dump(files));
}

// ---- 1: disable removes the claim from views/claims AND context.md ---------
FLEET_CASE(store, lc_disable_excludes_from_views) {
  // §6-1. The claim is LIVE before the disable, absent after: the fold's single
  // emission guard (the only exclusion chokepoint, §3) is what excludes it —
  // no per-surface filter was added anywhere.
  const std::string cid = g_seed_claim(1);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(2), "assert", cid,
                          "2026-12-02T04:00:00Z", "fleet", "live claim", "doc",
                          "file:a", "quoted A"),
      mk_ev(g_seed_claim(3), "disable", cid,
                          "2026-12-02T04:01:00Z", "fleet", "temporary off", "doc",
                          "file:a", "quoted B")};
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 1u);  // only context.md remains
  const std::string ctx_path = files[0].path;
  FLEET_CHECK_EQ(ctx_path, "views/context.md");
  const std::string ctx = files[0].bytes;
  FLEET_CHECK_EQ(ctx.find(cid), std::string::npos);  // not in context.md
  const std::string dump = fold_dump(files);
  FLEET_CHECK_EQ(dump.find(cid), std::string::npos);  // nor in any view file
}

// ---- 2: enable restores it (the reversible pair, round-trip) --------------
FLEET_CASE(store, lc_enable_restores_roundtrip) {
  // §6-2. assert → disable → enable reads exactly like assert: the claim is
  // back in the scope's claims file AND in context.md, with its pre-disable
  // content (the events, not an edit, are the record).
  const std::string cid = g_seed_claim(11);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(12), "assert", cid,
                          "2026-12-02T04:00:00Z", "fleet", "restored claim",
                          "doc", "file:a", "quoted A"),
      mk_ev(g_seed_claim(13), "disable", cid,
                          "2026-12-02T04:01:00Z", "fleet", "temporary off", "doc",
                          "file:a", "quoted B"),
      mk_ev(g_seed_claim(14), "enable", cid,
                          "2026-12-02T04:02:00Z", "fleet", "restore", "doc",
                          "file:a", "quoted C")};
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u);  // claims/fleet + context
  const std::string claims_path = files[0].path;
  FLEET_CHECK_EQ(claims_path, "views/claims/fleet.jsonl");
  const std::string claims = files[0].bytes;
  FLEET_CHECK(claims.find(cid) != std::string::npos);
  FLEET_CHECK(claims.find("restored claim") != std::string::npos);
  const std::string ctx = files[1].bytes;
  FLEET_CHECK(ctx.find(cid) != std::string::npos);
}

// ---- 3: flag keeps the claim live (context.md still carries it) -----------
FLEET_CASE(store, lc_flag_keeps_live_context) {
  // §6-3, the visible-but-inert law (§5, §8 ruling 3): flag marks; it does NOT
  // clear `live`, so the claim stays in every read surface the guard feeds.
  const std::string cid = g_seed_claim(21);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(22), "assert", cid,
                          "2026-12-02T04:00:00Z", "fleet", "flagged claim", "doc",
                          "file:a", "quoted A"),
      mk_ev(g_seed_claim(23), "flag", cid,
                          "2026-12-02T04:01:00Z", "fleet", "mark for review", "doc",
                          "file:a", "quoted B")};
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u);
  const std::string claims = files[0].bytes;
  FLEET_CHECK(claims.find(cid) != std::string::npos);
  const std::string ctx = files[1].bytes;
  FLEET_CHECK(ctx.find(cid) != std::string::npos);  // context.md still carries it
}

// ---- 4: unflag clears the mark; live unchanged throughout ------------------
FLEET_CASE(store, lc_unflag_clears_mark) {
  // §6-4. Nothing was ever excluded, so the fold bytes at rest after
  // flag→unflag equal the fold bytes of the never-flagged store.
  const std::string base = sha_of_fold({
      mk_ev(g_seed_claim(31), "assert",
                          g_seed_claim(32), "2026-12-02T04:00:00Z",
                          "fleet", "reviewed then cleared", "doc", "file:a",
                          "quoted A")});
  const std::string after = sha_of_fold({
      mk_ev(g_seed_claim(31), "assert",
                          g_seed_claim(32), "2026-12-02T04:00:00Z",
                          "fleet", "reviewed then cleared", "doc", "file:a",
                          "quoted A"),
      mk_ev(g_seed_claim(33), "flag",
                          g_seed_claim(32), "2026-12-02T04:01:00Z",
                          "fleet", "mark", "doc", "file:a", "quoted B"),
      mk_ev(g_seed_claim(34), "unflag",
                          g_seed_claim(32), "2026-12-02T04:02:00Z",
                          "fleet", "clear", "doc", "file:a", "quoted C")});
  FLEET_CHECK_EQ(base, after);
}

// ---- 5: retire (=DROP) excludes and is terminal (T4-class) ----------------
FLEET_CASE(store, lc_retire_terminal_drop) {
  // §6-5. DROP rides the existing retire: excluded from every view, terminal
  // in the state machine (the lifecycle pair cannot re-open it — the enable
  // refusal is the store-level statement of "T4 is audit-only"), and the
  // events themselves stay the audit record (fold never edits history).
  const std::string cid = g_seed_claim(41);
  const std::string assert_ev = mk_ev(
      g_seed_claim(42), "assert", cid, "2026-12-02T04:00:00Z",
      "fleet", "dropped claim", "doc", "file:a", "quoted A");
  const std::string drop_ev = mk_ev(
      g_seed_claim(43), "retire", cid, "2026-12-02T04:01:00Z",
      "fleet", "the drop", "doc", "file:a", "quoted B");
  std::vector<FoldFile> files;
  const Result r = fold_collect({assert_ev, drop_ev}, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 1u);
  const std::string ctx = files[0].bytes;
  FLEET_CHECK_EQ(ctx.find(cid), std::string::npos);
  // terminal: no lifecycle op re-opens a dropped claim.
  const std::string enable_ev = mk_ev(
      g_seed_claim(44), "enable", cid, "2026-12-02T04:02:00Z",
      "fleet", "try to re-open", "doc", "file:a", "quoted C");
  std::vector<FoldFile> none;
  const Result again =
      fold_collect({assert_ev, drop_ev, enable_ev}, none);
  FLEET_CHECK(!again.ok());
  FLEET_CHECK(again.code == Code::StoreRejected);
  const std::string msg = again.message;
  FLEET_CHECK(msg.find("enable of a claim that is not disabled") != std::string::npos);
}

// ---- 6: disable→enable yields byte-identical views to never-disabled ------
FLEET_CASE(store, lc_disable_enable_bytes_identical) {
  // §6-6 (reversibility, no residue): the full fold output — every path and
  // every byte — is equal, not merely "the claim comes back".
  const std::string cid = g_seed_claim(51);
  const std::string a = mk_ev(
      g_seed_claim(52), "assert", cid, "2026-12-02T04:00:00Z",
      "fleet", "round-tripped claim", "doc", "file:a", "quoted A");
  const std::string d = mk_ev(
      g_seed_claim(53), "disable", cid, "2026-12-02T04:01:00Z",
      "fleet", "off", "doc", "file:a", "quoted B");
  const std::string e = mk_ev(
      g_seed_claim(54), "enable", cid, "2026-12-02T04:02:00Z",
      "fleet", "on", "doc", "file:a", "quoted C");
  const std::string never = sha_of_fold({a});
  const std::string round = sha_of_fold({a, d, e});
  FLEET_CHECK_EQ(never, round);
}

// ---- 7: backward-compat — pre-P14-only events fold byte-identically -------
FLEET_CASE(store, lc_backcompat_pre_p14_identical) {
  // §6-7, the zero-migration proof. The two constants below are MEASURED, not
  // recalled: proof/lc_probe.cpp compiles the SAME fixture against the UNPATCHED
  // store at HEAD a1d66f2 (= snap @af54604 bytes) and prints both shas; the
  // first pins that this test's corpus is byte-for-byte the probe's corpus, the
  // second pins that this patched fold emits the exact bytes the base binary
  // emitted. Reason it holds by construction (§1a/§1d): no new op is present,
  // so the walk leaves every claim at the default enabled state and computes
  // `live` by the existing rules only, and build_claim_line is unchanged — so
  // golden fixtures and `fold --check` keep passing untouched, with ZERO
  // migration and ZERO rewrite.
  const std::vector<std::string> evs = pre_p14_fixture();
  const std::string fixture_sha =
      sha256_hex(join_lines(evs));
  const std::string fixture_pin =
      "5e3a0d6be32728515a91fb547f7f2ef5f986dbbca91129dc384ded5ec466d658";
  FLEET_CHECK_EQ(fixture_sha, fixture_pin);
  // the corpus truly carries no lifecycle op (old rows must read enabled):
  const std::string corpus = join_lines(evs);
  FLEET_CHECK_EQ(corpus.find("\"disable\""), std::string::npos);
  FLEET_CHECK_EQ(corpus.find("\"enable\""), std::string::npos);
  FLEET_CHECK_EQ(corpus.find("\"flag\""), std::string::npos);
  FLEET_CHECK_EQ(corpus.find("\"unflag\""), std::string::npos);
  // structural truth, then the byte pin:
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u);  // claims/fleet (A only) + context.md
  const std::string p0 = files[0].path;
  FLEET_CHECK_EQ(p0, "views/claims/fleet.jsonl");
  const std::string p1 = files[1].path;
  FLEET_CHECK_EQ(p1, "views/context.md");
  const std::string claims = files[0].bytes;
  FLEET_CHECK(claims.find("pre-p14 claim A amended") != std::string::npos);
  FLEET_CHECK_EQ(claims.find(g_seed_claim(404)),
                 std::string::npos);  // demoted B is out of views
  FLEET_CHECK_EQ(claims.find(g_seed_claim(408)),
                 std::string::npos);  // retired C is out of views
  const std::string fold_sha = sha_of_fold(evs);
  const std::string fold_pin =
      "c706f39346329c5cfd17fbf3ffca29ff492ba2f4bfec16d0ea9422ecc176473a";
  FLEET_CHECK_EQ(fold_sha, fold_pin);
}

// ---- 8: fold refuses disable of a non-live claim --------------------------
FLEET_CASE(store, lc_disable_nonlive_refused) {
  // §6-8, fail-closed: never-born, and a claim that is already disabled
  // (not-live) are both refused — the pair cannot double-disable.
  std::vector<FoldFile> none;
  const Result never = fold_collect(
      {mk_ev(g_seed_claim(61), "disable",
                           g_seed_claim(62), "2026-12-02T04:00:00Z",
                           "fleet", "disable of an unborn claim", "doc", "file:a",
                           "quoted A")},
      none);
  FLEET_CHECK(!never.ok());
  FLEET_CHECK(never.code == Code::StoreRejected);
  const std::string m1 = never.message;
  FLEET_CHECK(m1.find("disable of a claim that is not live") != std::string::npos);
  std::vector<FoldFile> none2;
  const Result twice = fold_collect(
      {mk_ev(g_seed_claim(63), "assert",
                           g_seed_claim(64), "2026-12-02T04:00:00Z",
                           "fleet", "one-disable claim", "doc", "file:a", "quoted A"),
       mk_ev(g_seed_claim(65), "disable",
                           g_seed_claim(64), "2026-12-02T04:01:00Z",
                           "fleet", "off", "doc", "file:a", "quoted B"),
       mk_ev(g_seed_claim(66), "disable",
                           g_seed_claim(64), "2026-12-02T04:02:00Z",
                           "fleet", "off again", "doc", "file:a", "quoted C")},
      none2);
  FLEET_CHECK(!twice.ok());
  FLEET_CHECK(twice.code == Code::StoreRejected);
  const std::string m2 = twice.message;
  FLEET_CHECK(m2.find("disable of a claim that is not live") != std::string::npos);
}

// ---- 9: fold refuses enable of a non-disabled claim -----------------------
FLEET_CASE(store, lc_enable_not_disabled_refused) {
  // §6-9. `enable` is the undo half ONLY where `disable` left a mark: a live
  // claim (enabled or review) and an unborn claim are both refused.
  std::vector<FoldFile> none;
  const Result live_again = fold_collect(
      {mk_ev(g_seed_claim(71), "assert",
                           g_seed_claim(72), "2026-12-02T04:00:00Z",
                           "fleet", "still live", "doc", "file:a", "quoted A"),
       mk_ev(g_seed_claim(73), "enable",
                           g_seed_claim(72), "2026-12-02T04:01:00Z",
                           "fleet", "enable of a live claim", "doc", "file:a",
                           "quoted B")},
      none);
  FLEET_CHECK(!live_again.ok());
  FLEET_CHECK(live_again.code == Code::StoreRejected);
  const std::string m1 = live_again.message;
  FLEET_CHECK(m1.find("enable of a claim that is not disabled") != std::string::npos);
  std::vector<FoldFile> none2;
  const Result unborn = fold_collect(
      {mk_ev(g_seed_claim(74), "enable",
                           g_seed_claim(75), "2026-12-02T04:00:00Z",
                           "fleet", "enable of an unborn claim", "doc", "file:a",
                           "quoted A")},
      none2);
  FLEET_CHECK(!unborn.ok());
  FLEET_CHECK(unborn.code == Code::StoreRejected);
  const std::string m2 = unborn.message;
  FLEET_CHECK(m2.find("enable of a claim that is not disabled") != std::string::npos);
}

// ---- 10: fold refuses flag on a dropped claim -----------------------------
FLEET_CASE(store, lc_flag_dropped_refused) {
  // §6-10, plus the sibling refusal the pair implies: a disabled (not-live)
  // claim carries no review mark either.
  std::vector<FoldFile> none;
  const Result on_dropped = fold_collect(
      {mk_ev(g_seed_claim(81), "assert",
                           g_seed_claim(82), "2026-12-02T04:00:00Z",
                           "fleet", "dropped then flagged", "doc", "file:a", "quoted A"),
       mk_ev(g_seed_claim(83), "retire",
                           g_seed_claim(82), "2026-12-02T04:01:00Z",
                           "fleet", "the drop", "doc", "file:a", "quoted B"),
       mk_ev(g_seed_claim(84), "flag",
                           g_seed_claim(82), "2026-12-02T04:02:00Z",
                           "fleet", "mark a dropped claim", "doc", "file:a",
                           "quoted C")},
      none);
  FLEET_CHECK(!on_dropped.ok());
  FLEET_CHECK(on_dropped.code == Code::StoreRejected);
  const std::string m1 = on_dropped.message;
  FLEET_CHECK(m1.find("flag of a dropped claim") != std::string::npos);
  std::vector<FoldFile> none2;
  const Result on_disabled = fold_collect(
      {mk_ev(g_seed_claim(85), "assert",
                           g_seed_claim(86), "2026-12-02T04:00:00Z",
                           "fleet", "disabled then flagged", "doc", "file:a", "quoted A"),
       mk_ev(g_seed_claim(87), "disable",
                           g_seed_claim(86), "2026-12-02T04:01:00Z",
                           "fleet", "off", "doc", "file:a", "quoted B"),
       mk_ev(g_seed_claim(88), "flag",
                           g_seed_claim(86), "2026-12-02T04:02:00Z",
                           "fleet", "mark a disabled claim", "doc", "file:a",
                           "quoted C")},
      none2);
  FLEET_CHECK(!on_disabled.ok());
  FLEET_CHECK(on_disabled.code == Code::StoreRejected);
  const std::string m2 = on_disabled.message;
  FLEET_CHECK(m2.find("flag of a claim that is not live") != std::string::npos);
}

// ---- 11: the op grammar accepts the 4 new ops, rejects an unknown one -----
FLEET_CASE(store, lc_op_grammar_new_ops_accepted) {
  // §6-11: collect_event_shape is the op-grammar validator ("invalid op",
  // store.cpp:596-599 at HEAD). Each new op is now shape-valid with an
  // unchanged payload; an invented lifecycle op that is NOT in the grammar is
  // still refused with the same wording, now listing the full set.
  const char* ops[] = {"disable", "enable", "flag", "unflag"};
  std::size_t accepted = 0;
  for (const char* op : ops) {
    const std::string line = mk_ev(
        g_seed_claim(90), op, g_seed_claim(91),
        "2026-12-02T04:00:00Z", "fleet", "shape probe", "doc", "file:a",
        "quoted A");
    fleet::Json ev;
    const Result p = parse_event_line(line, ev);
    FLEET_CHECK(p.ok());
    std::vector<std::string> why;
    std::set<std::string> none;
    const std::size_t n =
        collect_event_shape(ev, none, "", why);
    FLEET_CHECK_EQ(n, 0u);
    FLEET_CHECK(why.empty());
    ++accepted;
  }
  FLEET_CHECK_EQ(accepted, 4u);
  // the unknown-op half: "unretire" is not in the grammar (no un-drop law).
  const std::string bad = mk_ev(
      g_seed_claim(92), "unretire", g_seed_claim(93),
      "2026-12-02T04:00:00Z", "fleet", "invented op", "doc", "file:a",
      "quoted A");
  fleet::Json ev2;
  const Result p2 = parse_event_line(bad, ev2);
  FLEET_CHECK(p2.ok());
  std::vector<std::string> why2;
  std::set<std::string> none2;
  const std::size_t n2 = collect_event_shape(ev2, none2, "", why2);
  FLEET_CHECK_EQ(n2, 1u);
  const std::string w = why2[0];
  FLEET_CHECK(w.find("invalid op") != std::string::npos);
  FLEET_CHECK(w.find("disable|enable|flag|unflag") != std::string::npos);
}

// ---- 12: a new-op event passes the FULL validate gate (gate unchanged) ----
FLEET_CASE(store, lc_new_op_full_validate_gate) {
  // §6-12: the new ops ride the SAME gate — id/ts/actor/quote/sizes laws are
  // untouched, so a well-formed disable passes end to end, and the mandatory-
  // quote law still refuses a bare one (the gate was not widened for P14).
  const std::string good = mk_ev(
      g_seed_claim(100), "disable", g_seed_claim(101),
      "2026-12-02T04:00:00Z", "fleet", "a well-formed disable", "doc",
      "file:a", "quoted A");
  fleet::Json ev;
  const Result p = parse_event_line(good, ev);
  FLEET_CHECK(p.ok());
  StoreSchema lim;
  std::set<std::string> none;
  const Result v = validate_event(ev, lim, none, "");
  FLEET_CHECK(v.ok());
  const Result vl = validate_event_line(good, lim, none, "");
  FLEET_CHECK(vl.ok());
  // the unchanged quote law still refuses a quote-less disable:
  std::vector<fleet::Json::Pair> src;
  src.push_back({"kind", fleet::Json::make_string("doc")});
  src.push_back({"ref", fleet::Json::make_string("file:a")});
  std::vector<fleet::Json::Pair> m;
  m.push_back({"id", fleet::Json::make_string(g_seed_claim(102))});
  m.push_back({"op", fleet::Json::make_string("disable")});
  m.push_back({"claim_id", fleet::Json::make_string(g_seed_claim(103))});
  m.push_back({"ts", fleet::Json::make_string("2026-12-02T04:00:00Z")});
  m.push_back({"scope", fleet::Json::make_string("fleet")});
  m.push_back({"actor", fleet::Json::make_string("operator")});
  m.push_back({"text", fleet::Json::make_string("summary-only disable")});
  m.push_back({"source", fleet::Json::make_object(std::move(src))});
  const std::string bare_line = fleet::Json::make_object(std::move(m)).dump();
  fleet::Json ev2;
  const Result p2 = parse_event_line(bare_line, ev2);
  FLEET_CHECK(p2.ok());
  const Result v2 = validate_event(ev2, lim, none, "");
  FLEET_CHECK(!v2.ok());
  FLEET_CHECK(v2.code == Code::StoreRejected);
  const std::string det = v2.detail;
  FLEET_CHECK(det.find("source.quote missing or empty") != std::string::npos);
}

}  // namespace fleet::store
