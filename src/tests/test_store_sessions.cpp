// src/tests/test_store_sessions.cpp — the READ side of a memoryd session store
// (tools/store_sessions.hpp) and the text road it feeds in sessioncat.hpp.
//
// The store is built here by hand — tables and files exactly as memoryd writes them
// — because the point of this suite is what a READER owes the operator when the two
// disagree. Fixture roots are `t_storesess_*`: they cannot collide with t_att_*
// (attachment receiving), t_memsess_* (SF-2), t_memd_* (drain/boundary) or the
// session_push roots.
//
// The laws asserted:
//   * held-ness is MEASURED: a row that says "complete" for an object whose bytes are
//     not on disk answers absent, with the contradiction named in the notes — the same
//     law the daemon's loader runs, enforced independently here;
//   * the newest row for an object id is its account (the tables are append-only, so
//     a later correction must win);
//   * declared against held, never one without the other: a session with no manifest
//     is completeness UNKNOWN, which is a different claim from complete;
//   * a transcript rebuilt from chunks is byte-identical to the text that was pushed,
//     a chunk whose bytes contradict its recorded sha REFUSES the assembly by name,
//     and a chunk that is simply gone is answered with the gap named instead of
//     serving something that looks whole;
//   * rows that disagree with the table's own shape (a blob path outside
//     sessions/blobs/, a line that is not an object) are named and skipped — one
//     hand-edited line must not blind the page, and must not point a reader outside
//     the store;
//   * the text road and the file road of parse_session_detail AGREE BYTE FOR BYTE on
//     the same bytes: a consolidated session cannot have a different shape from the
//     file it was pushed from, and that is a fact about the code, not about the data.
#include "tools/store_sessions.hpp"

