// test_sessioncat_recover.cpp — the pins for `sessioncat recover` (the
// last-known-state reconstruction, operator law 2026-12-11: recovery must use
// BOTH the write payloads (intent) and the numbered reads (disk truth) on one
// event-time timeline, latest-per-line wins, with full provenance reported).
//
// These pins came first (R2): they name the surface before it existed, and the
// first NUC compile of this TU failing on the missing symbols is the red the
// implementation was written against.
//
// Fixture rule: scratch dirs are t_screc*/ at the CWD (the repo root) — the
// t_*/ ignore law keeps them out of git, and every case cleans its own dir.
#include "tools/sessioncat.hpp"

#include "core/test.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace sc = fleet::sessioncat;
namespace fs = std::filesystem;

namespace {

sc::RecoverEvent ev_write(long long t, long long seq, const std::string& content) {
  sc::RecoverEvent e;
  e.kind = sc::RecoverKind::Write;
  e.time = t;
  e.seq = seq;
  e.session = "s1";
  e.prov = "f.jsonl:1";
  e.content = content;
  return e;
}

sc::RecoverEvent ev_edit(long long t, long long seq, const std::string& old_s,
                         const std::string& new_s, bool replace_all = false) {
  sc::RecoverEvent e;
  e.kind = sc::RecoverKind::Edit;
  e.time = t;
  e.seq = seq;
  e.session = "s1";
  e.prov = "f.jsonl:2";
  e.old_s = old_s;
  e.new_s = new_s;
  e.replace_all = replace_all;
  return e;
}

sc::RecoverEvent ev_read(long long t, long long seq, std::map<std::size_t, std::string> lines) {
  sc::RecoverEvent e;
  e.kind = sc::RecoverKind::Read;
  e.time = t;
  e.seq = seq;
  e.session = "s1";
  e.prov = "f.jsonl:3";
  e.lines = std::move(lines);
  return e;
}

} // namespace

FLEET_CASE(sessioncat, recover_write_then_later_read_line_wins) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_write(10, 1, "alpha\nbeta\ngamma\n"));
  evs.push_back(ev_read(20, 2, {{2, "BETA-edited"}}));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("alpha\nBETA-edited\ngamma\n"));
  FLEET_CHECK_EQ(rep.numbers, std::size_t(3));
  FLEET_CHECK_EQ(rep.max_number, std::size_t(3));
  FLEET_CHECK_EQ(rep.events_write, std::size_t(1));
  FLEET_CHECK_EQ(rep.events_read, std::size_t(1));
  FLEET_CHECK_EQ(rep.reconstructed_sha256, sc::sha256_hex(out));
}

FLEET_CASE(sessioncat, recover_edit_applied_between_write_and_read) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_write(10, 1, "x\ny\n"));
  evs.push_back(ev_edit(20, 2, "y", "z"));
  evs.push_back(ev_read(30, 3, {{2, "z"}})); // the read CONFIRMS the edit — overlap agrees
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("x\nz\n"));
  FLEET_CHECK_EQ(rep.edits_applied, std::size_t(1));
  FLEET_CHECK_EQ(rep.edits_missed, std::size_t(0));
}

FLEET_CASE(sessioncat, recover_edit_ambiguous_is_missed_not_guessed) {
  // old_string occurs twice and replace_all is not set: the edit is REPORTED as
  // missed, never applied to a picked occurrence.
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_write(10, 1, "a\na\n"));
  evs.push_back(ev_edit(20, 2, "a", "b"));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Gaps);
  FLEET_CHECK_EQ(rep.edits_missed, std::size_t(1));
  FLEET_CHECK_EQ(rep.edits_applied, std::size_t(0));
}

FLEET_CASE(sessioncat, recover_replace_all_edit) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_write(10, 1, "a\na\n"));
  evs.push_back(ev_edit(20, 2, "a", "b", true));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("b\nb\n"));
}

FLEET_CASE(sessioncat, recover_edit_on_empty_state_is_missed) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_edit(20, 2, "y", "z"));
  evs.push_back(ev_read(30, 3, {{1, "only-read"}}));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Gaps); // the missed edit is never silent
  FLEET_CHECK_EQ(rep.edits_missed, std::size_t(1));
}

FLEET_CASE(sessioncat, recover_read_only_contiguous_is_ok) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_read(10, 1, {{1, "one"}, {2, "two"}, {3, "three"}}));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("one\ntwo\nthree\n"));
}

