// test_sessioncat_features.cpp — the pins for the 2026-12-13 feature pass:
// error-aware recovery (failed intents dropped, unanswered counted), zstd
// magic sniffing, reserved-name sanitization, quarantine verification, the
// raw evidence cache round-trip, and the wildcard file filters. Every case
// here is a claim the tools make; the suite is what keeps the claims true.
//
// Joins the suite through the TEST_SRCS wildcard (no Makefile change).
// Fixture rule: scratch dirs are t_feat*/ at the CWD (the repo root) — the
// t_*/ ignore law keeps them out of git, and every case cleans its own dir.
#include "tools/sessioncat.hpp"

#include "core/test.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace sc = fleet::sessioncat;
namespace fs = std::filesystem;

namespace {

void write_text(const fs::path& p, const std::string& s) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f << s;
}

void write_bytes(const fs::path& p, const std::vector<std::uint8_t>& b) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

// A valid zstd frame (magic + single-segment descriptor + 1-byte FCS + one
// raw block) carrying `body`. The frame shape is byte-verified against the
// decoder: it decodes to `body`, exit 0.
std::vector<std::uint8_t> zstd_frame(const std::string& body) {
  std::vector<std::uint8_t> f = {0x28, 0xB5, 0x2F, 0xFD, 0x20};
  f.push_back(static_cast<std::uint8_t>(body.size() & 0xFF)); // FCS (1 byte, < 256)
  const std::size_t hdr = 1u | (static_cast<std::uint32_t>(body.size()) << 3); // last|raw|size
  f.push_back(static_cast<std::uint8_t>(hdr & 0xFF));
  f.push_back(static_cast<std::uint8_t>((hdr >> 8) & 0xFF));
  f.push_back(static_cast<std::uint8_t>((hdr >> 16) & 0xFF));
  f.insert(f.end(), body.begin(), body.end());
  return f;
}

} // namespace

// ---------------------------------------------------------------------------
// Error-aware recovery: a write whose tool/result said isError NEVER landed —
// replaying it would make the recovery plausible-but-wrong. An unanswered
// write is kept but counted. This is the corpus-measured case: 157 of 801
// write/edit calls in one session came back isError (ReplaceFileW EIO,
// "file changed since it was read").
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, failed_write_is_dropped_unconfirmed_is_counted) {
  const fs::path dir = "t_feat_erraware";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    // Each line is one complete JSONL record. The "arguments" value is a JSON
    // string holding another JSON object — the file text therefore carries
    // \" for the inner quotes and \\n for the inner newline escape; the raw
    // string literals below reproduce that text byte-for-byte.
    body += R"({"type":"session","id":"fe","createdAt":1,"cwd":"C:\\proj"})" "\n";
    // cw1: write "AAA" — result OK
    body += R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"cw1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"AAA\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"cw1","isError":false}})" "\n";
    // cw2: write "BBB" — result isError (the write NEVER landed)
    body += R"({"type":"tool/call","seq":3,"time":20,"data":{"callId":"cw2","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"BBB\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":4,"time":21,"data":{"toolCallId":"cw2","isError":true,"message":{"role":"tool","content":[{"type":"text","text":"Error: ReplaceFileW EIO"}]}}})" "\n";
    // cw3: write "CCC" — no result at all (session cut mid-flight)
    body += R"({"type":"tool/call","seq":5,"time":30,"data":{"callId":"cw3","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"CCC\\n\"}"}})" "\n";
    write_text(dir / "fe.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  sc::CollectStats stats;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "z.txt", evs, why, &stats));
  FLEET_CHECK_EQ(stats.dropped_failed, 1u); // cw2 dropped
  FLEET_CHECK_EQ(stats.unconfirmed, 1u);    // cw3 kept, counted
  FLEET_CHECK_EQ(evs.size(), 2u);           // cw1 + cw3 survive
  // Replay: cw1 applies ("AAA"), cw3 applies ("CCC") — cw2's "BBB" never appears
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("CCC\n"));
  fs::remove_all(dir, ec);
}

