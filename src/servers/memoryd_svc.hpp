#pragma once
// memoryd service layer — the testable guts of the P3 memory server.
// (PLAN §2 L43: "`memoryd` | NUC, systemd user | streamable-http `:PORT/mcp` +
// JSON API | memory server; **only writer** of `~/memory`; ingest queue; BM25;
// window manager"; §4 = the four tools; §11 P3 row L233.)
//
// WHY A SERVICE LAYER APART FROM THE SERVER TU: src/servers/memoryd.cpp owns
// main() and is NEVER a fleet-test input (Makefile:14-15 law for main()-bearing
// server TUs — "control_server.cpp owns main(): it is NEVER a fleet-test
// input"). Everything the §8 suite must reach — init handshake, tool-list
// schema integrity, the call matrix including one triggering case per refusal
// code — lives HERE, behind no socket, and test_memoryd.cpp drives it through
// handle_rpc() with plain strings, exactly as the wire would. The server TU is
// thin wiring: argv, config, token, signals, routes, pre-hook.
//
// Naming/placement law (OQ-16 RULED at kickoff — the five names pinned):
// binary `memoryd` / unit `memoryd.service` / MCP serverName `memory` /
// kServerName `memory` / tool prefix `mcp__memory__`. This TU is named like the
// collector precedent ("src/servers/ is OUTSIDE both wildcards ... named
// explicitly", Makefile:10-13) — the executor adds MEMORYD_SVC_SRC to the
// fleet-test rule and MEMORYD_SRC to the new memoryd rule.
//
// Store law consumed, never forked (p2store/store.hpp 20b1d19abe56/254,
// byte-identical to committed): validation is store::commit_event's own
// fail-closed gate (S-3: every refusal before any filesystem side effect);
// views regeneration is store::fold_collect's deterministic bytes; fold-sha
// identity is store::fold_check per OQ-07 (a) law ("fold --check re-folds ...
// requires byte-identical sha256", §3 L92-93). memoryd IS the only writer of
// ~/memory at runtime (L43): after each accepted op it regenerates views/ with
// the store's own code, so the store never sits between a commit and its fold
// while the daemon runs. The git transport of the store repo is NOT memoryd's
// concern (store.cpp runs no git; cadence = flagged P3-OQ).
//
// Auth law consumed, never forked (OQ-17 RULED — "memoryd REUSES `fleet::auth`,
// not a fork"): the token gate installs in the SERVER TU via
// fleet::auth::pre_hook; this layer never sees tokens.
//
// Honesty law (§7 L191-192 verbatim): "{code,message,detail,hint} mirrored
// into structuredContent; every refusal ships a next step; fail safe toward
// refusal; no unobserved result is ever reported." Every refusal below carries
// the quartet; nothing here simulates a P4/P9 capability (OQ-14 RULED:
// runner-dependent status fields answer honest nulls until P4 — "null+gray
// law"). Zero getenv in this module (knobs = argv + the config file, §13
// EnvironmentFile-omission precedent). Nothing here prints or exits; the
// server main decides what a refusal costs.
//
// OQ STATUS (battery of 2026-12-02): OQ-02/04/15/20/22 + this module's other
// P3-OQs are [LEAD-RULED]; the previously
// flagged assumption paths are now the ruled behavior (sites still name the
// OQ for traceability). STILL OPEN: OQ-21 (model op matrix) — its sites
// refuse fail-safe.

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "core/bm25.hpp"
#include "core/honesty.hpp"
#include "core/json.hpp"
#include "core/store.hpp"

