// test_sessioncat.cpp — SF-1 session-forensics PURE-surface cases.
//
// Reaches src/tools/sessioncat.hpp (the inline surface; sessioncat.cpp is a thin
// main() over it) through the TEST_SRCS wildcard — no new link inputs, no Makefile
// rule change (the fleet-test link at Makefile:87-92 already carries CORE_SRCS, the
// vendored ZSTD_DEPS, $(ZSTD_DEFS) and $(ZSTD_INC)). Three things are pinned here
// because each is a claim, not a fact, until proven:
//
//   1. SHA-256 (hand-rolled FIPS 180-4, sessioncat.hpp:103). A hand-rolled hash
//      without a vector is a claim — so the canonical NIST vectors (empty / "abc" /
//      the 56-char) plus the padding-branch boundaries (55/56/63/64/65: the
//      rem<56 one-block path vs the two-block path, and the full-block remainder
//      interaction) and multi-block fills are pinned against independently computed
//      digests. This is the suite that would have caught the K[24] typo (0x983e5a1c
//      vs the correct 0x983e5152) that silently poisoned every extract key before
//      2026-12-05.
//   2. The stitcher's reconstruction convention (sessioncat.hpp:733-737): lines are
//      joined with "\n" and every line is terminated, so a re-stitch is byte-identical
//      to the source. stitch_joins_lines_with_newline is the regression guard — a bare
//      concat (no separators) mashed a 317-line objects.h into a single line before
//      2026-12-05; the live re-stitch must match the file's sha256, and a bare concat
//      can never do that.
//   3. base64 decoding and image-magic sniffing (base64_decode and image_b64 in the
//      same header) — the register's owed row, pinned from measured behaviour, not
//      from a base64 tutorial: padding is optional, '=' ends the data and everything
//      after the first '=' is ignored, whitespace is tolerated in transport, a
//      leftover character refuses in the house's words, leftover counts of 2 and 3
//      decode with the trailing bits dropped, and the sniff table is
//      png/jpeg/gif/webp/bmp. The data: prefix branch is pinned against its own law:
//      the documented shape sniffs, every other prefixed shape refuses
//      (image_b64_data_url_prefix_law).
//
// The forensic law rides along: gaps and disagreeing duplicates are REPORTED and the
// write refused (stitch_refuses_on_gaps / _on_conflicting_duplicates); no winner is
// ever silently picked.
#include "tools/sessioncat.hpp"

#include "core/test.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sc = fleet::sessioncat;

// ---------------------------------------------------------------------------
// SHA-256 — canonical NIST vectors.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, sha256_nist_vectors) {
  // empty
  FLEET_CHECK_EQ(sc::sha256_hex(""),
                 std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  // "abc"
  FLEET_CHECK_EQ(sc::sha256_hex("abc"),
                 std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  // the 56-char NIST vector
  FLEET_CHECK_EQ(sc::sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
                 std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

// ---------------------------------------------------------------------------
// SHA-256 — padding branches. 55 and 63 take the rem<56 one-block path; 56, 64 and
// 65 cross the rem>=56 two-block boundary or interact with a full 64-byte block.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, sha256_padding_boundaries) {
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(55, 'a')),
                 std::string("9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"));
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(56, 'a')),
                 std::string("b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"));
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(63, 'a')),
                 std::string("7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"));
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(64, 'a')),
                 std::string("ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"));
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(65, 'a')),
                 std::string("635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"));
}

// ---------------------------------------------------------------------------
// SHA-256 — multi-block fills (many folded 64-byte blocks).
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, sha256_multiblock) {
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(1000, 'a')),
                 std::string("41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"));
  FLEET_CHECK_EQ(sc::sha256_hex(std::string(65536, 'a')),
                 std::string("bf718b6f653bebc184e1479f1935b8da974d701b893afcf49e701f3e2f9f9c5a"));
}

// ---------------------------------------------------------------------------
// Stitch — the reconstruction convention. Every line is terminated with "\n"; a bare
// concat (the pre-2026-12-05 defect) can never reproduce a source file byte-for-byte.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, stitch_joins_lines_with_newline) {
  sc::BlockChunk c;
  c.lines[1] = "alpha";
  c.lines[2] = "beta";
  c.lines[3] = "gamma";
  std::string out;
  sc::StitchReport rep;
  const sc::StitchStatus st = sc::stitch_chunks({c}, out, rep);
  FLEET_CHECK(st == sc::StitchStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("alpha\nbeta\ngamma\n"));
  FLEET_CHECK_EQ(rep.reconstructed_sha256, sc::sha256_hex(out));
}

