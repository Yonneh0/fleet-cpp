# fleet-cpp — RULES

Operating law and the grounding document. Every turn re-reads this file before
work; every brief instantiates from it — exact commands, what to measure, where
to write, acceptance wording. State lives in the listed files or nowhere:
SPEC.md, RULES.md, PLAN.md, PROGRESS.md, BLOCKED.md, STATE.md, AGENTS.md, the
`.secrets`/`.env` shapes, `handoff/` streams. A lane that writes state into any
other file — a journal, notes, a local TODO, a scratch tracker — has started a
private memory: a drift signature. Cycle and delete.

## gates

The only gates that exist are the ones named here. A lane never writes, wraps,
aliases, or edits a check harness; unit checks are run and reported, never
promoted — promotion is a ruled edit to this file. No gate named here, no
evidence. The tiering law, uid-law, capture law, and run-record law are SPEC
`## gates`; what this section adds is the per-box instantiation. Tiers run on
the schedule that assigns them, scoped to what the unit touched — no "to be
safe" second suites.

Repo root, absolute: `C:\Projects\memory\fleet-cpp` — every command below runs
from the repo root.

- **tier 0** — every edit, seconds:
  `clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc <touched-file.cpp>`
- **tier 1** — per iteration, after push + `git pull --ff-only`, seconds:
  X1: `.\build\fleet-test.exe <substr>`. The suite rebuild on X1 is direct
  clang++ invocation; the codified X1 link door is queued work (PLAN), until
  which `build/fleet-test.exe` stands and is the door.
  NUC: `make -j8 all`, then `./build/fleet-test <substr>`; `make -j8 gate` is
  the filtered door (`FILTER=`).
- **tier 2** — once per unit, at handoff:
  X1: `.\build\fleet-test.exe`. NUC: `make -j8 gate-full`.

## instruments

An instrument reports facts, never a verdict; an instrument is blessed by
ruling, never self-made; wiring one into a gate is a gate change — a ruling.

- **speccheck** — the footprint instrument; its law and the ruled scope of its
  `## files` table live in SPEC. Build: X1 `clang++ -std=c++23 -O2 -Wall
  -Wextra src\tools\speccheck.cpp -o build\speccheck.exe`; NUC `make
  speccheck`. Run: `.\build\speccheck.exe SPEC.md` (sibling specs glob as
  `SPEC*.md`). Exit code is not a verdict. Its UNDECLARED count is the raw
  diff against the table; the ruled scope the preamble excludes is not yet
  consumed by the tool — the work teaching it that scope is queued in PLAN.
- **stalecheck** — blessed by R-M6; its description lives in SPEC `## files`.
- The suites (`citelint`, `speclint`, `webhygiene`, …) are checks, not
  instruments; they run as `.\build\fleet-test.exe <filter>` filters.

## patterns

Matchers per surface kind — `{name}` fills the row name. The kinds standing in
this project and their locators are SPEC `## surface`; what this section adds
is the matcher law: a row whose matcher reaches nothing gets a `manual:` row —
counted in the totals, cleared only by named audit coverage or a new pattern.
Unmatchable is never invisible. A new surface kind costs one pattern row here,
by dated ruling. A symbol belongs to exactly one spec; private never declared.

## endpoints

The classes standing in this project — CLOSED, PUBLIC, LOCAL-ONLY,
REFUSED-IN-WORDS — are law in SPEC `## endpoints`. No SANDBOX class stands
here (R-M5).

## commit-discipline

History and deployment mechanics are law in SPEC `## deploy` and `## versioning`
(forward-only history; ff-only deployment pulls; no out-of-band transfers; a
release refuses an uncommitted tree). What this section adds is the commit
mechanics: commit via `git commit -F <file>`; never amend; never drive-by
reformat; a commit carries only its unit's files — never `git add -A`.

## secrets