namespace fleet::memd {

// The five OQ-16 RULED names, single-sourced: binary `memoryd` / unit
// `memoryd.service` / MCP serverName `memory` / kServerName below / tool
// prefix `mcp__memory__`. serverInfo below is the ONLY place the wire name
// and version are written; the server TU logs them at startup.
inline constexpr const char* kServerName = "memory";
inline constexpr const char* kServerVersion = "0.1.0";

// ---- config: strict TOML over fleet::Toml, config.hpp loader shape ---------
// (OQ-02 RULED 2026-12-02 — notes §RULES/P3-OQ-01: argv `--config <path>` only,
// zero getenv; the unit passes the repo config/memoryd.toml. Flat
// key=value strict TOML, keys below; the loader is board-shaped per
// config.hpp:41-47 — "unknown keys, wrong types ... are all refusals — never
// silently ignored", strong guarantee, human_err names the offending key,
// Code::BadArgs + actionable hint. OQ-20 RULED 2026-12-02 (P3-OQ-12): mode (a)
// absolute fail-closed — one unknown key refuses the whole config, the server
// main exits 1 before bind. token_file is read by fleet::auth in the server TU;
// this loader validates its SHAPE only, never its contents.)
struct SvcConfig {
  std::string store_root; // required — the ~/memory repo root
  std::string
      queue_dir; // required in-file — RULED default ~/.fleet/queue, OUTSIDE the store (P3-OQ-04)
  std::string token_file;                      // optional; empty = announced unauthenticated mode
  std::uint64_t queue_max = 1024;              // RULED bound (P3-OQ-04 staged-form accepted)
  std::uint64_t context_budget_default = 2048; // RULED 2026-12-02 (P3-OQ-08): BYTES, whole lines
  std::uint64_t recall_default_k = 10;         // RULED 2026-12-02 (P3-OQ-08): k default
  std::uint64_t recall_max_k = 50;             // RULED 2026-12-02 (P3-OQ-08): hard cap
  // Drain cadence. The consumer used to be a literal 64 entries every 5 s — fine at
  // rest, and a ceiling nobody could raise: measured at ≤768 entries/min, a corpus
  // re-spool (~195k envelopes) is ~4 h of drain behind a pusher that can post that in
  // under an hour. Defaults are the historical literals; a bulk consolidation raises
  // them on purpose instead of discovering them by waiting.
  std::uint64_t drain_batch = 64;              // envelopes applied per drain tick
  std::uint64_t drain_interval_ms = 5000;      // drain tick period
};

// Parse the whole config text. Strict (see above). On refusal `out` is
// untouched (strong guarantee), human_err names the key or the problem.
Result load_config(std::string_view toml_text, SvcConfig& out, std::string& human_err);

// ---- ingest queue (§2 L43 "ingest queue"; §3 queue law) -------------------
// OQ-04 RULED 2026-12-02 (P3-OQ-04): shape ACCEPTED as staged; queue_dir
// ruled default ~/.fleet/queue/ — outside the store, "T0 fuel is not claims".
// The narrowest crash-honest shape stands:
// ONE JSONL file `<queue_dir>/pending.jsonl`, one envelope per line, append on
// push. G9 failover law (§1 L17-19: "judge verdicts **queue** ... never
// simulated") requires the queue to survive a crash, so it is disk-resident,
// not in-memory. Consumers (rules / P4 judge drain / P9 consolidation) read
// and rewrite via snapshot() + drain_and_rewrite(); P3 has no rule engine, so
// nothing auto-drains (honest: depth grows, bounded, QUEUE_FULL refusal).
// Producers wired in P3: model demote/retire (§4 L105 "queued for rules").
// POST /ingest — RULED-DEFERRAL LIFTED [LEAD-RULED 2026-12-02 — P4-prep +
// P8-FORWARD]: "P8 ingest pulled forward; sessions should ALREADY be piling up
// in queue". The endpoint calls the Queue API below unchanged; envelope bytes,
// cap law and file are unchanged — /ingest is one more producer.
// KINDS, stated in full (nothing else is ever written):
//   * memoryd NATIVE, never accepted from the wire: "demote" | "retire"
//     (its own rules-queue path, §4 L105) and — [P14-2 §2c] — "disable" |
//     "flag" (the model's PROPOSED lifecycle actions, queued by memory_write
//     on the same "a model may not apply" law; rules apply them). An external
//     POST of kind=demote/retire/disable/flag is a BAD_ARGS refusal — honest,
//     they stay internal.
//   * POST /ingest ACCEPTED SET: "claim" | "research_note" | "session_delta"
//     [LEAD-RULED 2026-12-02 — P4-prep (was {claim, research_note}, OPENED for
//     session_delta by the P8-FORWARD amendment)].
//   * "fuel" | "verdict" were the P3-OQ-04 staged-vocab names; nothing writes
//     them today (honest: no producer exists — the P4 judge would be one).
struct QueueEntry {
  std::string kind;     // see the KINDS block above; "" is refused by push()
  std::string claim_id; // "" when not claim-scoped (e.g. web fuel)
  std::string actor;
  std::string ts;
  std::string payload; // canonical JSON object text or "" — preserved verbatim
};

class Queue {
public:
  // Load <dir>/pending.jsonl when present; a missing file is a healthy empty
  // queue. Any unreadable/undecodable line is a refusal — a queue that cannot
  // be trusted is refused, never silently truncated (fail-closed).
  Result load(const std::string& dir, std::uint64_t max_entries);
  // Append one envelope. depth() >= max => Code::QueueFull refusal, NOTHING
  // written (validate-before-side-effect; "QUEUE_FULL is the refusal code",
  // §7 L194). Ok detail carries the measured depth after the push.
  Result push(const QueueEntry& e);
  std::size_t depth() const { return entries_.size(); }
  std::uint64_t max() const { return max_; }
  std::vector<QueueEntry> snapshot() const { return entries_; }
  // Consumer-side drain: the FIRST take_from_front entries are handed to
  // drained_out (in order) and the file is rewritten with what stays (full
  // rewrite via temp+rename — the queue is not the store; the append-only law
  // binds events/, not this state file). P3 wires no auto-caller (reachable
  // via tests + future P4/P5/P8/P9 consumers).
  Result drain_and_rewrite(std::size_t take_from_front, std::vector<QueueEntry>& drained_out);
  // P4-prep [LEAD-RULED 2026-12-02 — P4-prep + P8-FORWARD]: the two pending-set
  // lookups /ingest needs, both SAME-KIND (a crash-idempotent re-push is what
  // they refuse — dedupe only, no domain law: actor domain and quote
  // validation stay P4's OQ-13/OQ-46, untouched here).
  //   has_claim_id: kind already pending with this claim_id.
  //   has_payload_string: kind already pending whose payload object carries
  //     key == value (a string compare over the canonical payload text; the
  //     session_delta "sha" idempotency check).
  bool has_claim_id(std::string_view kind, const std::string& claim_id) const;
  bool has_payload_string(std::string_view kind, const std::string& key,
                          const std::string& value) const;

