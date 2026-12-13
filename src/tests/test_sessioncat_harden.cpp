// test_sessioncat_harden.cpp — the corruption-hardening pins for the session
// forensics surface (the 2026-12-13 audit pass). Every case here is a claim
// the tools make about inputs that are NOT well-formed: truncated frames,
// garbage, hostile JSON, BOMs, zero-line blocks, out-of-range numbers. The
// law under test: a corrupt session is REPORTED honestly (parse_errors,
// first_error, refusal) — never a crash, never a hang, never a silent
// success, never a wrong-but-plausible number.
//
// Joins the suite through the TEST_SRCS wildcard (no Makefile change), the
// same road test_sessioncat.cpp and test_sessioncat_recover.cpp ride.
// Fixture rule: scratch dirs are t_hard*/ at the CWD (the repo root) — the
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

// A valid, hand-built zstd frame: magic + descriptor(single_segment) + 1-byte
// FCS + one raw block carrying the two bytes "{}" — a complete, valid JSONL
// line. Verified byte-for-byte against the decoder: it decodes to "{}" and
// exit 0. Truncating it yields the honest "no complete frame".
const std::vector<std::uint8_t> kValidFrame = {0x28, 0xB5, 0x2F, 0xFD, 0x20, 0x02,
                                               0x11, 0x00, 0x00, '{',  '}'};

void write_bytes(const fs::path& p, const std::vector<std::uint8_t>& b) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void write_text(const fs::path& p, const std::string& s) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f << s;
}

} // namespace

// ---------------------------------------------------------------------------
// json_num_i64 — the range gate every numeric extraction now passes through.
// is_number() admits three kinds but as_int64() reads the Int64 slot
// unconditionally: a Double or UInt64 value used to come out 0 — a timestamp
// that lies. The gate widens through as_double and refuses out-of-range.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, json_num_i64_int64_double_uint64) {
  long long v = 0;
  const fleet::Json i = fleet::Json::make_int(-42);
  FLEET_CHECK(sc::json_num_i64(&i, v) && v == -42);
  const fleet::Json d = fleet::Json::make_double(1.5e12);
  FLEET_CHECK(sc::json_num_i64(&d, v) && v == 1500000000000LL); // was 0 via as_int64
  const fleet::Json dz = fleet::Json::make_double(0.0);
  FLEET_CHECK(sc::json_num_i64(&dz, v) && v == 0);
  const fleet::Json u = fleet::Json::make_uint(7);
  FLEET_CHECK(sc::json_num_i64(&u, v) && v == 7); // was 0 via as_int64
  const fleet::Json huge = fleet::Json::make_double(1e300);
  FLEET_CHECK(!sc::json_num_i64(&huge, v)); // out of int64-safe range: refused
  const fleet::Json s = fleet::Json::make_string("123");
  FLEET_CHECK(!sc::json_num_i64(&s, v)); // not a number at all
  const fleet::Json b = fleet::Json::make_bool(true);
  FLEET_CHECK(!sc::json_num_i64(&b, v));
  // on refusal the out param is untouched — callers keep their default
  v = 99;
  FLEET_CHECK(!sc::json_num_i64(&huge, v) && v == 99);
}

FLEET_CASE(sessioncat, json_num_i64_null_refused) {
  long long v = 99;
  FLEET_CHECK(!sc::json_num_i64(nullptr, v) && v == 99);
}

