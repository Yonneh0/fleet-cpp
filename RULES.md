# fleet-cpp — RULES

Operating law and the grounding document. Every turn re-reads this file before
work; every brief instantiates from it — exact commands, what to measure, where
to write, acceptance wording. SPEC.md says what the product **is**; RULES.md
says how work on it proceeds. State lives in the listed files or nowhere:
SPEC.md, RULES.md, PLAN.md, PROGRESS.md, BLOCKED.md, STATE.md, AGENTS.md, the
`.secrets`/`.env` shapes, `handoff/` streams. A lane that writes state into any
other file — a journal, notes, a local TODO, a scratch tracker — has started a
private memory: a drift signature. Cycle and delete.

## gates

The only gates that exist are the ones named here. A lane never writes, wraps,
aliases, or edits a check harness; unit checks are run and reported, never
promoted — promotion is a ruled edit to this file. No gate named here, no
evidence: **"not run" is a complete sentence.**

Repo root (absolute): `C:\Projects\memory\fleet-cpp` — every command below runs
from the repo root unless it names an absolute path. The box is X1 (Windows);
the compiler is `clang++` (`C:\Program Files\LLVM\bin\clang++.exe`, on PATH),
C++23. There is **no make on this box** (measured 2026-12-14); the Makefile's
doors belong to the Linux box (NUC, g++ pinned).

- **tier 0** — every edit, seconds:
  `clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc <touched-file.cpp>`
- **tier 1** — per iteration, after push + `git pull --ff-only`, seconds:
  build the suite, then `.\build\fleet-test.exe <substr>`.
  The filter is a **substring** of `suite/name`; **zero matched cases is a
  failure**. Suite rebuild on X1 is direct clang++ invocation; the codified
  link door is queued work (PLAN: "the door that links on the box the fleet
  actually builds on") — until it lands, `build/fleet-test.exe` stands and is
  the door. On NUC: `make -j8 all` then `./build/fleet-test <substr>`.
- **tier 2** — once per unit, at handoff:
  `.\build\fleet-test.exe` — full-suite run, **exit code captured on the next
  line**, totals quoted verbatim, **prediction written before the run**.
  On NUC: `make -j8 gate-full`.

Gate discipline (SPEC `## gates` is the law; this section is the command):

- **uid-law** — gate output names the user that ran it; a case whose premise is
  "the OS refuses this write" does not bind under root.
- A gate not captured is a gate not run, whatever the shell printed afterwards.
- Tiers run on the schedule that assigns them, scoped to what the unit touched
  — no "to be safe" second suites, no hour-long rebuilds of a comment change,
  no UI walks a one-line fix did not earn.
- The suite build produces `fleet-test`, not the daemon. Staleness is proven by
  binary mtime against the commits a binary must contain.
- Never stack unverified edits. Two attempts on the same build error, then stop
  and report.

## instruments

- **speccheck** — the footprint instrument (`src/tools/speccheck.cpp`, one TU,
  stdlib only). Builds: X1 `clang++ -std=c++23 -O2 -Wall -Wextra
  src\tools\speccheck.cpp -o build\speccheck.exe`; NUC `make speccheck`. Runs:
  `.\build\speccheck.exe SPEC.md` (sibling specs glob as `SPEC*.md`). Reports
  FACTS, never a verdict: MISSING (a declared path absent from the disk) and
  UNDECLARED (a tree file the table does not declare). Exit code is not a
  verdict. Its UNDECLARED count is the raw diff against the `## files` table —
  the scope the table's preamble rules out (test TUs, portability shims,
  internals owning no door) is not yet consumed by the tool; teaching it that
  ruled scope is queued work, and until it lands the count is a fact, not a
  finding list.
- **stalecheck** — the release door's staleness oracle and UTC clock
  (`src/tools/stalecheck.cpp`), compiled by `build-rel.bat`. Reports facts.
- The suites are **checks, not instruments**: `citelint`, `speclint`,
  `webhygiene` and the rest run as `.\build\fleet-test.exe <filter>` filters.
  They report; gates adjudicate.
- An instrument is blessed by ruling, never self-made; wiring one into a gate
  is a gate change — a ruling (R-M6).

## patterns