  // The transport's own body bound, MEASURED in the committed tree at
  // src/core/http_server.cpp:40 `constexpr size_t kMaxBodyBytes = 1024 * 1024`
  // (over-cap is HTTP 413 at http_server.cpp:494-501, answered before any route
  // runs). It lives in http_server.cpp's anonymous namespace, so this is the
  // service-layer mirror of the SAME number (a shared
  // header constant would be a core change the lead may want later). It exists
  // so the SERVICE boundary answers BAD_ARGS naming the number for any caller
  // that reaches it without the transport — the §8 suite among them.
  static constexpr std::uint64_t kBodyCapBytes = 1024ull * 1024ull;

private:
  std::string path_; // <dir>/pending.jsonl
  std::uint64_t max_ = 0;
  std::vector<QueueEntry> entries_;
};

// ---- id mint, monotonic within a ts second (P2.1 audit, [P4-prep]) ---------
// AUDIT VERDICT (measured on b254258-era bytes, no build claim): memoryd's
// mint path did NOT guarantee within-second monotonicity.
//   * svc minted with store::next_unique_id (memoryd_svc.cpp:1177 event id,
//     :1189 claim id) = 40 UNIFORM RANDOM bits per candidate
//     (src/core/store.cpp:444-459), retry ≤64 — no order at all;
//   * fold order is (ts,id): fold_collect sorts `if (a.ts != b.ts) return
//     a.ts < b.ts; return a.id < b.id;` (src/core/store.cpp:1003-1007);
//   * ts has SECOND precision (memoryd_svc.cpp:96-106 now_utc), so a burst
//     shares one ts, and the fold then orders those events by a coin flip.
//     Consequence: two events in one second where one depends on the other
//     (lineage: assert then demote/retire/amend/supersedes) can fold in the
//     WRONG order, and the fold's state machine is fail-closed on exactly that
//     ("fold refused: demote/retire of a claim that is not live", store.cpp
//     :1039-1044; "supersedes … is not a live claim / lineage must exist
//     before supersession", :1048-1057). A refused fold is not cosmetic:
//     regen_views_locked fails, memoryd reports the split truth, and every
//     LATER write reloads the same refusing event set — the lexicographic
//     deadlock before insertion order, i.e. a wedged store from two
//     legitimate same-second ops.
// THE FIX (this layer; store.* untouched — the P2 lane's committed artifacts
// are not mine to edit): for a FIXED ts second the minted ids strictly
// increase (hex10 is fixed-width, so numeric order == lexicographic order),
// hence fold order == mint order inside the second; across seconds `ts`
// already orders them, so no cross-second invariant is needed or claimed.
// Preserved laws: grammar ^c-[0-9a-f]{10}$ (checked with the store's own
// store::id_valid — one authority), uniqueness against `known` (the caller's
// seen-set, bounded scan, honest refusal — the store's kMaxIdRetries=64 bound
// mirrored, NO new Code, L193 frozen), and the per-second BASE comes from the
// store's own generator (store::next_unique_id), so there is exactly one
// randomness implementation. Entropy was never the boundary (store.hpp:117-122
// "the boundary is uniqueness, not entropy quality"); a run base is now
// followed by a short ascending sequence, which the store's own seeded
// sibling (next_unique_id_seeded) already does in a different shape.
struct MintState {
  std::string second;     // the ts second (first 19 chars) the run belongs to
  std::uint64_t next = 0; // next candidate value in that run
  bool seeded = false;    // false => no run yet (first mint picks a fresh base)
};

// Mint one id for a ts second. `ts` must be ts_valid (refused otherwise: an
// unstampable id run would make the ordering law unverifiable). `known` holds
// every id already in use (event AND claim ids — store law); the scan also
// dodges ids this call minted earlier. Refusals: Code::BadArgs for a malformed
// ts, Code::StoreRejected when the run cannot place an id (space exhausted or
// the bounded scan hit only taken slots) — never a silent duplicate.
Result mint_monotonic(MintState& st, const std::set<std::string>& known, std::string_view ts,
                      std::string& out);

// ---- window manager (§2 L43; §10 L222: "extraction, consolidation, and
// judge in bounded windows with wall timeouts and idle-exit models") --------
// OQ-14 RULED 2026-12-02: "runner-dependent memory_status fields answer honest
// nulls until P4 (null+gray law)". The runner binary is P4 (§2 L47 "runner |
// NUC | CLI, spawned by memoryd in bounded windows"). P3 truth: this manager
// measures the windows THIS process actually ran (zero) and answers null for
// anything only the runner can measure. It never simulates a window:
// requesting one now refuses honestly with CAPABILITY_UNAVAILABLE.
class WindowManager {
public:
  // The honest status slice: measured windows_run (a P3 zero — see class
  // comment) + nulls for compute_seconds_7nights / duty_cycle_7nights /
  // remote_availability. The number reaches the board ONLY through here —
  // no side channel, no dead accessor.
  Json status_json() const;

private:
  std::uint64_t windows_run_ = 0; // P3: no runner exists to run; stays measured-zero
};

// ---- P14-2 browse bounds (§2a) ---------------------------------------------
// DISPLAY limits for GET /api/claims, deliberately NOT config keys (the
// no-new-tunables law) and not behavior law: `total` is always the FULL
// filtered count, so a caller pages without guessing. A page of 50 rows is
// already 2.5x the whole P3 demo corpus (20 events). size above
// kBrowseMaxSize refuses and names the number.
inline constexpr std::uint64_t kBrowseDefaultSize = 50;
inline constexpr std::uint64_t kBrowseMaxSize = 500;

// ---- SF-2 sessions-surface bounds (operator-ruled 2026-12-06) ----------------
// Named bounds for the five /api/sessions* doors. Every number rides a bound
// already committed in this tree — no new tunables: the page bounds mirror the
// claims browse bounds above (a chunk is capped by schema.max_text_bytes, so a
// full page is display-bounded, not invented); the export cap mirrors the
// pusher's per-file text bound (session_push_svc.hpp kMaxFileTextBytes, 8 MiB)
// so a reassembled session never exceeds what was ever pushed as one file; the
// search bounds keep ONE call's work finite (scan rows in table order, stop at
// either bound, and SAY which bound fired — no silent truncation anywhere).
inline constexpr std::uint64_t kSessDefaultSize = 50;
inline constexpr std::uint64_t kSessMaxSize = 500;
inline constexpr std::uint64_t kSessSearchScanRows = 5000;
inline constexpr std::uint64_t kSessSearchMaxHits = 100;
inline constexpr std::uint64_t kSessSearchContextBytes = 120; // context window per hit
inline constexpr std::uint64_t kSessExportMaxBytes = 8ull << 20;

// ---- the service: four tools + /status, one write path ---------------------
// Single writer (§3 L92 "Single writer"): every mutation takes mu_. P3 scale
// (demo 20 events + session traffic) takes the simple lock; reads re-measure
// from disk-backed state, never from a cached story.
class Service {
public:
  // [LEAD-RULED 2026-12-02 — P3-OQ-06/07 + micro-rulings A/B/C]: memoryd is the
  // store's single runtime writer AND committer. Each accepted write runs
  // synchronously: event commit (hooks gate honored, explicit -c identity,
  // NEVER --no-verify) → fold → stage views → views commit. A commit failure
  // after the event landed is reported as Internal with git stderr verbatim —
  // the half-state is operator-visible; memoryd never undoes and never retries.
  explicit Service(SvcConfig cfg) : cfg_(std::move(cfg)) {}

