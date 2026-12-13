// fleetcore memory store — P2 unit tests (core/store.* + this test TU).
// Naming: brief deliverable 2 pins "src/tests/test_memoryctl*.cpp" for the P2
// unit-test source; this file follows that convention (the lead's "test_store
// .cpp" guess deviates). Suite token is `store`: the
// module under test is fleet::store (landed convention: suite = module name).
//
// Counted-cases law: every FLEET_CASE body carries explicit counted
// assertions; no loop mints an assertion (helper loops build fixtures only,
// never checks). The CASE COUNT is never pinned here (audit F-18: re-measure,
// do not re-pin — the suite's numbers belong to the run, not the comment).
// Harness trap honored: FLEET_CHECK_EQ operands are always named locals —
// never a chain ending in a reference-returning method, and never a scoped
// enum operand (no operator<< on fleet::Code — use FLEET_CHECK(r.code == …)).
//
// Wording law: the why-strings in collect_* are stable greppable text (their
// content is the machine contract for lint output); tests pin fragments of
// that wording — this file is the first pin set for those strings.
//
// Acceptance-checklist mapping (§4, brief): every hook reject class has a
// case — malformed id (reject_malformed_id), malformed op (reject_bad_op),
// schema violation (reject_missing_quote, schema_violations, parse_line
// dup-key/not-JSON),
// missing source.quote (reject_missing_quote), out-of-order ts (reject_out_of
// _order, commit_order_refused), unknown scope (reject_unknown_scope),
// oversized payload (reject_oversize), invalid UTF-8 (reject_invalid_utf8),
// secret pattern (secret_law, reject_secret_pattern end-to-end through
// validate+commit), view drift
// (reject_view_drift); double-fold sha equality (fold_determinism,
// fold_check_clean, fold_check_double); append-only (commit_pair_append);
// lint both directions (lint_clean, lint_dirty, lint_exception).

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#endif
#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace fsx = std::filesystem;