#include "core/test.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fleet::storesess {
namespace {

namespace fsx = std::filesystem;
using fleet::sessioncat::sha256_hex;

inline std::string sha12(const std::string& s) { return sha256_hex(s).substr(0, 12); }

void w_all(const std::string& path, const std::string& bytes) {
  std::error_code ec;
  fsx::create_directories(fsx::path(path).parent_path(), ec);
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  f.flush();
  FLEET_CHECK(static_cast<bool>(f));
}

std::string r_all(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// A chunk row as memoryd appends it.
inline std::string idx_row(const std::string& session, std::uint64_t seq, const std::string& text,
                           const std::string& blob_name) {
  return "{\"seq\":" + std::to_string(seq) + ",\"session\":\"" + session +
         "\",\"sha\":\"" + sha12(text) + "\",\"bytes\":" + std::to_string(text.size()) +
         ",\"blob\":\"sessions/blobs/" + blob_name + "\"}\n";
}

inline std::string man_row(const std::string& session, std::uint64_t chunks, std::uint64_t bytes,
                           const std::string& att_hex = "") {
  return "{\"session\":\"" + session + "\",\"stream_bytes\":" + std::to_string(bytes) +
         ",\"stream_sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"," +
         "\"text_chunks\":" + std::to_string(chunks) + ",\"part\":1,\"parts\":1,\"attachments\":[" +
         (att_hex.empty() ? std::string() : "\"sha256:" + att_hex + "\"") + "],\"ts\":\"t\"}\n";
}

inline std::string obj_row(const std::string& hex, std::uint64_t bytes, std::uint64_t total,
                           std::uint64_t seen, bool complete, bool hash_agrees,
                           const std::string& why = "") {
  return "{\"id\":\"sha256:" + hex + "\",\"bytes\":" + std::to_string(bytes) +
         ",\"chunks_total\":" + std::to_string(total) + ",\"chunks_seen\":" + std::to_string(seen) +
         ",\"complete\":" + (complete ? "true" : "false") +
         ",\"hash_agrees\":" + (hash_agrees ? "true" : "false") + ",\"ts\":\"t\",\"why\":\"" +
         why + "\"}\n";
}

constexpr const char* kTextA = "the first chunk of a consolidated session\n";
constexpr const char* kTextB = "and its second chunk, which completes it\n";

// Object ids are sha256 hex — 64 characters — because that is the wire law the reader
// enforces (wire::object_hex); a short id is a rejected row, not a shortcut. The
// first two characters double as the fan-out directory, so the fixture also proves the
// reader looks in the right place.
inline std::string hex_id(char c) { return std::string(64, c); }

// <root>/store/sessions/{index,manifests,objects}.jsonl + blobs + one real object.
// Session "s-one": 2 chunks, 1 declared attachment whose bytes ARE present.
// Session "s-two": 1 chunk, no manifest, one declared attachment that never arrived.
void build_store(const std::string& root, const std::string& hex_held,
                 const std::string& hex_gone) {
  const std::string s = root + "/store/sessions";
  w_all(s + "/index.jsonl",
        idx_row("s-one", 1, kTextA, sha12(kTextA)) + idx_row("s-one", 2, kTextB, sha12(kTextB)) +
            idx_row("s-two", 1, kTextA, sha12(kTextA)));
  w_all(s + "/blobs/" + sha12(kTextA), kTextA);
  w_all(s + "/blobs/" + sha12(kTextB), kTextB);
  w_all(s + "/manifests.jsonl",
        man_row("s-one", 2, std::string(kTextA).size() + std::string(kTextB).size(), hex_held) +
            man_row("s-two", 3, 999999, hex_gone));
  // One complete object on disk; one that the table calls complete but whose bytes
  // are not there; one partial, correctly partial.
  w_all(s + "/objects/" + hex_held.substr(0, 2) + "/" + hex_held, "the attachment bytes");
  w_all(s + "/objects.jsonl",
        obj_row(hex_held, 20, 1, 1, true, true) + obj_row(hex_gone, 4242, 1, 1, true, true) +
            obj_row(hex_id('c'), 7, 3, 1, false, false, "2 of 3 chunks have arrived"));
}

struct Fix {
  std::string root;
  explicit Fix(std::string r) : root(std::move(r)) {
    std::error_code ec;
    fsx::remove_all(root, ec);
    build_store(root, hex_id('b'), hex_id('d'));
  }
  ~Fix() {
    std::error_code ec;
    fsx::remove_all(root, ec);
  }
  std::string store() const { return root + "/store"; }
};

bool load_ok(const std::string& store, Store& st, std::string& why) { return load(store, st, why); }

} // namespace

FLEET_CASE(storesess, account_is_read_and_measured) {
  Fix fix("t_storesess_measure");
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  FLEET_CHECK_EQ(st.sessions.size(), static_cast<std::size_t>(2));
  const Session* one = st.find("s-one");
  FLEET_CHECK(one != nullptr);
  FLEET_CHECK_EQ(one->chunks.size(), static_cast<std::size_t>(2));
  FLEET_CHECK_EQ(one->bytes_held, static_cast<std::uint64_t>(std::string(kTextA).size() +
                                                              std::string(kTextB).size()));
  FLEET_CHECK(one->manifest_present);
  FLEET_CHECK_EQ(one->chunks_declared, static_cast<std::uint64_t>(2));
  FLEET_CHECK_EQ(one->attachments.size(), static_cast<std::size_t>(1));
  // The held object: row says complete, the bytes are there.
  const auto held = st.objects.find("sha256:" + hex_id('b'));
  FLEET_CHECK(held != st.objects.end());
  FLEET_CHECK(held->second.held);
  FLEET_CHECK_EQ(held->second.bytes_on_disk, static_cast<std::uint64_t>(20));
  // The contradiction: the row claims complete, the disk has nothing. Held-ness here
  // comes from the disk, and the disagreement is a note, not a silence.
  const auto gone = st.objects.find("sha256:" + hex_id('d'));
  FLEET_CHECK(gone != st.objects.end());
  FLEET_CHECK(!gone->second.held);
  FLEET_CHECK(gone->second.row_present);
  FLEET_CHECK(gone->second.declared);
  bool contradiction_named = false;
  for (const std::string& n : st.notes)
    if (n.find("sha256:" + hex_id('d')) != std::string::npos &&
        n.find("not at") != std::string::npos)
      contradiction_named = true;
  FLEET_CHECK(contradiction_named);
  // s-two has a manifest but its chunks never finished arriving.
  const Session* two = st.find("s-two");
  FLEET_CHECK(two != nullptr);
  FLEET_CHECK_EQ(two->chunks.size(), static_cast<std::size_t>(1));
  FLEET_CHECK_EQ(two->chunks_declared, static_cast<std::uint64_t>(3));
}

FLEET_CASE(storesess, transcript_rebuilds_byte_for_byte) {
  Fix fix("t_storesess_rebuild");
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  Assembly as;
  FLEET_CHECK(assemble(st, *st.find("s-one"), 0, as, why));
  FLEET_CHECK_EQ(as.text, std::string(kTextA) + kTextB);
  FLEET_CHECK_EQ(as.chunks_read, static_cast<std::uint64_t>(2));
  FLEET_CHECK(as.missing.empty());
  FLEET_CHECK(as.mismatched.empty());
  FLEET_CHECK(as.unhashed.empty());  // both rows carry a checkable sha12
  FLEET_CHECK(!as.truncated);
  FLEET_CHECK_EQ(why, std::string(""));
  // A byte cap answers short and SAYS so: a partial transcript is never presented as
  // the whole session.
  Assembly cut;
  FLEET_CHECK(assemble(st, *st.find("s-one"), 10, cut, why));
  FLEET_CHECK_EQ(cut.text.size(), static_cast<std::size_t>(10));
  FLEET_CHECK(cut.truncated);
}

FLEET_CASE(storesess, contradicted_chunk_refuses_assembly) {
  Fix fix("t_storesess_contradict");
  // The blob on disk no longer matches what its row recorded.
  w_all(fix.store() + "/sessions/blobs/" + sha12(kTextB), "rewritten behind the table\n");
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  Assembly as;
  FLEET_CHECK(!assemble(st, *st.find("s-one"), 0, as, why));
  FLEET_CHECK_EQ(as.mismatched.size(), static_cast<std::size_t>(1));
  FLEET_CHECK(why.find("do not hash") != std::string::npos);
  FLEET_CHECK(why.find(sha12(kTextB)) != std::string::npos);
}

FLEET_CASE(storesess, missing_chunk_is_named_not_hidden) {
  Fix fix("t_storesess_missing");
  std::error_code ec;
  fsx::remove(fix.store() + "/sessions/blobs/" + sha12(kTextB), ec);
  // A row whose bytes are simply not there — the shape a store has after someone
  // clears a blob directory by hand while the tables still describe the session.
  w_all(fix.store() + "/sessions/index.jsonl",
        r_all(fix.store() + "/sessions/index.jsonl") +
            idx_row("s-three", 1, "bytes that were deleted\n", "aaaaaaaaaaaa"));
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  Assembly as;
  // What remains is served, with the hole named — the transcript is not silently short.
  FLEET_CHECK(assemble(st, *st.find("s-one"), 0, as, why));
  FLEET_CHECK_EQ(as.text, std::string(kTextA));
  FLEET_CHECK_EQ(as.missing.size(), static_cast<std::size_t>(1));
  FLEET_CHECK(why.find("referenced but absent") != std::string::npos);
  // With nothing on disk at all there is no transcript to serve: that refuses, and
  // names the first path it looked for.
  Assembly none;
  FLEET_CHECK(!assemble(st, *st.find("s-three"), 0, none, why));
  FLEET_CHECK_EQ(none.missing.size(), static_cast<std::size_t>(1));
  FLEET_CHECK(none.missing.front().find("aaaaaaaaaaaa") != std::string::npos);
  FLEET_CHECK(why.find("no chunk of session") != std::string::npos);
}

FLEET_CASE(storesess, bad_rows_are_named_and_skipped) {
  Fix fix("t_storesess_badrows");
  const std::string s = fix.store() + "/sessions";
  std::string t = r_all(s + "/index.jsonl");
  t += "this line is not json at all\n";
  t += "{\"seq\":9,\"session\":\"s-one\",\"sha\":\"\",\"bytes\":4,"
       "\"blob\":\"../../outside\"}\n";
  w_all(s + "/index.jsonl", t);
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));  // one bad line does not blind the reader
  FLEET_CHECK_EQ(st.rows_bad, static_cast<std::uint64_t>(2));
  FLEET_CHECK_EQ(st.find("s-one")->chunks.size(), static_cast<std::size_t>(2));  // not 3
  bool escaped_named = false, unparsed_named = false;
  for (const std::string& n : st.notes) {
    if (n.find("outside sessions/blobs/") != std::string::npos)
      escaped_named = true;
    if (n.find("not a JSON object") != std::string::npos)
      unparsed_named = true;
  }
  FLEET_CHECK(escaped_named);
  FLEET_CHECK(unparsed_named);
}

