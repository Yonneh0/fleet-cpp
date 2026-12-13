// test_session_push.cpp — fleet-test cases for the X1 session-push successor
// (logic TU session_push_svc; main() law keeps it out). Auto-joins fleet-test
// via the TEST_SRCS wildcard (test_collector.cpp law, Makefile:6-9).
//
// Anchored case count: 18 FLEET_CASE blocks — chunker 3 (UTF-8 straddle 2-byte,
// 4-byte, exact-cap), sha 1 (known vectors), state codec 4 (round-trip, corrupt
// rebuild, V0-document compatibility, legacy negative-size refused), name filter 1, json escape 1,
// reply table 2 (dedup-skip + all fault classes), zstd fixtures 3 (embedded text w/ real UTF-8,
// multi-block RLE 60000B, two-frame concat — fixtures were made ON NUC with zstd CLI v1.5.7: exact
// inputs below, embedded as hex), foreign-container reject 1, offline-vs-401 log/exit law 1, walk
// symlink/junction belt 1 (POSIX only, like test_auth — the .exe is NOT run here; its
// winsock/junction branch is compile-verified cross).
#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h> // mkdir/unlink (fixture sandbox, POSIX only)
#include <unistd.h>
#endif

#include "core/test.hpp"
#include "servers/session_push_svc.hpp"

namespace {

using namespace fleet::push;

// fixtures generated on NUC 2026-12-02 with zstd 1.5.7:
// fx_text : printf 'x1 line one\nx1 line two é你好 🚗 end\n' | zstd -19
// fx_rle  : 60000 x 'A' | zstd -B4096 -19  (multi RLE-block frame)
static const char* FX_TEXT_HEX =
    "28b52ffd04685101007831206c696e65206f6e650a7831206c696e652074776f20c3a9e4"
    "bda0e5a5bd20f09f9a9720656e640ab85db15a";
static const char* FX_RLE_HEX = "28b52ffd04684d0000084101005c6a1d0801f64074a5";

std::string hex_to_bytes(const std::string& h) {
  std::string out;
  for (std::size_t i = 0; i + 1 < h.size(); i += 2)
    out.push_back(static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16) & 0xff));
  return out;
}

const std::string
    S_TEXT("x1 line one\nx1 line two \xc3\xa9\xe4\xbd\xa0\xe5\xa5\xbd \xf0\x9f\x9a\x97 end\n");

} // namespace

FLEET_CASE(session_push, chunker_straddle_two_byte) {
  std::string t;
  for (int i = 0; i < 200; ++i)
    t += "\xc3\xa9";
  FLEET_CHECK_EQ(chunk_end(t, 0, 7), 6u); // backs off the continuation byte at 7
  FLEET_CHECK_EQ(chunk_end(t, 1, 7), 8u);
  FLEET_CHECK_EQ(chunk_end(t, 2, 7), 8u);
  std::string a(40, 'x');
  FLEET_CHECK_EQ(chunk_end(a, 0, 7), 7u); // ASCII: exact cap
  FLEET_CHECK_EQ(chunk_end(t, t.size(), 16), t.size());
}

FLEET_CASE(session_push, chunker_straddle_four_byte) {
  std::string t;
  for (int i = 0; i < 100; ++i)
    t += "\xf0\x9f\x9a\x97";
  FLEET_CHECK_EQ(chunk_end(t, 0, 3), 0u); // cannot fit a 4B seq in 3: zero-progress (main breaks)
  FLEET_CHECK_EQ(chunk_end(t, 0, 6), 4u);
  FLEET_CHECK_EQ(chunk_end(t, 4, 6), 8u); // aligned starts keep multiples of 4
}

FLEET_CASE(session_push, chunker_exact_named_cap) {
  const std::string t(20000, 'a');
  const std::size_t c1 = chunk_end(t, 0, 16384);
  const std::size_t c2 = chunk_end(t, c1, 16384);
  FLEET_CHECK_EQ(c1, static_cast<std::size_t>(16384)); // the store.hpp:76 named cap
  FLEET_CHECK_EQ(c2, t.size());
}

FLEET_CASE(session_push, sha_known_vectors) {
  FLEET_CHECK_EQ(sha12("hello"), "2cf24dba5fb0"); // public test vector, first 12 hex
  FLEET_CHECK_EQ(sha12(""), "e3b0c44298fc");      // empty-input vector
  const std::string t = "abc" + S_TEXT;
  FLEET_CHECK_EQ(sha12(t), sha12(t)); // stability (dedup key law)
  FLEET_CHECK(sha12(t) != sha12(t + "x"));
}