namespace fleet::store {

// ---- fixture helpers (builders only: no assertions inside loops) -----------

static std::string g_seed_claim(int n) {
  // deterministic ids for fixtures: 10 hex of sha256, always id_valid.
  const std::string h = sha256_hex("seed:" + std::to_string(n));
  return "c-" + h.substr(2, 10);
}

static std::string mk_ev(const std::string& id, const std::string& op, const std::string& cid,
                         const std::string& ts, const std::string& scope, const std::string& text,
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

// same shape, but WITHOUT source.quote — the "summary-only is illegal" line.
static std::string mk_ev_noquote(const std::string& id, const std::string& cid,
                                 const std::string& ts, const std::string& scope,
                                 const std::string& text) {
  std::vector<fleet::Json::Pair> src;
  src.push_back({"kind", fleet::Json::make_string("doc")});
  src.push_back({"ref", fleet::Json::make_string("file:x")});
  std::vector<fleet::Json::Pair> m;
  m.push_back({"id", fleet::Json::make_string(id)});
  m.push_back({"op", fleet::Json::make_string("assert")});
  m.push_back({"claim_id", fleet::Json::make_string(cid)});
  m.push_back({"ts", fleet::Json::make_string(ts)});
  m.push_back({"scope", fleet::Json::make_string(scope)});
  m.push_back({"actor", fleet::Json::make_string("operator")});
  m.push_back({"text", fleet::Json::make_string(text)});
  m.push_back({"source", fleet::Json::make_object(std::move(src))});
  return fleet::Json::make_object(std::move(m)).dump();
}

static void write_file(const std::string& path, const std::string& content) {
  fsx::path pp(path);
  std::error_code mkec;
  fsx::create_directories(pp.parent_path(), mkec);
  // Hardened (B9b): a fixture that did not land fails the case here, at the
  // write site. FLEET_CHECK throws fleet::AssertionFail and the runner
  // (src/core/test.cpp:78) catches it and reports the case, so the harness's
  // own mechanism works inside this plain helper and is used, not improvised.
  // The counted-cases law above is untouched: this helper is not a loop, and
  // these are failure paths, not census.
  FLEET_CHECK(!mkec);
  std::ofstream f(path, std::ios::binary);
  FLEET_CHECK(f.is_open());
  f << content;
  f.close();
  FLEET_CHECK(!f.fail()); // write or close failed
  std::error_code szec;
  const auto landed = fsx::file_size(pp, szec);
  FLEET_CHECK(!szec);
  const auto want = content.size();
  FLEET_CHECK_EQ(landed, want);
}

static std::string str_replace_once(std::string s, const std::string& from, const std::string& to) {
  const std::size_t at = s.find(from);
  if (at == std::string::npos)
    return s;
  s.replace(at, from.size(), to);
  return s;
}

static void cleanup(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(fsx::path(root), ec);
}

// Fixture-tree law: every fixture ts shares 2026-12-02, so the OQ-09 daily
// file name is fixed below. tpath/tneedle/trepl tamper one views file after
// writing the byte-exact re-fold ("" tpath = clean tree).
static void build_tree(const std::string& root, const std::vector<std::string>& evs,
                       const std::string& tpath, const std::string& tneedle,
                       const std::string& trepl) {
  std::string joined;
  for (const std::string& l : evs)
    joined += l + "\n";
  write_file(root + "/events/events-2026-12-02.jsonl", joined);
  std::vector<FoldFile> files;
  fold_collect(evs, files); // fixtures are fold-valid by construction
  for (const FoldFile& f : files) {
    std::string bytes = f.bytes;
    if (!tpath.empty() && f.path == tpath) {
      bytes = str_replace_once(bytes, tneedle, trepl);
    }
    write_file(root + "/" + f.path, bytes);
  }
}

// ---- the ten hook-reject classes + laws ------------------------------------

FLEET_CASE(store, sha_vectors) {
  const std::string empty = sha256_hex("");
  const std::string abc = sha256_hex("abc");
  FLEET_CHECK_EQ(empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  FLEET_CHECK_EQ(abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

FLEET_CASE(store, id_derivation) {
  // sha256-derived ids: fixed vectors pinned from exact Decimal/hashlib
  // computation.
  const std::string i0 = id_from_seed("p2seed#0");
  const std::string i1 = id_from_seed("p2seed#1");
  FLEET_CHECK_EQ(i0, "c-dc99b35da7");
  FLEET_CHECK_EQ(i1, "c-40344a9891");
  FLEET_CHECK(id_valid(i0));
  const std::optional<std::string> name = daily_file_name("2026-12-02T04:00:00Z");
  FLEET_CHECK(name.has_value());
  const std::string nm = *name;
  FLEET_CHECK_EQ(nm, "events-2026-12-02.jsonl");
  FLEET_CHECK(!daily_file_name("2026-12-02T04:00:00+00").has_value());
}

FLEET_CASE(store, id_seeded_exhaust) {
  std::set<std::string> all;
  for (int k = 0; k < 64; ++k)
    all.insert(id_from_seed(std::string("exh#") + std::to_string(k)));
  std::string out;
  Result r = next_unique_id_seeded(all, "exh", out);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("id generation refused") != std::string::npos);
  FLEET_CHECK_EQ(out, "");
  all.erase(id_from_seed("exh#0"));
  Result r2 = next_unique_id_seeded(all, "exh", out);
  FLEET_CHECK(r2.ok());
  const std::string got = out;
  const std::string want = id_from_seed("exh#0");
  FLEET_CHECK_EQ(got, want);
}

FLEET_CASE(store, id_random_shape) {
  std::set<std::string> none;
  std::string out;
  Result r = next_unique_id(none, out);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(id_valid(out));
  FLEET_CHECK_EQ(out.size(), 12u);
}

FLEET_CASE(store, scope_vocab) {
  FLEET_CHECK(scope_known("fleet"));
  FLEET_CHECK(scope_known("prefs"));
  FLEET_CHECK(scope_known("um780"));
  FLEET_CHECK(scope_known("r9under"));
  FLEET_CHECK(scope_known("project:fleet-cpp"));
  FLEET_CHECK(!scope_known("garage"));
  FLEET_CHECK(!scope_known("project:"));
  FLEET_CHECK(!scope_known("project:Fleet"));
  FLEET_CHECK(!scope_known("project:fleet cpp"));
}

FLEET_CASE(store, utf8_strict) {
  FLEET_CHECK(utf8_well_formed("plain ascii"));
  FLEET_CHECK(utf8_well_formed("\xC3\xA9"));         // é
  FLEET_CHECK(utf8_well_formed("\xF0\x9F\x98\x80")); // grinning emoji
  FLEET_CHECK(utf8_well_formed("\xEF\xBF\xBF"));
  FLEET_CHECK(utf8_well_formed("\xF4\x8F\xBF\xBF")); // U+10FFFF
  FLEET_CHECK(!utf8_well_formed("\xC3\x28"));
  FLEET_CHECK(!utf8_well_formed("\xE0\x80\x80")); // overlong
  FLEET_CHECK(!utf8_well_formed("\xC0\xAF"));
  FLEET_CHECK(!utf8_well_formed("\xED\xB0\xA6"));            // lone surrogate
  FLEET_CHECK(!utf8_well_formed("\xF4\x90\x80\x80"));        // > U+10FFFF
  FLEET_CHECK(!utf8_well_formed("\xF0\x9F\x98"));            // truncated
  FLEET_CHECK(!utf8_well_formed(std::string("N\x00UL", 4))); // NUL (flagged)
  // B-3 boundary vectors (lead-accepted set): EF BF BF already asserted above;
  // E0 A0 80 is the corrected 3-byte-lead path (extra=2 now).
  FLEET_CHECK(utf8_well_formed("\xE4\xB8\xAD\xE6\x96\x87")); // 中文 → true
  FLEET_CHECK(utf8_well_formed("\xE0\xA0\x80"));             // U+0800 → true
  FLEET_CHECK(!utf8_well_formed("\xE6\xB1"));                // truncated → false
  FLEET_CHECK(!utf8_well_formed("\xEF\xBF"));                // truncated → false
  FLEET_CHECK(!utf8_well_formed("\xE4\xB8"));                // truncated → false
}

FLEET_CASE(store, ts_law) {
  FLEET_CHECK(ts_valid("2026-12-02T04:00:00Z"));
  FLEET_CHECK(ts_valid("2024-02-29T23:59:59Z")); // leap day
  FLEET_CHECK(!ts_valid("2026-02-29T00:00:00Z"));
  FLEET_CHECK(!ts_valid("2026-13-02T00:00:00Z"));
  FLEET_CHECK(!ts_valid("2026-12-02T24:00:00Z"));
  FLEET_CHECK(!ts_valid("2026-12-02T04:00:00+00"));
  FLEET_CHECK(!ts_valid("2026-12-2T04:00:00Z"));
  FLEET_CHECK(!ts_valid("2026-12-02t04:00:00Z"));
  FLEET_CHECK(!ts_valid("2026-12-02T04:00:60Z")); // no leap second (flagged)
}

FLEET_CASE(store, secret_law) {
  const auto hit1 = secret_pattern_find("rotates the session Token nightly");
  FLEET_CHECK(hit1.has_value());
  const std::string w1 = *hit1;
  FLEET_CHECK_EQ(w1, "token");
  const auto hit2 = secret_pattern_find("Cookie: abcd");
  FLEET_CHECK(hit2.has_value());
  const auto hit3 = secret_pattern_find("PASSWORD=...");
  FLEET_CHECK(hit3.has_value());
  FLEET_CHECK(!secret_pattern_find("the board host list loads fine").has_value());
}

FLEET_CASE(store, reject_secret_pattern) {
  // End-to-end secret refusal through validate AND commit: "token/password/
  // cookie patterns fail the commit" (L90). Also pins the S-3 law: a refused
  // commit leaves NO filesystem side effect (no mkdir on refusal).
  const std::string line =
      mk_ev(g_seed_claim(70), "assert", g_seed_claim(71), "2026-12-02T04:00:00Z", "fleet",
            "rotates the session Token nightly", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("secret pattern: token") != std::string::npos);
  const std::string root = "t_store_secret";
  cleanup(root);
  std::string target;
  Result c = commit_event(root, line, lim, none, target);
  FLEET_CHECK(!c.ok());
  FLEET_CHECK_EQ(c.message, msg);
  ScanReport sr;
  scan_dir(root + "/events", false, sr);
  const bool nodir = sr.no_directory;
  FLEET_CHECK_EQ(nodir, true); // refused commit: no events/ was created
  cleanup(root);
}

FLEET_CASE(store, parse_line) {
  // (a) valid line parses.
  const std::string good = mk_ev(g_seed_claim(1), "note", g_seed_claim(2), "2026-12-02T04:00:00Z",
                                 "fleet", "noting a fact", "doc", "file:x", "quoted text");
  fleet::Json ev;
  Result ok = parse_event_line(good, ev);
  FLEET_CHECK(ok.ok());
  // (b) duplicate keys are refused (last-wins hides one value).
  const std::string dup = R"({"id":"c-aaaaaaaaaa","op":"note","id":"c-bbbbbbbbbb"})";
  fleet::Json ev2;
  Result r = parse_event_line(dup, ev2);
  FLEET_CHECK(!r.ok());
  const std::string dupmsg = r.message;
  FLEET_CHECK_EQ(dupmsg, "duplicate object keys in event line");
  // (c) CR is refused (LF-only file law).
  const std::string crcr = "{\"id\":\"c-aaaaaaaaaa\"}\r";
  Result r2 = parse_event_line(crcr, ev2);
  FLEET_CHECK(!r2.ok());
  // (d) not-JSON is refused.
  Result r3 = parse_event_line("not json at all", ev2);
  FLEET_CHECK(!r3.ok());
}

FLEET_CASE(store, reject_malformed_id) {
  const std::string line = mk_ev("x-123", "assert", g_seed_claim(3), "2026-12-02T04:00:00Z",
                                 "fleet", "text here", "doc", "file:x", "quote text");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == Code::StoreRejected);
  const std::string det = r.detail;
  FLEET_CHECK(det.find("malformed event id") != std::string::npos);
}

FLEET_CASE(store, reject_bad_op) {
  const std::string line = mk_ev(g_seed_claim(4), "merge", g_seed_claim(5), "2026-12-02T04:00:00Z",
                                 "fleet", "text here", "doc", "file:x", "quote text");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  const std::string det = r.detail;
  FLEET_CHECK(det.find("invalid op") != std::string::npos);
}

FLEET_CASE(store, reject_missing_quote) {
  // "summary-only is illegal" (L89-90): the missing source.quote class.
  const std::string line = mk_ev_noquote(g_seed_claim(6), g_seed_claim(7), "2026-12-02T04:00:00Z",
                                         "fleet", "a summary without a quote");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  const std::string det = r.detail;
  FLEET_CHECK(det.find("source.quote missing or empty") != std::string::npos);
}

FLEET_CASE(store, reject_unknown_scope) {
  const std::string line = mk_ev(g_seed_claim(8), "assert", g_seed_claim(9), "2026-12-02T04:00:00Z",
                                 "garage", "text here", "doc", "file:x", "quote text");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  const std::string det = r.detail;
  FLEET_CHECK(det.find("unknown scope") != std::string::npos);
}

FLEET_CASE(store, reject_invalid_utf8) {
  // raw byte 0xA4 inside the JSON text — Json::parse rejects invalid UTF-8
  // anywhere in the line (json.hpp:56-57), which answers the hook class.
  std::string line = mk_ev(g_seed_claim(10), "assert", g_seed_claim(11), "2026-12-02T04:00:00Z",
                           "fleet", "capsized", "doc", "file:x", "quote text");
  const std::size_t at = line.find("capsized");
  FLEET_CHECK(at != std::string::npos);
  line.insert(at + 3, "\xA4");
  FLEET_CHECK(!utf8_well_formed(line));
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
}

FLEET_CASE(store, reject_oversize) {
  StoreSchema lim;
  lim.max_text_bytes = 16;
  const std::string line =
      mk_ev(g_seed_claim(12), "assert", g_seed_claim(13), "2026-12-02T04:00:00Z", "fleet",
            std::string(40, 'a'), "doc", "file:x", "q");
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == Code::StoreRejected);
  const std::string det = r.detail;
  // measured numbers in the wording: the bound claim is exact, not vague.
  FLEET_CHECK(det.find("40 bytes > max_text_bytes 16") != std::string::npos);
}

FLEET_CASE(store, reject_out_of_order) {
  const std::string line =
      mk_ev(g_seed_claim(14), "assert", g_seed_claim(15), "2026-12-02T09:00:00Z", "fleet",
            "text here", "doc", "file:x", "quote text");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "2026-12-02T10:00:00Z");
  FLEET_CHECK(!r.ok());
  const std::string det = r.detail;
  FLEET_CHECK(det.find("out-of-order ts") != std::string::npos);
}

FLEET_CASE(store, reject_view_drift) {
  // the "view drift" hook class = fold identity broken (L95 + L92-94).
  const std::string root = "t_store_drift";
  cleanup(root);
  const std::string cid1 = g_seed_claim(16);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(17), "assert", cid1, "2026-12-02T04:00:00Z", "fleet", "first live claim",
            "doc", "file:a", "quoted A"),
  };
  build_tree(root, evs, "views/context.md", "do not edit", "do not edits");
  StoreSchema lim;
  std::vector<FoldCheckRow> rows;
  Result r = fold_check(root, lim, rows);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("fold identity broken") != std::string::npos);
  FLEET_CHECK_EQ(rows.size(), 2u); // claims file + context.md
  const std::string want1 = rows[1].want_sha256;
  const std::string have1 = rows[1].have_sha256;
  FLEET_CHECK(!want1.empty());
  FLEET_CHECK(!have1.empty());
  FLEET_CHECK(want1 != have1);
  cleanup(root);
}

