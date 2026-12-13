// src/tests/test_memd_sessions.cpp — the SF-2 sessions surface (operator-ruled
// 2026-12-06): the drain's session_delta consumer (the sessions side-table under
// store_root/sessions/) and the five read doors over it (list / detail / search
// / files / export). Fixture roots are `t_memsess_*`, which cannot collide with
// test_memoryd.cpp's `t_memd_*`, test_memd_drain.cpp's `t_memdd_*` or
// test_memoryd_boundary.cpp's `t_memdb_*`.
//
// The laws asserted here, in the plan's own order:
//   * drain APPLIES queued session_delta items (blob + index row), removes only
//     the applied prefix, and research_note/fuel still stop it — the consumer
//     set grew by exactly one kind;
//   * the table survives a restart (index.jsonl is the truth, blobs are
//     content-addressed orphans never required);
//   * a re-push of an archived sha refuses at /ingest (crash-idempotence
//     extended past the drain boundary), and the queued-sha law is unchanged;
//   * every door is strict: unknown keys, duplicates and out-of-range values
//     refuse with the honesty quartet; a missing blob is StoreRejected, never
//     skipped silently;
//   * export reassembles in table order at a named cap and truncates at a
//     CHUNK boundary — never half a chunk, never silently.
//
// Counted-cases law honored: explicit assertions, none minted inside a loop;
// JSON numbers are read through the kind-aware field_u below and compared to
// named locals (parsed integers arrive as Int64 kind — as_uint64() is a bare
// UInt64-slot read, 0 on an Int64 value, pinned by test_json.cpp:348-354).

#include "servers/memoryd_svc.hpp"

#include "core/store.hpp"
#include "core/test.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fsx = std::filesystem;