FLEET_CASE(session_push, state_round_trip) {
  RunState a;
  a.version = 1;
  a.updated = "2026-12-02 12:00:00";
  a.last_status = "ok";
  FileRec r1;
  r1.path = "C:\\Users\\Yonneh\\.dsh\\sessions/sess-1/session.v4.jsonl.zstd";
  r1.offset = 4711u;
  r1.size = 9012u;
  r1.mtime = "1764000000";
  a.files.push_back(r1);
  const std::string doc = state_save(a);
  RunState b;
  bool cor = false;
  FLEET_CHECK(state_load(doc, b, cor));
  FLEET_CHECK(!cor);
  FLEET_CHECK_EQ(b.files.size(), 1u);
  FLEET_CHECK_EQ(b.files[0].path, r1.path);
  FLEET_CHECK_EQ(b.files[0].offset, r1.offset);
  FLEET_CHECK_EQ(b.files[0].size, r1.size);
  FLEET_CHECK_EQ(b.files[0].mtime, r1.mtime);
  FLEET_CHECK_EQ(b.version, 1);
}

FLEET_CASE(session_push, state_corrupt_rebuild) {
  RunState b;
  bool cor = false;
  const std::string trunc = "{\"version\":1,\"updated\":\"x\",\"last_status\":\"ok\",\"files\":[{"
                            "\"path\":\"a\",\"offset\":5,\"size\":9,\"mtime\":\"1\"}";
  state_load(trunc, b, cor);
  FLEET_CHECK(cor);
  RunState c;
  bool cor2 = false;
  const std::string junk = "{ \"version\": \"nope\" !!";
  state_load(junk, c, cor2);
  FLEET_CHECK(cor2);
  RunState d;
  bool cor3 = false;
  state_load("", d, cor3); // missing file = clean empty (first-run law)
  FLEET_CHECK(!cor3);
  FLEET_CHECK_EQ(d.files.size(), 0u);
}

FLEET_CASE(session_push, state_v0_doc_compatible) {
  // A V0-produced document verbatim (container offsets; mixed-separator keys).
  const std::string v0 =
      "{\"version\":1,\"updated\":\"2026-12-02 "
      "13:47:28\",\"last_status\":\"nuc-offline\",\"files\":[{\"path\":\"C:\\\\Users\\\\Yonneh\\\\."
      "dsh\\\\sessions\\\\sess-x/"
      "session.v4.jsonl.zstd\",\"offset\":123,\"size\":1000,\"mtime\":\"1764683248\"}]}";
  RunState st;
  bool cor = false;
  FLEET_CHECK(state_load(v0, st, cor));
  FLEET_CHECK(!cor);
  FLEET_CHECK_EQ(st.files.size(), 1u);
  FLEET_CHECK_EQ(st.files[0].path,
                 std::string("C:\\Users\\Yonneh\\.dsh\\sessions\\sess-x/session.v4.jsonl.zstd"));
  FLEET_CHECK_EQ(st.files[0].offset, 123u);
  FLEET_CHECK_EQ(st.version, 1);
  // handover law: our writer emits the SAME schema (version stays 1) — round-trip it.
  RunState back;
  bool cor2 = false;
  const std::string ours = state_save(st);
  FLEET_CHECK(state_load(ours, back, cor2));
  FLEET_CHECK(!cor2);
  FLEET_CHECK_EQ(back.files[0].offset, 123u);
}