// ---- commit: append-only, fail-closed --------------------------------------

FLEET_CASE(store, commit_ok) {
  const std::string root = "t_store_commit_ok";
  cleanup(root);
  const std::string line =
      mk_ev(g_seed_claim(18), "assert", g_seed_claim(19), "2026-12-02T04:00:00Z", "fleet",
            "the first committed claim", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  std::string target;
  Result r = commit_event(root, line, lim, none, target);
  FLEET_CHECK(r.ok());
  const std::string t = target;
  FLEET_CHECK_EQ(t, "events/events-2026-12-02.jsonl");
  const std::string det = r.detail;
  FLEET_CHECK(det.find("appended 1 line") != std::string::npos);
  // verbatim append: the file's single line is exactly the caller's bytes.
  std::vector<std::string> lines;
  Result rl = read_lines(root + "/events/events-2026-12-02.jsonl", lines);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(lines.size(), 1u);
  const std::string got0 = lines[0];
  FLEET_CHECK_EQ(got0, line);
  cleanup(root);
}

FLEET_CASE(store, commit_pair_append) {
  // the append-only law verified by suite fixture: two events, first line
  // byte-unchanged after the second append, no rewrite path taken.
  const std::string root = "t_store_commit_pair";
  cleanup(root);
  const std::string l1 = mk_ev(g_seed_claim(20), "assert", g_seed_claim(21), "2026-12-02T04:00:00Z",
                               "fleet", "first claim", "doc", "file:a", "quoted A");
  const std::string l2 = mk_ev(g_seed_claim(22), "amend", g_seed_claim(21), "2026-12-02T05:00:00Z",
                               "fleet", "amended claim", "doc", "file:a", "quoted A amended");
  StoreSchema lim;
  std::set<std::string> none;
  std::string target;
  Result r1 = commit_event(root, l1, lim, none, target);
  FLEET_CHECK(r1.ok());
  Result r2 = commit_event(root, l2, lim, none, target);
  FLEET_CHECK(r2.ok());
  std::vector<std::string> lines;
  Result rl = read_lines(root + "/events/events-2026-12-02.jsonl", lines);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(lines.size(), 2u);
  const std::string got0 = lines[0];
  const std::string got1 = lines[1];
  FLEET_CHECK_EQ(got0, l1);
  FLEET_CHECK_EQ(got1, l2);
  cleanup(root);
}

FLEET_CASE(store, commit_order_refused) {
  const std::string root = "t_store_commit_order";
  cleanup(root);
  const std::string l1 = mk_ev(g_seed_claim(23), "assert", g_seed_claim(24), "2026-12-02T05:00:00Z",
                               "fleet", "later first", "doc", "file:a", "quoted A");
  const std::string l2 = mk_ev(g_seed_claim(25), "note", g_seed_claim(26), "2026-12-02T04:00:00Z",
                               "fleet", "earlier second", "doc", "file:a", "quoted B");
  StoreSchema lim;
  std::set<std::string> none;
  std::string target;
  Result r1 = commit_event(root, l1, lim, none, target);
  FLEET_CHECK(r1.ok());
  Result r2 = commit_event(root, l2, lim, none, target);
  FLEET_CHECK(!r2.ok());
  const std::string msg = r2.message;
  FLEET_CHECK(msg.find("out-of-order ts") != std::string::npos);
  // fail-closed: the refused line never reached the file.
  std::vector<std::string> lines;
  Result rl = read_lines(root + "/events/events-2026-12-02.jsonl", lines);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(lines.size(), 1u);
  const std::string got0 = lines[0];
  FLEET_CHECK_EQ(got0, l1);
  cleanup(root);
}

FLEET_CASE(store, commit_corrupt_tail_refused) {
  // an unparseable tail line blocks the append: no silent ordering past it.
  const std::string root = "t_store_commit_tail";
  cleanup(root);
  write_file(root + "/events/events-2026-12-02.jsonl", "not json at all\n");
  const std::string l1 = mk_ev(g_seed_claim(27), "assert", g_seed_claim(28), "2026-12-02T06:00:00Z",
                               "fleet", "clean event", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  std::string target;
  Result r = commit_event(root, l1, lim, none, target);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("unparseable line") != std::string::npos);
  cleanup(root);
}

// ---- fold: derivation, determinism, identity -------------------------------

FLEET_CASE(store, fold_basic_derivation) {
  // assert c1 (fleet) + assert c2 (um780) + retire c1 → only c2 is in views.
  const std::string cid1 = g_seed_claim(29);
  const std::string cid2 = g_seed_claim(30);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(31), "assert", cid1, "2026-12-02T04:00:00Z", "fleet", "first claim", "doc",
            "file:a", "quoted A"),
      mk_ev(g_seed_claim(32), "assert", cid2, "2026-12-02T05:00:00Z", "um780", "second claim",
            "probe", "box:um780", "quoted B"),
      mk_ev(g_seed_claim(33), "retire", cid1, "2026-12-02T06:00:00Z", "fleet", "retire the first",
            "doc", "file:a", "quoted A retired"),
  };
  std::vector<FoldFile> files;
  Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u); // claims/um780 + context.md only
  FLEET_CHECK(files[0].path == "views/claims/um780.jsonl");
  FLEET_CHECK(files[1].path == "views/context.md");
  const std::string claim_bytes = files[0].bytes;
  FLEET_CHECK(claim_bytes.find(cid2) != std::string::npos);
  FLEET_CHECK(claim_bytes.find(cid1) == std::string::npos);
  FLEET_CHECK(!claim_bytes.empty());
  FLEET_CHECK(claim_bytes.back() == '\n');
  std::size_t nlines = 0;
  for (char c : claim_bytes) {
    if (c == '\n')
      ++nlines;
  }
  FLEET_CHECK_EQ(nlines, 1u);
  const std::string ctx = files[1].bytes;
  FLEET_CHECK(ctx.find("claim=" + cid2) != std::string::npos);
  FLEET_CHECK(ctx.find("ref=box:um780") != std::string::npos);
  FLEET_CHECK(ctx.find(cid1) == std::string::npos);
}

FLEET_CASE(store, fold_lineage_refused) {
  // double assert of one claim: the fold state machine refuses, not forks.
  const std::string cid = g_seed_claim(34);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(35), "assert", cid, "2026-12-02T04:00:00Z", "fleet", "first claim", "doc",
            "file:a", "quoted A"),
      mk_ev(g_seed_claim(36), "assert", cid, "2026-12-02T05:00:00Z", "fleet", "re-asserted claim",
            "doc", "file:a", "quoted B"),
  };
  std::vector<FoldFile> files;
  Result r = fold_collect(evs, files);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("asserted while already live") != std::string::npos);
  // amend of an unborn claim is likewise refused.
  const std::vector<std::string> evs2 = {
      mk_ev(g_seed_claim(37), "amend", cid, "2026-12-02T04:00:00Z", "fleet",
            "amended without assert", "doc", "file:a", "quoted B"),
  };
  Result r2 = fold_collect(evs2, files);
  FLEET_CHECK(!r2.ok());
  const std::string msg2 = r2.message;
  FLEET_CHECK(msg2.find("amend of a claim that is not live") != std::string::npos);
}