  // Verify the store root exists, load meta/schema.json when present (the
  // store's own StoreSchema document; absent = StoreSchema defaults, which is
  // exactly memoryctl's behavior at P2), load the queue, load events, build
  // the index. Fail-closed refusals name the path.
  Result init();

  // The full MCP subset over one request body (stateless single-response,
  // §7 L189-190): initialize | tools/list | tools/call | ping; batch refused
  // by fleet::rpc::parse_request. Returns true with out_body = the JSON
  // response (HTTP 200); returns true with out_is_notification for a
  // notification (HTTP 204, no body); malformed/invalid envelopes get their
  // JSON-RPC error object in out_body (codes exactly as the landed control
  // precedent: -32700 parse, -32600 invalid, -32601 unknown method, -32602
  // bad tools/call params — control_server.cpp:384-435 wire behavior).
  bool handle_rpc(const std::string& body, std::string& out_body, bool& out_is_notification);

  // GET /status body (also the memory_status tool payload). Every field is
  // fresh-measured now or labeled null (G14 "Fresh-measured or labeled-stale",
  // §1 L36; OQ-14 nulls for runner-dependent fields). Keys map the §6 card
  // labels T0 Fuel / T1 / T2 / T3 / T4 / Queue (OQ-03 RULED: "§6 card labels
  // are the contract ... memoryd /status provides").
  Json status_json();

