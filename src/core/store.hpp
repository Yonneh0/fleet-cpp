#pragma once
// fleetcore memory store — P2 core module for the `~/memory` store on NUC
// (`memoryctl` fold / lint / commit ops — PLAN §2 L46; §3 L61-98 event store
// law; §11 P2 row L232: "store on NUC: `memoryctl`, schema, hooks as compiled
// binaries + hook proof, 20 demo events, tag `init` | ... | hook proof PASS;
// fold sha identity"). This header declares the store contracts; core/store.cpp
// implements them. Law text is quoted at each contract; the quoted words are
// the contract, the line numbers are convenience (brief line-ref law).
//
// Link law (Makefile 4648b669f732/62L confirmed = box): src/core/store.cpp is
// picked up by the CORE_SRCS wildcard, and src/tests/test_memoryctl.cpp — THIS
// lane's test TU, named per the brief's deliverable-2 convention `src/tests/
// test_memoryctl*.cpp` — by the TEST_SRCS wildcard: "new ... is picked up
// automatically by the wildcard" (brief §6). This TU owns NO main(): the
// memoryctl binary's main() is a separate TU placed per the OQ-16 placement
// ruling the lead makes at integration (a main() inside src/core would hit the
// test.cpp reverse trap: "ld dies with multiple definition of main").
//
// Honest-return law, same shape as the just-landed core/auth.* module: a core
// module REFUSES; the process that owns the endpoints decides what a refusal
// costs. Every failure is a fleet::Result (core/honesty.hpp — "Code set,
// frozen at P0" §7 L193-194; the memory codes STORE_REJECTED/LINT_FAIL are
// already there, honesty.hpp:18-20 — no new codes). No printing, no exit,
// nothing throws across this boundary. §8 L205 "zero non-JSON stdout" + §7
// L201 "Logging to stderr only" bind the CLI that calls this; this module
// neither prints nor logs.
//
// RULED law (lead rulings 2026-12-02, carried in the current brief/OQ):
//  * OQ-09 [RESOLVED]: PLAN §3 L64 inline now reads
//    "events/YYYY/MM/<event-id>.jsonl … [RULED 2026-12-02 OQ-09 §13: DAILY
//    files events/events-YYYY-MM-DD.jsonl — supersedes the dated-dir sketch]".
//    Daily files, append-only; "event objects carry §3 ids generated at write".
//  * OQ-17: token/auth is committed src/core/auth.{hpp,cpp} (8d5d9bf) —
//    nothing here re-implements token logic anywhere (P2 needs no auth at all;
//    the store core is auth-free, the hooks are git's).
//
// OPEN OQs — implemented on the brief's primary path, flagged, listed in
// notes.md (deviations are never silent): OQ-07 → (a): fold --check byte-
// compares every regenerated views/ file and publishes per-file sha256
// ("requires byte-identical sha256" L92-93 is the truth test; per-file sha is
// the published identity for memory_status "last fold sha"). OQ-08 → (a): the
// literal scope string is the views filename (ext4 allows ':'). OQ-12 → (a):
// minimal custom schema document = the StoreSchema below ("meta/schema.json
// field/op/id/size limits, machine-checked" L68). OQ-13 → (a): the ts family is
// ISO-8601 UTC fixed-precision strings, lexicographic == chronological (§6's
// midnight lesson binds DISPLAY, not these stamps — not re-invented here).
// The OQ-09 id-generation mechanism and the OQ-13 sub-rulings (confidence
// domain, refs element law, actor vocabulary OQ-22) are NOT ruled anywhere:
// implemented as flagged assumptions, kept narrow and fail-closed.
//
// Zero-getenv law: every knob arrives through the StoreSchema argument; this
// module reads no environment.

// Include law (F-14 fix-batch): every standard type this header NAMES is
// included directly here — <string_view> for std::string_view (the predicate
// and id/canonical signatures), <cstddef> for std::size_t (collect_* return
// and the LintViolation line_no claim) — never relied on transitively from
// core/json.hpp or the libstdc++ chain. Compiles today either way; a header is
// a contract and must be self-sufficient.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.hpp"
#include "core/honesty.hpp"