FLEET_CASE(sessioncat, stitch_ok_counts_agreeing_overlaps) {
  sc::BlockChunk a;
  a.lines[1] = "one";
  a.lines[2] = "two";
  sc::BlockChunk b;
  b.lines[2] = "two"; // duplicate read of line 2 that AGREES
  b.lines[3] = "three";
  std::string out;
  sc::StitchReport rep;
  const sc::StitchStatus st = sc::stitch_chunks({a, b}, out, rep);
  FLEET_CHECK(st == sc::StitchStatus::Ok);
  FLEET_CHECK_EQ(rep.chunks, 2u);
  FLEET_CHECK_EQ(rep.numbers, 3u);
  FLEET_CHECK_EQ(rep.overlaps, 1u); // the agreeing duplicate, counted not refused
  FLEET_CHECK(out.empty() == false);
  FLEET_CHECK_EQ(out, std::string("one\ntwo\nthree\n"));
  FLEET_CHECK_EQ(rep.reconstructed_sha256, sc::sha256_hex(out));
}

FLEET_CASE(sessioncat, stitch_refuses_on_gaps) {
  sc::BlockChunk c;
  c.lines[1] = "one";
  c.lines[3] = "three"; // line 2 is missing
  std::string out;
  sc::StitchReport rep;
  const sc::StitchStatus st = sc::stitch_chunks({c}, out, rep);
  FLEET_CHECK(st == sc::StitchStatus::Gaps);
  FLEET_CHECK(rep.gap_numbers.empty() == false);
  FLEET_CHECK(rep.gap_numbers.front() == 2u);
  FLEET_CHECK(out.empty()); // refused: no bytes are handed back
}

FLEET_CASE(sessioncat, stitch_refuses_on_conflicting_duplicates) {
  sc::BlockChunk a;
  a.lines[1] = "one";
  sc::BlockChunk b;
  b.lines[1] = "ONE"; // same number, different text — no winner is picked
  std::string out;
  sc::StitchReport rep;
  const sc::StitchStatus st = sc::stitch_chunks({a, b}, out, rep);
  FLEET_CHECK(st == sc::StitchStatus::Conflicts);
  FLEET_CHECK(rep.conflicts.empty() == false);
  FLEET_CHECK(out.empty()); // refused: no bytes are handed back
}

FLEET_CASE(sessioncat, stitch_empty_when_no_chunks) {
  std::string out;
  sc::StitchReport rep;
  const sc::StitchStatus st = sc::stitch_chunks({}, out, rep);
  FLEET_CHECK(st == sc::StitchStatus::Empty);
  FLEET_CHECK(out.empty());
}

// ---------------------------------------------------------------------------
// Event parsing — a tool/result numbered-block event becomes a BlockChunk with its
// provenance (session/file/line) and the read's path/offset/totalLines.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, block_chunk_parses_tool_result_event) {
  const std::string ev_json =
      R"({"type":"tool/result","data":{"meta":{"path":"src/x.h","offset":2,"totalLines":9,)"
      R"("lines":[{"number":2,"text":"B"},{"number":3,"text":"C"}]}}})";
  const std::optional<fleet::Json> j = fleet::Json::parse(ev_json);
  FLEET_CHECK(j.has_value());
  sc::BlockChunk out;
  std::string why;
  const bool ok = sc::block_chunk_from_event(*j, "sess1", "file.jsonl.zstd", 7, out, why);
  FLEET_CHECK(ok);
  FLEET_CHECK_EQ(out.session, std::string("sess1"));
  FLEET_CHECK_EQ(out.file, std::string("file.jsonl.zstd"));
  FLEET_CHECK_EQ(out.line, 7u);
  FLEET_CHECK_EQ(out.path, std::string("src/x.h"));
  FLEET_CHECK_EQ(out.offset, 2u);
  FLEET_CHECK_EQ(out.total_lines, 9u);
  FLEET_CHECK_EQ(out.lines.size(), 2u);
  FLEET_CHECK_EQ(out.lines[2], std::string("B"));
  FLEET_CHECK_EQ(out.lines[3], std::string("C"));
}