FLEET_CASE(sessioncat, failed_edit_is_dropped_too) {
  const fs::path dir = "t_feat_erraware2";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    body += R"({"type":"session","id":"fe2","createdAt":1,"cwd":"C:\\proj"})" "\n";
    body += R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"e1","name":"edit","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"old_string\":\"A\",\"new_string\":\"B\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"e1","isError":true}})" "\n";
    body += R"({"type":"tool/call","seq":3,"time":20,"data":{"callId":"e2","name":"edit","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"old_string\":\"B\",\"new_string\":\"C\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":4,"time":21,"data":{"toolCallId":"e2","isError":false}})" "\n";
    write_text(dir / "fe2.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  sc::CollectStats stats;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "z.txt", evs, why, &stats));
  FLEET_CHECK_EQ(stats.dropped_failed, 1u);
  FLEET_CHECK_EQ(evs.size(), 1u); // only e2 survives
  FLEET_CHECK(evs[0].old_s == "B" && evs[0].new_s == "C");
  fs::remove_all(dir, ec);
}

// The LIVE corpus shape (measured 2026-12-13 on session-9aad8983): isError and
// the callId ride under data.message, never at data top level. 245 results carry
// message.isError=true and ZERO carry data.isError, so a collector that only
// reads data.isError would replay every failed write as if it landed. This pins
// the real shape end to end: correlate on message.toolCallId, drop on
// message.isError.
FLEET_CASE(sessioncat, message_shaped_error_result_is_dropped) {
  const fs::path dir = "t_feat_msgshape";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    body += R"({"type":"session","id":"msg","createdAt":1,"cwd":"C:\\proj"})" "\n";
    // m1: write "KEEP" — message.isError=false, callId under message
    body += R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"m1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"KEEP\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"turn":0,"step":0,"message":{"role":"tool","source":{"kind":"tool","callId":"m1"},"toolCallId":"m1","content":[{"type":"text","text":"ok"}],"isError":false}}})" "\n";
    // m2: write "DROP" — message.isError=true (the shape that was missed)
    body += R"({"type":"tool/call","seq":3,"time":20,"data":{"callId":"m2","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"DROP\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":4,"time":21,"data":{"turn":0,"step":1,"message":{"role":"tool","source":{"kind":"tool","callId":"m2"},"toolCallId":"m2","content":[{"type":"text","text":"Error: EIO"}],"isError":true}}})" "\n";
    write_text(dir / "msg.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  sc::CollectStats stats;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "z.txt", evs, why, &stats));
  FLEET_CHECK_EQ(stats.dropped_failed, 1u); // m2 dropped via message.isError
  FLEET_CHECK_EQ(stats.unconfirmed, 0u);
  FLEET_CHECK_EQ(evs.size(), 1u); // only m1 survives
  FLEET_CHECK_EQ(evs[0].content, std::string("KEEP\n"));
  fs::remove_all(dir, ec);
}

