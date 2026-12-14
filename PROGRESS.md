# PROGRESS — fleet-cpp

One row per feature. ○ PLANNED · ⊘ BLOCKED · ◐ IN DEVELOPMENT · ▲ IN/PENDING AUDIT · ⧗ IN/PENDING TESTING · ◑ PARTIAL (FIX PLANNED) · ● COMPLETE

Basis is measurement on X1 (`clang++ 20.1.8 -std=c++23`, the compiler SPEC:20 pins). **No row is `●` yet.** Nothing is
⊘ BLOCKED: where a case needs a library this box cannot build, that is named as a box limit with its repro.

## gate figures, measured on X1

| run | cases | pass | fail | log |
|---|---|---|---|---|
| first, 04:15Z | 1,123 | 1,107 | 16 | `build/suite_x1_first.log` |
| second, 04:47Z | 1,123 | **1,115** | **8** | `build/suite_x1_second.log` |
| third, 05:15Z | 1,124 | **1,118** | **6** | `build/suite_x1_third.log` |

What moved, each by measurement: `memoryctl/init_*` ×4 → green once `build/memoryctl.exe` existed; `tts/*` ×4 → green
once `build/libfleet-tts.so` (2,272,256 B) built from the vendored CPU path — on Windows that needed the **C** driver
for `ggml-cpu/arch/x86/quants.c` and explicit `/EXPORT` entries, because ELF default visibility exports everything and
a PE exports nothing; then both crashing lints were repaired and the orphan guard's blind spot closed (+1 case from the
new standing-switch pin).

The 05:15Z full-run figure is **stale**: since it, `speclint` went 2/4 → **4/4** (the two voided-law cases replaced, see
below) and `imgsvc` 32 → **36** (the switch-refusal narrowing plus a pickup-time TOCTOU case). A fresh full-run gate
figure is pending operator OK — filtered runs only until then. Current filtered state: `imgsvc` 36/36, `speclint` 4/4,
`citelint` **4/4** (2026-12-14, measured on the NUC), `engineq` 2/4.

The failing cases that remain (down from 6; citelint resolved 2026-12-14, below):
- ~~**1 citelint residue**~~ — **resolved at the gate 2026-12-14** (NUC, commits 8394cb5 + 28d2282). Measured: the red
  came from PROGRESS.md's own record of the absences — cite grammar in the ledger's prose — five findings, all
  "resolves to no tracked file"; `config/board.toml` is gitignored, so the git authority never scans it. The ledger now
  names the absences in prose, not cite grammar; `citelint` is 4/4 from the repo root (243 files, git authority) and
  red naming "scanned zero files" from `build/`, per the unit's done law. The operator question survives as a record,
  not a gate: whether the `docs/` tree this repo does not have gets restored, or the gitignored deployment file's cites
  get reworded. `handoff/lead.md` R-63.
- **1 instrument fault** — the page-link case resolves bare literals against a host that never receives them:
  `web/common.js:1588-1589` prefixes every nav href with `OLS_FLEET_ORIGIN`, which `web/sessions.html:208-209` sets to
  `:9120`, and `sessionweb_policy.hpp:53` serves the three assets the forensics page asks for. My earlier "7 dead links"
  was **my error**, corrected here rather than left in the ledger. (The two crashing lints and the orphan guard's blind
  spot are fixed and proven in both directions.)
- **2 box limit** — `engineq/*` need `build/libfleet-engine.*`. The blocker was never Vulkan alone: the vendored flat
  `ggml` had never been fetched. It is in the tree now (2,511 files at `5db9ef678…`, `.pin` written), and what remains is
  a port — 241 sd TUs + 371 ggml TUs, no `SDC_VULKAN` guards, no `make`/`cmake` on X1.

Resolved this pass: **speclint's two voided-law cases.** The closed-ordered-H2 demand and the "one provenance label per
top-level bullet" case both came from `RULES.md` R-15, which the operator deleted and the quarantine at
`handoff/lead.md` line 42 makes void. Ruled 05:41Z: **replaced, not waived.** The provenance case is now
`every_spec_key_reference_resolves_to_a_spec_anchor` — every `SPEC#<key>` in the tree must resolve to a real law bullet
or H2 slug, with a floor so "scanned zero files" is red, not green. It found 8 references to two sections that have
never existed (the `studio-caching` and `studio-editor` keys); all 8 retargeted to the law each comment means. `speclint`
4/4. The headings case is a membership drift-pin whose 19 names match SPEC's 19 H2s exactly.