FLEET_CASE(store, fold_determinism) {
  // the fold order law is (ts,id): input order must not change the bytes.
  const std::string ea = mk_ev(g_seed_claim(38), "assert", g_seed_claim(39), "2026-12-02T04:00:00Z",
                               "fleet", "alpha claim", "doc", "file:a", "quoted A");
  const std::string eb =
      mk_ev(g_seed_claim(40), "assert", g_seed_claim(41), "2026-12-02T04:00:00Z", "prefs",
            "bravo claim", "doc", "file:b", "quoted B"); // same ts: id tie
  const std::string ec = mk_ev(g_seed_claim(42), "assert", g_seed_claim(43), "2026-12-02T03:00:00Z",
                               "fleet", "charlie claim", "doc", "file:c", "quoted C");
  std::vector<FoldFile> f1;
  Result r1 = fold_collect({ea, eb, ec}, f1);
  FLEET_CHECK(r1.ok());
  std::vector<FoldFile> f2;
  Result r2 = fold_collect({ec, eb, ea}, f2);
  FLEET_CHECK(r2.ok());
  FLEET_CHECK_EQ(f1.size(), f2.size());
  const std::string a0 = f1[0].bytes;
  const std::string b0 = f2[0].bytes;
  FLEET_CHECK_EQ(a0, b0);
  const std::string a1 = f1[1].bytes;
  const std::string b1 = f2[1].bytes;
  FLEET_CHECK_EQ(a1, b1);
  const std::string p0 = f1[0].path;
  const std::string p1 = f2[0].path;
  FLEET_CHECK_EQ(p0, p1);
}

FLEET_CASE(store, fold_check_clean) {
  // "fold --check re-folds to a temp tree and requires byte-identical
  // sha256" (L92-94): the clean case answers Ok with per-file shas equal.
  const std::string root = "t_store_foldcheck_ok";
  cleanup(root);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(44), "assert", g_seed_claim(45), "2026-12-02T04:00:00Z", "fleet",
            "clean claim one", "doc", "file:a", "quoted A"),
      mk_ev(g_seed_claim(46), "amend", g_seed_claim(45), "2026-12-02T05:00:00Z", "fleet",
            "clean claim amended", "doc", "file:a", "quoted A amended"),
  };
  build_tree(root, evs, "", "", "");
  StoreSchema lim;
  std::vector<FoldCheckRow> rows;
  Result r = fold_check(root, lim, rows);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(rows.size(), 2u); // claims/fleet.jsonl + context.md
  const std::string w0 = rows[0].want_sha256;
  const std::string h0 = rows[0].have_sha256;
  const std::string w1 = rows[1].want_sha256;
  const std::string h1 = rows[1].have_sha256;
  FLEET_CHECK(!w0.empty());
  FLEET_CHECK_EQ(w0, h0);
  FLEET_CHECK_EQ(w1, h1);
  cleanup(root);
}

FLEET_CASE(store, fold_check_double) {
  // double-fold sha equality: re-folding the same events twice is byte- and
  // sha-identical (no wall-clock in fold bytes).
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(47), "assert", g_seed_claim(48), "2026-12-02T04:00:00Z", "fleet",
            "deterministic claim", "doc", "file:a", "quoted A"),
  };
  std::vector<FoldFile> first;
  Result r1 = fold_collect(evs, first);
  FLEET_CHECK(r1.ok());
  std::vector<FoldFile> second;
  Result r2 = fold_collect(evs, second);
  FLEET_CHECK(r2.ok());
  FLEET_CHECK_EQ(first.size(), second.size());
  const std::string a0 = first[0].bytes;
  const std::string b0 = second[0].bytes;
  const std::string a1 = first[1].bytes;
  const std::string b1 = second[1].bytes;
  FLEET_CHECK_EQ(a0, b0);
  FLEET_CHECK_EQ(a1, b1);
  const std::string s0 = sha256_hex(a0);
  const std::string s0b = sha256_hex(b0);
  FLEET_CHECK_EQ(s0, s0b);
}

// ---- lint: both directions ---------------------------------------------------

FLEET_CASE(store, lint_clean) {
  const std::string root = "t_store_lint_clean";
  cleanup(root);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(49), "assert", g_seed_claim(50), "2026-12-02T04:00:00Z", "fleet",
            "clean lint claim", "doc", "file:a", "quoted A"),
  };
  build_tree(root, evs, "", "", "");
  StoreSchema lim;
  std::vector<LintViolation> v;
  Result r = lint_store(root, lim, v);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(v.size(), 0u);
  const std::string det = r.detail;
  FLEET_CHECK(det.find("measured:") != std::string::npos);
  FLEET_CHECK(det.find("1 daily files, 1 events") != std::string::npos);
  cleanup(root);
}

FLEET_CASE(store, lint_dirty) {
  // one missing-quote line → exact two-row report (line + fold consistency),
  // no exception file: the "dirty is rejected" direction.
  const std::string root = "t_store_lint_dirty";
  cleanup(root);
  const std::string bad = mk_ev_noquote(g_seed_claim(51), g_seed_claim(52), "2026-12-02T04:00:00Z",
                                        "fleet", "summary only");
  write_file(root + "/events/events-2026-12-02.jsonl", bad + "\n");
  StoreSchema lim;
  std::vector<LintViolation> v;
  Result r = lint_store(root, lim, v);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == Code::LintFail);
  FLEET_CHECK_EQ(v.size(), 2u);
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("2 violation(s)") != std::string::npos);
  bool saw_quote = false;
  bool saw_fold = false;
  for (const LintViolation& x : v) {
    if (x.why.find("source.quote missing") != std::string::npos)
      saw_quote = true;
    if (x.why.find("fold inconsistency") != std::string::npos)
      saw_fold = true;
  }
  FLEET_CHECK(saw_quote);
  FLEET_CHECK(saw_fold);
  cleanup(root);
}

FLEET_CASE(store, lint_exception) {
  // the same tree, with the ONLY exception mechanism the plan allows (L71):
  // both rows exempted → the store passes. "clean passes" + exceptions law.
  const std::string root = "t_store_lint_exception";
  cleanup(root);
  const std::string bad = mk_ev_noquote(g_seed_claim(53), g_seed_claim(54), "2026-12-02T04:00:00Z",
                                        "fleet", "summary only");
  write_file(root + "/events/events-2026-12-02.jsonl", bad + "\n");
  write_file(root + "/meta/lint_exceptions.jsonl",
             "{\"file\":\"events/events-2026-12-02.jsonl\",\"why\":\"source.quote missing\"}\n"
             "{\"file\":\"events\",\"why\":\"fold inconsistency\"}\n");
  StoreSchema lim;
  std::vector<LintViolation> v;
  Result r = lint_store(root, lim, v);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(v.size(), 0u);
  const std::string det = r.detail;
  FLEET_CHECK(det.find("2 exemptions applied") != std::string::npos);
  cleanup(root);
}

FLEET_CASE(store, schema_roundtrip) {
  StoreSchema d;
  const std::string doc = schema_dump(d);
  StoreSchema back;
  Result r = schema_parse(doc, back);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(back.max_line_bytes, d.max_line_bytes);
  FLEET_CHECK_EQ(back.max_text_bytes, d.max_text_bytes);
  FLEET_CHECK_EQ(back.max_refs, d.max_refs);
  const std::string ds = d.schema;
  const std::string bs = back.schema;
  FLEET_CHECK_EQ(ds, bs);
  // custom caps survive the round trip too
  StoreSchema c;
  c.max_line_bytes = 120;
  c.max_text_bytes = 16;
  c.max_quote_bytes = 24;
  c.max_refs = 2;
  c.max_ref_bytes = 8;
  StoreSchema cback;
  Result r2 = schema_parse(schema_dump(c), cback);
  FLEET_CHECK(r2.ok());
  FLEET_CHECK_EQ(cback.max_text_bytes, 16u);
  FLEET_CHECK_EQ(cback.max_refs, 2u);
  // invalid documents are refused, never half-applied
  StoreSchema junk;
  Result r3 = schema_parse(R"({"schema":"x","max_text_bytes":"16"})", junk);
  FLEET_CHECK(!r3.ok());
  const std::string m3 = r3.message;
  FLEET_CHECK(m3.find("not a number") != std::string::npos);
  Result r4 = schema_parse(R"({"schema":"x","bogus":1})", junk);
  FLEET_CHECK(!r4.ok());
  const std::string m4 = r4.message;
  FLEET_CHECK(m4.find("unknown field: bogus") != std::string::npos);
}