  // POST /ingest body → the honesty quartet in `out`
  // [LEAD-RULED 2026-12-02 — P4-prep + P8-FORWARD]. ONE endpoint, ONE
  // envelope, kind discriminator:
  //   body  = {"kind": …, "actor": …, "payload": {…}} — strict object: a
  //           non-object, a duplicate key, an unknown top-level key, or a
  //           missing/empty kind/actor is BAD_ARGS (the config-loader law,
  //           same discipline); body larger than Queue::kBodyCapBytes is
  //           BAD_ARGS naming the measured number (the transport already
  //           answers 413 above it — this is the service-boundary mirror).
  //   kinds = claim | research_note | session_delta. Anything else — including
  //           memoryd's own "demote" — is BAD_ARGS ("kind not accepted", the
  //           accepted set named in the hint). No new Code anywhere (L193).
  //   ts    = STAMPED HERE with now_utc(); a client "ts" is an unknown key and
  //           refused, so the stamp can never be forged (server-now law).
  //   claim → payload.claim_id is REQUIRED and must pass store::id_valid
  //           (^c-[0-9a-f]{10}$); an id already pending as a claim → BAD_ARGS
  //           detail "claim_id already queued" (crash-idempotent pushes).
  //   session_delta → payload.text REQUIRED non-empty string; payload.session
  //           optional string, passed through untouched; payload.sha optional
  //           lowercase 12-hex (the pusher — an X1 scheduled task, built
  //           separately — is REQUIRED by ruling to send it). A sha already
  //           pending as a session_delta → BAD_ARGS detail "sha already
  //           queued". No sha → the item is accepted and the detail says the
  //           push is not idempotent (honest, never simulated).
  //   payload bytes are preserved verbatim into the envelope (Queue law); the
  //           envelope is the EXISTING pending.jsonl shape written by the
  //           EXISTING Queue::push/envelope_line — field-for-field:
  //           {kind, claim_id, actor, ts, payload}.
  // session_delta items are CONSOLIDATION FUEL for THIS endpoint: nothing here
  // parses, ranks or processes them. [SF-2 2026-12-06] Their consumer now
  // exists: drain_pending applies queued session_delta items to the sessions
  // side-table (store_root/sessions/) and the five /api/sessions* doors read
  // it; /ingest itself is unchanged — it still only decides the append. Cap
  // law unchanged: at queue_max the existing Code::QueueFull rides through,
  // nothing written.
  //
  // PAYLOAD TEXT IS OPAQUE DATA (operator law 2026-12-02, "anything that can
  // go wrong will go wrong"): special-token bytes (ChatML "<|" … "|>" shapes)
  // and control bytes are stored VERBATIM as data — memoryd never interprets,
  // tokenizes, neutralizes or rewrites them. The enforcement point for what
  // reaches a PROMPT is CONSUMER-side (runner/judge, P4/P9): every consumer
  // MUST scrub special tokens before any prompt. Server-side there is no
  // template engine here to abuse.
  // Bounds, all of them NUMBERS MEASURED IN THE COMMITTED TREE (no invented
  // tunables), each named in its refusal:
  //   body      <= Queue::kBodyCapBytes (1 MiB, the transport mirror);
  //   encoding   well-formed UTF-8 (store::utf8_well_formed), refused BEFORE
  //              the parse — invalid bytes never reach the queue file;
  //   label      actor/session: non-empty printable ASCII (the store's own
  //              actor grammar) and <= schema.max_ref_bytes (store.hpp:79);
  //   text       session_delta payload.text: non-empty (whitespace does not
  //              count) and <= schema.max_text_bytes (store.hpp:76);
  //   envelope   the exact bytes Queue::push would write, measured on a probe
  //              BEFORE writing, <= schema.max_line_bytes (store.hpp:75) — the
  //              queue file is re-read as JSONL by the store's canonical
  //              reader (store.cpp read_lines), so an over-long line would
  //              make memoryd itself unreadable at the next start.
  Result ingest(const std::string& body, Json& out);

  // D1 — THE DRAIN CONSUMER. [RQ-5 RULED by the operator 2026-12-03: "queued items
  // need to be ingested".] Before this existed, `Queue::drain_and_rewrite` had three
  // callers and all three were unit tests, so /ingest was a write-only black hole.
  // Law this function is built to, in order of importance:
  //   * NOTHING IS DROPPED. Entries are removed only after they were applied. A
  //     refusal, an unparsable payload, or a crash mid-batch leaves them queued.
  //   * NO NEW STORE LAW. A queued `claim` is replayed through the SAME public path an
  //     agent uses (call_tool -> memory_write), so validation, dedupe and the
  //     event+views-in-one-commit rule apply unchanged; the drain invents no second
  //     writer.
  //   * PREFIX-ONLY, STOP AT FIRST FAILURE. The queue keeps its order, and the number
  //     removed is exactly the applied count, so a bad head is visible (it stays at the
  //     head) instead of being skipped around and silently reordered.
  // Locking: takes mu_ ONLY to snapshot and to remove. It deliberately does NOT hold
  // mu_ while replaying, because memory_write re-enters the service under mu_ and
  // std::mutex is not recursive - holding it here would deadlock the daemon.
  Result drain_pending(std::size_t batch, Json& out);

