// src/tests/test_session_wire.cpp — the shared attachment/manifest WIRE law
// (servers/session_wire.hpp). The receiver's behaviour over these envelopes is
// asserted in test_session_attachments.cpp; what lives HERE is the contract the two
// ends compile, because a contract only one end checks is not a contract.
//
// The laws asserted:
//   * base64 is canonical RFC 4648 on encode, and STRICT on decode — a length that
//     is not a multiple of 4, padding anywhere but the end, more than two padding
//     characters, or a padding group whose discarded tail is not zero all refuse
//     the whole payload (a lenient decoder turns a truncated chunk into a corrupt
//     image, and an image is exactly what this lane carries);
//   * counts are read through json_uint: a parsed decimal lands in Json's Int64
//     slot, and a bare as_uint64() read answers 0 — which is how a chunk ordinal
//     becomes "0 is outside 1..0" and no object ever completes;
//   * the id is sha256:<64 lowercase hex> (bare hex accepted, canonical form
//     filed), and one object's chunk count is a function of its declared bytes —
//     a total that disagrees with bytes is a refusal at the door, not a surprise
//     at assembly;
//   * body_build → parse_object/parse_manifest round-trips, including a manifest
//     split across parts, and a manifest that predates parts still parses (0 of 1);
//   * the reference scan finds what a session file actually references: unique ids,
//     malformed references ignored, a reference truncated by end-of-file ignored.

#include "servers/session_wire.hpp"