FLEET_CASE(sessioncat, recover_gap_reported) {
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_read(10, 1, {{1, "one"}, {3, "three"}}));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Gaps);
  FLEET_CHECK_EQ(rep.gap_numbers.size(), std::size_t(1));
  FLEET_CHECK_EQ(rep.gap_numbers[0], std::size_t(2));
  // Gaps materialize with line numbers PRESERVED: line 2 is an empty line,
  // never a silent shift (the --allow-gaps write law).
  FLEET_CHECK_EQ(out, std::string("one\n\nthree\n"));
}

FLEET_CASE(sessioncat, recover_events_sorted_by_time_not_arrival) {
  // The vector arrives newest-first: the timeline must still replay write(t=10)
  // before read(t=20), so the read's line stands.
  std::vector<sc::RecoverEvent> evs;
  evs.push_back(ev_read(20, 5, {{1, "READ"}}));
  evs.push_back(ev_write(10, 9, "WROTE\nsecond\n"));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("READ\nsecond\n"));
  FLEET_CHECK_EQ(rep.first_time, 10LL);
  FLEET_CHECK_EQ(rep.last_time, 20LL);
}

FLEET_CASE(sessioncat, recover_empty_when_no_evidence) {
  std::vector<sc::RecoverEvent> evs;
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Empty);
}

// ---------------------------------------------------------------------------
// The collector road: a fixture corpus dir with a write call, its matching
// numbered read result, and a decoy write to a path the needle must not match.
// Event JSON shapes are the corpus-measured ones: tool/call data {name, callId,
// arguments-as-stringified-JSON}; tool/result data {meta:{path,lines:[{number,
// text}]}}; file paths with BACKSLASHES (the OLS corpus is Windows).
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, recover_collect_fixture_write_read_and_decoy) {
  const fs::path dir = "t_screc_collect";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  FLEET_CHECK(!ec);
  {
    std::ofstream f(dir / "s1.jsonl", std::ios::trunc);
    f << R"({"type":"session","id":"s1"})" << "\n";
    f << R"({"type":"tool/call","time":100,"seq":1,"data":{"name":"write","callId":"c1",)"
         R"("arguments":"{\"file_path\":\"C:\\\\proj\\\\ImageService.cpp\",\"content\":\"one\\ntwo\\nthree\\n\"}"}})"
      << "\n";
    f << R"({"type":"tool/result","time":101,"seq":2,"data":{"callId":"c1",)"
         R"("meta":{"path":"C:\\proj\\ImageService.cpp","lines":[{"number":1,"text":"one"},{"number":2,"text":"two"},{"number":3,"text":"three"}]}}})"
      << "\n";
    f << R"({"type":"tool/call","time":102,"seq":3,"data":{"name":"write","callId":"c2",)"
         R"("arguments":"{\"file_path\":\"C:\\\\proj\\\\OtherService.cpp\",\"content\":\"decoy\"}"}})"
      << "\n";
    f.close();
    FLEET_CHECK(bool(f));
  }
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  const bool ok = sc::collect_recover_events(dir, "imageservice.cpp", evs, why);
  FLEET_CHECK(ok);
  FLEET_CHECK_EQ(evs.size(), std::size_t(2)); // the decoy path is not collected
  std::size_t w = 0, r = 0;
  for (const auto& e : evs) {
    if (e.kind == sc::RecoverKind::Write)
      w++;
    if (e.kind == sc::RecoverKind::Read)
      r++;
    FLEET_CHECK_EQ(e.session, std::string("s1"));
  }
  FLEET_CHECK_EQ(w, std::size_t(1));
  FLEET_CHECK_EQ(r, std::size_t(1));
  std::string out;
  sc::RecoverReport rep;
  const sc::RecoverStatus st = sc::replay_recover(evs, out, rep);
  FLEET_CHECK(st == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("one\ntwo\nthree\n"));
  fs::remove_all(dir, ec);
}

FLEET_CASE(sessioncat, recover_collect_edit_keys_decode) {
  const fs::path dir = "t_screc_edit";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::ofstream f(dir / "s2.jsonl", std::ios::trunc);
    f << R"({"type":"tool/call","time":5,"seq":1,"data":{"name":"edit","callId":"c9",)"
         R"("arguments":"{\"file_path\":\"D:\\\\a\\\\imageService.h\",\"old_string\":\"int x;\",\"new_string\":\"int y;\",\"replace_all\":false}"}})"
      << "\n";
    f.close();
    FLEET_CHECK(bool(f));
  }
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "imageservice.h", evs, why));
  FLEET_CHECK_EQ(evs.size(), std::size_t(1));
  FLEET_CHECK(evs[0].kind == sc::RecoverKind::Edit);
  FLEET_CHECK_EQ(evs[0].old_s, std::string("int x;"));
  FLEET_CHECK_EQ(evs[0].new_s, std::string("int y;"));
  FLEET_CHECK(!evs[0].replace_all);
  fs::remove_all(dir, ec);
}