  // ---- P14-2 operator surface (design §2a/§2b/§4c) ------------------------
  // memoryd.cpp registers the three routes; every path starts "/api/", so the
  // landed gate law (core/auth.cpp:187-191 — exact "/mcp" OR the "/api/" PREFIX,
  // plus the "/git/" PREFIX now gated for the P16-D smart-HTTP door) covers them
  // with ZERO new policy bytes (verified at that file,
  // not assumed). Like /ingest, a refusal answers the honesty quartet in
  // `out`; on success `out` carries the payload. HTTP status is 200 for
  // anything PARSED — the /mcp and /ingest precedent (memoryd.cpp:229-252),
  // so the quartet stays the only verdict channel.

  // GET /api/claims?tier=&state=&scope=&q=&page=&size= — browse across ALL
  // lifecycle states (enabled|disabled|review|dropped), the browser's source.
  //   * no q: deterministic scan in (scope, claim_id) order — the fold's own
  //     emit order mirrored (store.cpp's scope-major, claim_id-ascending
  //     claims files), so paging is stable with zero ranking cost.
  //   * q: BM25 through `index_all_` — the SEPARATE browse-only index built in
  //     reload_locked beside `index_` from the FULL lifecycle set. The live
  //     `index_` (recall + context corpus) is never widened [LEAD-RULED
  //     2026-12-02 — §8-3]: the single live-guard chokepoint stays the spine,
  //     so a disabled claim can be FOUND here and must stay invisible to
  //     memory_recall — the two indexes are pinned apart by test.
  //   * filters AND together: tier t1|t2|t3|t4 (a dropped claim is t4),
  //     state, scope. An unknown key or value refuses BAD_ARGS naming it
  //     (the strict-loader law, same discipline as load_config).
  //   * page >= 1 (default 1); size 1..kBrowseMaxSize (default
  //     kBrowseDefaultSize). Out-of-range refuses naming the bound.
  Result browse_claims(const std::string& raw_query, Json& out);

  // GET /api/trace?claim_id=c-<10hex> — SOURCE/TRACE (§4): the evidence the
  // store already carries (source kind/ref/QUOTE — the read path that dropped
  // the quote ends here), the lifecycle chain, and the lineage chain
  // (assert/amend/supersedes, walked from the events, which ARE the record).
  // `provenance{session,turn,env_sha}` is the RESERVED slot (§4c/§8-4): it
  // renders honest nulls — the durable schema (store.cpp kEventOrder) has no
  // field that could carry a session linkage today, and inventing one is
  // forbidden ("a provenance field that lies is worse than absence").
  Result browse_trace(const std::string& raw_query, Json& out);

  // ---- SF-2 sessions surface (operator-ruled 2026-12-06) ----------------------
  // The five doors over the sessions table. The table is a SIDECAR of the
  // store (store_root/sessions/: index.jsonl + content-addressed blobs/), NOT
  // a new event op: session_delta stays consolidation fuel in the events law's
  // eyes until the extraction lane (P4) rules otherwise, and fold's
  // byte-compare law is untouched (fold_check sees no new views/ file). The
  // drain APPLIES queued session_delta items here — its consumer set grows by
  // exactly this kind; research_note/fuel still stop it. All five paths start
  // "/api/", so the token gate covers them with zero policy bytes (the same
  // law claims/trace/lifecycle ride). Ids in the <id> doors are the session
  // label, PERCENT-ENCODED (a raw '/' inside it is not parsed); the labels
  // "search" and "export" are unreachable by their detail doors — the exact
  // routes win, disclosed rather than papered over.
  Result sessions_list(const std::string& raw_query, Json& out);
  // [ATT 2026-12-13] The account the sessions surface never could give: for a
  // session file, what its manifest DECLARED (decoded length, chunk count, the
  // attachmentIds it references) against what this store actually HOLDS. Held
  // means complete and hash-agreeing; anything else is named, never counted.
  Result sessions_coverage(const std::string& raw_query, Json& out);
  Result sessions_detail(const std::string& id_encoded, const std::string& raw_query, Json& out);
  Result sessions_search(const std::string& raw_query, Json& out);
  Result sessions_files(const std::string& id_encoded, const std::string& raw_query, Json& out);
  Result sessions_export(const std::string& body, Json& out);