FLEET_CASE(storesess, newest_object_row_is_the_account) {
  Fix fix("t_storesess_newest");
  const std::string s = fix.store() + "/sessions";
  // A later correction to the same id must win over the row it corrects.
  w_all(s + "/objects.jsonl", r_all(s + "/objects.jsonl") +
                                  obj_row(hex_id('b'), 19, 1, 1, false, false,
                                          "found short later"));
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  const auto bb = st.objects.find("sha256:" + hex_id('b'));
  FLEET_CHECK(bb != st.objects.end());
  FLEET_CHECK(!bb->second.complete);
  FLEET_CHECK_EQ(bb->second.why, std::string("found short later"));
  FLEET_CHECK(bb->second.held);  // held is still measured, whatever either row claimed
  // …and the row's own byte count is checked against the disk, not believed.
  bool size_named = false;
  for (const std::string& n : st.notes)
    if (n.find("on disk with 20 bytes") != std::string::npos &&
        n.find("claims 19") != std::string::npos)
      size_named = true;
  FLEET_CHECK(size_named);
}

FLEET_CASE(storesess, no_manifest_is_unknown_not_complete) {
  Fix fix("t_storesess_unknown");
  std::error_code ec;
  fsx::remove(fix.store() + "/sessions/manifests.jsonl", ec);
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));  // an absent table is empty, not fatal
  FLEET_CHECK_EQ(st.sessions.size(), static_cast<std::size_t>(2));
  FLEET_CHECK(!st.find("s-one")->manifest_present);
  FLEET_CHECK_EQ(st.find("s-one")->chunks_declared, static_cast<std::uint64_t>(0));
  bool unknown_said = false;
  for (const std::string& n : st.notes)
    if (n.find("UNKNOWN") != std::string::npos)
      unknown_said = true;
  FLEET_CHECK(unknown_said);
  // And a directory that is not a store at all is refused, not read as empty.
  Store none;
  FLEET_CHECK(!load(fix.root + "/nope", none, why));
  FLEET_CHECK(why.find("not a memoryd store root") != std::string::npos);
}