Surface kinds and their matchers — `{name}` fills the row name. A row whose
matcher reaches nothing gets a `manual:` row — counted in the totals, cleared
only by named audit coverage or a new pattern. Unmatchable is never invisible.
Kinds standing in this project (SPEC `## surface`):

- **route** — `kind | name | locator`; name is the door (`/api/...`,
  `/voice/...`, `/git/...`, `/mcp`, page names); locator is a `file::symbol`
  object anchor, or the declaring section. Door tables **are** the surface:
  `projectsvc.cpp::kDoors`, `imagesvc.cpp::k_doors`, `voicesvc.cpp::doors()`.
- **key** — config knobs and token files (`FLEET_BIND`, `FLEET_PORT`,
  `FLEET_CONFIG`, `FLEET_TOKEN_FILE`, `/etc/fleet/*.token`).
- **flag** — argv contracts (`--model1b`, `--model2b`, sessionweb argv).
- **table** — runtime data surfaces (the sessions side table; model cards are
  a weights-directory scan — no model table in this tree).
- **manual** — what no matcher reaches (the store pre-commit hook).

Public-symbol matching for `## files` is the speccheck diff itself; a symbol
belongs to exactly one spec, private never declared. A new surface kind costs
one pattern row here, by dated ruling (R-M5).

## endpoints

Classes standing in this project (SPEC `## endpoints` is the law; R-M5 records
the extension from the skeleton's CLOSED/SANDBOX/PUBLIC shape — no SANDBOX
class stands here):

- **CLOSED** — exact `/mcp`; prefix `/api/`, `/git/`, `/voice/`. Bearer token
  required; token files mode 0600 or the server **refuses to boot**. Token
  bytes never appear in logs, commits, or reports — they travel read into
  headers only. Gate: `needs_token` in `src/core/auth.cpp`.
- **PUBLIC** — static pages and assets under `web/`, served without a token so
  the token gate itself can render.
- **LOCAL-ONLY** — `sessionweb` :9333, bound 127.0.0.1 unless the unit passes
  a bind address (widening the bind is an operator decision); its own narrower
  membership-gated allowlist (`src/tools/sessionweb_policy.hpp`).
- **REFUSED-IN-WORDS** — any door that does not exist, and any hand a service
  cannot do: `code`/`message`/`hint` (the honesty quartet where the door
  carries it), never a silent 404 and never an approximation.

## commit-discipline

- History is write-once: **no revert, reset, rebase, amend, force-push, or
  reference delete, ever.** Wrong code is corrected forward by fix-units, never
  erased; a history that can be rewritten makes every ff-only tree a liar.
- Commit via `git commit -F <file>`; never amend; never drive-by reformat.
- A commit carries only its unit's files — never `git add -A`.
- The deployment tree moves only by `git pull --ff-only`, never by hand; no
  out-of-band file transfers — the tree moves only by git.
- The release doors refuse an uncommitted tree: a release version is the commit
  its code stands on.

## secrets

- **Zero-getenv** under `src/servers/` and `src/core/` (SPEC `## stack`): every
  knob arrives via argv plus one strict TOML that refuses unknown keys.
- Secrets live **outside the repo** as mode-0600 token files (`/etc/fleet/*.token`
  in deployment; the X1 dev store's token stands at
  `C:\Projects\memory\corpus-store\token`, named by its TOML). Nothing
  secret-shaped is stored in the tree or committed, now or ever.
- `.secrets` serves the DEV tree's gates; `.env` serves the deployment. Both
  are shape-only placeholders in this tree (R-M3): no key the product reads
  lives in either file. Values never enter lane context: commands read the
  files directly; a lane greps key names (`grep -q '^NAME='`), never cats
  values. A missing or empty name is a hard blocker — BLOCKED.md,
  `blocked-by: operator`, action "fill NAME".
- A value surfacing in any lane output, log, commit, or report is a defect.

## operating-mode

This project runs **single-session on X1** (measured 2026-12-14, PLAN.md head):
no lane spawns, no pinned routes. The orchestrator's file contract stands
unchanged so lanes can resume without reformatting (R-M4):

- **PLAN.md** — the queue; head is the next item; never numbered or lettered,
  position is the only order; completed items are removed, never checked off.