FLEET_CASE(store, schema_violations) {
  // The "malformed id/op/schema" schema half — three shapes: unknown field,
  // missing required, source-not-object (§3 L75-77 field law).
  const std::string id1 = g_seed_claim(72);
  const std::string cid1 = g_seed_claim(73);
  const std::string ts1 = "2026-12-02T04:00:00Z";
  auto make_src = []() {
    std::vector<fleet::Json::Pair> s;
    s.push_back({"kind", fleet::Json::make_string("doc")});
    s.push_back({"ref", fleet::Json::make_string("file:x")});
    s.push_back({"quote", fleet::Json::make_string("quote text")});
    return fleet::Json::make_object(std::move(s));
  };
  // (a) unknown field: valid shape + {"bogus":1}.
  std::vector<fleet::Json::Pair> a;
  a.push_back({"id", fleet::Json::make_string(id1)});
  a.push_back({"op", fleet::Json::make_string("assert")});
  a.push_back({"claim_id", fleet::Json::make_string(cid1)});
  a.push_back({"ts", fleet::Json::make_string(ts1)});
  a.push_back({"scope", fleet::Json::make_string("fleet")});
  a.push_back({"actor", fleet::Json::make_string("operator")});
  a.push_back({"text", fleet::Json::make_string("text here")});
  a.push_back({"source", make_src()});
  a.push_back({"bogus", fleet::Json::make_uint(1)});
  const std::string la = fleet::Json::make_object(std::move(a)).dump();
  StoreSchema lim;
  std::set<std::string> none;
  Result ra = validate_event_line(la, lim, none, "");
  FLEET_CHECK(!ra.ok());
  const std::string da = ra.detail;
  FLEET_CHECK(da.find("unknown field: bogus") != std::string::npos);
  // (b) missing required "text".
  std::vector<fleet::Json::Pair> b;
  b.push_back({"id", fleet::Json::make_string(id1)});
  b.push_back({"op", fleet::Json::make_string("assert")});
  b.push_back({"claim_id", fleet::Json::make_string(cid1)});
  b.push_back({"ts", fleet::Json::make_string(ts1)});
  b.push_back({"scope", fleet::Json::make_string("fleet")});
  b.push_back({"actor", fleet::Json::make_string("operator")});
  b.push_back({"source", make_src()});
  const std::string lb = fleet::Json::make_object(std::move(b)).dump();
  Result rb = validate_event_line(lb, lim, none, "");
  FLEET_CHECK(!rb.ok());
  const std::string db = rb.detail;
  FLEET_CHECK(db.find("missing field: text") != std::string::npos);
  // (c) source is a string, not an object.
  std::vector<fleet::Json::Pair> c;
  c.push_back({"id", fleet::Json::make_string(id1)});
  c.push_back({"op", fleet::Json::make_string("assert")});
  c.push_back({"claim_id", fleet::Json::make_string(cid1)});
  c.push_back({"ts", fleet::Json::make_string(ts1)});
  c.push_back({"scope", fleet::Json::make_string("fleet")});
  c.push_back({"actor", fleet::Json::make_string("operator")});
  c.push_back({"text", fleet::Json::make_string("text here")});
  c.push_back({"source", fleet::Json::make_string("summary only")});
  const std::string lc = fleet::Json::make_object(std::move(c)).dump();
  Result rc = validate_event_line(lc, lim, none, "");
  FLEET_CHECK(!rc.ok());
  const std::string dc = rc.detail;
  FLEET_CHECK(dc.find("source must be an object") != std::string::npos);
}

FLEET_CASE(store, fold_supersedes_refused) {
  // supersedes must point at a live claim (lineage, fail-closed).
  const std::string ghost = g_seed_claim(55);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(56), "assert", g_seed_claim(57), "2026-12-02T04:00:00Z", "fleet",
            "claim superseding nothing", "doc", "file:a", "quoted A"),
  };
  // build the same line but with supersedes=ghost, by surgery on the JSON:
  std::string line = evs[0];
  const std::string needle = "\"source\"";
  const std::size_t at = line.find(needle);
  FLEET_CHECK(at != std::string::npos);
  line.insert(at, "\"supersedes\":\"" + ghost + "\",");
  const std::vector<std::string> evs2 = {line};
  std::vector<FoldFile> files;
  Result r = fold_collect(evs2, files);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("supersedes") != std::string::npos);
}

FLEET_CASE(store, event_link_requires_refs) {
  // op=link with no refs is refused (the element-carry law, derived).
  const std::string line = mk_ev(g_seed_claim(58), "link", g_seed_claim(59), "2026-12-02T04:00:00Z",
                                 "fleet", "link edge", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  Result r = validate_event_line(line, lim, none, "");
  FLEET_CHECK(!r.ok());
  const std::string det = r.detail;
  FLEET_CHECK(det.find("op=link requires at least one refs") != std::string::npos);
}

FLEET_CASE(store, note_op_neutral) {
  // note/link do not change live state: a noted claim stays in views.
  const std::string cid = g_seed_claim(60);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(61), "assert", cid, "2026-12-02T04:00:00Z", "fleet", "noted claim", "doc",
            "file:a", "quoted A"),
      mk_ev(g_seed_claim(62), "note", cid, "2026-12-02T05:00:00Z", "fleet",
            "an annotation about it", "doc", "file:a", "quoted B"),
  };
  std::vector<FoldFile> files;
  Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u);
  const std::string claims = files[0].bytes;
  // the claim line is the ASSERT payload, not the note's.
  FLEET_CHECK(claims.find("noted claim") != std::string::npos);
  FLEET_CHECK(claims.find("an annotation about it") == std::string::npos);
}

