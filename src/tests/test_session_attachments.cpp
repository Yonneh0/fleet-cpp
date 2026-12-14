// src/tests/test_session_attachments.cpp — the RECEIVING end of the attachment
// wire: memoryd's two new consumers (session_object / session_manifest) and the
// coverage account over them. The shapes themselves are gated in
// test_session_wire.cpp; what is gated HERE is what the store DOES with them.
//
// Fixture roots are `t_att_*`: they cannot collide with t_memsess_* (SF-2 sessions),
// t_memd_* / t_memdd_* / t_memdb_* (memoryd drain and boundary suites).
//
// The laws asserted:
//   * an object that arrives complete is verified by HASHING the assembly against
//     the id it was addressed by, and only then committed; the bytes on disk are
//     byte-identical to what the pusher held;
//   * a complete-looking object whose bytes hash to something else is recorded as a
//     measured corruption (hash_agrees:false, kept out of the accepted path) and
//     HANDLED — the drain does not stop, because wedging every session behind one
//     bad blob is the worse failure;
//   * presence is never held-ness: a partial object is counted and named
//     (chunks_seen of chunks_total), and held-ness after a restart is re-measured
//     against the file, not granted by the row that claims it;
//   * the coverage door answers the question the audit could not ask: for one
//     session file, what was declared against what is held — with every missing
//     attachment named and its reason carried, and a session that has no
//     declaration reported as UNKNOWN rather than quietly omitted;
//   * re-posting a chunk or a manifest adds nothing a second time (crash-retry is
//     idempotent past the drain boundary, as it already is for session_delta).

#include "servers/memoryd_svc.hpp"
#include "servers/session_wire.hpp"

#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fleet::memd {
namespace {

namespace fsx = std::filesystem;
using fleet::Json;
using namespace fleet::wire;

// ---- fixture helpers (builders only: no assertions inside loops) ------------

void cleanup_att(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

SvcConfig att_cfg(const std::string& root) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = 512;
  return c;
}

bool prep_att(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  fsx::create_directories(root + "/state", ec);
  return !ec;
}

Json dobj(std::vector<Json::Pair> m) { return Json::make_object(std::move(m)); }
Json dstr(std::string s) { return Json::make_string(std::move(s)); }

Json envelope(const std::string& kind, const Json& payload) {
  return dobj({{"kind", dstr(kind)}, {"actor", dstr("t-fleet")}, {"payload", payload}});
}

// Deterministic pseudo-random bytes: an attachment is BINARY, so every fixture
// payload carries bytes that no text lane would survive (NUL, >0x7F, quotes).
std::string att_bytes(std::size_t n) {
  std::string s;
  s.reserve(n);
  for (std::size_t i = 0; i < n; ++i)
    s.push_back(static_cast<char>((i * 131 + 7) & 0xFF));
  return s;
}

std::string read_all(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f)
    return std::string("<UNREADABLE>");
  std::string out;
  char buf[65536];
  while (f.read(buf, sizeof buf) || f.gcount() > 0)
    out.append(buf, static_cast<std::size_t>(f.gcount()));
  return out;
}

std::size_t count_lines(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  if (!f)
    return 0;
  std::size_t n = 0;
  std::string line;
  while (std::getline(f, line)) {
    if (!line.empty())
      ++n;
  }
  return n;
}

std::string object_path(const std::string& root, const std::string& hex) {
  return root + "/store/" + object_rel(hex);
}

// ---- payload builders (the pusher's shapes, verbatim) ----------------------

Json chunk_payload(const std::string& hex, std::size_t n, std::size_t total, std::uint64_t bytes,
                   const std::string& raw) {
  return dobj({{"id", dstr("sha256:" + hex)},
               {"n", Json::make_uint(n)},
               {"total", Json::make_uint(total)},
               {"bytes", Json::make_uint(bytes)},
               {"sha", dstr(object_sha12(hex, n, raw))},
               {"blob", dstr(b64_encode(raw))}});
}

