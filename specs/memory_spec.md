# fleet-cpp memory system — design spec

**Status.** Recovered-and-rewritten 2026-12-10. An earlier revision of this file described
the store and its tools and nothing else; the operator rejected it — *"it looks like you
dropped your entire plan for it, and decided it was just a database system instead. missing
dream cycle prompts- everything."* This revision restores the design as the most complete
last revision it ever was, from three sources, all quoted or cited by evidence:

1. **The rev-5 plan ledger**, verbatim: the payload `2b75c806a4c1…` extracted from the
   session corpus (`session-0c23e99c`, 2026-12-04) — "Fleet memory system + MCP toolchain —
   plan (rev 5, audited and consolidated 2026-12-03T09:55Z)". Held privately with PLAN.md
   (it quotes operator rulings and names live machines); never published.
2. **The 2026-12-04 doctrine entry** (same session): the NUC-heart / UM780-fast-forward
   ruling, quoted verbatim in § 2.
3. **The shipped code at HEAD**, every symbol read this session (line cites are real).

Law for this file per operator ruling 2026-12-10: where designs changed during development,
**the most complete later revision is canonical** — earlier retirements (a backend removed,
a dependency skipped) are history, not law.

---

## 1. What the system is for

Memory gives fleet agents **persistent, provable recall**: anything an agent or a session
learns can be asserted as a *claim*, judged, folded into a *context* view, and read back by
every future agent — while the raw evidence (sessions, events) stays queryable underneath.
It is not a database with tools bolted on; it is the loop by which the fleet's learning
survives between sessions and drives later behavior (§ 7).

The three planes:

| Plane | What lives there | Where |
| --- | --- | --- |
| **Store** | git-backed event log → folded context; the claim ladder | NUC, `~/memory` |
| **Surface** | MCP tools over `/mcp`, honest JSON API, sessions side table | `memoryd :9121` |
| **Dream machinery** | ingest → extraction → judging → consolidation, run when idle or fast-forwarded | NUC always-on, UM780 toggled |

## 2. Topology — NUC is the HEART, UM780 is the FAST-FORWARD button

Doctrine, verbatim from the operator (2026-12-04):

> sessions and data should always collect on NUC; and be queued processed as it comes in;
> and UM780 can be "toggled on", to chew thru NUC's queue much faster; and enabled during
> the judge window, to handle bulk judging and dream cycles, etc

Recorded the same day into the ledger as: *"doctrine - NUC heart / UM780 fast-forward
(toggle queue-chew + judge windows + dream cycles); drain-loop socket identified;
cross-backend determinism caveat -> provenance tag + ck-3d parity cert added to ladder"*.
That ledger (docs repo) was later re-initialized and the commit is orphaned; the entry's
full text survives in the session corpus and is the source of § 2 and § 6.

Measured topology this doctrine matches: heart plateaus ~220 np4-8 on the NUC; the
fast-forward box did 1,286 extraction + 151 judge co-resident on the UM780. The toggle
mechanism is the **drain loop** (`drain_and_rewrite`) pointed at a second consumer; the
half of it shipped today is `memoryd`'s own ingest drain (§ 9 of this file's shipped list;
the UM780 socket remains wired — matrix § B).

**CAVEAT (banked in the doctrine, still law):** cross-backend extraction determinism —
CUDA fast-forward vs Vulkan-certified gold. Until the ck-3d parity cert passes
(gold records rerun through the UM780 runner build post-ck-3b), **heavy extraction stays
heart-side and the fast-forward box does judging only**. Every claim carries the
provenance tag (box + build mint) so a mix is always attributable.

## 3. The store

- **Event log first.** Every mutation is an event; the store is a git tree, so the log has
  an external, checkable identity. `memoryctl` initializes and controls it (toolchain,
  AGENTS § 2); hooks are copies of `memoryctl` — one binary, no second dialect.
- **The fold** compiles events into `views/context.md` (agents read the fold; the raw log
  answers audit). Published identity is the **fold sha**: `memory_status` reports
  "last fold sha", and byte-identical fold output is the golden gate — a fold that changes
  without its events changing is a red run (store.hpp:41,116 — fold sha is the published
  identity; the law rides there, not in prose).
- **Scopes.** Claims carry a scope; shipped: `fleet` (shared) and `prefs` (this host/agent's
  own), pinned apart by test (test_memoryd.cpp:1126-1141).