FLEET_CASE(store, event_canonical_reparse) {
  // canonical bytes re-parse to an equal, equally-valid event (§3 field order
  // with null optionals).
  const std::string line =
      mk_ev(g_seed_claim(63), "assert", g_seed_claim(64), "2026-12-02T04:00:00Z", "fleet",
            "canonical", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  Result v = validate_event_line(line, lim, none, "");
  FLEET_CHECK(v.ok());
  fleet::Json ev;
  Result p = parse_event_line(line, ev);
  FLEET_CHECK(p.ok());
  std::string out;
  Result c = canonical_event(ev, out);
  FLEET_CHECK(c.ok());
  const std::string canon = out;
  Result v2 = validate_event_line(canon, lim, none, "");
  FLEET_CHECK(v2.ok());
  // the null optionals are visible in the canonical bytes (nulls not zeros):
  FLEET_CHECK(canon.find("\"confidence\":null") != std::string::npos);
}

// ---- daily-name layout law: REAL calendar dates (C-5 fix-batch) -----------
// The ruled name is events-YYYY-MM-DD.jsonl. Shape-only checking let
// events-9999-99-99.jsonl (and any month-13/day-45 picture) through both
// fold_check and lint; the fix judges the date with the SAME helper chain
// ts_valid() uses, so an event and its file can never disagree about what a
// date is. Accepted side first: real corpus dates keep passing, including a
// leap day (the fold/lint path must not start refusing a healthy store).
FLEET_CASE(store, daily_name_calendar_law) {
  const std::string root_ok = "t_store_dayname_ok";
  cleanup(root_ok);
  const std::string e_leap =
      mk_ev(g_seed_claim(80), "assert", g_seed_claim(81), "2024-02-29T00:00:00Z", "fleet",
            "leap-day claim", "doc", "file:a", "quoted A");
  const std::string e_year =
      mk_ev(g_seed_claim(82), "assert", g_seed_claim(83), "2026-12-31T23:59:59Z", "fleet",
            "year-end claim", "doc", "file:b", "quoted B");
  write_file(root_ok + "/events/events-2024-02-29.jsonl", e_leap + "\n");
  write_file(root_ok + "/events/events-2026-12-31.jsonl", e_year + "\n");
  std::vector<FoldFile> want;
  const Result fc = fold_collect({e_leap, e_year}, want); // fixtures only
  FLEET_CHECK(fc.ok());
  for (const FoldFile& f : want)
    write_file(root_ok + "/" + f.path, f.bytes);
  StoreSchema lim;
  std::vector<FoldCheckRow> rows_ok;
  const Result r_ok = fold_check(root_ok, lim, rows_ok);
  FLEET_CHECK(r_ok.ok());
  FLEET_CHECK_EQ(rows_ok.size(), 2u); // claims/fleet + context.md
  std::vector<LintViolation> v_ok;
  const Result l_ok = lint_store(root_ok, lim, v_ok);
  FLEET_CHECK(l_ok.ok());
  const std::string ldet = l_ok.detail;
  FLEET_CHECK(ldet.find("2 daily files, 2 events") != std::string::npos);
  cleanup(root_ok);

  // Refused side: five digit-pictures that are not dates. Each carries a VALID
  // event line, so the refusal can only come from the file NAME.
  const std::string root_bad = "t_store_dayname_bad";
  cleanup(root_bad);
  const std::string probe =
      mk_ev(g_seed_claim(84), "note", g_seed_claim(85), "2026-12-02T00:00:00Z", "fleet",
            "layout probe", "doc", "file:c", "quoted C");
  write_file(root_bad + "/events/events-2026-13-45.jsonl", probe + "\n");
  write_file(root_bad + "/events/events-2026-02-30.jsonl", probe + "\n");
  write_file(root_bad + "/events/events-2025-02-29.jsonl", probe + "\n");
  write_file(root_bad + "/events/events-9999-99-99.jsonl", probe + "\n");
  write_file(root_bad + "/events/events-2026-00-10.jsonl", probe + "\n");
  std::vector<FoldCheckRow> rows_bad;
  const Result r_bad = fold_check(root_bad, lim, rows_bad);
  FLEET_CHECK(!r_bad.ok());
  // scan_dir sorts (store.cpp:969), so the FIRST bad name in lexical order is
  // the named one — a deterministic contract, pinned here.
  const std::string bmsg = r_bad.message;
  FLEET_CHECK(bmsg.find("non-daily file under events/") != std::string::npos);
  FLEET_CHECK(bmsg.find("events-2025-02-29.jsonl") != std::string::npos);
  FLEET_CHECK_EQ(rows_bad.size(), 0u); // refuses at the layout law, before rows
  std::vector<LintViolation> v_bad;
  const Result l_bad = lint_store(root_bad, lim, v_bad);
  FLEET_CHECK(!l_bad.ok());
  FLEET_CHECK_EQ(v_bad.size(), 5u); // one row per impossible date
  // scan_dir sorts, so the five rows arrive in lexical file order.
  const std::string n0 = v_bad[0].file;
  const std::string n1 = v_bad[1].file;
  const std::string n2 = v_bad[2].file;
  const std::string n3 = v_bad[3].file;
  const std::string n4 = v_bad[4].file;
  FLEET_CHECK_EQ(n0, "events/events-2025-02-29.jsonl");
  FLEET_CHECK_EQ(n1, "events/events-2026-00-10.jsonl");
  FLEET_CHECK_EQ(n2, "events/events-2026-02-30.jsonl");
  FLEET_CHECK_EQ(n3, "events/events-2026-13-45.jsonl");
  FLEET_CHECK_EQ(n4, "events/events-9999-99-99.jsonl");
  cleanup(root_bad);
}

// ---- schema caps: integers, and the range edges (C-6 fix-batch) ----------
FLEET_CASE(store, schema_caps_integral) {
  StoreSchema junk;
  const Result f1 = schema_parse(R"({"max_text_bytes":12.5})", junk);
  FLEET_CHECK(!f1.ok());
  const std::string m1 = f1.message;
  FLEET_CHECK(m1.find("not an integer") != std::string::npos);
  const Result f2 = schema_parse(R"({"max_refs":2.5})", junk);
  FLEET_CHECK(!f2.ok());
  const std::string m2 = f2.message;
  FLEET_CHECK(m2.find("not an integer") != std::string::npos);
  // An integral VALUE written with a fraction is still an integer: accepted,
  // and lands EXACTLY (12, not 11 and not 13).
  StoreSchema s;
  const Result ok1 = schema_parse(R"({"max_text_bytes":12.0,"max_refs":3.0})", s);
  FLEET_CHECK(ok1.ok());
  FLEET_CHECK_EQ(s.max_text_bytes, 12u);
  FLEET_CHECK_EQ(s.max_refs, 3u);
}

FLEET_CASE(store, schema_cap_range_edges) {
  StoreSchema s;
  const Result lo = schema_parse(R"({"max_line_bytes":1})", s);
  FLEET_CHECK(lo.ok());
  const Result hi = schema_parse(R"({"max_line_bytes":2147483648})", s); // 2^31
  FLEET_CHECK(hi.ok());
  const Result over = schema_parse(R"({"max_line_bytes":2147483649})", s);
  FLEET_CHECK(!over.ok());
  const std::string omsg = over.message;
  FLEET_CHECK(omsg.find("out of range") != std::string::npos);
  const Result zero = schema_parse(R"({"max_line_bytes":0})", s);
  FLEET_CHECK(!zero.ok());
  const Result refs_hi = schema_parse(R"({"max_refs":4096})", s);
  FLEET_CHECK(refs_hi.ok());
  const Result refs_over = schema_parse(R"({"max_refs":4097})", s);
  FLEET_CHECK(!refs_over.ok());
}

// ---- fold: the project:* scope reaches views (F-16 fix-batch) ------------
// OQ-08 (a) says the literal scope string is the views filename, so a
// `project:` scope must fan out to views/claims/project:<name>.jsonl. Proven
// at fold level (the emitted PATH): the disk-level colon-filename golden is an
// executor-side multi-scope case (p2caudit M-12), not a host-portable unit.
FLEET_CASE(store, fold_project_scope) {
  const std::string cid = g_seed_claim(86);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(87), "assert", cid, "2026-12-02T04:00:00Z", "project:fleet-cpp",
            "colon-named scope claim", "doc", "file:a", "quoted A")};
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 2u);
  const std::string claims_path = files[0].path;
  FLEET_CHECK_EQ(claims_path, "views/claims/project:fleet-cpp.jsonl");
  const std::string ctx_path = files[1].path;
  FLEET_CHECK_EQ(ctx_path, "views/context.md");
  const std::string claims = files[0].bytes;
  FLEET_CHECK(claims.find(cid) != std::string::npos);
  const std::string ctx = files[1].bytes;
  FLEET_CHECK(ctx.find("claim=" + cid) != std::string::npos);
}

// ---- fold: demote writes T4 (p2audit §4 untested list) -------------------
FLEET_CASE(store, fold_demote_excludes_t4) {
  // "T4 retired, superseded, or incorrect — audit-only, excluded from every
  // recall" (L87) and demote writes T4: after a demote the claim is in NO
  // view, while the demote event itself stays in the events (the audit trail).
  const std::string cid = g_seed_claim(90);
  const std::vector<std::string> evs = {
      mk_ev(g_seed_claim(91), "assert", cid, "2026-12-02T04:00:00Z", "fleet", "demoted claim",
            "doc", "file:a", "quoted A"),
      mk_ev(g_seed_claim(92), "demote", cid, "2026-12-02T05:00:00Z", "fleet", "the demotion itself",
            "doc", "file:a", "quoted B")};
  std::vector<FoldFile> files;
  const Result r = fold_collect(evs, files);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(files.size(), 1u); // the scope's claims file is not emitted
  const std::string ctx_path = files[0].path;
  FLEET_CHECK_EQ(ctx_path, "views/context.md");
  const std::string ctx = files[0].bytes;
  FLEET_CHECK(ctx.find(cid) == std::string::npos);
}

// ---- fold: retiring the last claim of a scope stops emitting it ----------
// The contract the CLI's stale-views prune must honor (p2caudit M-1/M-12):
// the fold does not merely empty the file, it stops GENERATING the path.
FLEET_CASE(store, fold_retire_empties_scope) {
  const std::string c1 = g_seed_claim(93);
  const std::string c2 = g_seed_claim(94);
  const std::vector<std::string> both = {
      mk_ev(g_seed_claim(95), "assert", c1, "2026-12-02T04:00:00Z", "fleet", "one", "doc", "file:a",
            "quoted A"),
      mk_ev(g_seed_claim(96), "assert", c2, "2026-12-02T05:00:00Z", "um780", "two", "probe",
            "box:um780", "quoted B")};
  std::vector<FoldFile> before;
  const Result r1 = fold_collect(both, before);
  FLEET_CHECK(r1.ok());
  FLEET_CHECK_EQ(before.size(), 3u); // fleet + um780 + context
  std::vector<std::string> after = both;
  after.push_back(mk_ev(g_seed_claim(97), "retire", c2, "2026-12-02T06:00:00Z", "um780",
                        "retire two", "probe", "box:um780", "quoted C"));
  std::vector<FoldFile> now;
  const Result r2 = fold_collect(after, now);
  FLEET_CHECK(r2.ok());
  FLEET_CHECK_EQ(now.size(), 2u); // claims/um780.jsonl is gone from the emit set
  const std::string p0 = now[0].path;
  FLEET_CHECK_EQ(p0, "views/claims/fleet.jsonl");
  const std::string p1 = now[1].path;
  FLEET_CHECK_EQ(p1, "views/context.md");
  const std::string ctx = now[1].bytes;
  FLEET_CHECK(ctx.find(c2) == std::string::npos);
}