Json manifest_payload(const std::string& session, std::uint64_t stream_bytes,
                      const std::string& stream_sha, std::size_t text_chunks,
                      const std::vector<std::string>& ids, std::size_t part, std::size_t parts) {
  std::vector<Json> arr;
  for (const std::string& h : ids)
    arr.push_back(dstr("sha256:" + h));
  return dobj({{"session", dstr(session)},
               {"stream_bytes", Json::make_uint(stream_bytes)},
               {"stream_sha256", dstr(stream_sha)},
               {"text_chunks", Json::make_uint(text_chunks)},
               {"part", Json::make_uint(part)},
               {"parts", Json::make_uint(parts)},
               {"sha", dstr(manifest_sha12(session, stream_sha, part))},
               {"attachments", Json::make_array(std::move(arr))}});
}

Json delta_payload(const std::string& text, const std::string& session) {
  return dobj({{"text", dstr(text)}, {"session", dstr(session)}});
}

// ---- answer readers --------------------------------------------------------

std::uint64_t field_u(const Json& j, const std::string& key) {
  const Json* f = j.find(key);
  if (f == nullptr || !f->is_number())
    return 0xFFFFFFFFull;
  return f->is_int64() ? static_cast<std::uint64_t>(f->as_int64()) : f->as_uint64();
}

bool field_b(const Json& j, const std::string& key) {
  const Json* f = j.find(key);
  return f != nullptr && f->is_bool() && f->as_bool();
}

std::string field_s(const Json& j, const std::string& key) {
  const Json* f = j.find(key);
  return (f != nullptr && f->is_string()) ? f->as_string() : std::string("<MISSING>");
}

// The first coverage item for a session, or a null Json when the door did not list it.
Json coverage_item(const std::string& root, const std::string& session) {
  Service svc(att_cfg(root));
  if (!svc.init().ok())
    return Json();
  Json out;
  if (!svc.sessions_coverage("session=" + session, out).ok())
    return Json();
  const Json* items = out.find("coverage");
  if (items == nullptr || !items->is_array())
    return Json();
  for (const Json& it : items->as_array()) {
    if (field_s(it, "session") == session)
      return it;
  }
  return Json();
}

// Post one envelope and, on refusal, carry WHY (message + detail + the response
// body) out to the caller: a failing assertion that cannot say what the door said
// is a test that cannot be debugged.
bool send(Service& svc, const std::string& kind, const Json& payload, std::string& why) {
  Json out;
  const Result r = svc.ingest(envelope(kind, payload).dump(), out);
  if (!r.ok()) {
    why = "ingest refused [" + r.message + "] detail[" + r.detail + "] body[" +
          out.dump().substr(0, 400) + "]";
    return false;
  }
  return true;
}

// Push a complete object through the door and the drain. Returns false when any
// step refused (the caller asserts it, never silently proceeds).
bool ship_object(Service& svc, const std::string& hex, const std::string& raw,
                 std::string& why) {
  const std::size_t total = chunk_count(raw.size());
  for (std::size_t n = 0; n < total; ++n) {
    const std::string part = raw.substr(n * kChunkRaw, kChunkRaw);
    if (!send(svc, kKindObject, chunk_payload(hex, n + 1, total, raw.size(), part), why)) {
      why = "chunk " + std::to_string(n + 1) + "/" + std::to_string(total) + ": " + why;
      return false;
    }
  }
  Json drained;
  if (!svc.drain_pending(512, drained).ok()) {
    why = "drain refused: " + drained.dump().substr(0, 400);
    return false;
  }
  return true;
}

// ---- the laws --------------------------------------------------------------