- **Sessions side table** under the store root: pushed session deltas (from
  `src/servers/session_push.cpp`, the fleet's session pusher) land in a store-managed
  table served at `/api/sessions*` — the production forensics surface. The session corpus
  is never folded as text; it is the fuel the dream machinery reads (§ 6) and the evidence
  the recall ladder answers from (rev-5 § "recall ladder": session deltas reach recall as
  claims, not as transcripts spliced into context).

## 4. The claim ladder and provenance

A claim is one asserted sentence with its quote, source (`file:` reference), scope, and
tier. Tiers (rev-5 ladder, unchanged):

| Tier | Meaning |
| --- | --- |
| T0 | raw event, unjudged |
| T1 | asserted through `memory_write` — **provenance duty**: source named, quote held |
| T2 | judged/consolidated (the dream machinery's product) |
| T3 | folded into context — what agents act on |
| T4 | golden — the record reruns bit-identical; the determinism anchors |

Lifecycle ops, shipped and pinned: `assert`, `retire`, `demote`, `disable`, `enable`,
`flag`, `unflag` (memoryd_svc.cpp event-op dispatch :799-831; the operator-applied
`lifecycle_op` at :2586 rides the same sequence; lifecycle tests
test_memoryd_lifecycle.cpp). Disable is **now, not after a fold** — a disabled claim is
gone from `memory_recall` immediately and never folded; drop is refused while a claim is
enabled (F1 ruling, rev-5 P14-1). Every op rides the same event sequence `memory_write`
uses (memoryd_svc.cpp:2581) — no out-of-band mutations.

**Provenance tags** mint box + build with every machinery-produced claim, so a CUDA-made
judgment is never silently mixed with a Vulkan-certified gold (§ 2 caveat).

## 5. MCP interface and DeepSeek Harness integration

- **Transport.** `memoryd` speaks streamable-http: `POST /mcp` is a JSON-RPC 2.0 subset —
  `initialize | tools/list | tools/call | ping` (memoryd.cpp:5; route :614). Auth: bearer
  token; the gate covers exact `/mcp`, the `/api/` prefix, and `/git/`+`/voice/` on
  fleet-control (auth.cpp:201-210). A PARSED request answers 200 with an in-body error —
  the MCP law that a protocol-level lie is worse than a refusal (memoryd.cpp:273-292).
- **The four tools** (memoryd_svc.cpp:1064-1080): `memory_write` (ops matrix above;
  success RETURNS `claim_id`), `memory_recall` (query + scope + k, live claims only,
  results carry claim_ids), `memory_context` (the budgeted fold view agents load —
  `budget` honored, scope-aware), `memory_status` (store census, fold sha, honest
  runner-dependent fields per OQ-14 ruling).
- **Two indexes, pinned apart.** `memory_recall` answers the corpus; a **separate
  browse-only index** serves `/api/claims` forensics and does include disabled claims —
  the two are separated by test, never by comment (memoryd.cpp:10, memoryd_svc.hpp:411).
- **Harness integration.** The fleet's DSH agents connect through the repo-carried bundle
  `mcp-bundles/memory`: every harness session gets
  `memory__memory_write|recall|context|status` as first-class tools. (A `mcp-bundles/control`
  bundle once rode beside it; that door — fleet-control's `/mcp` — was removed in N1,
  2026-12-11.) The folded
  `context.md` is the **replacement for the hand-maintained local.md**: the harness's
  project-context file becomes the fold's published view, so what agents believe is
  auditable down to its event (rev-5 P3/P2 contracts; hooks make the store update a
  keystroke-close operation, not a ceremony).
- **Injection is a named enemy.** The templated-prompt boundary is guarded: a
  `session_delta` payload carrying a forged `<|im_start|>system` line is refused, pinned
  by test_memoryd.cpp:2098-2100. Fuel bytes never read into the stop path (route.cpp:5).

## 6. The dream cycle — judge windows and offline consolidation

The design's beating heart, and the part the earlier version of this file dropped entirely.

**Cycle.** While the fleet sleeps (or the fast-forward box is toggled on), queued session
deltas and unjudged claims are processed in bulk:

1. **Ingest** — queued session deltas/fuel are handed to the extraction lane; claim JSONL
   lines are produced (route.hpp:8,200 — "JSONL claim line posted as the ingest payload
   text"; runner main.cpp:378-395 builds the fuel and POSTs `/ingest`).
2. **Extraction** — the engine runner (`src/runner/`, llama-aware: ingest, judge, chat
   duties) turns fuel into claims under a **templated prompt**: the prompt is assembled
   through the model's chat template, generation-prompt-terminated (route.cpp:55,
   111-142), and **the templated shape is certified, not trusted** — `--print-prompt-hex`
   dumps the fully-templated prompt (hex only, ever) for the suite smoke hook and the
   ck-3b cert (main.cpp:48,188-220; engine.hpp:33-37: template never leaks into output
   text). There are **no prose prompt strings in the tree**: the prompt *is* the claim/fuel
   JSONL under the model's template. Design decision of record.
3. **Judging** — the **judge window**: a bounded run in which judging (and, once ck-3d
   passes, heavy extraction) is bulked — on the UM780 when toggled, "enabled during the
   judge window, to handle bulk judging and dream cycles" (doctrine, § 2). For most of the
   fleet's testing **MiniCPM5 served as the ingest and judging agent** (operator,
   2026-12-10; hundreds of MiniCPM-era transcript windows across the corpus — the
   extraction/judge lanes of rev-5 P4, runner ck-3a/3b/3c).
4. **Consolidation** — judged claims land through the same `memory_write` sequence
   (§ 4), flags/demotions queue honestly ("a model may not…" — the flag path pins the
   model-submittable op matrix, OQ-21 discipline), and the next fold carries the fleet's
   new beliefs with their provenance.

The default-mode-network naming the operator uses is exact: the machinery is the fleet's
DMN — offline, associative, consolidating, always fed by the heart's queue.

**Lane briefs are recovered artifacts.** The fast-forward lanes ran under briefs like the
recovered *"You are um780-lane child p2store…"* (session corpus, 2026-12-03/04) — lane
identity + duty + throttle, no credentials. Pinned artifact status: § 9.

## 7. The RSI loop

Memory is the recursive step: agents act **through** `memory_context` (their beliefs are
the fold), sessions record what they did, `session_push` lands the deltas on the heart,
the dream machinery judges them back into claims, the fold moves, and the next agent acts
on a better world-model than the last. Nothing in the loop is manual and nothing is
invisible: every belief has an event, every event a fold, every fold a sha. The judge
window is where the fleet decides what it believes; the provenance tag is what makes that
decision auditable across boxes.

## 8. Verification ladder (the `ck-` certs)

| Cert | Statement |
| --- | --- |
| hook proof | store update through the hook binary round-trips (P2 gate) |
| fold sha identity | re-fold byte-identical; golden records never drift |
| ck-3a | runner input discipline (fuel/prompt bytes never in stop path) |
| ck-3b | templated-prompt shape certified via `--print-prompt-hex` + suite smoke |
| ck-3c | extraction/judge output discipline on the heart (Vulkan, MiniCPM era) |
| ck-3d | **cross-box parity**: gold records rerun through the UM780 runner build — or a documented tolerance. Blocks heavy extraction on the fast-forward box until it passes |
| zero-migration golden gate | P14-1: lifecycle never rewrites history; drop on DISABLED refuses |

## 9. Shipped vs designed — honest ledger (2026-12-10, measured on the pre-reset tree)

**Shipped, tested (in-tree, suite-pinned):** the four MCP tools over `/mcp` + JSON API,
token-gated; lifecycle ops; scopes; dual-index separation; fold + fold-sha status;
`/ingest` with queue drain (test_memd_drain.cpp); sessions side table + `/api/sessions*`;
runner with templated-prompt certification + `--print-prompt-hex` (ck-3b hooks);
`session_push`; `memoryctl`; `sessioncat`/`sessionweb`; `mcp-bundles/{memory,control}`;
prompt-injection guard.

**Designed, not shipped (the matrix § B rows carry these):** the live store is **empty on
the NUC today** — `~/memory` measured 0 commits, `views/context.md` fold-header-only
(2026-12-10); the 18-claims LIVE store of the rev-5 era did not survive the box reset, and
re-seeding is a D-list item. The **judge-window orchestration** (toggle protocol, window
scheduling) is doctrine + corpus, not code. The **UM780 drain-loop socket** is half-wired.
The dream-cycle **prompt pack as a first-class pinned artifact** (lane briefs + judge
brief text recovered verbatim in the corpus but not yet held in-tree or cert-pinned) is
OPEN — the shape law (§ 6.2: templated, hex-certified, no prose prompts in tree) shipped;
the concrete brief text awaiting its pin. The **ck-3d parity cert** has not run: until it
passes, extraction stays heart-side (§ 2 caveat).

*Sources of record: rev-5 ledger payload `2b75c806a4c1…` (private copy beside PLAN.md;
re-derivable on X1 as `Get-FileHash -Algorithm SHA256 plan-history\rev5-2026-12-03-ledger.md`,
prefix `2b75c806a4c1` matched 2026-12-11); doctrine window, `session-0c23e99c`;
code cites above, all read 2026-12-10.*