// ---- views: an EXTRA on-disk file is drift (fold AND lint) ---------------
// The state the CLI prune exists to prevent, pinned at module level so the
// truth tests are proven to catch it (p2caudit M-12 coverage gap).
FLEET_CASE(store, views_extra_file_drift) {
  const std::string root = "t_store_views_extra";
  cleanup(root);
  const std::vector<std::string> evs = {mk_ev(g_seed_claim(98), "assert", g_seed_claim(99),
                                              "2026-12-02T04:00:00Z", "fleet", "clean claim", "doc",
                                              "file:a", "quoted A")};
  build_tree(root, evs, "", "", "");
  write_file(root + "/views/claims/stale-scope.jsonl", "{}\n");
  StoreSchema lim;
  std::vector<FoldCheckRow> rows;
  const Result r = fold_check(root, lim, rows);
  FLEET_CHECK(!r.ok());
  const std::string msg = r.message;
  FLEET_CHECK(msg.find("fold identity broken") != std::string::npos);
  FLEET_CHECK_EQ(rows.size(), 3u); // both sides are published
  std::vector<LintViolation> v;
  const Result lr = lint_store(root, lim, v);
  FLEET_CHECK(!lr.ok());
  FLEET_CHECK_EQ(v.size(), 1u);
  const std::string vfile = v[0].file;
  FLEET_CHECK_EQ(vfile, "views/claims/stale-scope.jsonl");
  const std::string why = v[0].why;
  FLEET_CHECK(why.find("EXTRA on disk") != std::string::npos);
  cleanup(root);
}

// ---- commit: the target file's own ids are law (C-4 fix-batch) -----------
FLEET_CASE(store, commit_dup_id_refused) {
  // A caller whose seen-set is stale (empty here) must not be able to append
  // the same event id twice: commit re-reads the target daily file and refuses.
  // Equal ts is legal, so the dup-id law is the ONLY thing that can refuse this.
  const std::string root = "t_store_commit_dup";
  cleanup(root);
  const std::string l1 =
      mk_ev(g_seed_claim(100), "assert", g_seed_claim(101), "2026-12-02T04:00:00Z", "fleet",
            "first copy", "doc", "file:a", "quoted A");
  StoreSchema lim;
  std::set<std::string> none;
  std::string target;
  const Result r1 = commit_event(root, l1, lim, none, target);
  FLEET_CHECK(r1.ok());
  const Result r2 = commit_event(root, l1, lim, none, target);
  FLEET_CHECK(!r2.ok());
  FLEET_CHECK(r2.code == Code::StoreRejected);
  const std::string det = r2.detail;
  FLEET_CHECK(det.find("event id already present in store") != std::string::npos);
  std::vector<std::string> lines;
  const Result rl = read_lines(root + "/events/events-2026-12-02.jsonl", lines);
  FLEET_CHECK(rl.ok());
  FLEET_CHECK_EQ(lines.size(), 1u); // the refused line never reached the file
  cleanup(root);
}

// ---- read_lines: the LF-termination law (p2audit §4 untested list) -------
FLEET_CASE(store, read_lines_tail_law) {
  const std::string root = "t_store_readlines_tail";
  cleanup(root);
  // An unterminated tail is store corruption (the append law keeps every line
  // terminated): refuse, never silently drop the partial line.
  write_file(root + "/bad.jsonl", "{\"a\":1}\n{\"b\":2}");
  std::vector<std::string> bad_lines;
  const Result rb = read_lines(root + "/bad.jsonl", bad_lines);
  FLEET_CHECK(!rb.ok());
  const std::string bmsg = rb.message;
  FLEET_CHECK(bmsg.find("does not end with LF") != std::string::npos);
  write_file(root + "/empty.jsonl", "");
  std::vector<std::string> empty_lines;
  const Result re = read_lines(root + "/empty.jsonl", empty_lines);
  FLEET_CHECK(re.ok());
  FLEET_CHECK_EQ(empty_lines.size(), 0u); // empty file = healthy zero lines
  write_file(root + "/good.jsonl", "one\ntwo\n");
  std::vector<std::string> good_lines;
  const Result rg = read_lines(root + "/good.jsonl", good_lines);
  FLEET_CHECK(rg.ok());
  FLEET_CHECK_EQ(good_lines.size(), 2u);
  cleanup(root);
}

// ---- CLI: init (defect D-1) — process-level against the built binary -------
// memoryctl.cpp owns main() and is NEVER a fleet-test input (Makefile:122-126
// main()-TU law), and the init mode's logic is inseparable from that binary —
// so the cases drive the SHIPPED binary as a process. The binary path is
// cwd-relative build/memoryctl: `make test` must build it first (the one-line
// Makefile prereq patch lives in the lane's REPORT.md — the Makefile itself is
// append-only-law and owned by another seat). pclose's raw value: 0 ⇔ exit 0
// on both platforms — the git_capture precedent in test_memoryd.cpp:113-121.
// Linux is the suite's only platform (test_memoryd.cpp:83 law); the _WIN32
// branch exists for compile hygiene only.

#if defined(_WIN32)
constexpr const char* kCtlDevNull = "nul";
inline std::string ctl_q(const std::string& p) { return "\"" + p + "\""; }
#else
constexpr const char* kCtlDevNull = "/dev/null";
inline std::string ctl_q(const std::string& p) { return "'" + p + "'"; }
#endif

static std::string ctl_binary() {
  std::error_code ec;
#if defined(_WIN32)
  // This box builds with a .exe suffix; the shipped-binary law is the same.
  if (fsx::exists("build/memoryctl.exe", ec))
    // cmd.exe, which _popen hands the string to, does not resolve a program
    // path written with forward slashes; the native form is what runs.
    return "build\\memoryctl.exe";
#endif
  if (!fsx::exists("build/memoryctl", ec)) {
    throw fleet::AssertionFail(
        "build/memoryctl not built — run make memoryctl first (the process-level "
        "init cases drive the shipped binary)");
  }
  return "build/memoryctl";
}

// Run the CLI with `args`, capture its stdout, drop stderr; return pclose's
// raw wait status (0 ⇔ exit 0).
static int ctl_run(const std::string& args, std::string& out) {
  out.clear();
  #if defined(_WIN32)
  FILE* p = ::_popen((ctl_binary() + " " + args + " 2>" + std::string(kCtlDevNull)).c_str(), "r");
#else
  FILE* p = ::popen((ctl_binary() + " " + args + " 2>" + std::string(kCtlDevNull)).c_str(), "r");
#endif
  if (!p)
    throw fleet::AssertionFail("popen failed for memoryctl");
  int c = 0;
  while ((c = std::fgetc(p)) != EOF)
    out.push_back(static_cast<char>(c));
  #if defined(_WIN32)
  return ::_pclose(p);
#else
  return ::pclose(p);
#endif
}

// The ONE JSON document on stdout — parse it or the case is dishonest.
static fleet::Json ctl_doc(const std::string& out) {
  fleet::Json::ParseErr err;
  const auto j = fleet::Json::parse(out, &err);
  if (!j || !j->is_object()) {
    throw fleet::AssertionFail("memoryctl stdout is not one JSON object: " + out);
  }
  return *j;
}