FLEET_CASE(session_push, state_legacy_negative_size_refused) {
  // The live artifact on this box is this shape - C:\Users\Yonneh\.fleet\push-state.json
  // carries {"offset":0,"size":-1,"mtime":""}. A negative count is not a count: the
  // state law (session_push_svc.cpp:250-262, the '-' branch of parse_value at :259-262)
  // refuses the document rather than coercing to 0 (the old `num = neg ? 0 : v;`, which re-pushed a
  // finished transcript) and rather than wrapping into std::uint64_t (~18 EiB, which
  // would make the consumer's kMaxCompressedFile bound skip that transcript forever,
  // silently). Refused means: corrupt=true, and nothing half-parsed.
  const std::string legacy = "{\"version\":1,\"updated\":\"2026-12-03 "
                             "16:49:24\",\"last_status\":\"ok\",\"files\":[{\"path\":\"C:"
                             "\\\\Users\\\\Yonneh\\\\.dsh\\\\sessions/sess-legacy/"
                             "session.v4.jsonl.zstd\",\"offset\":0,\"size\":-1,\"mtime\":\"\"}]}";
  RunState st;
  bool cor = false;
  state_load(legacy, st, cor);
  FLEET_CHECK(cor);
  FLEET_CHECK_EQ(st.files.size(), 0u);
  // The same file with a real size parses: the refusal is about the '-1', not about
  // the shape around it, and an empty mtime in a STATE record is a stored empty, not
  // a walk result - the walk now refuses unread mtimes before they can be stored.
  const std::string sized = "{\"version\":1,\"updated\":\"2026-12-03 "
                            "16:49:24\",\"last_status\":\"ok\",\"files\":[{\"path\":\"C:"
                            "\\\\Users\\\\Yonneh\\\\.dsh\\\\sessions/sess-legacy/"
                            "session.v4.jsonl.zstd\",\"offset\":0,\"size\":4096,\"mtime\":\"\"}]}";
  RunState ok;
  bool cor2 = false;
  FLEET_CHECK(state_load(sized, ok, cor2));
  FLEET_CHECK(!cor2);
  FLEET_CHECK_EQ(ok.files.size(), 1u);
  FLEET_CHECK_EQ(ok.files[0].size, 4096u);
  FLEET_CHECK(ok.files[0].mtime.empty()); // tolerated on READ; never produced by the walk
}

FLEET_CASE(session_push, name_garbage_filter) {
  FLEET_CHECK(name_match("session.v4.jsonl.zstd"));
  FLEET_CHECK(name_match("session.jsonl.zstd"));
  FLEET_CHECK(!name_match("garbage.png"));
  FLEET_CHECK(!name_match("xsession.v1.jsonl.zstd"));
  FLEET_CHECK(!name_match("session.zip"));
  FLEET_CHECK(!name_match("session.zstd"));
}

FLEET_CASE(session_push, json_escape_minimal_nonascii_raw) {
  const std::string in = "\"a\\\n\x01"
                         "\xc3\xa9";
  const std::string exp = "\\\"a\\\\\\n\\u0001\xc3\xa9"; // non-ASCII passes RAW (real text)
  FLEET_CHECK_EQ(json_escape(in), exp);
}

FLEET_CASE(session_push, reply_dedup_is_success_skip) {
  FLEET_CHECK(classify(200, "{\"ok\":false,\"code\":\"sha already queued\",\"message\":\"x\"}") ==
              Reply::DedupSkip);
  FLEET_CHECK(classify(200, "{\"CODE\":\"Already QUEUED\"}") ==
              Reply::DedupSkip); // case-insensitive needle
  FLEET_CHECK(classify(200, "dedup absorbed") == Reply::DedupSkip);
  FLEET_CHECK(classify(200, "{\"ok\": true}") == Reply::Accepted); // whitespace-tolerant ok:true
  FLEET_CHECK_EQ(run_exit_for(Reply::DedupSkip), 0);               // skip advances offset, exit 0
}

FLEET_CASE(session_push, reply_fault_classes) {
  FLEET_CHECK(classify(401, "anything") == Reply::AuthFault);
  FLEET_CHECK(classify(404, "{\"kind\":\"session_delta\"}") == Reply::EndpointAbsent);
  FLEET_CHECK(classify(413, "{\"kind\":\"payload too large\"}") ==
              Reply::Rejected); // the 413 lesson, generalized
  FLEET_CHECK(classify(200, "<html>not json</html>") == Reply::Rejected);
  FLEET_CHECK(classify(200, "{\"ok\":false,\"code\":\"QueueFull\"}") == Reply::QueueFull);
  FLEET_CHECK(classify(200, "{\"ok\":false,\"code\":\"PayloadTooLarge\"}") == Reply::Rejected);
}

FLEET_CASE(session_push, zstd_fixture_text_real_utf8) {
  const std::string in = hex_to_bytes(FX_TEXT_HEX);
  std::string out, err;
  FLEET_CHECK(zstd_decode_all(in, out, err));
  FLEET_CHECK_EQ(out, S_TEXT); // real UTF-8 text recovered — V0's opaque container is gone
}