## NUC release-door test + citelint unit — measured 2026-12-14

**build-rel.sh on the NUC** (Ubuntu 26.10, g++ 15.3.0, make 4.4.1, wired route): the first full run built 8 of 11
targets — `fleet-control`, `fleet-webd`, `fleet-probe` each answered "make: *** No rule to make target": the door
asked by artifact names while the Makefile's phony targets are `control`, `webd`, `probe`. Fixed in the open (87a8a97).
Rerun: **11/11**, artifacts under `Release/linux-x86_64` + tar.gz + SHA256SUMS + build-info; `sessioncat --version`
states `87a8a97… 2026-12-14T02:07:02Z` — the hash is in the binary. Incremental law proven: a no-change third pass
recompiled nothing but the stamp TU (five stamp recompiles, one per make invocation that re-stamps; every other binary
relinked or skipped). Dirty-tree refusal proven: a touched `src/` file exits 1 naming the line, tree restored. The NUC
branch's `install` target (operator law 2026-12-13, commit 0e29dc1 there) merged into master whole (092ec6b) and proven
staged: `make install DESTDIR=…` laid eight binaries + the web tree, nothing touched under /usr/local.

**citelint unit** (PLAN.md's first queue item; 8394cb5 + 28d2282): the scan set now attests itself — a named
known-absent allow-list (`specs`), a finding for every other non-directory root, a finding for every existing root
that yields zero files, the authority printed with its count (`git ls-files`, 243 files from the repo root),
`skip_permission_denied` gone from the walk and both speclint walks, and the walk sweeps top-level .md so both
authorities lint the same tree. Measured both directions: repo root → 4/4 green; `build/` → red naming "scanned zero
files" plus the missing roots. The speclint heading pin named the `versioning` section (the version law, chosen work):
the list is 20, speclint 4/4. One fault seen and NOT fixed (queue discipline — it is another case): the web-orphan
case throws on a wrong cwd instead of reporting a finding, the same class this unit closed for the cite case.

## sessions tree recovery — measured on X1 (2026-12-13)

`sessioncat tree` restores the whole OLS tree at any date in one command:

    sessioncat tree <corpus> --as-of DATE|EPOCHMS --out DIR --root PROJDIR [--root PROJDIR ...]
                     [--staging DIR] [--cache FILE] [--rebuild-cache] [--report FILE]

Filtering is resolved-path-under-project-roots (rename-safe across
api-server → imagegen → open-local-services): reads, writes, and edits are matched by schema
(read = tool/result meta lines; write/edit = tool/call args), relative paths resolve against the
session's `cwd`, replay is chronological (`time, seq, prov`) with a `time ≤ as-of` cutoff.

Two defects found and fixed on 2026-12-13, both measured:

1. **Worktree lineage was dropped.** Development happened in `gt-*` worktrees under
   `C:\Projects\TEMP`; a directory-prefix filter discarded that history, so a file worked on
   there and only tail-read in the project root recovered as a fragment (`src/TlsLayer.cpp`
   came back as 551 blank lines plus a mid-struct tail). Fix: `--staging DIR` lets worktree
   events join the `<rel...>` lineage, but only when that top-level directory already stands
   under a root — staging enriches known lineages, it never invents one.
2. **No anchor.** Forward replay from empty meant one missed edit could corrupt everything
   after it. Fix: when a file has a FULL read (its lines are exactly 1..totalLines), replay
   starts at the most recent one — that read is observed disk truth; the history before it
   is discarded. Missed edits after the anchor stay honestly reported.

Full corpus (485 sessions, 2026-10-10 → 2026-11-30 UTC), measured:

| run | events | files | files_with_gaps | missed edits | anchored |
|---|---|---|---|---|---|
| 2026-12-31, anchored + staging | 43,340 | 1,895 | 206 | 1,785 | 359 |
| 2026-12-31, anchored, no staging | 43,092 | 1,889 | 204 | 1,759 | 355 |
| 2026-12-31, pre-anchor baseline | 43,055 | 1,889 | 278 | 3,158 | — |
| 2026-11-01, anchored + staging | 43,340 / 15,217 after cutoff | 1,676 | 141 | 1,226 | 234 |

The remaining gaps are real and post-anchor: evidence genuinely absent from the corpus
(truncated sessions, state predating the corpus window). The report lists them (capped at
4,096). `src/TlsLayer.cpp` now restores whole (25,492 B, terminating `} // namespace ols`).
The recover pin suite stayed 11/11 green through every change. `--cache` writes the
extracted event stream once (166 MB); warm re-runs take 12 s against 27 s cold, and the
report is byte-identical cold vs warm.

Note: `handoff/lead.md` — cited above at R-63 and R-15 — does not exist on this machine; the
ledger went with the `.git` deletion. Those cites dangle until the ledger is restored.

## session forensics — recovery audit, 2026-12-13

Measured over the reference corpus the operator supplied: **485 files, 847,910 events, 0 parse
errors, 2 salvaged lines**. The census is what drove this pass — it is a count of what the files
actually hold, not of what the tools claimed to read.

**The conversation surface rendered 4 of the 54 event types the files carry** (38% of events). The
classes it never looked at are where the recoverable data lives: `system/message` (598 — the system
prompts), `todo/write` (536 — the plans), `goal/change` (378), `compaction/summary` (885 — context
that exists nowhere else, because the events it summarises were pruned), `approval/asked` +
`approval/decided` (75 + 75 — the question/answer pairs), `agent/inbox/spliced` (24,210 injected
instructions), `session/title-llm-request` (135, which carries a second system prompt), plus
titles, models, commands, deliverables, working-directory changes and states. Content items were
filtered to `type == "text"`, which discarded **115,324 reasoning items of 135,983** assistant
items and **every one of the 564 image items**.

Fixed, each pinned by a case in `src/tests/test_sessioncat_recoverall.cpp` (session suite now
**66/66**, up from 53):

* `detail` classifies ~30 event types and reports **coverage** — every event type counted, every
  type rendered marked, and the counted-but-unrendered remainder published per type. A surface that
  renders a subset and says nothing tells a lie of omission.
* reasoning, images, plans, goals, Q&A (paired on both roads, **including questions nobody
  answered**), compaction summaries with their paired prune evidence, and the session header's own
  `version` / `agentPreset` / `isSeeded` fields.
* Images are **references** (`attachmentId` + mediaType + bytes + dimensions); the pixels live in
  the harness attachment store. The surface says `bytes_in_session_file: false` rather than
  implying it recovered an image it cannot show.
* `cap_utf8` never splits a UTF-8 sequence — half a character is invalid UTF-8 and one invalid byte
  poisons the whole document downstream.
* **Byte-faithful output.** The `--out` road opened its stream in text mode, so every artifact
  carried CRLF row endings on Windows and LF elsewhere — the same index of the same corpus was not
  byte-reproducible. Same defect in the quarantine sidecar (the payload beside it was already
  binary, which is the worst of both). Both are binary now, `main()` sets stdout binary like
  `zstdcat` already did, and the pin asserts CR-free output plus stdout/file byte equality.
* **`dump`** — one command for the whole session: `events.jsonl` verbatim (no BOM strip, no salvage,
  no re-encode; the manifest's hash is the hash of those bytes), `transcript.txt` uncapped and
  chronological, `manifest.json` with per-type counts and the salvage/BOM notes. Refuses a
  destination inside the session file's own directory, modes 0700/0600 like the quarantine.
* `index`/`search`/`inventory`/`stitch`/`recover` now accept a **single session file** as the root,
  not only a directory — the operator's workflow is "this file, or these few".
* `--since YYYY-MM-DD` is the first millisecond of that day (it was landing 999 ms inside it).

**Two reporting lies, both from the same silence.** A numbered read cannot see three things a
byte-exact claim needs, and `ok` said nothing about any of them: whether the original's last line
was terminated, which line-ending profile the file had, and whether a BOM was present. Measured: a
167-byte file ending **without** a newline was recovered as 168 bytes and reported `ok`. Worse, one
target had exactly one piece of evidence — a read of 70 lines whose `data.meta.totalLines` said
**84** — and both roads reconstructed 70 and reported `ok`, because the gap test only looked as high
as the highest line in hand. `FidelityNote` now travels with every stitch/recover report
(`assumes_final_newline`, `line_endings`, `crlf_lines`, `held_through_line`, `declared_total_lines`,
`missing_tail_lines`, and the hash of the reconstruction **minus** its final byte, so an operator
holding a known hash gets a decisive answer either way), the gap scan runs to the declared length,
and that 70-of-84 case now reports `gaps` with `71..84` named and refuses the write.

The two road-specific emitters of the detail shape (CLI and the web door) are gone: both doors call
one serializer, and `--full` / `?full=1` lift the caps, so the preview road and the recovery road
are the same code differing only in how much of the file they may show.

Cross-implementation check: frames produced by an independent encoder (libarchive's zstd) decode
through the vendored decoder byte-for-byte, at 1 kB / 100 kB / 400 kB / 1 MB. Every recovered text
item across a 10-file sample (475 items) is byte-identical to a source item — no codepage round
trip anywhere on the path.

Vendor note so nobody re-runs this: three files under `third_party/zstd` (`lib/zstd.h`,
`lib/common/compiler.h`, `lib/common/xxhash.h`) no longer match `SHA256SUMS.txt`. The difference is
auto-formatting; the only carryable consequence is that the checksum file no longer describes the
vendored tree.

## session pusher attachments — audit and fix, 2026-12-13

The pusher's job was to ship the session trees. The audit's demand: ship what those trees **point
at**, and make the receiving end able to say what it holds. Measured first, over the reference corpus
the operator supplied (485 files, 847,910 events): **649 image references, 517 unique attachment ids,
140,543,906 unique bytes** (191,628,138 counting repeats), 283 png / 233 jpeg / 1 webp, largest
single object **2,783,763 B = 227 wire chunks** at the 12 KiB chunk bound.

**Not one referenced byte was ever shipped, and neither end could say so.** The attachment store was
never a root of the walk, so the ids travelled inside session text and the objects stayed home.
Cross-checked against the harness attachment store on the box that runs the pusher: **0 of the 517
corpus ids present**, verified both by key and by hashing the stored bytes; meanwhile that store held
**192 objects / 29,361,907 B** that no corpus file references. The two populations are disjoint — a
corpus re-spool could never have completed, and a local push was backing up data no session asked
for. An `ok` in the log meant the text arrived, which was true, and nothing about the backup.

**One header, both ends** (`src/servers/session_wire.hpp`, `fleet::wire`): chunk envelope, manifest,
and the accounting shape are compiled into the pusher and the daemon together, so the wire cannot
drift between builds. Chunk bound 12,288 raw bytes → exactly 16,384 base64 chars, which is the
daemon's own `max_text_bytes` — the envelope is sized to the receiver's law, not to convenience.
Object cap 64 MiB, 512 references per manifest part.

The first probe of the wire caught a bug that would have eaten every count: a parsed decimal lands in
Json's **Int64** slot while `as_uint64()` reads the **UInt64** slot and answers `0`. A chunk ordinal of
0, or a total of 0, is an object that never completes and never complains. Every integer on the wire
now goes through one reader (`wire::json_uint`), pinned by a case that asserts the broken read *is*
broken.

Pusher (`--attachments-root`, `--att-state`, `--no-attachments`, `--no-default-roots`): one walk with
one predicate and one reparse/cycle law for both trees (session names, and a 64-lowercase-hex object
name law over the store); references scanned from the **decoded** bytes on every tick a file is read
and merged into the run's set, so a file that completes mid-run still declares everything it named;
manifests post only once the file's text is fully pushed, and more than 512 ids become numbered parts,
never a truncated list. The objects lane runs after the text lane: missing ids counted **and named**;
present ones verified by local sha256 **before a single chunk leaves** (mismatch is a loud log line and
no push); resume at the recorded offset; fresh files deferred; per-tick line
`referenced=… present_locally=… sent_now=… missing_locally=… unreadable_or_hash_mismatch=… deferred_fresh=…`.

Daemon (`/ingest` now takes `session_object` and `session_manifest`): the same validation quartet as
`session_delta` — shape, size against the runtime `max_text_bytes`, session label law, payload-sha
dedupe. Chunks stage at `sessions/objects/.staging/<hex>/<n>` by temp+rename, and the staged count is
**measured from the directory**, never inferred from the ordinal just accepted; a partial object has no
JSONL row at all, because traffic is not a terminal fact. On the last chunk the pieces are assembled,
hashed and compared to the id: agree → object written, staging removed, row `complete:true,
hash_agrees:true`; disagree → the staging directory moves to `objects/.corrupt/<hex>` (evidence kept,
out of the accepted path), the row says `hash_agrees:false` with a why, and **the entry is still
handled** — one corrupt blob must not wedge everything queued behind it. `GET /api/sessions/coverage`
is the answer to "what do we actually have": per session the manifest, or the sentence *completeness
is UNKNOWN*; text declared against held; per attachment held / bytes / chunks / hash_agrees / why.
Held-ness is **re-measured at load against the file**, so a row claiming complete over an object that
was deleted reports `absent from disk` instead of reporting a backup.

New cases: `attwire` 11 + `attach` 6 = **17** (canonical base64 vectors and strict refusals including a
non-zero residue; the two Json slots; chunk arithmetic including 2,783,763 → 227; an ordinal-aware
stream hash so identical repeated chunks dedupe instead of colliding; the reference scan against the
TypeScript source that mentions `attachmentId` in prose and must not count; object commit, corrupt,
partial-count, restart-re-measure and door-refusal; manifest parts union and a repost that adds
nothing). Suite with the sessions surface: **39/39**. Sessioncat suite unchanged: **66/66**.

Live against real data, both rebuilt binaries, receiver on loopback:

* Two real sessions (103,141 B and 238,083 B compressed) → 25 and 53 text chunks, one reference each;
  their real objects **912,737 B in 75 chunks** and **76,156 B in 7 chunks** arrived and are
  **SHA256-identical to their source files**. The door: both held, `hash_agrees:true`,
  `attachments_missing:0`.
* One real corpus session (40,967,726 B of text, five ticks): mid-transfer the door said
  `completeness is UNKNOWN, not complete`; on completion the manifest landed and the door named the one
  referenced object **absent: "no chunk of this object has ever arrived"** — the exact fact the old
  pusher hid behind `ok`, and the pusher's own line said `missing_locally=1` with the id.
* Drain cadence measured: 64 entries per 5 s tick, **≤768 entries/min**. Nothing is lost (the queue is
  disk-resident), but a corpus-scale re-spool of 847,910 events is an ~18 h restore, and that number
  belongs to anyone planning one.

**Found, named, deliberately not fixed here:**

* **The whole-decode bound starves the largest sessions.** `kMaxCompressedFile` (16 MiB, on-disk)
  bounds a whole-file decode, and an oversize file is skipped *every tick forever* with offsets never
  advancing. Measured: 3 of 485 corpus files (74,502,011 B, largest 29,479,353) and 4 of 360 sessions
  on the pusher's own box (106,913,681 B, largest 42,598,329) are unpushable today. Raising the number
  would remove the only thing bounding the process's memory; the real fix is a streaming decode with a
  running hash and a manifest posted at completion (PLAN).
* **Blob keys are 48-bit.** Session blobs are named by sha256-12 of the chunk and an existing name
  short-circuits the write without comparing content, so a collision keeps the first payload and
  silently drops the second. Low probability, silent failure — the attachment lane hash-verifies
  because this lane proved what an unverified write is worth.
* **The root law is append-only with compiled-in defaults**, proven live: pointing `--root` at one
  directory still walked the compiled-in tree (a scoped run pushed 12 sessions before it was stopped).
  `--no-default-roots` now clears both default lists at the point it appears and changes nothing when
  absent; whether a public repo should carry one host's paths as its defaults is a decision the repo
  should make on purpose, not inherit.
* **Per-tick text-cap boundaries re-chunk the residual.** The corpus session above declared 2,501
  chunks while the store holds 2,504. Coverage publishes both counts so the mismatch is visible instead
  of silent; the extra chunk per boundary is pre-existing text-lane behaviour.
* **Two thirds of the corpus is invisible to the walk.** The session file law is `session*.jsonl.zstd`
  and the corpus holds `<uuid>.v4.jsonl.zstd` for **333 of its 485 files** — never walked, never
  logged, not even as a skip. The same archive read by name-matching files ships 152 of 485; a tree
  whose names the law does not cover produces silence, which is the failure mode this whole pass is
  about. Either the law widens or the walk reports what it declined to consider.

## consolidated sessions in the forensics page — and what the store really holds, 2026-12-13

The point of pushing a session is that it is readable afterwards. It was not: `sessionweb` served
`.zstd` files under a corpus root, and `memoryd`'s consolidated store — the thing the pusher exists
to fill — had no reader outside the daemon's own doors. A read-side header, three doors and one
full-corpus run later, the same page serves both, and the run surfaced a defect worth more than the
wiring.

* **Read surface:** `tools/store_sessions.hpp` reads the store's three tables
  (`sessions/index.jsonl`, `manifests.jsonl`, `objects.jsonl`) and the payload trees beside them. A
  reader, not a second writer, and it asks `session_wire.hpp` where an object lives rather than
  repeating the fan-out.
* **Two doors, one renderer:** `GET /api/store/sessions` lists every consolidated session with held
  against declared; `GET /api/store/sessions/detail?session=<label>` rebuilds the transcript from
  its chunks and answers through `parse_session_detail_text` → `detail_to_json` — the same
  serializer the CLI and the `?file=` door use, so a session cannot look different depending on
  which half of the system holds its bytes. `--store <root>` turns them on; without it they answer
  503 with that sentence rather than an empty list, which is a different fact.
* **Held-ness is measured, never granted:** an attachment a row calls complete but the disk does not
  have answers `held:false`, contradiction in `notes`; a chunk whose bytes do not hash to the sha its
  row recorded **refuses** the assembly by name. `GET /api/store/sessions/verify?session=` hashes a
  rebuilt transcript against the stream sha the pusher declared — the only check that separates "I
  hold the declared byte count" from "I hold the declared content". Paid per session, never in a list.
* **Two roads, byte-identical:** on the reference corpus a consolidated session and the file it came
  from return the same document from the two doors, apart from `file` (label vs path) — measured, and
  pinned by `storesess/text_road_matches_file_road`. Suite: **187/187** (9 new).

**Consolidation, measured end to end.** 485 corpus files plus 2 control sessions, 673,708,418 B
compressed, through one daemon into a fresh store: **487 of 487 declared, 151,313 index rows,
2,472,779,155 B held, 0 malformed rows**, 53 passes in 1,799 s, queue drained between passes
(`drain_batch=2048`, `drain_interval_ms=500` — `Queue::drain_and_rewrite` rewrites the whole queue
file every tick, so a deep queue is quadratic and consolidation must be flow-controlled). Three
pusher bounds had to leave their defaults, and each is now a flag that logs what it overrode:
`--loose-names` (333 of 485 files wear a name the old law never walked), `--max-compressed-file`
(3 files exceed 16 MiB), `--max-run-bytes` and `--max-decode-bytes` (the decoder refused 6 files at
its compiled 64 MiB bound — every tick, forever, which is silent starvation wearing a new hat).

**The defect: identical chunk text destroys content.** `apply_session_entry` dedupes on a global set
of chunk hashes (`memoryd_svc.cpp:3415`) and the wire carries no positional identity
(`payload:{text, session, sha}`), so two chunks whose text is identical collapse into one: no blob,
no row — and the pusher advances on *accepted-or-dedup-skip*, so nothing comes back for it. Measured
on the final store: **418 of 487 sessions are byte-identical to the file they were pushed from; 67
are not, 7,815,177 B short in total** (three independent measurements agree: the door, an out-of-tree
Python reader, and held-vs-declared arithmetic). In **all 67** the declared stream sha equals the
**source** hash and never the assembly's — the declaration is right, the store lost bytes. 54 of the
67 shortfalls are exact multiples of the 16,384-byte chunk: whole chunks, gone.
**Not fixed, deliberately.** The fix is positional identity on the wire — a per-chunk key the sender
mints (its stream offset), deduped at ingest and at apply in place of content identity, with blob
writes keyed by full sha256 so a 48-bit collision cannot substitute another chunk's bytes either.
That changes the wire format and implies re-pushing the corpus, so it is a decision, not a refactor.
Until it lands, `/api/store/sessions/verify` is the only honest completeness answer, and the list's
`covers_declared` says "arithmetic" in its own name — its first version compared chunk *counts* and
called a session 114,689 bytes short of its own content "complete".

## rows

⧗ board — machine panel, memory hop, open-models cards, network panel, log on :9120 — **running** on X1
⧗ project studio doors — 63 doors (26 GET / 37 POST), announced by the daemon at boot
⧗ project studio git wire — smart-HTTP doors mounted; response-side streaming is a named gap (PLAN)
◐ image studio doors — 29 doors; container law agrees in SPEC, header and code; `run-inherits-page-switch` is being
  implemented so the standing switches reach the engine (law restored, not weakened)
◐ image engine seam — refusal now writes its sentence to the caller; library unbuilt (no Vulkan SDK on X1)
● voice studio tts seam — 8/8 cases green against a library built on this box
⧗ voice studio doors — doors answer; synthesis awaits named models
⧗ memory store, mcp memory surface, sessions forensics — tree recovery landed and measured above, memoryctl cli
● session pusher attachments — wire shared with the daemon, objects hash-verified end to end, coverage
  door answers "what do we have": 39/39; whole-decode bound and 48-bit blob keys named above
⧗ gitcore library — 19 TUs / 18 headers; two safety laws (banned paths, size caps) still unpinned
○ webui conformance — deep link, syntax highlighting, sessionweb shared assets: all unbuilt (PLAN)
◐ consolidated sessions readable in the forensics page — `--store`, three doors, one renderer,
  per-session hash verify; the chunk-dedupe hole (67 of 487, 7,815,177 B) is named and unfixed