static std::string read_whole(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// D-10 addendum: owner-only = no group/other bits at all ((mode & 0077)==0).
// The umask carries no meaning where ACLs do. The addendum's intent — nobody
// but the owner can read what init creates — is measured here against the
// file's own DACL: an ACE handing the name to Everyone, Authenticated Users or
// the built-in Users group breaks it, exactly as a group/other bit would.
#if defined(_WIN32)
static bool ctl_owner_only(const std::string& path) {
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetNamedSecurityInfoA(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                            nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS)
    return false;
  PACL dacl = nullptr;
  BOOL dacl_present = FALSE;
  BOOL defaulted = FALSE;
  const bool ok = GetSecurityDescriptorDacl(sd, &dacl_present, &dacl, &defaulted) != FALSE;
  bool world_open = false;
  if (ok && dacl_present && dacl != nullptr) {
    for (DWORD i = 0; i < dacl->AceCount; ++i) {
      void* ace = nullptr;
      if (GetAce(dacl, i, &ace) == FALSE)
        continue;
      auto* hdr = static_cast<ACE_HEADER*>(ace);
      if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE)
        continue;
      auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(ace);
      PSID sid = &allowed->SidStart;
      if (IsWellKnownSid(sid, WinWorldSid) || IsWellKnownSid(sid, WinAuthenticatedUserSid))
        world_open = true;
      else {
        PSID users = nullptr;
        if (ConvertStringSidToSidA("S-1-5-32-545", &users) != FALSE) {
          if (EqualSid(sid, users))
            world_open = true;
          LocalFree(users);
        }
      }
    }
  }
  LocalFree(sd);
  return !world_open;
}
#else
static bool ctl_owner_only(const std::string& path) {
  std::error_code ec;
  const fsx::perms pm = fsx::status(path, ec).permissions();
  if (ec)
    return false;
  const fsx::perms go = fsx::perms::group_read | fsx::perms::group_write | fsx::perms::group_exec |
                        fsx::perms::others_read | fsx::perms::others_write |
                        fsx::perms::others_exec;
  return (pm & go) == fsx::perms::none;
}
#endif

FLEET_CASE(memoryctl, init_fresh_path) {
  const std::string root = fleet::tmp_dir() + "/fleet-mctl-init-fresh";
  cleanup(root);
  std::string out;
  const int rc = ctl_run("init " + ctl_q(root), out);
  FLEET_CHECK_EQ(rc, 0);
  const fleet::Json doc = ctl_doc(out);
  const fleet::Json* code = doc.find("code");
  FLEET_CHECK(code != nullptr && code->is_string());
  const std::string code_s = code->as_string();
  FLEET_CHECK_EQ(code_s, std::string("OK"));
  const fleet::Json* did = doc.find("did");
  FLEET_CHECK(did != nullptr && did->is_string());
  const std::string did_s = did->as_string();
  FLEET_CHECK_EQ(did_s, std::string("init"));
  const fleet::Json* branch = doc.find("branch");
  FLEET_CHECK(branch != nullptr && branch->is_string());
  const std::string branch_s = branch->as_string();
  FLEET_CHECK(!branch_s.empty()); // the daemon is branch-agnostic: any branch
  const fleet::Json* created = doc.find("created");
  FLEET_CHECK(created != nullptr && created->is_array());
  const std::vector<fleet::Json>& arr = created->as_array();
  bool has_git = false, has_events = false, has_ctx = false;
  for (const fleet::Json& c : arr) { // flags built here; asserts below
    FLEET_CHECK(c.is_string());
    const std::string s = c.as_string();
    if (s == ".git")
      has_git = true;
    else if (s == "events")
      has_events = true;
    else if (s == "views/context.md")
      has_ctx = true;
  }
  FLEET_CHECK(has_git);
  FLEET_CHECK(has_events);
  FLEET_CHECK(has_ctx);
  // The shape on disk — the daemon-acceptance proxies, derived from code:
  std::error_code ec;
  FLEET_CHECK(fsx::is_directory(root, ec));             // memoryd_svc.cpp Service::init
  FLEET_CHECK(fsx::is_directory(root + "/.git", ec));   // the pinned --git-dir
  FLEET_CHECK(fsx::is_directory(root + "/events", ec)); // fold_check's first gate
  FLEET_CHECK(fsx::is_regular_file(root + "/views/context.md", ec)); // views-empty set
  FLEET_CHECK(!fsx::exists(root + "/meta/schema.json", ec));         // optional, not seeded
  // D-10 addendum: everything init creates is owner-only (the umask 0077
  // guard): the .git dir, git's own files, events/, the views seed.
  FLEET_CHECK(ctl_owner_only(root + "/.git"));
  FLEET_CHECK(ctl_owner_only(root + "/.git/HEAD"));
  FLEET_CHECK(ctl_owner_only(root + "/.git/config"));
  FLEET_CHECK(ctl_owner_only(root + "/events"));
  FLEET_CHECK(ctl_owner_only(root + "/views/context.md"));
  // fold_check — the exact gate /status runs — is green on the fresh shape
  std::string out2;
  const int rc2 = ctl_run("fold --check " + ctl_q(root), out2);
  FLEET_CHECK_EQ(rc2, 0);
  const fleet::Json doc2 = ctl_doc(out2);
  const fleet::Json* code2 = doc2.find("code");
  FLEET_CHECK(code2 != nullptr && code2->is_string());
  const std::string code2_s = code2->as_string();
  FLEET_CHECK_EQ(code2_s, std::string("OK"));
  cleanup(root);
}

FLEET_CASE(memoryctl, init_nonempty_refused) {
  const std::string root = fleet::tmp_dir() + "/fleet-mctl-init-nonempty";
  cleanup(root);
  std::error_code ec;
  fsx::create_directories(root, ec);
  FLEET_CHECK(!ec);
  const std::string sentinel = root + "/sentinel.bin";
  write_file(sentinel, "SENTINEL-BYTES-DO-NOT-TOUCH\n");
  std::string out;
  const int rc = ctl_run("init " + ctl_q(root), out);
  FLEET_CHECK(rc != 0); // refusal exits non-zero (house exit-code law)
  const fleet::Json doc = ctl_doc(out);
  const fleet::Json* code = doc.find("code");
  FLEET_CHECK(code != nullptr && code->is_string());
  const std::string code_s = code->as_string();
  FLEET_CHECK_EQ(code_s, std::string("STORE_REJECTED"));
  // NOTHING modified: the sentinel survives byte-for-byte, nothing created.
  const std::string back = read_whole(sentinel);
  FLEET_CHECK_EQ(back, std::string("SENTINEL-BYTES-DO-NOT-TOUCH\n"));
  FLEET_CHECK(!fsx::exists(root + "/.git", ec));
  FLEET_CHECK(!fsx::exists(root + "/events", ec));
  cleanup(root);
}

FLEET_CASE(memoryctl, init_double_refused) {
  const std::string root = fleet::tmp_dir() + "/fleet-mctl-init-double";
  cleanup(root);
  std::string out;
  FLEET_CHECK_EQ(ctl_run("init " + ctl_q(root), out), 0);
  const std::string ctx_before = read_whole(root + "/views/context.md");
  FLEET_CHECK(!ctx_before.empty());
  std::string out2;
  const int rc2 = ctl_run("init " + ctl_q(root), out2);
  FLEET_CHECK(rc2 != 0); // idempotence law: refuse, never repair/overwrite
  const fleet::Json doc = ctl_doc(out2);
  const fleet::Json* code = doc.find("code");
  FLEET_CHECK(code != nullptr && code->is_string());
  const std::string code_s = code->as_string();
  FLEET_CHECK_EQ(code_s, std::string("STORE_REJECTED"));
  // Nothing destroyed: the initialized shape stands byte-identical.
  const std::string ctx_after = read_whole(root + "/views/context.md");
  FLEET_CHECK_EQ(ctx_after, ctx_before);
  std::error_code ec;
  FLEET_CHECK(fsx::is_directory(root + "/.git", ec));
  FLEET_CHECK(fsx::is_directory(root + "/events", ec));
  cleanup(root);
}

FLEET_CASE(memoryctl, init_path_is_file_refused) {
  const std::string root = fleet::tmp_dir() + "/fleet-mctl-init-file";
  cleanup(root);
  std::error_code ec;
  fsx::create_directories(root, ec);
  FLEET_CHECK(!ec);
  const std::string target = root + "/afile";
  write_file(target, "NOT-A-STORE\n");
  std::string out;
  const int rc = ctl_run("init " + ctl_q(target), out);
  FLEET_CHECK(rc != 0);
  const fleet::Json doc = ctl_doc(out);
  const fleet::Json* code = doc.find("code");
  FLEET_CHECK(code != nullptr && code->is_string());
  const std::string code_s = code->as_string();
  FLEET_CHECK_EQ(code_s, std::string("STORE_REJECTED"));
  const std::string back = read_whole(target);
  FLEET_CHECK_EQ(back, std::string("NOT-A-STORE\n")); // byte-check: untouched
  FLEET_CHECK(!fsx::exists(target + "/.git", ec));
  cleanup(root);
}

} // namespace fleet::store