// ---------------------------------------------------------------------------
// base64_decode — the RFC 4648 alphabet (base64_rev_table), padding optional,
// '=' ending the data, whitespace tolerated in transport. Every expectation
// below was measured against the code before it was written.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, b64_roundtrip_known_string) {
  std::string out;
  std::string why;
  FLEET_CHECK(sc::base64_decode("aGVsbG8=", out, why));
  FLEET_CHECK_EQ(out, std::string("hello"));
  FLEET_CHECK(sc::base64_decode("Zg==", out, why));
  FLEET_CHECK_EQ(out, std::string("f"));
  FLEET_CHECK(sc::base64_decode("Zm9vYmFy", out, why));
  FLEET_CHECK_EQ(out, std::string("foobar"));
  // the empty string is valid base64 and decodes to nothing
  out = "SENTINEL";
  FLEET_CHECK(sc::base64_decode("", out, why));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(sessioncat, b64_padding_is_optional_and_eq_ends_data) {
  std::string out;
  std::string why;
  // padded and unpadded forms of the same payload decode identically
  FLEET_CHECK(sc::base64_decode("aGVsbG8=", out, why));
  FLEET_CHECK_EQ(out, std::string("hello"));
  FLEET_CHECK(sc::base64_decode("aGVsbG8", out, why));
  FLEET_CHECK_EQ(out, std::string("hello"));
  // one data character plus any padding all decode to the same byte
  FLEET_CHECK(sc::base64_decode("QQ==", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  FLEET_CHECK(sc::base64_decode("QQ=", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  FLEET_CHECK(sc::base64_decode("QQ", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  // '=' ends the data: everything after the first '=' is ignored
  FLEET_CHECK(sc::base64_decode("QQ==ignored!", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  // a leading '=' is data-less: an empty decode, not a refusal
  FLEET_CHECK(sc::base64_decode("=", out, why));
  FLEET_CHECK(out.empty());
  FLEET_CHECK(sc::base64_decode("=Q", out, why));
  FLEET_CHECK(out.empty());
  // '=' mid-quad: the characters before it stand, the rest is gone. Two leave
  // a decodable byte; one leaves the length refusal below.
  FLEET_CHECK(sc::base64_decode("QQ=Q", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  FLEET_CHECK(!sc::base64_decode("Q=QQ", out, why));
  FLEET_CHECK_EQ(why, std::string("the base64 length is not a multiple of 4: a truncated "
                                  "payload is a refusal, not a payload"));
}

FLEET_CASE(sessioncat, b64_whitespace_tolerated) {
  std::string out;
  std::string why;
  // '\n', '\r', ' ' and '\t' are skipped mid-stream: transport wrapping is
  // not data
  FLEET_CHECK(sc::base64_decode("aGVs bG8=", out, why));
  FLEET_CHECK_EQ(out, std::string("hello"));
  FLEET_CHECK(sc::base64_decode("aGVs\r\n\tbG8=", out, why));
  FLEET_CHECK_EQ(out, std::string("hello"));
}

FLEET_CASE(sessioncat, b64_rejects_non_alphabet_with_named_char) {
  std::string out;
  std::string why;
  FLEET_CHECK(!sc::base64_decode("a!b", out, why));
  FLEET_CHECK_EQ(why, std::string("the string is not base64: it carries the character '!'"));
  // the URL-safe alphabet is NOT accepted: '-' and '_' refuse with their own
  // character named, the same way
  FLEET_CHECK(!sc::base64_decode("a-b", out, why));
  FLEET_CHECK_EQ(why, std::string("the string is not base64: it carries the character '-'"));
  FLEET_CHECK(!sc::base64_decode("a_b", out, why));
  FLEET_CHECK_EQ(why, std::string("the string is not base64: it carries the character '_'"));
  FLEET_CHECK(out.empty());
}

FLEET_CASE(sessioncat, b64_length_law_and_trailing_bits) {
  std::string out;
  std::string why;
  // one leftover character is a refusal, in the house's words
  FLEET_CHECK(!sc::base64_decode("Q", out, why));
  FLEET_CHECK_EQ(why, std::string("the base64 length is not a multiple of 4: a truncated "
                                  "payload is a refusal, not a payload"));
  FLEET_CHECK(out.empty());
  // five characters: the first full quad decodes into out, the leftover
  // character refuses — and the already-decoded bytes STAY (out is cleared at
  // entry, never on refusal)
  FLEET_CHECK(!sc::base64_decode("QQQQQ", out, why));
  FLEET_CHECK_EQ(why, std::string("the base64 length is not a multiple of 4: a truncated "
                                  "payload is a refusal, not a payload"));
  FLEET_CHECK_EQ(out, std::string("\x41\x04\x10"));
  // leftover counts of 2 and 3 are ACCEPTED, and the trailing bits are dropped
  // silently — the code has no opinion that the dropped bits must be zero
  FLEET_CHECK(sc::base64_decode("QQ", out, why));
  FLEET_CHECK_EQ(out, std::string("A"));
  FLEET_CHECK(sc::base64_decode("QR==", out, why));
  FLEET_CHECK_EQ(out, std::string("A")); // the trailing 4 bits are dropped, not refused
  FLEET_CHECK(sc::base64_decode("QQQ", out, why));
  FLEET_CHECK_EQ(out, std::string("\x41\x04"));
  FLEET_CHECK(sc::base64_decode("QQR", out, why));
  FLEET_CHECK_EQ(out, std::string("\x41\x04")); // the trailing 2 bits are dropped, not refused
}

// ---------------------------------------------------------------------------
// image_b64 — the sniff table the code actually checks: the 8-byte PNG
// signature, the 3-byte JPEG start, both GIF flavors, RIFF with WEBP at offset
// 8, and the 2-byte BMP floor. magic_out is written only on a positive sniff.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, image_b64_png_jpeg_gif) {
  std::string magic;
  FLEET_CHECK(sc::image_b64("iVBORw0KGgo=", magic)); // the 8-byte PNG signature
  FLEET_CHECK_EQ(magic, std::string("png"));
  FLEET_CHECK(sc::image_b64("/9j/", magic)); // the 3-byte JPEG start
  FLEET_CHECK_EQ(magic, std::string("jpeg"));
  FLEET_CHECK(sc::image_b64("R0lGODdh", magic)); // GIF87a
  FLEET_CHECK_EQ(magic, std::string("gif"));
  FLEET_CHECK(sc::image_b64("R0lGODlh", magic)); // GIF89a
  FLEET_CHECK_EQ(magic, std::string("gif"));
  // the unpadded form sniffs the same
  FLEET_CHECK(sc::image_b64("iVBORw0KGgo", magic));
  FLEET_CHECK_EQ(magic, std::string("png"));
}

FLEET_CASE(sessioncat, image_b64_webp_bmp) {
  std::string magic;
  // RIFF + four size bytes + WEBP: the sniff reads the WEBP tag at offset 8
  FLEET_CHECK(sc::image_b64("UklGRgAAAABXRUJQ", magic));
  FLEET_CHECK_EQ(magic, std::string("webp"));
  // BMP is the two-byte floor of the table: "BM" alone sniffs, and so does a
  // longer body behind it
  FLEET_CHECK(sc::image_b64("Qk0=", magic));
  FLEET_CHECK_EQ(magic, std::string("bmp"));
  FLEET_CHECK(sc::image_b64("Qk14eHh4eHh4eHh4eHh4eHh4eHh4eA==", magic));
  FLEET_CHECK_EQ(magic, std::string("bmp"));
  // the sniff's negatives read directly off image_magic: one character is
  // below the BMP floor, "AB" carries no magic, "GIF99a" is neither GIF
  // flavor, and RIFF without the WEBP tag is not a webp
  FLEET_CHECK_EQ(sc::image_magic("B"), std::string(""));
  FLEET_CHECK_EQ(sc::image_magic("AB"), std::string(""));
  FLEET_CHECK_EQ(sc::image_magic(""), std::string(""));
  FLEET_CHECK_EQ(sc::image_magic("GIF99a"), std::string(""));
  FLEET_CHECK_EQ(sc::image_magic("RIFF" + std::string(8, 'x')), std::string(""));
}

FLEET_CASE(sessioncat, image_b64_negatives_leave_magic_out) {
  // valid base64 that is not an image: refused, and magic_out keeps what it
  // had — the code writes magic_out only on a positive sniff
  std::string magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("aGVsbG8=", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  // invalid base64: refused the same way
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("a!b", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  // too short to carry a magic: one decoded byte, and the empty string
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("QQ==", magic)); // decodes to the single byte "A"
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  // two decoded bytes still carry no magic: "QUI=" is "AB", not "BM"
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("QUI=", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
}

// The prefix branch obeys its own law: a documented data URL sniff clean, every
// other prefixed shape refused with magic_out untouched. The window ending AT the
// comma is the fix — started eight back it could never contain one.
FLEET_CASE(sessioncat, image_b64_data_url_prefix_law) {
  std::string magic = "SENTINEL";
  // the unprefixed body sniffs clean, so every refusal below is the prefix
  // branch's, not the payload's
  FLEET_CHECK(sc::image_b64("iVBORw0KGgo=", magic));
  FLEET_CHECK_EQ(magic, std::string("png"));
  // the exact data URL the comment describes: tolerated, sniffs as png
  magic = "SENTINEL";
  FLEET_CHECK(sc::image_b64("data:image/png;base64,iVBORw0KGgo=", magic));
  FLEET_CHECK_EQ(magic, std::string("png"));
  // a second magic through the same branch, so the window is not png-specific
  magic = "SENTINEL";
  FLEET_CHECK(sc::image_b64("data:image/gif;base64,R0lGODlh", magic));
  FLEET_CHECK_EQ(magic, std::string("gif"));
  // the rest of the prefixed shapes: no ";base64" marker, the bare prefix, no
  // comma at all, an empty body — all refused, magic_out untouched
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("data:image/png,iVBORw0KGgo=", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("data:image/", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("data:image/png;base64", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
  magic = "SENTINEL";
  FLEET_CHECK(!sc::image_b64("data:image/png;base64,", magic));
  FLEET_CHECK_EQ(magic, std::string("SENTINEL"));
}