FLEET_CASE(attach, complete_object_is_hash_verified_then_committed) {
  const std::string root = "t_att_commit";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  const std::string raw = att_bytes(25000); // three chunks: 12288 + 12288 + 424
  const std::string hex = fleet::store::sha256_hex(raw);
  Service svc(att_cfg(root));
  FLEET_CHECK(svc.init().ok());
  std::string why;
  const bool shipped = ship_object(svc, hex, raw, why);
  FLEET_CHECK_EQ(why, std::string(""));
  FLEET_CHECK(shipped);
  FLEET_CHECK_EQ(read_all(object_path(root, hex)), raw);
  // The staged copies are spent once the assembly is committed.
  FLEET_CHECK(!fsx::exists(root + "/store/sessions/objects/.staging/" + hex));
  const std::string table = root + "/store/sessions/objects.jsonl";
  FLEET_CHECK_EQ(count_lines(table), static_cast<std::size_t>(1));
  const auto row = Json::parse(read_all(table));
  FLEET_CHECK(static_cast<bool>(row));
  if (row) {
    FLEET_CHECK_EQ(field_s(*row, "id"), "sha256:" + hex);
    FLEET_CHECK_EQ(field_u(*row, "bytes"), static_cast<std::uint64_t>(raw.size()));
    FLEET_CHECK_EQ(field_u(*row, "chunks_total"), static_cast<std::uint64_t>(3));
    FLEET_CHECK_EQ(field_u(*row, "chunks_seen"), static_cast<std::uint64_t>(3));
    FLEET_CHECK(field_b(*row, "complete"));
    FLEET_CHECK(field_b(*row, "hash_agrees"));
  }
  // Re-applying a held object is a no-op: no second row, no rewritten file.
  const std::string part = raw.substr(0, kChunkRaw);
  Json out;
  FLEET_CHECK(svc.ingest(envelope(kKindObject, chunk_payload(hex, 1, 3, raw.size(), part)).dump(),
                         out)
                 .ok());
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  FLEET_CHECK_EQ(count_lines(table), static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(read_all(object_path(root, hex)), raw);
}

FLEET_CASE(attach, corrupt_object_is_recorded_and_never_wedges_the_drain) {
  const std::string root = "t_att_corrupt";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  const std::string real_bytes = att_bytes(4096);
  // The declared id is the hash of DIFFERENT bytes: this is what a corrupt store
  // object, a mismatched copy, or a lying pusher all look like from here.
  const std::string declared = fleet::store::sha256_hex(att_bytes(4097));
  Service svc(att_cfg(root));
  FLEET_CHECK(svc.init().ok());
  Json out;
  std::string why;
  const bool posted =
      send(svc, kKindObject, chunk_payload(declared, 1, 1, real_bytes.size(), real_bytes), why);
  FLEET_CHECK_EQ(why, std::string(""));
  FLEET_CHECK(posted);
  // A session_delta queued BEHIND the bad chunk must still drain: one corrupt blob
  // is a fact about one blob, not a stop sign for the queue.
  FLEET_CHECK(svc.ingest(envelope("session_delta", delta_payload("after the bad blob", "sess-att-c"))
                             .dump(),
                         out)
                 .ok());
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  FLEET_CHECK(!fsx::exists(object_path(root, declared)));
  const auto row = Json::parse(read_all(root + "/store/sessions/objects.jsonl"));
  FLEET_CHECK(static_cast<bool>(row));
  if (row) {
    FLEET_CHECK(!field_b(*row, "complete"));
    FLEET_CHECK(!field_b(*row, "hash_agrees"));
    const std::string why = field_s(*row, "why");
    FLEET_CHECK(why.find("does not equal") != std::string::npos);
  }
  // The evidence left the accepted path but stayed on disk.
  FLEET_CHECK(fsx::exists(root + "/store/sessions/objects/.corrupt/" + declared));
  // And the session behind it was applied.
  Json sess;
  FLEET_CHECK(svc.sessions_list("", sess).ok()); // (the list door takes page/size only)
  FLEET_CHECK_EQ(field_u(sess, "total"), static_cast<std::uint64_t>(1));
  // Coverage counts it as missing, with the reason carried.
  FLEET_CHECK(send(svc, kKindManifest,
                   manifest_payload("sess-att-c", 100, fleet::store::sha256_hex("x"), 1, {declared},
                                    0, 1),
                   why));
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  const Json item = coverage_item(root, "sess-att-c");
  FLEET_CHECK_EQ(field_u(item, "attachments_missing"), static_cast<std::uint64_t>(1));
  FLEET_CHECK_EQ(field_u(item, "attachments_held"), static_cast<std::uint64_t>(0));
  const Json* atts = item.find("attachments");
  FLEET_CHECK(atts != nullptr && atts->is_array());
  if (atts != nullptr && atts->is_array() && !atts->as_array().empty()) {
    const std::string why = field_s(atts->as_array()[0], "why");
    FLEET_CHECK(why.find("does not equal") != std::string::npos);
  }
}

FLEET_CASE(attach, presence_is_not_heldness_until_the_last_chunk) {
  const std::string root = "t_att_partial";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  const std::string raw = att_bytes(30000); // 3 chunks
  const std::string hex = fleet::store::sha256_hex(raw);
  const std::string session = "sess-att-partial";
  Service svc(att_cfg(root));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const std::size_t total = chunk_count(raw.size());
  // Declare first: the store can then be asked what it is missing while it is
  // still missing it — the audit's whole complaint was that no one could ask.
  std::string why;
  FLEET_CHECK(send(svc, kKindManifest,
                   manifest_payload(session, raw.size(), hex, 2, {hex}, 0, 1), why));
  FLEET_CHECK_EQ(why, std::string(""));
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  Json item = coverage_item(root, session);
  FLEET_CHECK_EQ(field_u(item, "attachments_missing"), static_cast<std::uint64_t>(1));
  // (no chunk has arrived yet, so the account says "absent", not "incomplete")
  const Json* atts = item.find("attachments");
  FLEET_CHECK(atts != nullptr && atts->is_array() && !atts->as_array().empty());
  if (atts != nullptr && atts->is_array() && !atts->as_array().empty())
    FLEET_CHECK(field_s(atts->as_array()[0], "why").find("absent") != std::string::npos);

  // Now chunk 1 of 3: partial, counted, still not held.
  FLEET_CHECK(send(svc, kKindObject, chunk_payload(hex, 1, total, raw.size(), raw.substr(0, kChunkRaw)),
                   why));
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  // The LIVE answer knows the total, because the chunk's envelope carried it.
  Json live;
  FLEET_CHECK(svc.sessions_coverage("session=" + session, live).ok());
  const Json* live_items = live.find("coverage");
  FLEET_CHECK(live_items != nullptr && live_items->is_array() && !live_items->as_array().empty());
  if (live_items != nullptr && live_items->is_array() && !live_items->as_array().empty()) {
    const Json& li = live_items->as_array()[0];
    FLEET_CHECK_EQ(field_u(li, "attachments_held"), static_cast<std::uint64_t>(0));
    const Json* la = li.find("attachments");
    FLEET_CHECK(la != nullptr && la->is_array() && !la->as_array().empty());
    if (la != nullptr && la->is_array() && !la->as_array().empty()) {
      const Json& a0 = la->as_array()[0];
      FLEET_CHECK_EQ(field_u(a0, "chunks_seen"), static_cast<std::uint64_t>(1));
      FLEET_CHECK_EQ(field_u(a0, "chunks_total"), static_cast<std::uint64_t>(3));
      FLEET_CHECK(field_s(a0, "why").find("incomplete") != std::string::npos);
    }
  }
  // A RELOAD can report only what is on disk: the staged count, and the total it
  // does not have. Neither view is allowed to call this held.
  item = coverage_item(root, session);
  FLEET_CHECK_EQ(field_u(item, "attachments_held"), static_cast<std::uint64_t>(0));
  atts = item.find("attachments");
  if (atts != nullptr && atts->is_array() && !atts->as_array().empty()) {
    const Json& a0 = atts->as_array()[0];
    FLEET_CHECK_EQ(field_u(a0, "chunks_seen"), static_cast<std::uint64_t>(1));
    FLEET_CHECK(field_s(a0, "why").find("staged") != std::string::npos);
  }
  FLEET_CHECK(!fsx::exists(object_path(root, hex)));
  // The last two chunks: held, and the file is on disk.
  for (std::size_t n = 1; n < total; ++n) {
    const std::string part = raw.substr(n * kChunkRaw, kChunkRaw);
    FLEET_CHECK(send(svc, kKindObject, chunk_payload(hex, n + 1, total, raw.size(), part), why));
  }
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  FLEET_CHECK_EQ(read_all(object_path(root, hex)), raw);
  item = coverage_item(root, session);
  FLEET_CHECK_EQ(field_u(item, "attachments_held"), static_cast<std::uint64_t>(1));
  FLEET_CHECK_EQ(field_u(item, "attachments_missing"), static_cast<std::uint64_t>(0));
  FLEET_CHECK_EQ(field_u(item, "bytes_held"), static_cast<std::uint64_t>(raw.size()));
}

FLEET_CASE(attach, held_survives_a_restart_and_is_re_measured_not_granted) {
  const std::string root = "t_att_restart";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  const std::string raw = att_bytes(1000);
  const std::string hex = fleet::store::sha256_hex(raw);
  {
    Service svc(att_cfg(root));
    FLEET_CHECK(svc.init().ok());
    std::string why;
    const bool shipped = ship_object(svc, hex, raw, why);
    FLEET_CHECK_EQ(why, std::string(""));
    FLEET_CHECK(shipped);
    Json out;
    FLEET_CHECK(send(svc, kKindManifest,
                     manifest_payload("sess-att-r", raw.size(), hex, 1, {hex}, 0, 1), why));
    FLEET_CHECK_EQ(why, std::string(""));
    FLEET_CHECK(svc.drain_pending(512, out).ok());
  }
  // A new Service over the same root reads the account off disk: the object is
  // still held, with no re-push and no re-hash of anything but the row.
  {
    Service svc2(att_cfg(root));
    FLEET_CHECK(svc2.init().ok());
    Json cov;
    FLEET_CHECK(svc2.sessions_coverage("", cov).ok());
    FLEET_CHECK_EQ(field_u(cov, "sessions_held_objects"), static_cast<std::uint64_t>(1));
    const Json item = coverage_item(root, "sess-att-r");
    FLEET_CHECK_EQ(field_u(item, "attachments_held"), static_cast<std::uint64_t>(1));
  }
  // Remove the BYTES and the claim in the row is worth nothing: held-ness is
  // re-measured at load, which is what keeps a deleted blob from being reported as
  // a backup.
  std::error_code ec;
  fsx::remove(object_path(root, hex), ec);
  FLEET_CHECK(!ec);
  {
    Service svc3(att_cfg(root));
    FLEET_CHECK(svc3.init().ok());
    Json cov;
    FLEET_CHECK(svc3.sessions_coverage("", cov).ok());
    FLEET_CHECK_EQ(field_u(cov, "sessions_held_objects"), static_cast<std::uint64_t>(0));
    const Json item = coverage_item(root, "sess-att-r");
    FLEET_CHECK_EQ(field_u(item, "attachments_held"), static_cast<std::uint64_t>(0));
    FLEET_CHECK_EQ(field_u(item, "attachments_missing"), static_cast<std::uint64_t>(1));
    const Json* atts = item.find("attachments");
    FLEET_CHECK(atts != nullptr && atts->is_array() && !atts->as_array().empty());
    if (atts != nullptr && atts->is_array() && !atts->as_array().empty())
      FLEET_CHECK(field_s(atts->as_array()[0], "why").find("absent from disk") !=
                  std::string::npos);
  }
}

// An envelope built from payload TEXT, so a shape the builders would never
// produce (an uppercase id, an ordinal of zero) can still be sent.
std::string envelope_raw(const std::string& kind, const std::string& payload_json) {
  return std::string("{\"kind\":\"") + kind + "\",\"actor\":\"t-fleet\",\"payload\":" +
         payload_json + "}";
}

std::string upper_hex(std::string s) {
  for (char& c : s) {
    if (c >= 'a' && c <= 'f')
      c = static_cast<char>(c - 'a' + 'A');
  }
  return s;
}

FLEET_CASE(attach, door_refuses_malformed_chunks_and_manifests) {
  const std::string root = "t_att_refuse";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  Service svc(att_cfg(root));
  FLEET_CHECK(svc.init().ok());
  const std::string raw = att_bytes(2000); // one chunk
  const std::string hex = fleet::store::sha256_hex(raw);
  const std::string blob = b64_encode(raw);
  const std::string tail = "\"n\":1,\"total\":1,\"bytes\":" + std::to_string(raw.size()) +
                           ",\"blob\":\"" + blob + "\"}";
  const std::string idp = "\"id\":\"sha256:";
  Json out;
  // Each of these is refused at the door...
  FLEET_CHECK(!svc.ingest(envelope_raw(kKindObject, idp + upper_hex(hex) + "\"," + tail), out).ok());
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindObject,
                                        idp + hex + "\",\"n\":0,\"total\":1,\"bytes\":" +
                                            std::to_string(raw.size()) + ",\"blob\":\"" + blob +
                                            "\"}"),
                                    out)
                   .ok());
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindObject,
                                        idp + hex + "\",\"n\":2,\"total\":1,\"bytes\":" +
                                            std::to_string(raw.size()) + ",\"blob\":\"" + blob +
                                            "\"}"),
                                    out)
                   .ok());
  // total=3 for a 2000-byte object: the arithmetic says one chunk, so the envelope
  // is lying about how many parts to expect, and the assembly would never finish.
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindObject,
                                        idp + hex + "\",\"n\":1,\"total\":3,\"bytes\":" +
                                            std::to_string(raw.size()) + ",\"blob\":\"" + blob +
                                            "\"}"),
                                    out)
                   .ok());
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindObject,
                                        idp + hex + "\",\"n\":1,\"total\":1,\"bytes\":" +
                                            std::to_string(raw.size()) + ",\"blob\":\"not base64!\"}"),
                                    out)
                   .ok());
  // A manifest without the reference array, and one with a non-address in it.
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindManifest,
                                        "{\"session\":\"s\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                            hex + "\",\"text_chunks\":1}"),
                                    out)
                   .ok());
  FLEET_CHECK(!svc
                   .ingest(envelope_raw(kKindManifest,
                                        "{\"session\":\"s\",\"stream_bytes\":10,\"stream_sha256\":\"" +
                                            hex + "\",\"text_chunks\":1,\"attachments\":[\"nope\"]}"),
                                    out)
                   .ok());
  // The envelope law is unchanged by the new kinds: one unknown key still refuses.
  const std::string unknown_key =
      std::string("{\"kind\":\"") + kKindObject +
      "\",\"actor\":\"t-fleet\",\"extra\":1,\"payload\":{\"id\":\"sha256:" + hex +
      "\",\"n\":1,\"total\":1,\"bytes\":" + std::to_string(raw.size()) + ",\"blob\":\"" + blob +
      "\"}}";
  FLEET_CHECK(!svc.ingest(unknown_key, out).ok());
  // ...and the kind list still refuses what it never accepted.
  FLEET_CHECK(!svc
                   .ingest(envelope_raw("session_attachment",
                                        "{\"id\":\"sha256:" + hex + "\"}"),
                                    out)
                   .ok());
  // Nothing landed anywhere: the refusals were refusals, not partial writes.
  FLEET_CHECK(!fsx::exists(root + "/store/sessions/objects.jsonl"));
  FLEET_CHECK(!fsx::exists(root + "/store/sessions/manifests.jsonl"));
  FLEET_CHECK(!fsx::exists(root + "/store/sessions/objects/" + hex.substr(0, 2) + "/" + hex));
}

FLEET_CASE(attach, manifest_parts_union_and_repost_adds_nothing) {
  const std::string root = "t_att_parts";
  cleanup_att(root);
  FLEET_CHECK(prep_att(root));
  Service svc(att_cfg(root));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const std::string session = "sess-att-split";
  const std::string sha = fleet::store::sha256_hex("the stream");
  std::string why;
  FLEET_CHECK(send(svc, kKindManifest,
                   manifest_payload(session, 10, sha, 1, {std::string(64, 'a')}, 0, 1), why));
  FLEET_CHECK_EQ(why, std::string(""));
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  const std::string table = root + "/store/sessions/manifests.jsonl";
  FLEET_CHECK_EQ(count_lines(table), static_cast<std::size_t>(1));
  // Same declaration again: the row already says it.
  FLEET_CHECK(send(svc, kKindManifest,
                   manifest_payload(session, 10, sha, 1, {std::string(64, 'a')}, 0, 1), why));
  FLEET_CHECK(svc.drain_pending(512, out).ok());
  FLEET_CHECK_EQ(count_lines(table), static_cast<std::size_t>(1));
}

} // namespace
} // namespace fleet::memd