The zero-getenv law is SPEC `## stack`; the token-file law is SPEC `## deploy`
and `## endpoints`. What this section adds is the lane mechanics: values never
enter lane context — commands read the secret files directly; a lane greps key
names (`grep -q '^NAME='`), never cats values; a value surfacing in any lane
output, log, commit, or report is a defect. A missing or empty key name is a
hard blocker: BLOCKED.md, `blocked-by: operator`, action "fill NAME". The
`.secrets`/`.env` shapes in this tree are ruled by R-M3.

## operating-mode

This project runs single-session on X1 (R-M4); the lane machinery is dormant
and the file contract stands unchanged so lanes can resume without
reformatting. PLAN.md is the queue — its own header carries the position law.
PROGRESS.md: one row per feature, symbol last, so `grep '▲'` is exactly the
audit queue — `○ PLANNED · ⊘ BLOCKED · ◐ IN DEVELOPMENT · ▲ IN/PENDING AUDIT ·
⧗ IN/PENDING TESTING · ◑ PARTIAL (FIX PLANNED) · ● COMPLETE`. BLOCKED.md:
hard blockers only (recoverable by the user alone), PLAN shape plus a
`blocked-by:` line; the blocker command is re-run with the lane's own hands
first; the dependent chain gets a one-line `## blocked:` tombstone in PLAN.md.
STATE.md: grounding, 5-10 lines, untracked, read before any decision; all keys
`none` means clean start; completion or shutdown clears every key. handoff/:
one file per lane, entries headed `## <UTC> <lane>`, drained top-down, never
edited, only consumed.

Every session re-grounds before work: this file, PLAN.md head, PROGRESS.md,
and a fresh `git status` / `git rev-parse --short HEAD`. A citation that no
longer matches the tree is drift caught at its cheapest point — stop, report.
Test-first: pin the behaviour in the project's test idiom, watch it fail for
the named red, then change the entry point; new cases fold into the module's
existing test file — never a file named for the discovery. A block claim is a
measured claim: the NAME, the exact command, the failing output verbatim, and
why only the user clears it — no repro, no block. A red build is never a
blocker; red is the work itself.

## operator-decisions

A reserved decision is never funded by a lane, never answered, never waited
on: it routes to the user as a visible ask plus a STATE.md pending-request,
and the work goes around it — where no workaround exists, that is what
tombstones are for. The register: credentials, tokens, and licensing;
vendoring (R-15); irreversible or real-world-cost actions; service restarts
and boot changes; store re-initialisation; bind widening; OQ-21; the speccheck
scope line; deploy-form changes. Each stands as law where it belongs — SPEC
`## deploy` (restart authority, deploy form), SPEC `## endpoints` (one-writer),
SPEC `## entry-points` (bind), SPEC `## memory` (OQ-21), SPEC
`## project-studio` (R-15), PLAN (speccheck scope) — and nowhere else.

## rulings

Cite by id; re-proposing a ruled ruling is drift. The ledger was re-grounded
2026-12-14: the only surviving pre-recovery cite is R-M3 (cited by `.secrets`,
`.env` and `.gitignore`); it is re-issued under its existing id, R-M1/R-M2
left unnumbered — nothing in the tree cites them, and no ruling is invented to
fill a number.

- **R-M3: secrets shape** — 2026-12-14 (re-issued; first issuance untracked).
  `.secrets`/`.env` are shape-only placeholders: this tree reads zero env keys
  (SPEC `## stack`), so no `KEY=` row stands in either file; the lane mechanics
  are `## secrets` above.
- **R-M4: operating mode** — 2026-12-14. Single-session on X1; the lane
  machinery is dormant; the file contract stands unchanged so lanes resume
  without reformatting.
- **R-M5: footprint room** — 2026-12-14. SPEC's section set and its endpoint
  classes extend the orchestrator skeleton by dated ruling — the standing
  extensions are visible in SPEC itself; the room bends once, visibly, never
  per lane.
- **R-M6: instruments** — 2026-12-14. speccheck and stalecheck are the blessed
  instruments; the suite (`citelint`, `speclint`, `webhygiene`, …) is checks,
  not instruments. Wiring any of them into a gate is a gate change — a ruling.