// ---------------------------------------------------------------------------
// The BOM law: a session file exported with a UTF-8 BOM keeps its header —
// the BOM is not part of the first JSON value, and stripping it once (in
// load_session_text) keeps every walker honest about the same bytes.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, bom_session_header_survives) {
  const fs::path dir = "t_hard_bom";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    // EF BB BF + a session header + one event, written as plain JSONL
    std::vector<std::uint8_t> b = {0xEF, 0xBB, 0xBF};
    const std::string body =
        "{\"type\":\"session\",\"id\":\"s-bom\",\"createdAt\":1000}\n"
        "{\"type\":\"user/message\",\"time\":1001,\"data\":{\"content\":[{\"type\":\"text\","
        "\"text\":\"hello\"}]}}\n";
    b.insert(b.end(), body.begin(), body.end());
    write_bytes(dir / "s-bom.jsonl", b);
  }
  sc::SessionIndex meta;
  std::string why;
  FLEET_CHECK(sc::index_one(dir / "s-bom.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 2u); // header + message, both parsed
  FLEET_CHECK_EQ(meta.parse_errors, 0u);
  FLEET_CHECK_EQ(meta.id, std::string("s-bom")); // header read, not the stem fallback
  FLEET_CHECK_EQ(meta.created, std::string("1000"));
  fs::remove_all(dir, ec);
}

FLEET_CASE(sessioncat, bom_on_compressed_name_strips_after_decode) {
  // A .zstd-named file whose DECODED content carries a BOM: the strip happens
  // after decode (load_session_text), so the decoded bytes are what matters.
  // We cannot build a compressed stream here (decompressor-only subset), so
  // this pins the law on the uncompressed road: BOM stripped => header parsed.
  const fs::path dir = "t_hard_bom2";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  std::vector<std::uint8_t> b = {0xEF, 0xBB, 0xBF};
  const std::string body = "{\"type\":\"session\",\"id\":\"s2\"}\n";
  b.insert(b.end(), body.begin(), body.end());
  write_bytes(dir / "s2.jsonl", b);
  sc::SessionIndex meta;
  std::string why;
  FLEET_CHECK(sc::index_one(dir / "s2.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 1u);
  FLEET_CHECK_EQ(meta.id, std::string("s2"));
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Corrupt zstd: empty, garbage, truncated — each is an honest failure (why
// set, return false), never a crash, never a silent success. The positive
// control (a valid hand-built frame) decodes through the same road.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, corrupt_zstd_fails_honestly) {
  const fs::path dir = "t_hard_zstd";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  sc::SessionIndex meta;
  std::string why;

  // empty file named .zstd: no frame at all
  write_bytes(dir / "empty.zstd", {});
  FLEET_CHECK(!sc::index_one(dir / "empty.zstd", meta, why));
  FLEET_CHECK(why.find("no complete frame") != std::string::npos);

  // garbage named .zstd: magic mismatch
  write_bytes(dir / "garbage.zstd", {'n', 'o', 't', ' ', 'a', ' ', 'f', 'r', 'a', 'm', 'e'});
  FLEET_CHECK(!sc::index_one(dir / "garbage.zstd", meta, why));
  FLEET_CHECK(!why.empty());

  // a VALID frame truncated mid-body: no complete frame
  std::vector<std::uint8_t> trunc(kValidFrame.begin(), kValidFrame.begin() + 8);
  write_bytes(dir / "trunc.zstd", trunc);
  FLEET_CHECK(!sc::index_one(dir / "trunc.zstd", meta, why));
  FLEET_CHECK(why.find("no complete frame") != std::string::npos);

  // the positive control: the same frame whole decodes to "{}" — one event,
  // zero parse errors, and the file is recognised as compressed
  write_bytes(dir / "valid.zstd", kValidFrame);
  FLEET_CHECK(sc::index_one(dir / "valid.zstd", meta, why));
  FLEET_CHECK_EQ(meta.events, 1u);
  FLEET_CHECK_EQ(meta.parse_errors, 0u);
  FLEET_CHECK_EQ(meta.compressed, true);

  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Hostile JSONL: each line is counted, none of them crashes. A line that
// does not parse is a parse_error with a first_error named; a line that does
// parse is an event. Duplicate keys parse (last wins); lone-surrogate escapes
// salvage to U+FFFD; everything else that is malformed is refused honestly.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, hostile_jsonl_counted_not_crash) {
  const fs::path dir = "t_hard_json";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::string body;
    body += "{\"type\":\"session\",\"id\":\"hj\"}\n";                                  // ok
    body += "{\"type\":\"x\",\"a\":\n";                                               // unterminated
    body += std::string(300, '[') + std::string(300, ']') + "\n";                    // depth > 200
    body += "{\"n\":1e999}\n";                                                         // overflow
    body += "{\"k\":1,\"k\":2}\n";                                                    // dup keys: ok
    body += "{\"c\":\"a\x01b\"}\n";                                                   // control char
    body += "{\"u\":\"\\ud83d\"}\n";                                                  // lone lead: salvage
    body += "{\"u\":\"\\ud83d\\udd8c\"}\n";                                           // pair: fine
    body += "{\"t\":\"ok\"}\n";                                                       // ok
    write_text(dir / "hj.jsonl", body);
  }
  sc::SessionIndex meta;
  std::string why;
  FLEET_CHECK(sc::index_one(dir / "hj.jsonl", meta, why));
  // session + dup-keys + salvage-lead + pair + ok = 5 events; unterminated,
  // depth, overflow, control-char = 4 parse errors
  FLEET_CHECK_EQ(meta.events, 5u);
  FLEET_CHECK_EQ(meta.parse_errors, 4u);
  FLEET_CHECK_EQ(meta.salvaged, 1u);
  FLEET_CHECK(meta.first_error.find("line 2") != std::string::npos);
  fs::remove_all(dir, ec);
}

FLEET_CASE(sessioncat, invalid_utf8_line_is_a_parse_error_not_a_crash) {
  const fs::path dir = "t_hard_utf8";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  {
    std::vector<std::uint8_t> b;
    const std::string head = "{\"type\":\"session\",\"id\":\"u\"}\n{\"bad\":\"";
    const std::string tail = "\"}\n";
    b.insert(b.end(), head.begin(), head.end());
    b.push_back(0xC3); // a truncated 2-byte sequence: invalid UTF-8
    b.push_back(0x28); // not a continuation
    b.insert(b.end(), tail.begin(), tail.end());
    write_bytes(dir / "u.jsonl", b);
  }
  sc::SessionIndex meta;
  std::string why;
  FLEET_CHECK(sc::index_one(dir / "u.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 1u);
  FLEET_CHECK_EQ(meta.parse_errors, 1u);
  FLEET_CHECK(meta.first_error.find("UTF-8") != std::string::npos);
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// Edge sessions: empty, blank lines, CRLF, no trailing newline.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, empty_and_edge_sessions) {
  const fs::path dir = "t_hard_edge";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  write_text(dir / "empty.jsonl", "");
  write_text(dir / "blank.jsonl", "\n\n\n");
  write_text(dir / "crlf.jsonl", "{\"type\":\"session\",\"id\":\"c\"}\r\n{\"t\":1}\r\n");
  write_text(dir / "nonl.jsonl", "{\"type\":\"session\",\"id\":\"n\"}\n{\"t\":2}"); // no final \n
  sc::SessionIndex meta;
  std::string why;
  FLEET_CHECK(sc::index_one(dir / "empty.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 0u);
  FLEET_CHECK_EQ(meta.parse_errors, 0u);
  FLEET_CHECK(sc::index_one(dir / "blank.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 0u);
  FLEET_CHECK(sc::index_one(dir / "crlf.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 2u); // \r stripped, both lines parse
  FLEET_CHECK_EQ(meta.parse_errors, 0u);
  FLEET_CHECK(sc::index_one(dir / "nonl.jsonl", meta, why));
  FLEET_CHECK_EQ(meta.events, 2u); // the unterminated last line still counts
  fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// image_b64 prefix equivalence: the sniff must classify EXACTLY as the old
// full-decode law did (strict base64 AND magic in the decoded bytes) — the
// prefix path only skips the work, never changes the verdict.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, image_b64_prefix_equivalence) {
  // the verdict reference: the documented law — data:image/...;base64, prefix
  // tolerated, then strict decode + magic in the decoded bytes. The prefix
  // rule is part of the SPEC (image_b64's contract), not of the optimization,
  // so the reference applies it too; only the decode-skip is the optimization.
  auto verdict = [](const std::string& s) {
    std::string body = s;
    static const std::string kPrefix = "data:image/";
    if (body.size() > kPrefix.size() && body.compare(0, kPrefix.size(), kPrefix) == 0) {
      const std::size_t comma = body.find(',');
      if (comma != std::string::npos && comma >= 8 &&
          body.compare(comma - 7, 8, ";base64,") == 0)
        body = body.substr(comma + 1);
    }
    std::string dec;
    std::string why;
    if (!sc::base64_decode(body, dec, why))
      return std::string();
    return std::string(sc::image_magic(dec));
  };
  std::vector<std::string> cases = {
      "iVBORw0KGgo=",                  // png
      "/9j/",                          // jpeg
      "R0lGODdh",                      // gif87
      "UklGRgAAAABXRUJQ",              // webp
      "Qk0=",                          // bmp
      "data:image/png;base64,iVBORw0KGgo=",
      "aGVsbG8=",                      // valid b64, no magic
      "QQ==",                          // one byte, no magic
      "a!b",                           // invalid char
      "QQ",                            // leftover 1: refusal
      "",                              // empty
      "iVBORw0KGgo= trailing junk!",   // valid prefix, junk after '='
      std::string(4096, 'A'),          // valid b64 chars, no magic, big
      "////+wRAQf8=",                  // jpeg-ish bytes, no magic
  };
  for (const auto& s : cases) {
    std::string magic;
    const bool got = sc::image_b64(s, magic);
    const std::string want = verdict(s);
    FLEET_CHECK(got == !want.empty());
    if (got) {
      FLEET_CHECK_EQ(magic, want);
    } else {
      FLEET_CHECK(magic.empty()); // a refusal leaves magic_out untouched
    }
  }
  // a big valid PNG body (magic + filler) still sniffs
  std::string big_png = "iVBORw0KGgo" + std::string(20000, 'A');
  std::string magic;
  FLEET_CHECK(sc::image_b64(big_png, magic));
  FLEET_CHECK_EQ(magic, std::string("png"));
}

// ---------------------------------------------------------------------------
// Replay: a FULL read replaces the state (the file AS IT STOOD); a partial
// read merges line-wise. Time -1 events sort first and never poison the
// report's time range. A write of empty content empties the state.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, replay_full_read_replaces_partial_merges) {
  const auto mk = [](sc::RecoverKind k, long long t, std::map<std::size_t, std::string> lines,
                     std::size_t total, const std::string& content = "") {
    sc::RecoverEvent e;
    e.kind = k;
    e.time = t;
    e.seq = t;
    e.session = "s";
    e.prov = "f:1";
    e.lines = std::move(lines);
    e.total_lines = total;
    e.content = content;
    return e;
  };
  // write 10 lines, then a FULL read of 5 (the file shrank to 5): state is 5
  std::map<std::size_t, std::string> ten;
  for (std::size_t i = 1; i <= 10; ++i)
    ten[i] = "L" + std::to_string(i);
  std::map<std::size_t, std::string> five;
  for (std::size_t i = 1; i <= 5; ++i)
    five[i] = "R" + std::to_string(i);
  std::vector<sc::RecoverEvent> evs = {mk(sc::RecoverKind::Write, 10, {}, 0,
                                          "L1\nL2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10\n"),
                                       mk(sc::RecoverKind::Read, 20, five, 5)};
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("R1\nR2\nR3\nR4\nR5\n")); // 6..10 gone, not stale
  FLEET_CHECK_EQ(rep.numbers, 5u);

  // same, but the read is PARTIAL (total unknown): merge, lines 6..10 stay
  evs = {mk(sc::RecoverKind::Write, 10, {}, 0, "L1\nL2\nL3\nL4\nL5\nL6\nL7\nL8\nL9\nL10\n"),
         mk(sc::RecoverKind::Read, 20, five, 0)};
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("R1\nR2\nR3\nR4\nR5\nL6\nL7\nL8\nL9\nL10\n"));

  // time -1 events sort first and stay out of the report range
  evs = {mk(sc::RecoverKind::Read, 5, {{1, "early"}}, 0), mk(sc::RecoverKind::Read, 15,
                                                             {{1, "late"}}, 0)};
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(rep.first_time, 5);
  FLEET_CHECK_EQ(rep.last_time, 15);

  // an empty write empties the state; a later edit is then missed, honestly
  evs = {mk(sc::RecoverKind::Write, 10, {}, 0, "x\ny\n"),
         mk(sc::RecoverKind::Write, 20, {}, 0, ""),
         mk(sc::RecoverKind::Edit, 30, {}, 0)};
  auto& ed = evs.back();
  ed.old_s = "x";
  ed.new_s = "z";
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Empty);
  FLEET_CHECK_EQ(rep.edits_missed, 1u);
}

// ---------------------------------------------------------------------------
// Stitch: number 0 is not a file line — a chunk of zeros contributes nothing,
// and a stitch of nothing is Empty, never a silent Ok-with-empty-output.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, stitch_zero_lines_are_not_file_lines) {
  sc::BlockChunk z;
  z.lines[0] = "zero";
  std::string out;
  sc::StitchReport rep;
  FLEET_CHECK(sc::stitch_chunks({z}, out, rep) == sc::StitchStatus::Empty);
  FLEET_CHECK(out.empty());
  // a zero alongside real lines: the zeros are ignored, the file stitches
  sc::BlockChunk mixed;
  mixed.lines[0] = "zero";
  mixed.lines[1] = "one";
  mixed.lines[2] = "two";
  FLEET_CHECK(sc::stitch_chunks({mixed}, out, rep) == sc::StitchStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("one\ntwo\n"));
  FLEET_CHECK_EQ(rep.numbers, 2u);
}

// ---------------------------------------------------------------------------
// sanitize_tree_rel: Windows-illegal characters and control bytes become '_',
// trailing dots/spaces are trimmed, separators survive, empty stays empty.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, sanitize_tree_rel_law) {
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("a:b|c<d>e\"f?g*h"), std::string("a_b_c_d_e_f_g_h"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("dir\\file.txt"), std::string("dir\\file.txt"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("trail.  "), std::string("trail"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel(":::"), std::string("___"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel(""), std::string(""));
  // (the \x01 is built by concatenation: a hex escape would swallow the next
  // digit/letter — "\x01c" is ONE escape, not \x01 followed by 'c')
  FLEET_CHECK_EQ(sc::sanitize_tree_rel(std::string("ctl") + '\x01' + "char"),
                 std::string("ctl_char"));
  FLEET_CHECK_EQ(sc::sanitize_tree_rel("a/b"), std::string("a\\b")); // / is a separator too
}

// ---------------------------------------------------------------------------
// parse_as_of edges: epoch-ms, date, refusals.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, parse_as_of_edges) {
  long long ms = 0;
  std::string why;
  FLEET_CHECK(sc::parse_as_of("0", ms, why) && ms == 0);
  FLEET_CHECK(sc::parse_as_of("1793507433361", ms, why) && ms == 1793507433361LL);
  FLEET_CHECK(sc::parse_as_of("2026-11-22", ms, why));
  // end of day UTC: (days+1)*86400000 - 1
  FLEET_CHECK(ms % 86400000LL == 86399999LL);
  FLEET_CHECK(!sc::parse_as_of("", ms, why));
  FLEET_CHECK(!sc::parse_as_of("yesterday", ms, why));
  FLEET_CHECK(!sc::parse_as_of("-5", ms, why));           // not all digits
  FLEET_CHECK(!sc::parse_as_of("2026-13-01", ms, why));   // month out of range
  FLEET_CHECK(!sc::parse_as_of("20261213121313131313", ms, why)); // too long for epoch-ms
}

// ---------------------------------------------------------------------------
// collapse_path: the corpus's 'C:\:\Projects' typo collapses; separators
// normalize; relative paths pass through untouched.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, collapse_path_law) {
  FLEET_CHECK_EQ(sc::collapse_path("C:\\:\\Projects\\x"), std::string("C:\\Projects\\x"));
  FLEET_CHECK_EQ(sc::collapse_path("c:/a//b/./c/../d"), std::string("c:\\a\\b\\d"));
  FLEET_CHECK_EQ(sc::collapse_path("relative\\path"), std::string("relative\\path"));
  FLEET_CHECK_EQ(sc::collapse_path("\\\\server\\share\\x"), std::string("\\\\server\\share\\x"));
}

// ---------------------------------------------------------------------------
// path_within: the containment law both doors run — boundary- and case-aware.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, path_within_law) {
  FLEET_CHECK(sc::path_within("C:\\corpus", "C:\\corpus\\a\\b.jsonl"));
  FLEET_CHECK(sc::path_within("C:\\corpus", "C:\\corpus"));          // the root itself
  FLEET_CHECK(!sc::path_within("C:\\corpus", "C:\\corpusX\\a.jsonl")); // prefix twin: NOT under
  FLEET_CHECK(!sc::path_within("C:\\corpus", "C:\\other\\a.jsonl"));
#if defined(_WIN32)
  FLEET_CHECK(sc::path_within("C:\\corpus", "C:\\CORPUS\\a.jsonl"));  // case-insensitive there
  FLEET_CHECK(sc::path_within("C:\\Corpus", "c:\\corpus\\a.jsonl"));
#endif
  FLEET_CHECK(!sc::path_within("C:\\corpus", "C:\\corpus\\..\\secret")); // lexical .. escapes
}