FLEET_CASE(session_push, zstd_fixture_multi_rle_blocks) {
  const std::string in = hex_to_bytes(FX_RLE_HEX);
  std::string out, err;
  FLEET_CHECK(zstd_decode_all(in, out, err));
  FLEET_CHECK_EQ(out.size(), static_cast<std::size_t>(60000)); // 15 x 4096 blocks (-B4096)
  FLEET_CHECK_EQ(out, std::string(60000, 'A'));
}

FLEET_CASE(session_push, zstd_two_frames_concat) {
  std::string in = hex_to_bytes(FX_TEXT_HEX);
  in += hex_to_bytes(FX_RLE_HEX);
  std::string out, err;
  FLEET_CHECK(zstd_decode_all(in, out, err));
  FLEET_CHECK_EQ(out, S_TEXT + std::string(60000, 'A'));
}

FLEET_CASE(session_push, zstd_rejects_foreign_container) {
  std::string out, err;
  FLEET_CHECK(!zstd_decode_all("plain text, no zstd frame here", out, err));
  FLEET_CHECK(!err.empty());
  FLEET_CHECK(out.empty());
  std::string e2, e2err; // empty file = clean empty text (recorded, nothing to push)
  FLEET_CHECK(zstd_decode_all("", e2, e2err));
  FLEET_CHECK(e2.empty());
}

FLEET_CASE(session_push, offline_and_auth_log_exit_law) {
  FLEET_CHECK_EQ(line_offline(),
                 "nuc offline, spooling"); // exact single quiet line (word forms only)
  FLEET_CHECK(line_auth_fault().find("AUTH FAULT") != std::string::npos);
  FLEET_CHECK_EQ(run_exit_for(classify(401, "{}")), 1); // 401 = the ONLY nonzero class
  FLEET_CHECK_EQ(run_exit_for(Reply::Rejected), 0);
  FLEET_CHECK_EQ(run_exit_for(Reply::Accepted), 0);
}

#if !defined(_WIN32)
// Symlinks are the POSIX way to point a directory at another; this box's suite
// states the case where the law stands, and the Windows suite states none, so
// the case does not register there rather than passing without its witness.
FLEET_CASE(session_push, walk_never_follows_symlinked_dir) {
  const std::string base = fleet::tmp_dir() + "/fleet_push_walk_t";
  // Clear leftovers first: a directory surviving from a previous run makes this case
  // pass for the wrong reason (the walk finding files the case never created).
  std::error_code rmec;
  std::filesystem::remove_all(base, rmec);
  FLEET_CHECK(::mkdir(base.c_str(), 0755) == 0);
  FLEET_CHECK(::mkdir((base + "/a").c_str(), 0755) == 0);
  {
    std::ofstream o1(base + "/session.v9.jsonl.zstd");
    o1 << "z";
  }
  {
    std::ofstream o2(base + "/a/session.v4.jsonl.zstd");
    o2 << "z";
  }
  {
    std::ofstream o3(base + "/note.png");
    o3 << "z";
  } // garbage in the tree
  FLEET_CHECK(::symlink((base + "/a").c_str(), (base + "/lnk").c_str()) == 0);
  std::vector<std::string> nf;
  const auto got = walk_roots({base}, nf, 12);
  FLEET_CHECK_EQ(got.size(), 2u); // garbage + symlink dupes excluded
  FLEET_CHECK_EQ(got[0].key, base + "/a/session.v4.jsonl.zstd");
  FLEET_CHECK_EQ(got[1].key, base + "/session.v9.jsonl.zstd");
  FLEET_CHECK_EQ(got[0].rel, "a/session.v4.jsonl.zstd"); // session field = relpath
  bool noted = false;
  for (const auto& s : nf)
    if (s.find("not followed") != std::string::npos && s.find("lnk") != std::string::npos)
      noted = true;
  FLEET_CHECK(noted);
  ::unlink((base + "/session.v9.jsonl.zstd").c_str());
  ::unlink((base + "/a/session.v4.jsonl.zstd").c_str());
  ::unlink((base + "/note.png").c_str());
  ::unlink((base + "/lnk").c_str());
  ::rmdir((base + "/a").c_str());
  ::rmdir(base.c_str());
}
#endif