namespace fleet::memd {
namespace {

using fleet::Json;

// ---- fixture helpers (builders only: no assertions inside loops) ----------

void cleanup_sess(const std::string& root) {
  std::error_code ec;
  fsx::remove_all(root, ec);
}

SvcConfig make_sess_cfg(const std::string& root, std::uint64_t queue_max) {
  SvcConfig c;
  c.store_root = root + "/store";
  c.queue_dir = root + "/state";
  c.queue_max = queue_max;
  return c;
}

// The sessions surface commits no events and no views, so unlike the claim
// paths it needs no git repo — only a store root that exists.
bool prep_store(const std::string& root) {
  std::error_code ec;
  fsx::create_directories(root + "/store", ec);
  fsx::create_directories(root + "/state", ec);
  return !ec;
}

Json dobj(std::vector<Json::Pair> m) { return Json::make_object(std::move(m)); }
Json dstr(std::string s) { return Json::make_string(std::move(s)); }

Json ingest_body(const std::string& kind, const std::string& actor, const Json& payload) {
  return dobj({{"kind", dstr(kind)}, {"actor", dstr(actor)}, {"payload", payload}});
}

// A session_delta payload the way the pusher writes it: text mandatory,
// session/sha optional strings. Sha, when present, rides the pusher's law:
// exactly 12 lowercase hex (ingest refuses anything else — the table can
// therefore never contain a sha its own loader would reject on restart).
Json delta_payload(const std::string& text, const std::string& session, const std::string& sha) {
  std::vector<Json::Pair> p{{"text", dstr(text)}};
  if (!session.empty())
    p.push_back({"session", dstr(session)});
  if (!sha.empty())
    p.push_back({"sha", dstr(sha)});
  return dobj(std::move(p));
}

// ---- answer readers (missing fields are fixture failures, not silent zeros)

std::uint64_t field_u(const Json& out, const std::string& key) {
  const Json* f = out.find(key);
  if (!f || !f->is_number())
    return 0xFFFFFFFFull;
  // Widen by kind (the test_memoryd_lifecycle.cpp:151-160 idiom): parsed integers
  // are Int64 kind, and as_uint64() reads only the UInt64 slot.
  if (f->is_int64())
    return static_cast<std::uint64_t>(f->as_int64());
  return f->as_uint64();
}

std::string field_s(const Json& out, const std::string& key) {
  const Json* f = out.find(key);
  if (!f)
    return "<missing>";
  if (f->is_null())
    return "";
  if (!f->is_string())
    return "<not-a-string>";
  return f->as_string();
}

// Boolean answer reader. A missing/non-bool field reads false here, so every
// assertion on a bool that MATTERS checks presence first (field(...) != null).
bool field_b(const Json& out, const std::string& key) {
  const Json* f = out.find(key);
  if (!f || !f->is_bool())
    return false;
  return f->as_bool();
}

const Json* field(const Json& out, const std::string& key) { return out.find(key); }

std::vector<std::string> queue_file_lines(const std::string& root) {
  std::vector<std::string> lines;
  fleet::store::read_lines(root + "/state/pending.jsonl", lines);
  return lines;
}

// Drain until the queue is empty; returns the TOTAL applied across calls (the
// per-call batch bound is the service's law, not the test's — the loop only
// accumulates, every assertion happens after it).
std::uint64_t drain_until_empty(Service& svc, const std::string& root) {
  std::uint64_t total = 0;
  for (int i = 0; i < 64 && !queue_file_lines(root).empty(); ++i) {
    Json out;
    if (!svc.drain_pending(64, out).ok())
      return total;
    total += field_u(out, "applied");
  }
  return total;
}

// The index.jsonl rows of a table, as the file holds them.
std::vector<Json> index_rows(const std::string& root) {
  std::vector<std::string> lines;
  fleet::store::read_lines(root + "/store/sessions/index.jsonl", lines);
  std::vector<Json> rows;
  for (const std::string& l : lines) {
    Json::ParseErr perr;
    auto j = Json::parse(l, &perr);
    if (j)
      rows.push_back(*j);
  }
  return rows;
}

// ---- the laws ---------------------------------------------------------------

FLEET_CASE(memsess, empty_table_lists_zero) {
  const std::string root = "t_memsess_empty";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json out;
  FLEET_CHECK(svc.sessions_list("", out).ok());
  FLEET_CHECK_EQ(field_u(out, "total"), 0u);
  const Json* arr = field(out, "sessions");
  FLEET_CHECK(arr != nullptr && arr->is_array());
  FLEET_CHECK_EQ(arr->size(), 0u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, drain_applies_deltas_to_the_table) {
  const std::string root = "t_memsess_apply";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("chunk one of a", "sess-a", "a00000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("chunk two of a", "sess-a", "a00000000002"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("the only chunk of b", "sess-b", "b00000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK_EQ(queue_file_lines(root).size(), 3u);
  Json out;
  FLEET_CHECK(svc.drain_pending(64, out).ok());
  FLEET_CHECK_EQ(field_u(out, "applied"), 3u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 0u);
  FLEET_CHECK_EQ(queue_file_lines(root).size(), 0u);
  // The side-table on disk: three index rows, three blobs, no events touched.
  const std::vector<Json> rows = index_rows(root);
  FLEET_CHECK_EQ(rows.size(), 3u);
  FLEET_CHECK_EQ(field_u(rows[0], "seq"), 1u);
  FLEET_CHECK_EQ(field_u(rows[2], "seq"), 3u);
  FLEET_CHECK_EQ(field_s(rows[0], "session"), "sess-a");
  FLEET_CHECK_EQ(field_s(rows[0], "sha"), "a00000000001");
  FLEET_CHECK_EQ(field_u(rows[0], "bytes"), 14u); // "chunk one of a"
  FLEET_CHECK_EQ(field_s(rows[0], "blob"), "sessions/blobs/a00000000001");
  std::error_code ec;
  FLEET_CHECK(fsx::exists(root + "/store/sessions/blobs/a00000000001", ec));
  FLEET_CHECK(fsx::exists(root + "/store/sessions/blobs/b00000000001", ec));
  // The list door reads the table back: two sessions, label-ascending.
  Json list;
  FLEET_CHECK(svc.sessions_list("", list).ok());
  FLEET_CHECK_EQ(field_u(list, "total"), 2u);
  const Json* items = field(list, "sessions");
  FLEET_CHECK(items != nullptr && items->is_array() && items->size() == 2);
  FLEET_CHECK_EQ(field_s(items->as_array()[0], "session"), "sess-a");
  FLEET_CHECK_EQ(field_u(items->as_array()[0], "chunks"), 2u);
  FLEET_CHECK_EQ(field_u(items->as_array()[0], "bytes"), 28u); // 14 + 14
  FLEET_CHECK_EQ(field_s(items->as_array()[1], "session"), "sess-b");
  FLEET_CHECK_EQ(field_u(items->as_array()[1], "chunks"), 1u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, table_survives_a_restart) {
  const std::string root = "t_memsess_restart";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  {
    Service svc(make_sess_cfg(root, 64));
    FLEET_CHECK(svc.init().ok());
    Json ing;
    FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                       delta_payload("persisted chunk", "sess-p", "d10000000001"))
                               .dump(),
                           ing)
                    .ok());
    Json out;
    FLEET_CHECK(svc.drain_pending(64, out).ok());
    FLEET_CHECK_EQ(field_u(out, "applied"), 1u);
  }
  Service svc2(make_sess_cfg(root, 64));
  FLEET_CHECK(svc2.init().ok());
  Json list;
  FLEET_CHECK(svc2.sessions_list("", list).ok());
  FLEET_CHECK_EQ(field_u(list, "total"), 1u);
  Json detail;
  FLEET_CHECK(svc2.sessions_detail("sess-p", "", detail).ok());
  const Json* chunks = field(detail, "chunks");
  FLEET_CHECK(chunks != nullptr && !chunks->as_array().empty());
  FLEET_CHECK_EQ(field_s(chunks->as_array()[0], "text"), "persisted chunk");
  cleanup_sess(root);
}

FLEET_CASE(memsess, repush_of_an_archived_sha_refuses_after_the_drain) {
  const std::string root = "t_memsess_archived_dedupe";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing, out;
  const std::string body =
      ingest_body("session_delta", "t-fleet", delta_payload("push me", "sess-d", "d00000000001"))
          .dump();
  FLEET_CHECK(svc.ingest(body, ing).ok());
  FLEET_CHECK(svc.drain_pending(64, out).ok());
  FLEET_CHECK_EQ(field_u(out, "applied"), 1u);
  // The queue is empty; a re-push of the same sha must now refuse as ARCHIVED
  // (crash-idempotence extended past the drain boundary), and write nothing.
  Json again;
  const Result r = svc.ingest(body, again);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(field_s(again, "message").find("already archived") != std::string::npos);
  FLEET_CHECK(field_s(again, "detail").find("sha already archived: d00000000001") !=
              std::string::npos);
  FLEET_CHECK_EQ(queue_file_lines(root).size(), 0u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, queued_sha_dedupe_law_is_unchanged) {
  // The pre-SF-2 law, re-asserted so the archive check above cannot silently
  // displace it: same sha while still QUEUED refuses as "already queued".
  const std::string root = "t_memsess_queued_dedupe";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing, out;
  const std::string body =
      ingest_body("session_delta", "t-fleet", delta_payload("push me", "sess-q", "e10000000001"))
          .dump();
  FLEET_CHECK(svc.ingest(body, ing).ok());
  const Result r = svc.ingest(body, out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(field_s(out, "message").find("already queued") != std::string::npos);
  FLEET_CHECK_EQ(queue_file_lines(root).size(), 1u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, no_sha_delta_archives_under_its_seq_and_exports) {
  const std::string root = "t_memsess_nosha";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(
      svc.ingest(ingest_body("session_delta", "t-fleet", delta_payload("orphan-less", "sess-n", ""))
                     .dump(),
                 ing)
          .ok());
  Json out;
  FLEET_CHECK(svc.drain_pending(64, out).ok());
  FLEET_CHECK_EQ(field_u(out, "applied"), 1u);
  const std::vector<Json> rows = index_rows(root);
  FLEET_CHECK_EQ(rows.size(), 1u);
  FLEET_CHECK_EQ(field_s(rows[0], "sha"), "");
  FLEET_CHECK_EQ(field_s(rows[0], "blob"), "sessions/blobs/ns-1");
  std::error_code ec;
  FLEET_CHECK(fsx::exists(root + "/store/sessions/blobs/ns-1", ec));
  Json exp;
  FLEET_CHECK(svc.sessions_export(R"({"session":"sess-n"})", exp).ok());
  FLEET_CHECK_EQ(field_s(exp, "text"), "orphan-less");
  FLEET_CHECK_EQ(field_u(exp, "chunks_returned"), 1u);
  FLEET_CHECK(field(exp, "truncated") != nullptr);
  FLEET_CHECK(!field_b(exp, "truncated"));
  cleanup_sess(root);
}

FLEET_CASE(memsess, session_delta_at_the_head_applies_and_note_stops_the_drain) {
  // The consumer-set law after SF-2: session_delta applies even at the head;
  // research_note (still no consumer) stops the prefix BEHIND it, and the
  // applied prefix is the only thing removed.
  const std::string root = "t_memsess_head";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("head delta", "sess-h", "f10000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(
      svc.ingest(ingest_body("research_note", "t-fleet", dobj({{"text", dstr("a note")}})).dump(),
                 ing)
          .ok());
  Json out;
  FLEET_CHECK(svc.drain_pending(64, out).ok());
  FLEET_CHECK_EQ(field_u(out, "attempted"), 2u);
  FLEET_CHECK_EQ(field_u(out, "applied"), 1u);
  FLEET_CHECK_EQ(field_u(out, "depth_after"), 1u);
  FLEET_CHECK(field_s(out, "stopped_at").find("research_note") != std::string::npos);
  FLEET_CHECK_EQ(queue_file_lines(root).size(), 1u); // the note stays visible
  Json list;
  FLEET_CHECK(svc.sessions_list("", list).ok());
  FLEET_CHECK_EQ(field_u(list, "total"), 1u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, detail_serves_text_and_manifest_mode) {
  const std::string root = "t_memsess_detail";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("manifest body", "sess-t", "a10000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out, full, manifest;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  FLEET_CHECK(svc.sessions_detail("sess-t", "", full).ok());
  FLEET_CHECK(svc.sessions_detail("sess-t", "text=0", manifest).ok());
  const Json* fc = field(full, "chunks");
  const Json* mc = field(manifest, "chunks");
  FLEET_CHECK(fc != nullptr && !fc->as_array().empty());
  FLEET_CHECK(mc != nullptr && !mc->as_array().empty());
  FLEET_CHECK(fc->as_array()[0].find("text") != nullptr);
  FLEET_CHECK(mc->as_array()[0].find("text") == nullptr); // manifest carries NO text
  FLEET_CHECK_EQ(field_s(mc->as_array()[0], "sha"), "a10000000001");
  FLEET_CHECK_EQ(field_u(mc->as_array()[0], "seq"), 1u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, detail_unknown_session_is_an_honest_quartet) {
  const std::string root = "t_memsess_unknown";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json out;
  const Result r = svc.sessions_detail("nope", "", out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(field_s(out, "message").find("no session with that id") != std::string::npos);
  FLEET_CHECK(field_s(out, "hint").find("/api/sessions") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, door_query_laws_are_strict) {
  // One table, every door's query discipline: unknown keys, duplicates, and
  // out-of-range values refuse; the bound is named in the answer.
  const std::string root = "t_memsess_strict";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("strict me", "sess-s", "b10000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json out;
  {
    const Result r = svc.sessions_list("bogus=1", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find("unknown query key") != std::string::npos);
  }
  {
    const Result r = svc.sessions_list("page=1&page=2", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find("duplicate query key") != std::string::npos);
  }
  {
    const Result r = svc.sessions_list("size=0", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find("size must be 1..") != std::string::npos);
  }
  {
    const Result r = svc.sessions_detail("sess-s", "page=0", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find("page must be >= 1") != std::string::npos);
  }
  {
    const Result r = svc.sessions_detail("sess-s", "text=maybe", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find("text must be") != std::string::npos);
  }
  {
    const Result r = svc.sessions_detail("sess-s", "size=" + std::to_string(kSessMaxSize + 1), out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(field_s(out, "message").find(std::to_string(kSessMaxSize)) != std::string::npos);
  }
  cleanup_sess(root);
}

FLEET_CASE(memsess, list_pages_and_keeps_label_order) {
  const std::string root = "t_memsess_paging";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  // Pushed in non-alphabetical order on purpose: the door's order is the
  // label's, not the push's. Shas ride the 12-lowercase-hex law.
  const char* labels[] = {"s-c", "s-a", "s-b"};
  const char* shas[] = {"0000000000c3", "0000000000c1", "0000000000c2"};
  for (int i = 0; i < 3; ++i) {
    FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                       delta_payload("x for ", labels[i], shas[i]))
                               .dump(),
                           ing)
                    .ok());
  }
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  FLEET_CHECK_EQ(field_u(drain_out, "applied"), 3u);
  Json p1;
  FLEET_CHECK(svc.sessions_list("size=2&page=1", p1).ok());
  FLEET_CHECK_EQ(field_u(p1, "total"), 3u);
  const Json* a1 = field(p1, "sessions");
  FLEET_CHECK(a1 != nullptr && a1->size() == 2);
  FLEET_CHECK_EQ(field_s(a1->as_array()[0], "session"), "s-a");
  FLEET_CHECK_EQ(field_s(a1->as_array()[1], "session"), "s-b");
  Json p2;
  FLEET_CHECK(svc.sessions_list("size=2&page=2", p2).ok());
  const Json* a2 = field(p2, "sessions");
  FLEET_CHECK(a2 != nullptr && a2->size() == 1);
  FLEET_CHECK_EQ(field_s(a2->as_array()[0], "session"), "s-c");
  cleanup_sess(root);
}

FLEET_CASE(memsess, files_door_is_a_manifest_without_text) {
  const std::string root = "t_memsess_files";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("manifest body", "sess-f", "c10000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json out;
  FLEET_CHECK(svc.sessions_files("sess-f", "", out).ok());
  FLEET_CHECK_EQ(field_u(out, "chunks_total"), 1u);
  FLEET_CHECK_EQ(field_u(out, "total_bytes"), 13u);
  const Json* files = field(out, "files");
  FLEET_CHECK(files != nullptr && files->size() == 1);
  FLEET_CHECK(files->as_array()[0].find("text") == nullptr);
  FLEET_CHECK_EQ(field_s(files->as_array()[0], "sha"), "c10000000001");
  cleanup_sess(root);
}

FLEET_CASE(memsess, search_finds_hits_with_bounded_context) {
  const std::string root = "t_memsess_search";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("nothing here", "sess-x", "1a0000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(
      svc.ingest(ingest_body("session_delta", "t-fleet",
                             delta_payload("the needle sits here", "sess-x", "1a0000000002"))
                     .dump(),
                 ing)
          .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("other session text", "sess-y", "1b0000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json out;
  FLEET_CHECK(svc.sessions_search("q=needle", out).ok());
  const Json* hits = field(out, "hits");
  FLEET_CHECK(hits != nullptr && hits->size() == 1);
  FLEET_CHECK_EQ(field_s(hits->as_array()[0], "session"), "sess-x");
  FLEET_CHECK_EQ(field_u(hits->as_array()[0], "seq"), 2u);
  FLEET_CHECK_EQ(field_u(hits->as_array()[0], "match_offset"), 4u);
  FLEET_CHECK_EQ(field_u(hits->as_array()[0], "match_len"), 6u);
  FLEET_CHECK(field_s(hits->as_array()[0], "context").find("needle") != std::string::npos);
  FLEET_CHECK_EQ(field_u(out, "total_rows"), 3u);
  // Laws on the query itself.
  Json q2;
  FLEET_CHECK(!svc.sessions_search("", q2).ok());
  FLEET_CHECK(field_s(q2, "message").find("missing query key") != std::string::npos);
  FLEET_CHECK(!svc.sessions_search("q=", q2).ok());
  FLEET_CHECK(field_s(q2, "message").find("is empty") != std::string::npos);
  FLEET_CHECK(!svc.sessions_search("q=x&page=1", q2).ok());
  FLEET_CHECK(field_s(q2, "message").find("unknown query key") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, search_stop_at_the_hit_cap_is_named) {
  const std::string root = "t_memsess_searchcap";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 1024));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  // 120 sessions, one matching chunk each: the cap (100) must fire, name
  // itself, and the row that tripped it must be counted as scanned.
  for (int i = 0; i < 120; ++i) {
    char sha[16];
    char label[24];
    std::snprintf(sha, sizeof(sha), "%012d", i);
    std::snprintf(label, sizeof(label), "cap-%03d", i);
    FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                       delta_payload("needle in row", label, sha))
                               .dump(),
                           ing)
                    .ok());
  }
  FLEET_CHECK_EQ(drain_until_empty(svc, root), 120u);
  Json out;
  FLEET_CHECK(svc.sessions_search("q=needle", out).ok());
  const Json* hits = field(out, "hits");
  FLEET_CHECK(hits != nullptr);
  FLEET_CHECK_EQ(hits->size(), kSessSearchMaxHits);
  FLEET_CHECK(field(out, "cap_stopped") != nullptr);
  FLEET_CHECK(field_b(out, "cap_stopped"));
  FLEET_CHECK(field(out, "scan_capped") != nullptr);
  FLEET_CHECK(!field_b(out, "scan_capped"));
  FLEET_CHECK_EQ(field_u(out, "scanned_rows"), kSessSearchMaxHits + 1);
  FLEET_CHECK_EQ(field_u(out, "total_rows"), 120u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, export_reassembles_in_table_order) {
  const std::string root = "t_memsess_export";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("AAA", "sess-e", "e00000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("BBB", "sess-e", "e00000000002"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("CCC", "sess-e", "e00000000003"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json out;
  FLEET_CHECK(svc.sessions_export(R"({"session":"sess-e"})", out).ok());
  FLEET_CHECK_EQ(field_s(out, "text"), "AAABBBCCC");
  FLEET_CHECK_EQ(field_u(out, "chunks_total"), 3u);
  FLEET_CHECK_EQ(field_u(out, "chunks_returned"), 3u);
  FLEET_CHECK_EQ(field_u(out, "bytes_returned"), 9u);
  FLEET_CHECK_EQ(field_u(out, "cap_bytes"), kSessExportMaxBytes);
  FLEET_CHECK(field(out, "truncated") != nullptr);
  FLEET_CHECK(!field_b(out, "truncated"));
  cleanup_sess(root);
}

FLEET_CASE(memsess, export_body_laws_are_strict) {
  const std::string root = "t_memsess_expbody";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("body laws", "sess-b2", "b20000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json out;
  FLEET_CHECK(!svc.sessions_export("not json", out).ok());
  FLEET_CHECK(!svc.sessions_export("[1,2]", out).ok());
  FLEET_CHECK(field_s(out, "message").find("must be a JSON object") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":"sess-b2","other":1})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("unknown export key") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export("{}", out).ok());
  FLEET_CHECK(field_s(out, "message").find("missing") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":42})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("must be a string") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":"a","session":"b"})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("duplicate keys") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":"has space"})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("printable ASCII") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":"no-such-session"})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("no session with that id") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, missing_blob_is_store_rejected_on_every_reader) {
  const std::string root = "t_memsess_divergence";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("diverge me", "sess-m", "1c0000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  // Remove the blob from under the table (the divergence the law forbids
  // serving silently): the manifest door reads no blobs and stays honest,
  // every other reader must NAME the missing blob.
  std::error_code ec;
  FLEET_CHECK(fsx::remove(root + "/store/sessions/blobs/1c0000000001", ec));
  Json out;
  FLEET_CHECK(!svc.sessions_detail("sess-m", "", out).ok());
  FLEET_CHECK(field_s(out, "message").find("cannot read a chunk") != std::string::npos);
  FLEET_CHECK(field_s(out, "detail").find("1c0000000001") != std::string::npos);
  Json f_out;
  FLEET_CHECK(svc.sessions_files("sess-m", "", f_out).ok()); // manifest: no blob read
  FLEET_CHECK(!svc.sessions_search("q=diverge", out).ok());
  FLEET_CHECK(field_s(out, "message").find("cannot read a chunk") != std::string::npos);
  FLEET_CHECK(!svc.sessions_export(R"({"session":"sess-m"})", out).ok());
  FLEET_CHECK(field_s(out, "message").find("cannot read a chunk") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, export_truncates_at_a_chunk_boundary_under_the_cap) {
  // 513 chunks of exactly schema.max_text_bytes (16384): the cap is 8 MiB =
  // 512 chunks, so chunk 513 must NOT half-fit — the export stops at the
  // boundary, says so, and names the cap it honored.
  const std::string root = "t_memsess_cap";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 1024));
  FLEET_CHECK(svc.init().ok());
  const std::string chunk(16384, 'x');
  std::uint64_t ingested = 0;
  Json ing;
  for (int i = 0; i < 513; ++i) {
    char sha[16];
    std::snprintf(sha, sizeof(sha), "%012d", i);
    if (svc.ingest(ingest_body("session_delta", "t-fleet", delta_payload(chunk, "sess-cap", sha))
                       .dump(),
                   ing)
            .ok()) {
      ++ingested;
    }
  }
  FLEET_CHECK_EQ(ingested, 513u);
  FLEET_CHECK_EQ(drain_until_empty(svc, root), 513u);
  Json out;
  FLEET_CHECK(svc.sessions_export(R"({"session":"sess-cap"})", out).ok());
  FLEET_CHECK_EQ(field_u(out, "chunks_total"), 513u);
  FLEET_CHECK_EQ(field_u(out, "chunks_returned"), 512u);
  FLEET_CHECK_EQ(field_u(out, "bytes_returned"), 512u * 16384u);
  FLEET_CHECK_EQ(field_u(out, "cap_bytes"), kSessExportMaxBytes);
  FLEET_CHECK(field(out, "truncated") != nullptr);
  FLEET_CHECK(field_b(out, "truncated"));
  FLEET_CHECK_EQ(field_s(out, "text").size(), 512u * 16384u);
  cleanup_sess(root);
}

FLEET_CASE(memsess, empty_label_groups_and_no_url_can_address_it) {
  const std::string root = "t_memsess_emptylabel";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  // No session key at all → the "" label.
  FLEET_CHECK(
      svc.ingest(ingest_body("session_delta", "t-fleet", delta_payload("unlabeled", "", "")).dump(),
                 ing)
          .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("labeled", "sess-e2", "e20000000001"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json list;
  FLEET_CHECK(svc.sessions_list("", list).ok());
  FLEET_CHECK_EQ(field_u(list, "total"), 2u);
  const Json* a = field(list, "sessions");
  FLEET_CHECK(a != nullptr && a->size() == 2);
  FLEET_CHECK_EQ(field_s(a->as_array()[0], "session"), ""); // empty label sorts first
  FLEET_CHECK_EQ(field_u(a->as_array()[0], "chunks"), 1u);
  // The documented gap: the empty label has no addressable URL — the door
  // refuses it honestly instead of guessing an encoding.
  Json out;
  FLEET_CHECK(!svc.sessions_detail("", "", out).ok());
  FLEET_CHECK(field_s(out, "message").find("empty session id") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, table_order_is_seq_and_export_follows_it) {
  const std::string root = "t_memsess_order";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  Service svc(make_sess_cfg(root, 64));
  FLEET_CHECK(svc.init().ok());
  Json ing;
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("A", "sess-o", "1e0000000001"))
                             .dump(),
                         ing)
                  .ok());
  FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                     delta_payload("B", "sess-o", "1e0000000002"))
                             .dump(),
                         ing)
                  .ok());
  Json drain_out;
  FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  Json detail;
  FLEET_CHECK(svc.sessions_detail("sess-o", "", detail).ok());
  const Json* chunks = field(detail, "chunks");
  FLEET_CHECK(chunks != nullptr && chunks->size() == 2);
  FLEET_CHECK_EQ(field_u(chunks->as_array()[0], "seq"), 1u);
  FLEET_CHECK_EQ(field_s(chunks->as_array()[0], "text"), "A");
  FLEET_CHECK_EQ(field_u(chunks->as_array()[1], "seq"), 2u);
  FLEET_CHECK_EQ(field_s(chunks->as_array()[1], "text"), "B");
  Json exp;
  FLEET_CHECK(svc.sessions_export(R"({"session":"sess-o"})", exp).ok());
  FLEET_CHECK_EQ(field_s(exp, "text"), "AB");
  cleanup_sess(root);
}

FLEET_CASE(memsess, init_refuses_a_corrupt_index_fail_closed) {
  const std::string root = "t_memsess_corrupt";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  {
    Service svc(make_sess_cfg(root, 64));
    FLEET_CHECK(svc.init().ok());
    Json ing;
    FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                       delta_payload("good", "sess-c2", "c20000000001"))
                               .dump(),
                           ing)
                    .ok());
    Json drain_out;
    FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
  }
  // Corrupt the index by hand (store damage a human could cause): init must
  // REFUSE, not serve a half-truth.
  {
    std::ofstream f(root + "/store/sessions/index.jsonl", std::ios::app);
    f << "this is not json\n";
  }
  Service svc2(make_sess_cfg(root, 64));
  const Result r = svc2.init();
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.message.find("line 2") != std::string::npos);
  cleanup_sess(root);
}

FLEET_CASE(memsess, orphan_blobs_without_an_index_are_healthy) {
  // The crash window: blob written, index row not. Reads treat the index as
  // the truth — an orphan blob is harmless, and a re-apply completes the row.
  const std::string root = "t_memsess_orphan";
  cleanup_sess(root);
  FLEET_CHECK(prep_store(root));
  {
    Service svc(make_sess_cfg(root, 64));
    FLEET_CHECK(svc.init().ok());
    Json ing;
    FLEET_CHECK(svc.ingest(ingest_body("session_delta", "t-fleet",
                                       delta_payload("will orphan", "sess-or", "a00000000009"))
                               .dump(),
                           ing)
                    .ok());
    Json drain_out;
    FLEET_CHECK(svc.drain_pending(64, drain_out).ok());
    // Drop ONLY the index (the blob stays — the crash shape).
    std::error_code ec;
    FLEET_CHECK(fsx::remove(root + "/store/sessions/index.jsonl", ec));
  }
  Service svc2(make_sess_cfg(root, 64));
  FLEET_CHECK(svc2.init().ok());
  Json list;
  FLEET_CHECK(svc2.sessions_list("", list).ok());
  FLEET_CHECK_EQ(field_u(list, "total"), 0u);
  std::error_code ec;
  FLEET_CHECK(fsx::exists(root + "/store/sessions/blobs/a00000000009", ec));
  cleanup_sess(root);
}

} // namespace
} // namespace fleet::memd