- **PROGRESS.md** — one row per feature, symbol last, so `grep '▲'` is exactly
  the audit queue: `○ PLANNED · ⊘ BLOCKED · ◐ IN DEVELOPMENT · ▲ IN/PENDING
  AUDIT · ⧗ IN/PENDING TESTING · ◑ PARTIAL (FIX PLANNED) · ● COMPLETE`.
- **BLOCKED.md** — hard blockers only (recoverable by the user alone), PLAN
  shape plus a `blocked-by:` line; the blocker command is re-run with the
  lane's own hands first; the dependent chain gets a one-line `## blocked:`
  tombstone in PLAN.md.
- **STATE.md** — grounding, 5-10 lines, untracked; read before any decision;
  all keys `none` means clean start; completion or shutdown clears every key.
- **handoff/** — one file per lane, that lane's stream; entries headed
  `## <UTC> <lane>`, complete enough to act on cold; drained top-down; entries
  are never edited, only consumed. Dormant while single-session; the format
  stands for resumption.

Every session re-grounds before work: this file, PLAN.md head, PROGRESS.md,
and a fresh `git status` / `git rev-parse --short HEAD`. A citation that no
longer matches the tree is drift caught at its cheapest point — stop, report.
Test-first law: pin the behaviour in the project's test idiom
(`FLEET_CASE(suite, name)`), watch it fail for the named red, then change the
entry point; new cases fold into the module's existing test file — never a file
named for the discovery. A block claim is a measured claim: the NAME, the exact
command, the failing output verbatim, and why only the user clears it — no
repro, no block. A red build is never a blocker; red is the work itself.

## operator-decisions

Reserved — never funded by a lane, never answered, never waited on; routed to
the user as a visible ask plus a STATE.md pending-request, and the work goes
around it (where no workaround exists, that is what tombstones are for):

- Credentials, tokens, licensing — including vendoring a TLS library or an
  OpenSSH pipe (R-15), and highlight.js under `web/vendor/`.
- Irreversible or real-world-cost actions; anything that restarts a service,
  changes what starts at boot, or re-initialises a store. `memoryd` is never
  signalled; the corpus store is never re-initialised or deleted.
- Bind widening (sessionweb's bind address) and any exposure change.
- OQ-21: whether `amend`/`link`/`note` join the model-submittable op matrix.
- The speccheck scope line: whether test TUs and portability shims are
  "public surface" — the ruling moves the UNDECLARED count materially.
- Deploy-form changes (e.g. user-units instead of system-units) — a ruled edit
  to SPEC `## deploy`, never a silent shape change.

## rulings

Cite by id; re-proposing a ruled ruling is drift. The ledger was re-grounded
2026-12-14: the only surviving pre-recovery cite is R-M3 (cited by `.secrets`,
`.env` and `.gitignore`); it is re-issued under its existing id and the
sequence continues from it. R-M1/R-M2 are left unnumbered — nothing in the
tree cites them, and no ruling is invented to fill a number.

- **R-M3: secrets shape** — 2026-12-14 (re-issued; first issuance untracked).
  This tree reads zero env keys; secrets live outside the repo as mode-0600
  token files; `.secrets`/`.env` are shape-only placeholders completing the
  file contract; no value is stored here or committed; a lane greps key names,
  never cats values.
- **R-M4: operating mode** — 2026-12-14. Single-session on X1; the lane
  machinery is dormant; the file contract (PLAN/PROGRESS/BLOCKED/STATE/handoff
  formats) stands unchanged so lanes resume without reformatting.
- **R-M5: footprint room** — 2026-12-14. SPEC's section set extends the
  skeleton (product/stack/entry-points/files/surface/endpoints/deploy/done,
  plus the domain sections it carries); endpoint classes extend
  CLOSED/SANDBOX/PUBLIC to CLOSED/PUBLIC/LOCAL-ONLY/REFUSED-IN-WORDS — no
  SANDBOX class stands in this project; surface kinds are
  route/key/flag/table/manual.
- **R-M6: instruments** — 2026-12-14. speccheck (footprint) and stalecheck
  (release door) are the blessed instruments; `citelint`, `speclint`,
  `webhygiene` and the rest of the suite are checks, not instruments. Wiring
  any of them into a gate is a gate change — a ruling.