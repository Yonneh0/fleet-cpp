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
`citelint` 3/4, `engineq` 2/4.

The 4 failing cases that remain (down from 6):
- **1 citelint residue, operator call** — `citelint/every_file_cite…` runs and is down from 8 dangling cites to **2**.
  Six were retargeted to what actually carries the claim (`engine_api.h` → full `third_party/VENDORED.md:44,74`;
  `test_webhygiene.cpp` → `imagesvc.cpp:1623`; two illustrative fixture cites reworded; `board.toml` staleness →
  `src/servers/collector.cpp:1102`). The last two are `config/board.toml:70,77` citing `docs/lan.md:247` and
  `docs/serves.md:13` — a `docs/` tree this repo does not have. No in-repo target exists, deleting a cite is forbidden,
  and fabricating one is worse, so they stay red: restore the docs, authorize rewording the gitignored deployment file,
  or exclude untracked files from the walk. `handoff/lead.md` R-63.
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
`handoff/lead.md:42` makes void. Ruled 05:41Z: **replaced, not waived.** The provenance case is now
`every_spec_key_reference_resolves_to_a_spec_anchor` — every `SPEC#<key>` in the tree must resolve to a real law bullet
or H2 slug, with a floor so "scanned zero files" is red, not green. It found 8 references to two sections that have
never existed (`SPEC#studio-caching`, `SPEC#studio-editor`); all 8 retargeted to the law each comment means. `speclint`
4/4. The headings case is a membership drift-pin whose 19 names match SPEC's 19 H2s exactly.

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
⧗ gitcore library — 19 TUs / 18 headers; two safety laws (banned paths, size caps) still unpinned
○ webui conformance — deep link, syntax highlighting, sessionweb shared assets: all unbuilt (PLAN)
