#pragma once
// session_push_svc.hpp — X1 session-push successor: logic TU (NO main(); the
// main() law is in the Makefile block "after memoryd lines", memoryd_svc
// precedent). Laws: the V0 contract (state schema, atomic write, offline law,
// dedup-success-skip, 401-loud class)
// + the memoryd named caps (store.hpp:76 max_text_bytes = 16384 — chunk law).
// G16 NOTE (2026-12-02): pushed text stays OPAQUE here — scrubbing happens
// consumer-side at prompt-entry, never in this pusher.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fleet {
namespace push {

// Reply classification — the one decision table both main() and tests share.
enum class Reply { Accepted, DedupSkip, AuthFault, EndpointAbsent, QueueFull, Rejected };

// Named caps/limits (single home for both main() and tests):
inline constexpr std::size_t kMaxTextBytes = 16384; // chunk law: a COMPILED-IN DEFAULT
// It is NOT the store's max_text_bytes value. store.hpp:75-76 says the size caps are
// DATA ("A store's real caps live in meta/schema.json"), and the field carrying the
// default is store.hpp:84 (max_text_bytes = 16384), not store.hpp:76. memoryd refuses
// against the RUNTIME value (memoryd_svc.cpp:2051-2057, schema_.max_text_bytes).
// This constant must not EXCEED the target store's configured bound: if it does, every
// chunk is refused, only Accepted/DedupSkip advance offsets (session_push.cpp:218-220),
// so the offsets never advance and the pusher makes no progress, ever. OPEN ITEM: reading
// the store's schema here is NOT done in this change — the number stays compiled-in.
inline constexpr std::uint64_t kMaxFileTextBytes = 8ull << 20; // V0 per-file read cap (text)
inline constexpr std::uint64_t kMaxRunTextBytes = 64ull
                                                  << 20; // V0 per-run cap (text) AND the
                                                         // decode-output bound (zstd_decode_all)
inline constexpr std::uint64_t kMaxCompressedFile = 16ull << 20; // ON-DISK .zstd size cap per file
// This bounds the COMPRESSED file as read from disk (compared against
// std::filesystem::file_size at session_push_svc.cpp:692 into Walked::size, refused at
// session_push.cpp:142-145) — it is NOT a whole-decode bound. The decoded size is
// bounded separately, at kMaxRunTextBytes, in zstd_decode_all.
inline constexpr int kFreshSec = 120;                    // V0 mid-write guard
inline constexpr int kNetTimeoutS = 30;                  // V0 curl --max-time equivalent
inline constexpr const char* kActor = "x1-session-push"; // envelope actor (fixed)
inline constexpr const char* kKind = "session_delta";    // envelope kind (fixed)

// Exit law: ONLY the 401 class is loud/nonzero (V0 law); every other class,
// including "nuc offline", is exit 0 (the queue IS the untouched files +
// unadvanced offsets).
int run_exit_for(Reply r);

// Exact V0 quiet line (one per run, no spam) and the exact 401 line. Shared so
// the log law is testable and cannot drift between main() and tests.
std::string line_offline();
std::string line_auth_fault();

// ---- state codec (V0 schema verbatim; "version":1 so V0 could still read a
// V1-written file after rollback; offsets here mean DECOMPRESSED TEXT bytes —
// the re-splice boundary of the handover; advancement uses {path,offset} only,
// size/mtime informational). Corrupt/truncated -> corrupt=true (rebuild + warn,
// sha-dedup absorbs the re-spool).
struct FileRec {
  std::string path;
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
  std::string mtime;
};
struct RunState {
  int version = 1;
  std::string updated;
  std::string last_status;
  std::vector<FileRec> files;
};
// "" (missing state) is a clean empty state; malformed text -> corrupt=true.
bool state_load(const std::string& text, RunState& st, bool& corrupt);
std::string state_save(const RunState& st);

// ---- vendored zstd (third_party/zstd/: upstream v1.5.7 decompressor-only
// subset): decode an entire .zstd FILE (concatenated frames; headers may omit
// FCS -> streaming decode + growing output buffer). false => not decodable
// (corrupt container: per-file error class, offsets NOT advanced).
// Decode a whole .zstd member into `out`. The output bound is a PARAMETER now, with
// the historical kMaxRunTextBytes as its default: measured on the reference corpus, a
// fixed 64 MiB ceiling made six files unpushable forever — they passed the on-disk
// gate, then the decoder refused them every tick with offsets never advancing. The
// caller decides the bound (and logs it); refusing is still a per-file decode error
// on the existing path, and nothing is ever silently truncated.
bool zstd_decode_all(const std::string& in, std::string& out, std::string& err,
                     std::uint64_t max_out_bytes = kMaxRunTextBytes);

// ---- chunk law: payload text <= 16384 bytes (the named service refusal,
// store.hpp:76). Returns the END position (>= from), never splitting a UTF-8
// sequence; end==text.size() when done.
std::size_t chunk_end(const std::string& text, std::size_t from, std::size_t max);

// How many chunks this file WOULD be cut into under the chunk law above — the
// number a manifest declares and the receiver counts rows against. Computed by
// replaying chunk_end, never estimated by dividing: a division disagrees with the
// UTF-8-safe boundary every time a chunk ends short of the cap, and the receiver
// would then report a complete session as short by one.
std::size_t count_chunks(const std::string& text);

// ---- sha = sha256-12 of the EXACT raw chunk bytes (decompressed-text
// semantics).
std::string sha12(const std::string& bytes);

// ---- JSON string escaping: minimal (", \, control); non-ASCII UTF-8 bytes
// pass through RAW (real text transport — V0's Latin-1 opaque escape is gone).
std::string json_escape(const std::string& s);

// Envelope build (memoryd law, fixed key order): {kind,actor,payload:{text,session,sha}}
std::string body_build(const std::string& text, const std::string& session_rel,
                       const std::string& sha);

Reply classify(int status, const std::string& body);

// ---- name filter (V0 NAMEPAT verbatim)
bool name_match(const std::string& name);

// The same suffix law with the `session` prefix requirement dropped, reachable ONLY
// through an explicit --loose-names. Why it exists is measured, not theoretical: the
// reference corpus is 485 files of which **333 are named `<uuid>.v4.jsonl.zstd`** —
// invisible to the pinned law, never walked, never even logged as skipped. The law
// stands (name_match is untouched and its cases still pin it); widening it is an
// operator decision per invocation, and the run logs that it was taken.
bool name_match_loose(const std::string& name);

// ---- walk roots READ-ONLY; NEVER follows junctions/symlinked dirs;
// keys = find-style paths (root verbatim + "/" separators — the V0 key format,
// state-compatible). Collected not-followed notices for the belt-guard log.
struct Walked {
  std::string key; // find-style key == path usable for open (Windows takes '/')
  std::string rel; // root-relative path ('/' separators) — the session field
  std::uint64_t size = 0;
  bool size_unknown = false; // the stat's size call failed: `size` is NOT a measurement.
                             // The consumer must not run the whole-decode bound against 0;
                             // it logs and skips (ruling: a bound announced in a log line
                             // must be enforceable, not vacuously true).
  std::string mtime;         // epoch-seconds string. LOAD-BEARING, not informational: the
                             // consumer's mid-write guard at session_push.cpp:146-147 decides
                             // whether this file is pushed. An UNREADABLE mtime is therefore
                             // refused in the walk (skipped this tick + a not-followed line),
                             // never carried as "" — "" silently disarmed the guard and pushed
                             // a possibly half-written transcript.
};
std::vector<Walked> walk_roots(const std::vector<std::string>& roots,
                               std::vector<std::string>& not_followed, int max_depth,
                               bool loose_names = false);

// ---- [ATT 2026-12-13] the attachment lane (envelope shapes: session_wire.hpp,
// the header the receiver compiles too, so the two ends cannot disagree).
// What this lane exists because of, measured over the reference corpus: 649 image
// references / 517 unique attachments / 140,543,906 recorded bytes, and the store
// held ZERO — the pusher walked transcripts and shipped text, so the reference
// travelled and the bytes it named stayed home.
inline constexpr std::uint64_t kMaxRunObjectBytes = 64ull << 20; // object bytes per tick

// The attachment-store walk: the SAME read-only, never-follow links/junctions law
// as walk_roots (one walk_rec, one predicate), with the store's own name filter —
// an object file IS its sha256, 64 lowercase hex, in a two-level fan-out.
std::vector<Walked> walk_attachment_store(const std::vector<std::string>& roots,
                                          std::vector<std::string>& not_followed, int max_depth);

// Attachment-lane progress, in its OWN document. The V0 run-state codec is
// verbatim-compat law ("version":1 so V0 can still read a V1 file); a lane that
// needs new fields gets a new file rather than a schema two readers must renegotiate.
struct ObjRec {
  std::string hex;          // canonical 64-hex id (the object's own name)
  std::uint64_t pushed = 0; // raw bytes acked — the resume point, always chunk-aligned
  std::uint64_t size = 0;   // declared size when that progress was recorded
};
struct AttState {
  int version = 1;
  std::string updated;
  std::string last_status;
  std::vector<std::string> refs;      // every attachment id referenced by a file we pushed
  std::vector<std::string> manifests; // "session\n<stream sha256>" already declared
  std::vector<ObjRec> objects;
};
// "" (missing) is a clean empty state; malformed -> corrupt=true (start fresh:
// losing attachment progress costs re-push only, the receiver dedupes every chunk).
bool att_state_load(const std::string& text, AttState& st, bool& corrupt);
std::string att_state_save(const AttState& st);

// Whole-file read with the cap checked BEFORE the read (an over-long object is a
// fact to report, not a buffer to grow into).
bool read_whole_file(const std::string& path, std::string& out, std::string& why,
                     std::uint64_t cap);

// ---- HTTP: raw BSD sockets (POSIX branch + winsock branch under _WIN32).
// down=true => connection refused/timeout => the ONE quiet line class.
struct PostResult {
  bool down = false;
  int status = 0;
  std::string body;
  // Why down: 0 none, 1 endpoint parse, 2 socket, 3 connect, 4 send/empty-reply,
  // 5 no HTTP status line. The offline law keeps ONE quiet line; this names the
  // class on it so an operator never has to guess.
  int why = 0;
};
PostResult http_post(const std::string& endpoint, const std::string& token, const std::string& body,
                     int timeout_s);

} // namespace push
} // namespace fleet