#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fleet::wire {
namespace {

using fleet::Json;

std::string hex_of(char c, std::size_t n = 64) { return std::string(n, c); }

// The suite's own reader: a parsed integer arrives in Json's Int64 slot, so a bare
// as_uint64() read answers 0 for every count in a re-parsed document.
std::uint64_t num(const Json& j, const std::string& key) {
  const Json* f = j.find(key);
  if (f == nullptr || !f->is_number())
    return 0xFFFFFFFFull;
  return f->is_int64() ? static_cast<std::uint64_t>(f->as_int64()) : f->as_uint64();
}

// ---- base64 ----

FLEET_CASE(attwire, b64_encode_is_canonical) {
  FLEET_CHECK_EQ(b64_encode(""), std::string(""));
  FLEET_CHECK_EQ(b64_encode("h"), std::string("aA=="));
  FLEET_CHECK_EQ(b64_encode("he"), std::string("aGU="));
  FLEET_CHECK_EQ(b64_encode("hi"), std::string("aGk="));
  FLEET_CHECK_EQ(b64_encode("hi!"), std::string("aGkh"));
  // The full 0..255 range in one payload: every bit pattern that an attachment
  // byte can be must survive encode/decode, not just the ASCII subset.
  std::string all;
  for (int i = 0; i < 256; ++i)
    all.push_back(static_cast<char>(i));
  std::string back, why;
  const bool ok = b64_decode(b64_encode(all), back, why);
  FLEET_CHECK(ok);
  FLEET_CHECK(back == all);
}

FLEET_CASE(attwire, b64_decode_is_strict) {
  std::string out, why;
  // length not a multiple of 4
  FLEET_CHECK(!b64_decode("a", out, why));
  FLEET_CHECK(!b64_decode("abc", out, why));
  // padding beyond two
  FLEET_CHECK(!b64_decode("a===", out, why));
  // padding inside the data
  FLEET_CHECK(!b64_decode("ab=c", out, why));
  // a character outside the alphabet (and whitespace: this wire does not swallow it)
  FLEET_CHECK(!b64_decode("a*==", out, why));
  FLEET_CHECK(!b64_decode("aG k", out, why));
  // A padding group whose leftover bits are not zero is data the encoder did not
  // send: "ab==" carries 12 bits for ONE byte, and the 4 discarded bits here are
  // 1011. Accepting it is how a mangled payload passes as intact.
  FLEET_CHECK(!b64_decode("ab==", out, why));
  // The legal neighbour of that same shape: "aA==" leaves 0000, so it decodes.
  FLEET_CHECK(b64_decode("aA==", out, why));
  FLEET_CHECK_EQ(out, std::string("h"));
  // "aGk=" (no residue, 2 bytes) and "aGkh" (no padding at all) both stand.
  FLEET_CHECK(b64_decode("aGk=", out, why));
  FLEET_CHECK_EQ(out, std::string("hi"));
  FLEET_CHECK(b64_decode("aGkh", out, why));
  FLEET_CHECK_EQ(out, std::string("hi!"));
  FLEET_CHECK(b64_decode("", out, why)); // the empty payload is empty, not an error
  FLEET_CHECK(out.empty());
}

// ---- the Int64/UInt64 slot trap ----

FLEET_CASE(attwire, json_uint_reads_both_slots_and_refuses_the_rest) {
  const Json i = Json::make_int(7);
  const Json u = Json::make_uint(9);
  std::uint64_t got = 0;
  FLEET_CHECK(json_uint(i, got));
  FLEET_CHECK_EQ(got, static_cast<std::uint64_t>(7));
  FLEET_CHECK(json_uint(u, got));
  FLEET_CHECK_EQ(got, static_cast<std::uint64_t>(9));
  // The proof that this helper is load-bearing rather than decorative: the same
  // Int64 value read through the bare slot accessor answers 0.
  FLEET_CHECK_EQ(u.is_int64(), false);
  FLEET_CHECK_EQ(i.as_uint64(), static_cast<std::uint64_t>(0));
  const Json neg = Json::make_int(-1);
  FLEET_CHECK(!json_uint(neg, got));
  FLEET_CHECK(!json_uint(Json::make_double(1.5), got)); // a count is not a float
  FLEET_CHECK(!json_uint(Json::make_string("3"), got));
}

// ---- id + chunk arithmetic ----

FLEET_CASE(attwire, object_id_forms) {
  std::string hex, why;
  FLEET_CHECK(object_hex("sha256:" + hex_of('a'), hex, why));
  FLEET_CHECK_EQ(hex, hex_of('a'));
  FLEET_CHECK(object_hex(hex_of('0'), hex, why)); // bare hex is the same address
  FLEET_CHECK_EQ(hex, hex_of('0'));
  FLEET_CHECK(!object_hex("sha256:" + hex_of('A'), hex, why)); // uppercase is not hex
  FLEET_CHECK(!object_hex(hex_of('a', 63), hex, why));         // short
  FLEET_CHECK(!object_hex(hex_of('a', 65), hex, why));         // long
  FLEET_CHECK(!object_hex("sha256:", hex, why));
  FLEET_CHECK(!object_hex(std::string("sha256:") + hex_of('a', 63) + "g", hex, why));
}

FLEET_CASE(attwire, chunk_count_tracks_declared_bytes) {
  FLEET_CHECK_EQ(chunk_count(0), static_cast<std::size_t>(0));
  FLEET_CHECK_EQ(chunk_count(1), static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(chunk_count(kChunkRaw), static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(chunk_count(kChunkRaw + 1), static_cast<std::size_t>(2));
  // The transport bound is arithmetic, not folklore: three quarters of the text
  // cap encodes to exactly the text cap, with no padding to overflow it.
  FLEET_CHECK_EQ((kChunkRaw / 3) * 4, kChunkB64);
  // The largest corpus attachment measured (2,783,763 bytes) is 227 chunks, and
  // every chunk of it fits one envelope line under the default schema.
  FLEET_CHECK_EQ(chunk_count(2783763), static_cast<std::size_t>(227));
}

FLEET_CASE(attwire, object_sha12_is_ordinal_aware) {
  // A repetitive object can repeat a chunk's bytes exactly; only the ordinal says
  // which chunk this is, so the dedupe id has to cover it or chunk 2 of an
  // already-queued chunk 1 would be silently swallowed.
  const std::string same(12288, 'x');
  const std::string a = object_sha12(hex_of('a'), 1, same);
  const std::string b = object_sha12(hex_of('a'), 2, same);
  FLEET_CHECK_EQ(a.size(), static_cast<std::size_t>(12));
  FLEET_CHECK(a != b);
  FLEET_CHECK(object_sha12(hex_of('a'), 1, same) == a); // stable: retries dedupe
  FLEET_CHECK(object_sha12(hex_of('b'), 1, same) != a); // and the id is in it too
}

// ---- body round-trips ----

FLEET_CASE(attwire, object_body_round_trips) {
  std::string raw = "PNG-ish bytes: ";
  raw.push_back('\x89');
  raw.push_back('P');
  raw.push_back('N');
  raw.push_back('G');
  raw.push_back('\x00');
  raw.push_back('\xff');
  const std::string body = object_body(hex_of('a'), 1, 1, raw.size(), raw);
  const auto j = Json::parse(body);
  FLEET_CHECK(static_cast<bool>(j));
  if (!j)
    return;
  const Json* p = j->find("payload");
  FLEET_CHECK(p != nullptr);
  if (p == nullptr)
    return;
  ObjectEnvelope oe;
  std::string why;
  FLEET_CHECK(parse_object(p->dump(), oe, why));
  FLEET_CHECK_EQ(oe.hex, hex_of('a'));
  FLEET_CHECK_EQ(oe.n, static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(oe.total, static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(oe.bytes, static_cast<std::uint64_t>(raw.size()));
  FLEET_CHECK(oe.raw == raw);
  FLEET_CHECK_EQ(j->find("kind")->as_string(), std::string("session_object"));
  const Json* s = p->find("sha");
  FLEET_CHECK(s != nullptr && s->is_string() && s->as_string().size() == 12);
}

FLEET_CASE(attwire, object_envelope_refusals) {
  ObjectEnvelope oe;
  std::string why;
  const std::string raw(1000, 'q');
  const std::string enc = b64_encode(raw);
  auto mk = [&](const std::string& id, const std::string& n, const std::string& t,
                const std::string& b, const std::string& blob) {
    return "{\"id\":\"" + id + "\",\"n\":" + n + ",\"total\":" + t + ",\"bytes\":" + b +
           ",\"blob\":\"" + blob + "\"}";
  };
  FLEET_CHECK(!parse_object(mk("sha256:ZZ", "1", "1", "1000", enc), oe, why));
  FLEET_CHECK(!parse_object(mk("sha256:" + hex_of('a'), "0", "1", "1000", enc), oe, why));
  FLEET_CHECK(!parse_object(mk("sha256:" + hex_of('a'), "2", "1", "1000", enc), oe, why));
  FLEET_CHECK(!parse_object(mk("sha256:" + hex_of('a'), "1", "3", "1000", enc), oe, why));
  FLEET_CHECK(!parse_object(mk("sha256:" + hex_of('a'), "1", "1", "0", enc), oe, why));
  FLEET_CHECK(!parse_object(mk("sha256:" + hex_of('a'), "1", "1", "1000", "not base64!"), oe,
                            why));
  FLEET_CHECK(!parse_object("{\"id\":\"sha256:" + hex_of('a') + "\"}", oe, why));
  // A declared size above the object cap is refused before any assembly is attempted.
  const std::string big = std::to_string(kMaxObjectBytes + 1);
  FLEET_CHECK(!parse_object(
      mk("sha256:" + hex_of('a'), "1", std::to_string(chunk_count(kMaxObjectBytes + 1)), big, enc),
      oe, why));
}

FLEET_CASE(attwire, manifest_round_trip_and_parts) {
  const std::vector<std::string> ids{hex_of('a'), hex_of('b')};
  const std::string body = manifest_body("s/v4.jsonl.zstd", 4096, hex_of('c'), 3, ids, 0, 1);
  const auto j = Json::parse(body);
  FLEET_CHECK(static_cast<bool>(j));
  if (!j)
    return;
  ManifestEnvelope me;
  std::string why;
  FLEET_CHECK(parse_manifest(j->find("payload")->dump(), me, why));
  FLEET_CHECK_EQ(me.session, std::string("s/v4.jsonl.zstd"));
  FLEET_CHECK_EQ(me.stream_bytes, static_cast<std::uint64_t>(4096));
  FLEET_CHECK_EQ(me.stream_sha256, hex_of('c'));
  FLEET_CHECK_EQ(me.text_chunks, static_cast<std::size_t>(3));
  FLEET_CHECK_EQ(me.part, static_cast<std::size_t>(0));
  FLEET_CHECK_EQ(me.parts, static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(me.attachments.size(), static_cast<std::size_t>(2));

  // A split part keeps its identity and its neighbours' numbering.
  const std::string p1 = manifest_body("s/v4.jsonl.zstd", 4096, hex_of('c'), 3, {hex_of('d')}, 1, 3);
  ManifestEnvelope m1;
  FLEET_CHECK(parse_manifest(Json::parse(p1)->find("payload")->dump(), m1, why));
  FLEET_CHECK_EQ(m1.part, static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(m1.parts, static_cast<std::size_t>(3));
  FLEET_CHECK_EQ(m1.attachments.size(), static_cast<std::size_t>(1));

  // The two parts of one declaration are different items (their sha differs), so
  // the receiver's dedupe keeps both; the same part posted twice is one item.
  FLEET_CHECK(manifest_sha12("s", hex_of('c'), 0) != manifest_sha12("s", hex_of('c'), 1));
  FLEET_CHECK(manifest_sha12("s", hex_of('c'), 2) == manifest_sha12("s", hex_of('c'), 2));

  // A manifest written before parts existed still parses: 0 of 1.
  ManifestEnvelope old_me;
  FLEET_CHECK(parse_manifest("{\"session\":\"x\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                 hex_of('e') + "\",\"text_chunks\":2,\"attachments\":[]}",
                             old_me, why));
  FLEET_CHECK_EQ(old_me.parts, static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(old_me.attachments.size(), static_cast<std::size_t>(0));

  // Refusals: the shape the door will not file.
  FLEET_CHECK(!parse_manifest("{\"session\":\"\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                  hex_of('e') + "\",\"text_chunks\":2,\"attachments\":[]}",
                              old_me, why));
  FLEET_CHECK(!parse_manifest("{\"session\":\"x\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                  hex_of('e') + "\",\"text_chunks\":2,\"attachments\":\"nope\"}",
                              old_me, why));
  FLEET_CHECK(!parse_manifest("{\"session\":\"x\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                  hex_of('e') + "\",\"text_chunks\":2}",
                              old_me, why));
  FLEET_CHECK(!parse_manifest("{\"session\":\"x\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                  hex_of('e') + "\",\"text_chunks\":2,\"part\":4,\"parts\":3,"
                                  "\"attachments\":[]}",
                              old_me, why));
}

FLEET_CASE(attwire, reference_scan_finds_what_the_file_actually_says) {
  const std::string a = hex_of('a'), b = hex_of('b');
  std::string stream = "{\"item\":{\"attachment\":{\"attachmentId\":\"sha256:" + a +
                       "\",\"mediaType\":\"image/png\"}}}\n";
  stream += "{\"attachmentId\":\"sha256:" + a + "\"} {\"attachmentId\":\"sha256:" + b + "\"}\n";
  // A sha256: mention that is not an attachment reference, and a reference whose id
  // is garbage, are both noise: the scan counts addresses, not occurrences.
  stream += "{\"garbage\":\"sha256:ZZ\"} {\"other\":\"sha256:" + b + "\"}\n";
  const std::vector<std::string> got = attachments_referenced(stream);
  FLEET_CHECK_EQ(got.size(), static_cast<std::size_t>(2)); // a and b, each once
  if (got.size() == 2) {
    FLEET_CHECK_EQ(got[0], a);
    FLEET_CHECK_EQ(got[1], b);
  }
  // A bare sha256: string that is not a reference is not counted as one.
  FLEET_CHECK_EQ(attachments_referenced("{\"x\":\"sha256:" + a + "\"}").size(),
                 static_cast<std::size_t>(0));
  // A reference cut off by end-of-file is not a reference: the scan reports nothing
  // rather than inventing an address from a truncated line.
  const std::string cut = "{\"attachmentId\":\"sha256:" + a.substr(0, 20);
  FLEET_CHECK_EQ(attachments_referenced(cut).size(), static_cast<std::size_t>(0));
  FLEET_CHECK_EQ(attachments_referenced(std::string("{}")).size(), static_cast<std::size_t>(0));
}

FLEET_CASE(attwire, account_json_names_what_is_not_held) {
  SessionAccount a;
  a.session = "sess-1";
  a.manifest_present = true;
  a.stream_bytes = 100;
  a.stream_sha256 = hex_of('c');
  a.text_chunks_declared = 2;
  a.text_chunks_held = 1;
  a.text_bytes_held = 40;
  ObjectAccount held;
  held.hex = hex_of('a');
  held.held = true;
  held.hash_agrees = true;
  held.bytes = 10;
  held.chunks_total = 1;
  held.chunks_seen = 1;
  ObjectAccount gone;
  gone.hex = hex_of('b');
  gone.why = "absent: no chunk of this object has ever arrived";
  a.attachments = {held, gone};
  a.held_count = 1;
  a.missing_count = 1;
  a.held_bytes = 10;
  const Json j = account_json(a);
  const auto back = Json::parse(j.dump());
  FLEET_CHECK(static_cast<bool>(back));
  if (!back)
    return;
  FLEET_CHECK_EQ(num(*back, "attachments_missing"), static_cast<std::uint64_t>(1));
  FLEET_CHECK_EQ(num(*back, "attachments_held"), static_cast<std::uint64_t>(1));
  FLEET_CHECK_EQ(num(*back, "text_chunks_held"), static_cast<std::uint64_t>(1));
  FLEET_CHECK_EQ(num(*back, "bytes_held"), static_cast<std::uint64_t>(10));
  const Json* atts = back->find("attachments");
  FLEET_CHECK(atts != nullptr && atts->is_array());
  if (atts == nullptr || !atts->is_array() || atts->as_array().size() != 2)
    return;
  const Json& first = atts->as_array()[0];
  const Json& second = atts->as_array()[1];
  FLEET_CHECK_EQ(first.find("held")->as_bool(), true);
  FLEET_CHECK_EQ(first.find("attachment_id")->as_string(), "sha256:" + hex_of('a'));
  FLEET_CHECK_EQ(second.find("held")->as_bool(), false);
  // The reason travels in the answer: a report that says "missing" without saying
  // WHY is a 404 with better grammar.
  FLEET_CHECK(second.find("why") != nullptr);
  FLEET_CHECK_EQ(second.find("why")->as_string(),
                 std::string("absent: no chunk of this object has ever arrived"));
}

} // namespace
} // namespace fleet::wire