  // POST /api/lifecycle {claim_id, action, reason} — the operator-APPLIED
  // path [LEAD-RULED 2026-12-02 — §8-1/§8-2]: action ∈ disable|enable|flag|
  // unflag|drop, applied IMMEDIATELY as an operator-keyed event through the
  // EXISTING commit → reload → views → git pipeline (the assert path's
  // sequence reused, not forked); "fold/nightly obeys" = the fold is the
  // interpreter of the op. `drop` maps to the existing terminal `retire` op
  // (no unretire; T4 is audit-only). actor = kActorOperator, machine-stamped;
  // a client actor is an unknown key and refuses (the OQ-22 trap law).
  // reason is mandatory: it rides the event's mandatory `text` and
  // `source.quote` (the store's quote law makes an unexplained lifecycle
  // change structurally impossible — a fact of the schema, not a policy
  // invention here). Bounds reuse measured numbers only: claim_id via
  // store::id_valid, reason via schema.max_ref_bytes + well-formed UTF-8
  // (the /ingest bounds list), and the commit/fold path enforces the rest.
  // The accept/reject matrix mirrors the store's ruled fold state machine
  // EXACTLY (P14-1 with the lead's flags F1-F6 RULED): disable is legal from
  // any LIVE state (enabled OR review); enable only from disabled; flag and
  // unflag refuse dropped and disabled (distinct wordings); unflag on an
  // enabled claim is an idempotent accept (a record of the click, the state
  // unchanged). Refusals name CLASSES — unknown action / not a live target /
  // no such claim — and never echo the body.
  Result lifecycle_op(const std::string& body, Json& out);

  // Direct tool call: the tools/call result object ({content,isError,
  // structuredContent}, control precedent :212-222). Public for the suite;
  // handle_rpc routes through it. `tool` exact, `args` an object (the
  // handler re-validates).
  void call_tool(const std::string& tool, const Json& args, Json& out);

  // The four tools' live list for tools/list (schemas with
  // "additionalProperties": false, control precedent :277-312 flat style).
  Json tool_list();

private:
  struct ClaimRow { // one live claim from the fold-derived views
    std::string claim_id, scope, actor, text, source_kind, source_ref, ts;
  };

  // P14-2 §1c — the DERIVED lifecycle read state, one row per claim_id that
  // ever appeared in the events. Recomputed from scratch in every
  // reload_locked (the events are the durable record; this is a projection,
  // so a restart can never drift and no new views/ file exists to put
  // "EXTRA on disk" into fold --check — §1a's argument, accepted by the lead).
  // `state` mirrors the store's ruled vocabulary exactly (P14-1): a claim with
  // no lifecycle op reads "enabled" (the zero-migration law), and
  // live == (state != disabled && state != dropped) — `review` keeps live
  // (visible-but-inert), which is why NO read surface below re-checks state:
  // recall/context keep inheriting the single `live` bool (store.cpp:1204).
  struct LifecycleRow {
    std::string claim_id;
    std::string scope;
    std::string tier;         // t1..t4; derived: dropped = t4, else by claim_actor
    std::string state;        // enabled | disabled | review | dropped
    std::string actor;        // lifecycle actor of the last state change (operator)
    std::string ts_lifecycle; // that change's ts ("" until a lifecycle op touched it)
    std::string reason;       // that change's reason (the event's text field)
    std::string claim_actor;  // actor of the last CONTENT event — the tier key
                              // (status_json's census law, one actor vocabulary)
    std::string claim_ts;     // the claim's own ts (last content event)
    std::string text;         // claim text (last assert/amend)
    std::string source_kind, source_ref, source_quote; // evidence for TRACE
  };

  // ---- internals, all called with mu_ held ----
  Result reload_locked();        // events -> seen ids -> fold bytes -> index
  Result regen_views_locked();   // store::fold_collect -> write views/*
  void commit_census_locked();   // tier/scope census from live rows + events
  Result ensure_loaded_locked(); // lazy reload guard for reads
  Result load_sessions_locked(); // [SF-2] sessions/index.jsonl -> rows/shas, fail-closed

  // [SF-2] NOT mu_-held-by-caller: drain_pending calls this WITHOUT mu_ (the
  // file-IO-outside-the-lock pattern the claim replay already follows). It
  // takes mu_ itself to read the next seq and to commit the row; a refusal
  // stops the drain prefix exactly like a claim refusal does.
  Result apply_session_entry(const QueueEntry& e);

  // [ATT 2026-12-13] The two consumers the attachment wire opens (shapes in
  // servers/session_wire.hpp, shared with the pusher so the ends cannot drift).
  // Same NOT-mu_-held-by-caller pattern as apply_session_entry: file IO outside
  // the lock, mu_ taken only to read counters and commit rows.
  //
  // apply_object_entry files one base64 chunk under the staging dir and, when
  // the last chunk lands, assembles, VERIFIES the assembly hashes to the id it
  // was addressed by, and only then commits the object. A mismatch is recorded
  // as a measured corruption (hash_agrees=false) and the entry is still
  // HANDLED: a corrupt object is a fact about the data, not a transient fault,
  // and stopping the drain prefix over one would wedge every session behind it.
  Result apply_object_entry(const QueueEntry& e);
  Result apply_manifest_entry(const QueueEntry& e);