FLEET_CASE(storesess, text_road_matches_file_road) {
  // The seam the consolidated detail door rests on: parsing bytes that are already in
  // memory answers identically to parsing the file holding those bytes.
  Fix fix("t_storesess_seam");
  const std::string text =
      "{\"type\":\"user\",\"timestamp\":\"2026-12-13T12:00:00Z\",\"message\":{\"role\":\"user\","
      "\"content\":\"recover the instruction from last week\"}}\n"
      "{\"type\":\"assistant\",\"timestamp\":\"2026-12-13T12:00:05Z\",\"message\":{\"role\":"
      "\"assistant\",\"content\":\"here is what was said\"}}\n"
      "not json on this line\n";
  const std::string file = fix.root + "/plain/session-seam.v4.jsonl";
  w_all(file, text);
  sessioncat::SessionDetail from_file;
  std::string why;
  FLEET_CHECK(sessioncat::parse_session_detail(fsx::path(file), from_file, why));
  sessioncat::SessionDetail from_text;
  FLEET_CHECK(sessioncat::parse_session_detail_text(fsx::path(file), text, from_text, why));
  const sessioncat::DetailOptions o;
  FLEET_CHECK_EQ(sessioncat::detail_to_json(from_file, o),
                 sessioncat::detail_to_json(from_text, o));
  // The label the caller supplies is what the document reports: a store session is
  // addressed by its label, not by a path that does not exist.
  FLEET_CHECK(sessioncat::detail_to_json(from_text, o).find("session-seam.v4") !=
              std::string::npos);
}

FLEET_CASE(storesess, stream_proof_hashes_what_is_held) {
  Fix fix("t_storesess_proof");
  const std::string whole = std::string(kTextA) + kTextB;
  // s-one's manifest now declares the hash its assembled bytes really carry.
  w_all(fix.store() + "/sessions/manifests.jsonl",
        "{\"session\":\"s-one\",\"stream_bytes\":" + std::to_string(whole.size()) +
            ",\"stream_sha256\":\"" + sha256_hex(whole) +
            "\",\"text_chunks\":2,\"part\":1,\"parts\":1,\"attachments\":[],\"ts\":\"t\"}\n" +
            man_row("s-two", 3, 999999));
  Store st;
  std::string why;
  FLEET_CHECK(load_ok(fix.store(), st, why));
  StreamProof p;
  Assembly as;
  FLEET_CHECK(verify_stream(st, *st.find("s-one"), p, as, why));
  FLEET_CHECK(p.has_declaration);
  FLEET_CHECK(p.agrees);
  FLEET_CHECK_EQ(p.assembled_sha, sha256_hex(whole));
  FLEET_CHECK_EQ(p.bytes_off_declared, static_cast<std::int64_t>(0));
  // s-two holds one chunk and declared three: NO agreement, and the gap is a SIGNED
  // number, because holding more than declared is as much a discrepancy as holding
  // less and an unsigned word would report it as a very large shortfall.
  StreamProof q;
  Assembly as2;
  FLEET_CHECK(verify_stream(st, *st.find("s-two"), q, as2, why));
  FLEET_CHECK(!q.agrees);
  FLEET_CHECK(q.bytes_off_declared > 0);
  // No declaration is UNKNOWN, reported as such rather than folded into a verdict.
  StreamProof r;
  Assembly as3;
  w_all(fix.store() + "/sessions/manifests.jsonl", "");
  Store bare;
  FLEET_CHECK(load_ok(fix.store(), bare, why));
  FLEET_CHECK(verify_stream(bare, *bare.find("s-one"), r, as3, why));
  FLEET_CHECK(!r.has_declaration);
  FLEET_CHECK(!r.agrees);
}

} // namespace fleet::storesess