FLEET_CASE(sessioncat, tree_collector_drops_failed_too) {
  const fs::path dir = "t_feat_errtree";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    body += R"({"type":"session","id":"fet","createdAt":1,"cwd":"C:\\proj"})" "\n";
    body += R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"t1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"GOOD\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"t1","isError":true}})" "\n";
    body += R"({"type":"tool/call","seq":3,"time":20,"data":{"callId":"t2","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\z.txt\",\"content\":\"FINE\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":4,"time":21,"data":{"toolCallId":"t2","isError":false}})" "\n";
    write_text(dir / "fet.jsonl", body);
  }
  std::vector<sc::TreeEvent> events;
  sc::CollectStats stats;
  std::string why;
  const std::vector<std::string> roots = {"C:\\proj"};
  FLEET_CHECK(sc::collect_tree_events(dir, roots, events, why, "", &stats));
  FLEET_CHECK_EQ(stats.dropped_failed, 1u);
  FLEET_CHECK_EQ(events.size(), 1u);
  FLEET_CHECK_EQ(events[0].path, std::string("z.txt"));
  FLEET_CHECK_EQ(events[0].ev.content, std::string("FINE"));
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// zstd magic sniffing: the NAME is a hint, the BYTES are the law.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, zstd_magic_sniffing) {
  const fs::path dir = "t_feat_magic";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  const std::string payload = R"({"type":"session","id":"mag","createdAt":7})" "\n";
  // a .jsonl NAME carrying zstd BYTES: sniffed, decoded, indexed
  {
    auto frame = zstd_frame(payload);
    write_bytes(dir / "sniff.jsonl", frame);
    sc::SessionIndex meta;
    std::string why;
    FLEET_CHECK(sc::index_one(dir / "sniff.jsonl", meta, why));
    FLEET_CHECK_EQ(meta.events, 1u);
    FLEET_CHECK(meta.compressed); // the truth: it WAS compressed
    FLEET_CHECK_EQ(meta.id, std::string("mag"));
  }
  // a .zstd NAME carrying plain JSONL: the name claims compression, the bytes
  // deny it — an honest decode failure, never a silent pass-through
  {
    write_text(dir / "liar.zstd", payload);
    sc::SessionIndex meta;
    std::string why;
    FLEET_CHECK(!sc::index_one(dir / "liar.zstd", meta, why));
    FLEET_CHECK(!why.empty());
  }
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Reserved Windows names never reach the filesystem unguarded.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, reserved_names_guarded) {
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("CON"), std::string("_CON"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("con.txt"), std::string("_con.txt"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("NUL"), std::string("_NUL"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("COM9"), std::string("_COM9"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("LPT1"), std::string("_LPT1"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("dir\\AUX\\x.txt"), std::string("dir\\_AUX\\x.txt"));
  // lookalikes are NOT reserved
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("CONsole.txt"), std::string("CONsole.txt"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("normal.txt"), std::string("normal.txt"));
}

// ---------------------------------------------------------------------------
// Quarantine verification: the chain of custody re-hashes every payload.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, quarantine_verify_catches_tampering) {
  const fs::path dir = "t_feat_verify";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  const std::string payload = "the recovered bytes\n";
  const std::string sha = sc::sha256_hex(payload);
  {
    std::ofstream f(dir / (sha + ".bin"), std::ios::binary);
    f << payload;
    std::ofstream s(dir / (sha + ".json"));
    s << R"({"session":"s","file":"f","line":1,"len":)" << payload.size() << R"(,)"
      << R"("sha256":")" << sha << R"(","tag":"read-result"})";
  }
  sc::VerifyReport rep;
  std::string why;
  FLEET_CHECK(sc::verify_quarantine(dir, rep, why));
  FLEET_CHECK_EQ(rep.checked, 1u);
  FLEET_CHECK_EQ(rep.ok, 1u);
  FLEET_CHECK_EQ(rep.mismatched, 0u);
  // tamper with the payload: the sidecar's sha no longer matches
  {
    std::ofstream f(dir / (sha + ".bin"), std::ios::binary | std::ios::trunc);
    f << "tampered";
  }
  FLEET_CHECK(sc::verify_quarantine(dir, rep, why));
  FLEET_CHECK_EQ(rep.mismatched, 1u);
  FLEET_CHECK_EQ(rep.ok, 0u);
  // orphan: a .bin whose sidecar is gone
  {
    std::ofstream f(dir / (sc::sha256_hex("orphan") + ".bin"), std::ios::binary);
    f << "orphan bytes";
  }
  FLEET_CHECK(sc::verify_quarantine(dir, rep, why));
  FLEET_CHECK_EQ(rep.orphan_payloads, 1u);
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Raw evidence cache: collect -> write -> read round-trips every field, and
// the stats ride in the header.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, raw_cache_roundtrip) {
  const fs::path dir = "t_feat_cache";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    body += R"({"type":"session","id":"fc","createdAt":1,"cwd":"C:\\proj"})" "\n";
    body += R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"w1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\c.txt\",\"content\":\"x\\ny\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"w1","isError":false}})" "\n";
    body += R"({"type":"tool/result","seq":3,"time":12,"data":{"meta":{"path":"C:\\proj\\c.txt","offset":1,"totalLines":2,"lines":[{"number":1,"text":"x"},{"number":2,"text":"y"}]}}})" "\n";
    write_text(dir / "fc.jsonl", body);
  }
  std::vector<sc::RawEvent> raws;
  sc::CollectStats stats;
  std::string why;
  FLEET_CHECK(sc::collect_raw_events(dir, raws, why, &stats));
  FLEET_CHECK_EQ(raws.size(), 2u); // one write + one read
  const fs::path cache = dir / "cache.jsonl";
  FLEET_CHECK(sc::write_raw_events_cache(raws, cache, dir.string(), 1, stats, why));
  std::vector<sc::RawEvent> raws2;
  sc::CollectStats stats2;
  FLEET_CHECK(sc::read_raw_events_cache(cache, dir.string(), 1, raws2, stats2, why));
  FLEET_CHECK_EQ(raws2.size(), 2u);
  // find the write and the read in the round-tripped set
  const sc::RawEvent* w = nullptr;
  const sc::RawEvent* r = nullptr;
  for (const auto& e : raws2) {
    if (e.kind == sc::RecoverKind::Write)
      w = &e;
    else if (e.kind == sc::RecoverKind::Read)
      r = &e;
  }
  FLEET_CHECK(w != nullptr && r != nullptr);
  if (w) {
    FLEET_CHECK_EQ(w->path, std::string("C:\\proj\\c.txt"));
    FLEET_CHECK_EQ(w->content, std::string("x\ny\n"));
    FLEET_CHECK_EQ(w->time, 10);
  }
  if (r) {
    FLEET_CHECK_EQ(r->total_lines, 2u);
    FLEET_CHECK_EQ(r->lines.size(), 2u);
    FLEET_CHECK_EQ(r->lines.at(1), std::string("x"));
  }
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Wildcard filters (--include/--exclude).
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, wildcard_match_law) {
  FLEET_CHECK(sc::wildcard_match("*.zstd", "session-1.v4.jsonl.zstd"));
  FLEET_CHECK(sc::wildcard_match("*.ZSTD", "session-1.v4.jsonl.zstd")); // case-insensitive
  FLEET_CHECK(!sc::wildcard_match("*.zst", "session-1.v4.jsonl"));
  FLEET_CHECK(sc::wildcard_match("?.jsonl", "a.jsonl"));
  FLEET_CHECK(!sc::wildcard_match("?.jsonl", "ab.jsonl"));
  FLEET_CHECK(sc::wildcard_match("session-*", "session-abc.v4.jsonl.zstd"));
  FLEET_CHECK(sc::wildcard_match("*", ""));
  FLEET_CHECK(sc::wildcard_match("exact.txt", "exact.txt"));
  FLEET_CHECK(sc::wildcard_match("EXACT.TXT", "exact.txt")); // case-insensitive
  // the filter actually shapes the listing
  const fs::path dir = "t_feat_wild";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  write_text(dir / "a.jsonl", "{}\n");
  write_text(dir / "b.jsonl", "{}\n");
  write_text(dir / "c.txt", "not a session\n");
  std::vector<fs::path> files;
  std::string why;
  FLEET_CHECK(sc::list_session_files(dir, files, why, {"*.jsonl"}, {}));
  FLEET_CHECK_EQ(files.size(), 2u);
  files.clear();
  FLEET_CHECK(sc::list_session_files(dir, files, why, {}, {"a.jsonl"}));
  FLEET_CHECK_EQ(files.size(), 1u);
  FLEET_CHECK_EQ(files[0].filename().string(), std::string("b.jsonl"));
  fs::remove_all(dir, ec);
}