  // The two loaders, fail-closed like load_sessions_locked: the JSONL tables are
  // the truth across a restart (staged chunks need no reload — they are re-fed
  // by the pusher's own object state).
  Result load_objects_locked();
  Result load_manifests_locked();

  // The judge half of the drain (P4 lane handoff). NOT mu_-held-by-caller: the
  // drain calls this WITHOUT mu_ (the apply_session_entry pattern). The judge
  // RUNS on every extraction-lane entry the drain hands it (research_note /
  // fuel) and answers its verdict. No runner window stands in this process —
  // the window orchestration, the runner spawn, is its own unit — so the
  // verdict is the measured absence, never a simulated one (G9: "judge verdicts
  // queue and drain; nothing is ever faked"), and the entry stays queued for
  // the judge window. When the runner machinery lands, this is the socket the
  // drain hands the entry to.
  void judge_entry(const QueueEntry& e, Json& verdict_out);

  void tool_write(const Json& args, Json& out);
  void tool_recall(const Json& args, Json& out);
  void tool_context(const Json& args, Json& out);
  void tool_status(Json& out);

  SvcConfig cfg_;
  store::StoreSchema schema_;

  std::mutex mu_;
  bool loaded_ = false;
  std::vector<std::string> event_lines_;   // all events/*.jsonl lines, file order
  std::set<std::string> seen_ids_;         // event ids AND claim ids (store law)
  MintState mint_;                         // id runs, monotonic within a ts second (mu_-held)
  std::vector<ClaimRow> live_;             // live claims (views-derived), fold order
  std::uint64_t t4_count_ = 0;             // claims retired/demoted/superseded
  std::size_t last_views_paths_ = 0;       // regen measurement (views-commit subject, B)
  bm25::Index index_;                      // recall/context corpus: LIVE claims only,
                                           // never widened (§8-3; svc.cpp rebuild site)
  std::map<std::string, LifecycleRow> lc_; // P14-2 browse source: every claim, ALL
                                           // states, keyed by claim_id (mu_-held)
  bm25::Index index_all_;                  // P14-2 browse-only BM25 over lc_ (§2a);
                                           // /api/claims?q reads this, recall never does
  Queue queue_;
  // [SF-2] The sessions side-table (store_root/sessions/). sess_rows_ is the
  // table in append (seq) order; sess_by_ groups row indexes per session label
  // (std::map order = label ascending, the list door's deterministic order);
  // sess_shas_ is the archived-sha set the /ingest dedupe consults so a
  // re-push stays crash-idempotent AFTER the drain moved the item out of the
  // queue. All mu_-held; loaded once in init(), grown only by the drain.
  struct SessionRow {
    std::uint64_t seq = 0;   // 1-based table position (index.jsonl line order)
    std::string ts;          // the delta's own ingest stamp (server-now law)
    std::string session;     // payload.session verbatim ("" when the pusher sent none)
    std::string sha;         // payload.sha verbatim ("" when the pusher sent none)
    std::uint64_t bytes = 0; // text byte count (the blob's size)
    std::string blob;        // store-relative path under sessions/blobs/
  };
  std::vector<SessionRow> sess_rows_;
  std::map<std::string, std::vector<std::size_t>> sess_by_;
  std::set<std::string> sess_shas_;

  // [ATT] The attachment accounts (sessions/objects.jsonl is the truth; the
  // objects themselves live at the wire's layout, sessions/objects/<2>/<hex>).
  // obj_rows_ keeps the LAST row per id so a re-measure after a re-push wins;
  // obj_held_ is the set the coverage door counts, and it holds an id only when
  // the bytes on disk hash to it — presence alone is never held-ness.
  struct ObjectRow {
    std::string hex;            // canonical 64-hex (the id, minus the "sha256:")
    std::uint64_t bytes = 0;    // declared size
    std::size_t chunks_total = 0;
    std::size_t chunks_seen = 0; // staged chunks present at measure time
    bool complete = false;       // assembled
    bool hash_agrees = false;    // sha256(assembly) == hex, measured
    std::string ts;
    std::string why;             // why not held: absent / incomplete n-of-m / mismatch
  };
  std::map<std::string, ObjectRow> obj_rows_;
  std::set<std::string> obj_held_;
  // Manifests: what each pushed session file declared. Keyed so a re-push of the
  // same declaration adds no row (idempotence lives here, not in the pusher).
  struct ManifestRow {
    std::string session;
    std::uint64_t stream_bytes = 0;
    std::string stream_sha256;
    std::size_t text_chunks = 0;
    std::size_t part = 0; // a declaration wider than one line arrives as parts
    std::size_t parts = 1;
    std::vector<std::string> attachments;
    std::string ts;
  };
  std::vector<ManifestRow> manifest_rows_;
  std::map<std::string, std::size_t> manifest_key_; // session+"\n"+sha -> row index
  WindowManager wm_;
};

} // namespace fleet::memd