namespace fleet::store {

// ---- schema document (meta/schema.json model — OQ-12 primary (a)) ---------
// "field/op/id/size limits, machine-checked" (L68): the field law, op enum and
// id grammar are FIXED in code (they are §3 text); only the size caps are
// data. The default numbers are kickoff ASSUMPTIONS — the plan names no
// numbers (OQ-12's only precedent, the 1 MiB body cap, is http-scoped and not
// imported). A store's real caps live in meta/schema.json; schema_parse
// produces the numbers every event is machine-checked against, schema_dump is
// the same document memoryctl writes.
struct StoreSchema {
  std::string schema = "store-p2-0";      // document identity (informational)
  std::uint64_t max_line_bytes = 65536;   // one JSONL event line, bytes
  std::uint64_t max_text_bytes = 16384;   // event text
  std::uint64_t max_quote_bytes = 16384;  // source.quote
  std::uint64_t max_refs = 64;            // refs[] element count
  std::uint64_t max_ref_bytes = 2048;     // one refs[] element
};

Result schema_parse(std::string_view text, StoreSchema& out);
std::string schema_dump(const StoreSchema& s);

// ---- vocab/shape predicates — each plan clause is named at its definition --
// "`id` and `claim_id` are machine-generated `^c-[0-9a-f]{10}$`" (L77-78):
// the grammar's literal reading.
bool id_valid(std::string_view s);
// ts family law (ASSUMPTION OQ-13 (a)): "YYYY-MM-DDTHH:MM:SSZ" exactly —
// fixed width, UTC 'Z', real calendar day, no leap second, no offsets.
bool ts_valid(std::string_view t);
// "Scopes: `fleet`, `<box>`, `project:*`, `prefs`." (L108); <box> set =
// §6 L143 host list. The `project:` suffix charset is a flagged assumption.
bool scope_known(std::string_view s);
// "invalid UTF-8" hook class (L95): strict well-formedness (overlongs,
// surrogate encodings, > U+10FFFF, truncation refuse; NUL refuses — flagged
// extension: a JSONL line carries no NUL).
bool utf8_well_formed(std::string_view s);
// "Secrets are rejected at the hook: token/password/cookie patterns fail the
// commit." (L90) — case-insensitive scan for exactly those three words;
// returns the first word hit (honest scope: a pattern scan, not a detector).
std::optional<std::string> secret_pattern_find(std::string_view line);
// OQ-09 RULED path derived from the event's own ts (derivation of the ruled
// path, flagged): "events-YYYY-MM-DD.jsonl"; nullopt when ts is not ts_valid.
std::optional<std::string> daily_file_name(std::string_view ts);

// ---- sha256 + id generation -----------------------------------------------
// "requires byte-identical sha256" (L92-93) + memory_status "last fold sha"
// (L106): per-file sha256 is the published identity (OQ-07 (a) law).
// Self-contained FIPS 180-2 implementation — its K/IV constants were
// re-generated from their definitions on 2026-12-02, not recalled (provenance
// in notes.md); if fleetcore grows a sha helper, the executor may swap
// (flagged for step-0 — none is in the §5 reuse table).
std::string sha256_hex(std::string_view msg);
// OQ-09 ruling wording: ids are "generated at write". Generation mechanism is
// NOT ruled (OQ-09's candidates are history). Law implemented (flagged):
// 40 random bits per candidate = the full 2^40 of the id grammar, bounded
// collision retry (64), honest refusal after exhaustion — never a silent
// duplicate, never a truncated search. known_ids holds every event id AND
// claim id the caller has written. std::random_device is not guaranteed
// cryptographic; the boundary is uniqueness, not entropy quality.
Result next_unique_id(const std::set<std::string>& known_ids, std::string& out);
// Deterministic sibling for golden fixtures / tests: candidate k =
// id_from_seed(seed + "#" + k), same retry law.
Result next_unique_id_seeded(const std::set<std::string>& known_ids,
                            std::string_view seed, std::string& out);
// "c-" + first 10 hex of sha256(seed): always id_valid, end to end
// deterministic (fixture path — the same seed yields the same id).
std::string id_from_seed(std::string_view seed);

// ---- event gate: parse, then semantics, then sizes ------------------------
// Strict single-line parse: Json::parse (invalid UTF-8 anywhere in text is a
// parse error, so the "invalid UTF-8" hook class is answered here) +
// duplicate-key refusal (last-wins hides one value — fail-closed) + empty/CR/
// NUL line refusal + secret-pattern refusal. No size law here.
Result parse_event_line(std::string_view line, fleet::Json& ev);
// All SEMANTIC violations of the event law (§3 L75-90): field/enum/grammar
// checks, `source.quote` mandatory ("missing source.quote" hook class, L95;
// L89: "summary-only is illegal"), confidence/refs/supersedes/validity laws
// (flagged assumptions where OQ-13 is silent), duplicate event ids, and the
// "out-of-order ts" class against prior_ts ("" = no positional law applies;
// ordering WITHIN a daily file is positional, fold order is (ts,id)).
// Returns the count added; `why` strings are stable, greppable wording —
// they ARE the machine contract for lint output, tests pin fragments.
std::size_t collect_event_shape(const fleet::Json& ev,
                                const std::set<std::string>& seen_event_ids,
                                const std::string& prior_ts,
                                std::vector<std::string>& why);
// The "oversized payload" class only (L95): line/text/quote/ref-count/ref-
// element bytes against the schema caps. Returns count added.
std::size_t collect_event_sizes(std::string_view raw_line,
                                const fleet::Json& ev, const StoreSchema& lim,
                                std::vector<std::string>& why);
// Composed gate. Ok <=> zero violations; failure = Code::StoreRejected with
// every violation on detail. This is the FULL hook reject list MINUS "view
// drift" (that class is fold_check below — one implementation each, no fork).
Result validate_event_line(std::string_view line, const StoreSchema& lim,
                           const std::set<std::string>& seen_event_ids,
                           std::string prior_ts);
Result validate_event(const fleet::Json& ev, const StoreSchema& lim,
                      const std::set<std::string>& seen_event_ids,
                      std::string prior_ts);
// Re-emit an event as one canonical line: §3's own field order (L75-77),
// absent optional fields emitted as null ("nulls not zeros" law). Defined on
// VALIDATED events (call after validate_event); the output re-parses to an
// equal, equally-valid event (pinned in test). commit itself appends the
// caller's bytes VERBATIM — canonical bytes are what the CLI supplies.
Result canonical_event(const fleet::Json& ev, std::string& out);

// ---- commit op (append-only, OQ-09 RULED daily-file path) ------------------
// "An op is always a **new** event; history is never edited." (L77) — the ONLY
// write shape here is append: the target daily file is opened in append mode,
// never truncated or rewritten. Validates fully BEFORE touching any file
// (fail-closed, no half-state); reads the target file's last line for the
// out-of-order law; refuses honestly if that line is corrupt. target_out
// receives the store-relative path written; detail carries the measured bytes.
Result commit_event(const std::string& root, std::string_view line,
                    const StoreSchema& lim, const std::set<std::string>& seen_event_ids,
                    std::string& target_out);

// ---- filesystem walks + line reads (fold/lint consumers) -------------------
// Non-throwing scan; files/dirs carry names RELATIVE to dir, sorted; no_
// directory distinguishes absent from empty; io_error names a real failure.
struct ScanReport {
  std::vector<std::string> files;
  std::vector<std::string> dirs;
  bool no_directory = false;
  std::string io_error;
};
void scan_dir(const std::string& dir, bool recurse, ScanReport& rep);
// Read one file as lines. Refuses unreadable, > 16 MiB (bounded claim), and a
// non-empty file whose last line lacks the terminating LF (the append law
// keeps files terminated; an unterminated tail is store corruption).
Result read_lines(const std::string& path, std::vector<std::string>& lines);

// ---- fold (L92-94 verbatim law) --------------------------------------------
// "Single writer scans events ordered by `(ts, id)` and regenerates `views/`
// deterministically". Input = raw event lines in any order; fold sorts by
// (ts,id) itself (that IS the fold order law). Derivation laws (flagged at
// the site): views/claims/<scope>.jsonl = LIVE claims only — "T4 retired,
// superseded, or incorrect — audit-only, excluded from every recall" (L87),
// and demote/retire ops write T4 (L87 right column); claim lines = the last
// setting op's payload, sorted by claim_id; views/context.md = the derived
// session-start block, "every line stamped with its ts and ref" (§4 L103
// wording), scopes sorted then claims sorted. No wall-clock in fold bytes —
// fold --check compares regenerated bytes, so a generation stamp would make
// the identity gate impossible (flagged).
//
// P14-1 — store lifecycle ops (the ONLY part of P14 that lands in this module;
// §1b/§1c/§3/§8-3 of the design spec). Vocabulary: the event op enum gains the
// reversible PAIRS disable|enable and flag|unflag; DROP rides the existing
// `retire` (terminal — no unretire, T4 is audit-only). Semantics are DURABLE
// ONLY AS EVENTS: a lifecycle change is a new event, never an edit ("An op is
// always a new event; history is never edited", L77). The read state
// {enabled|disabled|review|dropped} is derived inside the fold walk IN MEMORY
// and never written to disk — no new views/ file: fold_check/
// views_compare byte-compare EVERY file under views/ recursively, so a new
// emitted file would put "EXTRA on disk" drift into every fold --check and
// every nightly. Instead the walk sets the existing `live` bool from the
// derived state (live == state not in {disabled,dropped}) and the ONE
// emission guard in fold_collect stays the exclusion chokepoint: views, the
// memoryd live-set, the BM25 corpus, recall, and context inherit that bool —
// no filter fork anywhere. `review` keeps live=true (visible-but-inert).
// Backward-compat is ZERO migration and ZERO rewrite: pre-P14 event sets carry
// none of the new ops, the walk leaves them at enabled, and build_claim_line
// is unchanged, so their fold bytes are identical to HEAD af54604 (pinned as
// test lc_backcompat_pre_p14_identical, plus an out-of-band base-binary
// probe). The full event gate (id/ts/actor/quote, sizes) is unchanged for the
// new ops; only the op grammar and the fold's state machine move.
struct FoldFile {
  std::string path;  // store-relative: "views/claims/<scope>.jsonl" | "views/context.md"
  std::string bytes;
};
Result fold_collect(const std::vector<std::string>& event_lines,
                    std::vector<FoldFile>& files);

// fold --check: "re-folds … requires byte-identical sha256" (L92-93) —
// OQ-07 (a) law: byte comparison is the truth test; rows publish per-file
// sha256 for both sides ("" = absent on that side). Ok = every path present
// both sides and byte-identical. Failure = Code::StoreRejected: the "view
// drift" hook class AND the tag-before-check gate ("Tags happen only after
// the check passes", L93-94).
struct FoldCheckRow {
  std::string path;
  std::string want_sha256;  // from the re-fold
  std::string have_sha256;  // from disk
};
Result fold_check(const std::string& root, const StoreSchema& lim,
                  std::vector<FoldCheckRow>& rows);

// ---- lint, both directions (§8 L207: "lint both directions" — clean passes,
// dirty is rejected) ----------------------------------------------------------
struct LintViolation {
  std::string file;   // store-relative
  std::uint64_t line_no = 0;  // 1-based; 0 = not line-scoped
  std::string why;    // same stable wording collect_* emits
};
// "meta/lint_exceptions.jsonl  the only place an exception may live" (L71).
// Entry shape is an ASSUMPTION (the plan names the file, not the entries):
// {"file": <store-relative>, "why": <needle>, "line": <optional 1-based>}.
// The exceptions document parses strictly; an unparseable entry is a
// violation, never ignored.
struct LintException {
  std::string file;
  std::uint64_t line_no = 0;  // 0 = matches any line
  std::string why_needle;
};
Result load_lint_exceptions(std::string_view text, std::vector<LintException>& out);
// Full-store lint: events/ name law (only the OQ-09 daily names), every line
// through validate_event_line (positional order per file), the views/drift
// state via fold_check when events all parse, exceptions applied last. Ok
// carries measured counts in detail; failure = Code::LintFail with rows.
Result lint_store(const std::string& root, const StoreSchema& lim,
                  std::vector<LintViolation>& violations);

}  // namespace fleet::store
