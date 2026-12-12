# Conformance matrix — the gap register (all subsystems)

The single register of incomplete features, fleet-wide. A feature is incomplete if and only if
it has a row here (or an X/P/C status in §A). Each subsystem spec points at its section; specs
carry the prose, this file carries the truth of what is missing. Legend as in the old meter:
X absent · P present-but-partial · C consolidated/renamed · S shipped.

Provenance of §A: the original sf4 matrix (2026-12-06) died with the memory lane; rebuilt
2026-12-10 from the spec §11 door map (`specs/project_studio_spec.md` §11)
against the shipped table, re-measured 2026-12-11. §B–§F folded from the retired
meter (PROGRESS.md) and the door tables, measured 2026-12-11.

## Gates, stated honestly
Newest measured full-suite run, and the first green this tree has had: **builder Tier 2 on the gate
box at `8ad2f7b`, 2026-12-11 22:41:23Z → 22:41:43Z — `git pull --ff-only` rc 0 with porcelain empty,
`make -j8 gate FILTER=citelint` rc 0 reporting 2 cases, 2 pass, 0 fail and no `cite-lint:` line,
then `make -j8 all memoryd control engine tts memoryctl` rc 0, then full Tier 2 rc 0 with
`"totals": {"cases": 1060, "pass": 1060, "fail": 0}` and `"ok": true`.** The census prediction held
exactly: 1067 line-start `FLEET_CASE(` definitions minus the 7 `probe, win_*` cases behind
`#ifdef _WIN32` at `src/tests/test_probe.cpp:496` (`:498, :522, :533, :543, :560, :570, :604`)
= **1060** executing on Linux. That figure was written into the plan and the commit messages before
the run, then measured — which is the only reason the number means anything.
This retires the standing sentence that no full-suite green run exists. It was true through the two
runs recorded below; it was falsified once by our own `08a3d41`, whose two-line deletion in
`web/common.js` pushed the cite at `web/index.html:172` past the end of that file, and citelint could
not see a sibling defect in the same class because the lint fails only on cites that resolve nowhere
or beyond end of file — never on a cite that is in range and lines off. A measurement has now replaced
the sentence, so it is gone.
**Green is claimed at `8ad2f7b` and nowhere later.** The batch that records it lands docs-only commits
on top of that commit, so the next Tier 2 re-verifies; and this batch applied its own standing rule —
any change that alters a file's length re-greps the line cites pointing into it — which caught a live
defect: `src/tests/test_cite_lint.cpp:181` cited `conformance_matrix.md:282` for the last-revision
quant-law row that is at **:362** in this file, in range and therefore invisible to the very lint the
test is about. Re-pointed in this unit.
Previous run, same box: **Tier 2 at `e46576f`, 21:35-21:41Z — `cases 1059, pass 1058, fail 1`,
`"ok": false`.** The single failure was `citelint`, named by the only `cite-lint:` line in the suite
stderr: `config/webd.toml: cite config/memoryd.toml resolves to no tracked file`. That is the
untracked-file class — a target gitignored at `.gitignore:9` that resolves on the edit box, where the
deployed file sits on disk, and fails on a clean clone. `d3a475a` re-pointed it to
`config/memoryd.example.toml`, and the green run above is what verifies that repair.
Previous run again: **Tier 2 at `e42a414`, fresh clone, 21:03-21:04Z — `cases 1059, pass 1050,
fail 9`, `"ok": false`.** Six of the nine were gate composition rather than code faults: `make all`
builds neither `memoryctl` nor the dlopen'd engine libraries those cases drive, which is why the
recorded full-suite command names `all memoryd control engine tts memoryctl` before `./build/fleet-test`.
The box rebooted at 21:06Z and `/tmp` went with it, so two of the nine are unrecoverable. The first
build on that fresh clone stopped at `src/tts/seam.hpp:9` because `third_party/qwen3-tts.cpp` is
gitignored and absent; it was reproduced on the gate box at the pin recorded in its `.pin`, with
nothing transferred between boxes. Records describing **1058/1058 `ok:true`**, or a census of 1065,
describe no tree this repository can reproduce: their anchors resolve nowhere in this history, and
they stand here only as the audit trail of what was claimed, pending removal of those dead anchors.
Previous record: **1056/1056, `ok:true`, exit 0 — lead-run Tier-2 of batch B11
(door-doctrine pin + census ledger) on the batch tree (2026-12-11),
tree sha-matched on all batch files; executed total matches the census arithmetic exactly** — witness method:
the case census measures 1063 `FLEET_CASE` definitions at the B11 tree (line-start definitions only
via `git grep -cE '^FLEET_CASE('`; the raw `-o` count reads 1067 — 4 comment mentions, the four
projectsvc test headers), and 7 `win_*` probe cases sit behind `#ifdef _WIN32` at
`src/tests/test_probe.cpp:496`, so the Linux gate executes 1063 − 7 = 1056, matching the suite
JSON exactly (`cases 1056, pass 1056, fail 0`). The +3 over the 1053 record is B8's two
cases (the `httpsrv` shutdown canary + the `webhygiene` body-cap pin) plus B11's one case
(`webhygiene/every_door_path_the_pages_call_resolves_against_the_server_route_tables`,
`src/tests/test_webhygiene.cpp`), no platform guard. Witnessed this unit: every shipped file
md5-matched X1↔NUC; Tier-1 filters webhygiene 4/4, citelint 2/2 (implementer runs; the Tier-2
above is the lead's).
Previous record: **1053/1053, `ok:true`, exit 0 — lead-run Tier-2 of batch B7
(content-anchor final attempt reverted inert + webhygiene suite + shutdown-race hardening +
ledger custody) on the batch tree (2026-12-11), sha-matched on all batch files** — witness method:
the case census measures 1060 `FLEET_CASE` definitions (line-start definitions only
via `git grep -cE '^FLEET_CASE('`; the raw `-o` count reads 1064 — 4 comment mentions, the four
projectsvc test headers), and 7 `win_*` probe cases sit behind `#ifdef _WIN32` at
`src/tests/test_probe.cpp:496`, so the Linux gate executes 1060 − 7 = 1053, matching the suite
JSON exactly. The +2 over the 1051 record is suite `webhygiene` 2 cases
(`src/tests/test_webhygiene.cpp`), no platform guard. Cold build rc 0; 7/7 batch
files sha-matched X1↔NUC; witnessed filters webhygiene 2/2, citelint 2/2, builds 13/13,
buildhygiene 2/2. Witness-phrasing note, going forward: a gate row claims "tree sha-matched on all batch files; executed total matches the census arithmetic exactly" — the stronger "byte-identical" claim is not asserted, since the repo's history of ahead-of-HEAD binaries makes it unwitnessable.
B8 note (no new gate number claimed): the two cases batch B8 adds — `httpsrv/stop_joins_an_inflight_handler_before_returning` (`src/tests/test_http_server.cpp`, the shutdown canary) and `webhygiene/the_client_body_cap_matches_the_server_transport_cap` (`src/tests/test_webhygiene.cpp`, the body-cap pin) — are in the tree but no recorded full-suite gate covers them yet; the record above is the gate of the tree it ran on, and it moves with the next recorded Tier-2. Census measured at this tree 2026-12-11: 1062 line-start `FLEET_CASE` definitions (raw `-o` 1066 — the same 4 comment mentions), 7 `win_*` behind `#ifdef _WIN32`, so 1055 execute on Linux (1062 − 7).
B11 note (supersedes the B8 note above): the two cases B8 named — the `httpsrv` shutdown canary
and the `webhygiene` body-cap pin — and B11's own case
(`webhygiene/every_door_path_the_pages_call_resolves_against_the_server_route_tables`) are all
inside the gated 1056 total recorded at the top of this section (lead-run Tier-2 of batch B11,
exit 0, `cases 1056, pass 1056, fail 0`); the B8 note's "no recorded full-suite gate covers them
yet" no longer stands. Census at the B11 tree: 1063 line-start `FLEET_CASE` definitions (raw `-o`
1067 — the same 4 comment mentions), 7 `win_*` behind `#ifdef _WIN32`, so 1056 execute on Linux
(1063 − 7).
F0 note (2026-12-11): at the F0 tree the census measured **1065** line-start `FLEET_CASE` definitions
(`grep -rho '^FLEET_CASE' src/tests/*.cpp | wc -l`), of which 7 sat behind `#ifdef _WIN32` —
`FLEET_CASE(probe, win_…)` measured 7 hits at `src/tests/test_probe.cpp:498, 522, 533, 543, 560,
570, 604` under the `#ifdef` at `:496`; this note's earlier claim that no substring grep matches
the `win_*` phrasing was false, restated here against the measurement — so **1058 executed on Linux**
at that tree. Its +2 over the B11 record: F0's
`httpsrv/restricted_static_serves_only_the_allowlist` and the then in-flight `webhygiene` page-link
pin, which was **red in the working tree and not part of the F0 commit**; the F0 committed tree
carried 1064 definitions and 1057 executing. The tree as it stands, re-measured for this correction
(2026-12-11): **1067** line-start definitions (`git grep -c -E '^FLEET_CASE\(' -- src/tests/` summed
over 64 files), of which the same 7 sit behind the guard, so **1060 execute on Linux** — the
arithmetic the head record above states for the next Tier 2. `httpsrv` measures 21 definitions, matching the gated
21 pass / 0 fail. No full-suite Tier-2 is claimed for F0 — see its §D row for what did run.
Previous record: **1051/1051, `ok:true`, exit 0 — lead-run Tier-2 of batch B6
(olsvoice handler witnesses + deadline-law gap-down + build-door thread hygiene + ledger custody)
on the batch tree (2026-12-11)** — witness method: the case census
measures 1058 `FLEET_CASE` definitions (line-start definitions only via
`git grep -cE '^FLEET_CASE('`; the raw `-o` count reads 1062 — 4 comment mentions, the four
projectsvc test headers), and 7 `win_*` probe cases sit behind `#ifdef _WIN32` at
`src/tests/test_probe.cpp:496`, so the Linux gate executes 1058 − 7 = 1051, matching the suite
JSON exactly. The +2 over the 1049 record is suite `buildhygiene` 2 cases
(`src/tests/test_projectsvc_builds.cpp`), no platform guard. Cold build rc 0; 8/8
batch files sha-matched X1↔NUC; witnessed filters buildhygiene 2/2, olsvoice 7/7, citelint 2/2,
builds 13/13.
Previous record: **1049/1049, `ok:true`, exit 0 — lead-run Tier-2 of batch B5
(olsvoice conformance pack + store appendbench + docs custody) on the batch tree (2026-12-11)** — witness method: the case census measures 1056 `FLEET_CASE` definitions
(line-start definitions only via `git grep -cE '^FLEET_CASE('`; the raw `-o` count
reads 1060 — 4 comment mentions, the four projectsvc test headers), and 7 `win_*` probe cases sit
behind `#ifdef _WIN32` at `src/tests/test_probe.cpp:496`, so the Linux gate executes 1056 − 7 =
1049, matching the suite JSON exactly. The +8 over the 1041 record is suite `olsvoice` 7
cases (`src/tests/test_ols_voice_conf.cpp`) + suite `appendbench` 1 case
(`src/tests/test_appendbench.cpp`), neither carrying a platform guard. Ledger-truth
audit note (2026-12-11): the audit lane ran no suite; this row's arithmetic is measured from the
B5 tree.
Previous record: **1041/1041, `ok:true`, exit 0 — implementer pre-validation
of batch B3-U1 + B4 (sshx sftp aggregate deadline; cite-integrity content repair and lint
hardening), 2026-12-11** — witness method: B3-U1
pins `sshx` `sftp_put`/`sftp_get` aggregate deadlines (3 cases, suite 11→14): expiry returns
`Code::Timeout` naming bytes moved and leaves the session in error; B4a re-points the
shift-sweep's off-by-one and stale-family cite repairs (config.cpp family :360/:335/:344 and
ranges :318-360, store.hpp:79→:87 ×2, http.cpp:164→:192, the token_file no-I/O law →
config.cpp:316-318, the projectsvc +2 family re-derived per site), every target line read in
session; B4c hardens `citelint` — tracked-only scan set (`git ls-files`), config+systemd roots,
`Makefile:NN` matchable, inverted-range rejection, `dead_docs_law` anchored to its two citers,
`makefile_evidence` whitelist. B4b's content anchor is prototyped but NOT wired (measured 55
over-capture hits on the repaired tree — not green-from-birth; staged for follow-up). Tier-0
clean on the edited lint TU (the two pre-existing POSIX-header cases unchanged); Tier-1
`FILTER=citelint` 2/2 rc 0; Tier-2 full suite rc 0, suite JSON `"cases": 1041, "pass": 1041,
"fail": 0`, `"ok": true` — 1038 + the 3 sshx sftp pins. B3-U2..U5 (getaddrinfo bound,
projectsvc build-door thread hygiene, store hot-path evidence, format wave 1) are not in this
batch.
Previous record: **1038/1038, `ok:true`, exit 0 — implementer pre-validation
of batch B2 (cite integrity), 2026-12-11** —
witness method: new suite `citelint` (2 cases, `src/tests/test_cite_lint.cpp`) scans every
`file:line` cite in the tracked src/specs/web text, resolves root-relative, src/-relative, or
unique-basename, and fails on anything unresolved or out of range; the orphan case pins every
web/*.js to a page script tag or a reasoned whitelist entry. Red/green witness: a planted bogus
cite in webd.cpp failed the suite naming the line (`RED-RC=1`), the md5-proven restore returned
it green (`RESTORE-OK`, `GREEN-RC=0`). Tier-0 clean on the edited TUs except the two
pre-existing POSIX-header cases (netdb.h/dirent.h absent on the edit box; comment-only edits,
verified by the NUC build). Tier-1 `FILTER=citelint` 2/2 rc 0; Tier-2 `make -j8 gate-full` rc 0,
suite JSON `"cases": 1038, "pass": 1038, "fail": 0`, `"ok": true` — 1036 + the 2 new cases.
Previous record: **1036/1036, `ok:true`, exit 0 — implementer pre-validation
of batch B1 (OLS-1 conformance pack, DEAD sweep, MISC formatter record), 2026-12-11** — witness method: new suite `olsconf` (7 cases,
`src/tests/test_ols_conformance.cpp`; Tier-0 clean, clang-format drift-0, md5-verified to the
NUC) pins the recovered-OLS page-name surface; the dead-code census deleted `web/board.js`
(orphan since the initial commit — repo-wide reference census 0; no page ever
loaded it) and the dead `opbtn` class token from `web/auth.js`, browser-witnessed on
Unlock button's class attribute measured removed on a fresh origin; `.clang-format` gained the
five measured LLVM-20 formatter behaviors (comment-only; the six D5 files re-verified drift-0).
Tier-1 `FILTER=olsconf` 7/7 rc 0; Tier-2 `make -j8 gate-full` rc 0, suite JSON
`"cases": 1036, "pass": 1036, "fail": 0`, `"ok": true` — 1029 + the 7 new cases; 1035 of 1036
pass lines carry a clean status, one interwoven with probe stderr by the pre-existing log
artifact.
Previous record: 1029/1029, `ok:true`, exit 0 — implementer pre-validation
on the D5 tree: clang-format convergence of the six drifted files (session_push_svc.cpp,
test_session_push.cpp, session_push_svc.hpp, http_server.hpp, http_client.hpp, collector.hpp)
plus cite repairs across 13 further files and the AGENTS.md remote-edit law (2026-12-11)** —
witness method: format-only proof per file (code-token multisets equal with comments stripped;
string runs folded equal after the formatter's adjacent-literal splits; comment word/char
frequencies equal modulo the six namespace-close normalizations the formatter performs);
Tier-0 on the 37 affected TUs: 29 clean, 8 pre-existing POSIX-header-only failures proven
identical against HEAD extracts; NUC `make -j8 all` rc 0 with the relink against the synced
objects, Tier 1 `FILTER=session_push` 18/18 rc 0 and `FILTER=http` 88/88 rc 0, Tier 2
`make -j8 gate-full` rc 0, suite JSON `"cases": 1029, "pass": 1029, "fail": 0`, `"ok": true`
— case count identical to the N5 record, the format moved no behavior. All 20 changed files
MD5-matched edit-box–NUC before the run (stage, verify, swap).
Previous record: 1029/1029, `ok:true`, exit 0 — implementer pre-validation
on the N5 tree: the control_server route-census pin (suite `controlsrv`, 3 cases) plus the
completed test_auth gated-route enumeration (26 auth cases) (2026-12-11)** — witness method:
the pin reads control_server.cpp from the repo root (the gate runs ./build/fleet-test there).
Tier-1 `gate
FILTER=controlsrv` 3/3 rc 0 and `FILTER=auth` 26/26 rc 0; Tier-2 `make -j8 gate-full` rc 0,
suite JSON `"cases": 1029, "pass": 1029, "fail": 0`, `"ok": true`. 1027 of 1029 case lines
carry a clean `"status": "pass"`; two lines (engine `top_p_nucleus_stops_at_the_mass`, toml
`err_duplicate_key`) have stderr interwoven mid-line by the Vulkan-probe/memory-probe output
— a pre-existing log-interleave artifact, not a failure (the harness totals count 1029
passes).
Previous record: 1026/1026, `ok:true`, exit 0 — implementer pre-validation
on the N4b tree: the dead-`notes.md` cite sweep (48 cites across 20 files, comment-only) plus
whole-file clang-format convergence of the three test TUs (2026-12-11)** — witness
method: all 21 swept files + the 3 formatted TUs MD5-matched edit-box↔NUC before the run (the
matrix is not a compile input — re-measured: `git grep -n conformance_matrix -- src/tests/`
= 5 files / 7 lines, all comments or the citelint whitelist constant; no test reads it at
runtime); cold gate `make -j8 all memoryd control engine tts memoryctl` rc 0
(start 07:47:43Z, `build/fleet-test` relinked 07:47:45 against the synced TUs); Tier 1
`make -j8 gate FILTER=absent_` rc 0, 12/12; Tier 2 `make -j8 gate-full` rc 0, suite JSON
`"cases": 1026, "pass": 1026, "fail": 0`, `"ok": true`, 1026 pass lines / 0 fail lines. An
intermediate sweep-only run before formatting (07:44:19–07:45:51Z) was also 1026/1026 rc 0 —
formatting changed no case count (comment-only sweep + one joined `open_lib` signature per
file). The formatted TUs' sole hunks were each the wrapped `open_lib` defaulted-path
signature, no legacy drift found in any of the three.
Previous record: 1026/1026, `ok:true`, exit 0 — implementer pre-validation
on the post-N4 tree carrying the dlerror crash-fix WIP (2026-12-11) — witness method: the
three changed test TUs MD5-matched edit-box↔NUC before the run (the matrix is not a compile
input — no test reads a spec file at runtime; re-measured: `git grep -n conformance_matrix --
src/tests/` = 5 files / 7 lines, all comments or the citelint whitelist constant); cold gate `make -j8 all memoryd control engine tts memoryctl` rc 0 with
`build/fleet-test` relinked against the synced TUs and the other five targets already current
(no source they consume changed in the unit); Tier 1 `make -j8 gate FILTER=absent_` rc 0,
12/12 (the three new absent-seam pins + nine pre-existing absent-name cases); Tier 2
`make -j8 gate-full` rc 0, suite JSON `"cases": 1026, "pass": 1026, "fail": 0`, `"ok": true`.
Composition from the 1023 baseline: +3 (`tts/absent_seam_library_fails_open_with_words`,
`engineq/absent_engine_library_fails_open_with_words`,
`engineq/absent_engine_seam_fails_open_with_words`) pinning the dlerror double-read crash —
red witness measured outside the tree in /tmp on the NUC: the HEAD ternary
(`why = ::dlerror() ? ::dlerror() : "dlopen failed"`) on an absent library segfaults rc 139,
gdb bt `__strlen_avx2` ← `main`; the fixed pattern reads dlerror once, rc 0, message kept.
Previous record: 1023/1023, `ok:true`, exit 0 — lead-run verdict on the
N3 tree (2026-12-11) — every compiled byte sha256-matched edit-box↔NUC before the run; the
spec files touched after the run are not compile inputs (no test reads a spec file —
`grep -rl conformance_matrix src/tests/` = 0, measured). Composition from the 1060 baseline:
−38 cases deleted with their subjects (named-ops
law — config 16, request-body 7, render 8, classify/descriptors 3, finish 2, auth-gate 1, N2
live-refusal 1) +1 added (`config_ops_section_refused`, pinned red-first against the pre-cut
tree). N3 witnesses beyond the suite, lead-run: a config naming `[[ops]]` refuses boot, rc 1,
`fleet-control: config: unknown key "ops"` + the recognized-set hint; throwaway daemon on
127.0.0.1 — `GET`/`POST /api/op` → **404** alike while `/api/board` → **200**; `make control`
rc 0, 0 warnings; `grep -rn "route_op_surface\|OpSpec" src/ web/ config/` = 0 and
`ops::finish` = 0; `config/board.example.toml` loads and fails later only on its deployment
token path, honest. N2 verdict record: 1060/1060, exit 0, lead-run on the N2 tree; N2
witnesses: `make control` rc 0, 0 warnings; `grep -rn request_exec src/` = **0**; a throwaway
daemon with a temporary live `[[ops]]` entry — `POST /api/op` → **403** carrying the ruled
refusal sentence verbatim, plus a fail `op-fold` ring row; the temp command string never
appears in the daemon log — nothing executed. N1 verdict record: 1060/1060, exit 0, lead-run
on the N1 tree; N1 witness: throwaway `POST /mcp` unauth → 401 / authed → **404** (route
gone), `/api/board` → 200. Previous record: 1060/1060 (2026-12-11). The 1060
composition: the 1049 baseline + 11 `sessioncat recover` pins.
History on the way: 859→863→885→891→899→918→956→963→964→981 (all gcc 15.3, exit 0),
then the phases D..H tree re-gated on the NUC as 1048/1049 — the one failure was the
stale tags census pin (`test_projectsvc_tags.cpp:433` pinned 54 rows; the resolve door
made the table 55) — fixed forward and re-gated 1049/1049 same day.

**2026-12-11 — tiered gate landed** (operator ruling: the full-suite-per-change gate is too
slow to run on every edit; AGENTS.md R5 rewritten accordingly). Tier 0: `clang++
-fsyntax-only` per changed TU on the edit box. Tier 1 (per iteration, NUC): `make -j8 gate
FILTER=<substring>` — build all, then `./build/fleet-test <substring>`, where the filter
matches as a substring of `suite.name` (`src/core/test.cpp:69-71`) and zero matched cases is
never a pass. Tier 2 (once per unit, at handoff): `make -j8 gate-full` — full build + full
suite, exit code and case-count totals reported honestly as pre-validation; the lead's own
pre-commit gate remains the verdict. The `gate`/`gate-full` targets live in the append-only
block at the end of the Makefile.

## §A — project studio (spec §11 map vs shipped doors)
Door census: **55 rows / 49 paths, 22 GET / 33 POST** — rows = `kDoors` entries, paths = distinct (`doors()` in
`src/servers/projectsvc.cpp:9817-9929`; pins in `src/tests/test_projectsvc.cpp`).

Control-plane census (N5, 2026-12-11): fleet-control's own surface is pinned by
`src/tests/test_control_routes.cpp` (suite `controlsrv`, 3 cases). The census is
hand-listed by design — a generated pin could never fail — so a removed route and an
unlisted new route BOTH break the pin: neither happens silently again (the N1/N3
removals were silent; this is the objection). Covered surface, measured: the eight
direct `srv.route` doors (control_server.cpp:692-760), the four door-table mounts
(:767-769 projsvc/imgsvc/voicesvc, :792 configsvc), the git prefix mount (:777), and
the static fallback (:794); plus a regression lock keeping the retired N1/N3 surface
(`/mcp`, `/api/op`, `route_mcp`, `route_op_surface`, the tool machinery, `OpSpec`)
absent from the TU's code. In the same unit `test_auth.cpp`'s gated-route enumeration
moved from 9 to the full measured set of 15 (memoryd 7 + fleet-control 8; `/status`
and `/ingest` remain exempt by the `needs_token` law) — the old citation had drifted.

| spec §11 item | shipped door | status |
| --- | --- | --- |
| GET index (dropdown+revs+counts) | /list + /status | C — data present, split across two doors |
| projects/new · adopt · delete · rename | all four (:9781-9787) | S×4 |
| meta GET / POST edit | /meta GET+POST (:9757-9759) | S |
| tree (lazy, badges, issue counts) | /tree (:9768) | S (content fields not re-verified this pass) |
| file blob (oid-keyed variant) | /file (:9767) | S (oid-keyed Tier-B variant unverified) |
| file/patch §9.4 delta | /patch unified-diff, check-only (:9771) | **P** — shipped shape is unified diff, not §9.4 delta; ruling owed: conform or supersede in writing |
| file-outline | /file-outline (:9770) | S |
| blame | /blame (:9755) | S |
| history (file log) | /history (:9754) | S |
| commit {branch,files[],message} | /commit whole-worktree (:9789) | **P** — files[] selection half returns with the editor (R-16) |
| diff | /diff (:9751) | S |
| branches + new/delete/rename | /branches GET + /branch POST all three acts (:9761-9762) | S+C |
| issues list (+compact=1) | /issues GET (:9792) | S (compact param unverified) |
| issues new/edit/comment/close/reopen/link | six doors (:9794-9804) | S×6 |
| pulls list + detail GET/POST | /pulls GET+POST + /pulls/get (:9809-9812) | S |
| pulls approve / request-changes / comment | three doors (:9814-9817) | S×3 |
| pulls/merge {style}, conflict lists files | /pulls/merge (:9819) | S ({style} body not re-verified) |
| pulls/resolve {file,content} | /pulls/resolve (:9825) — the merge re-ask carries settles into gitcore's resolution overload, answers took/unused | S — CLOSED 2026-12-11, pins in `test_projectsvc_pulls.cpp` |
| pulls/close / reopen | (:9821,:9823) | S×2 |
| builds GET definitions+runs | /builds GET + builds/get + builds/runs + run/get (:9834-9845) | S+richer |
| builds/new\|delete CRUD | /builds POST (:9837) | C |
| builds/run → job; kill | /builds/run + /builds/run/kill (:9839,:9845) | S — fleet-cpp owns its job door model |
| remotes GET / set | /remotes + /remote POST (:9772-9773) | S |
| remotes/fetch \| pull \| push | /fetch /pull /push (:9845-9849) | fetch **P** — reads the advertisement, moves nothing ("object road deferred" is the door's own detail, pinned); pull **P** — parity answered with both oids or the move refused, no force; push **S** — the send-pack road landed (lead ruling 2026-12-10, ruled at `projectsvc.cpp:6323`), no-force send of the branch HEAD stands on. Pins: `fetch_answers_the_advertisement_and_moves_no_ref`, `pull_says_up_to_date_naming_both_oids_and_moves_nothing`, `pull_refuses_an_unprovable_move_without_offering_force`, `the_push_door_posts_its_ask_and_reads_the_report`, `push_to_a_tls_url_answers_the_gate_s_own_words` (`src/tests/test_projectsvc.cpp:1087,1118,1148,941,1181`); remote=true (`projectsvc.hpp:128`) |
| remotes/probe validation battery (§5.7) | — | **X** |
| keys GET / new / trust-host (R-12/R-15) | — | **X** — ssh identity family absent |
| events SSE | — | **X** — poll-based pages are the house position; decide SSE for real or close the row |
| search (paths+issues) | — | **X** — bm25 exists in core; no door |
| gc repo stats/repack | — | **X** |
| Git smart-HTTP /git/\<slug\>/… | info/refs + git-upload-pack + git-receive-pack (`serve.cpp`, `serve_receive.cpp`, phase G slices 1-3; witness `test_gitcore_interop.cpp`) | S |

Shipped beyond §11 (no spec door): tags GET/POST/delete, /stash, /list+/status split, settings
GET/POST. Key-functionality score: browsing S · issues S · PR workflow S · builds S ·
forge-as-remote S-mount/P-transfer · push-out S (send road landed 2026-12-10; fetch/pull landing roads deferred) · editor **X** (R-16, returns with
§5.9 work) · SSE/search/gc X.

**§A gaps ranked by scope weight**: 1) fetch/pull object+landing roads — the send road LANDED
(store-side wiring + fixtures shipped: `the_push_door_posts_its_ask_and_reads_the_report`,
`src/tests/test_projectsvc.cpp:941`, lead ruling 2026-12-10; the send-pack wire was
oracle-witnessed pre-replacement (the witness commit died with the replaced history — §G); owed
now: gitcore `fetch.cpp` landing zone + store-side wiring for fetch's object road and pull's
landing road; fetch v0-over-stdio unwitnessable by recorded refusal — git 2.56 speaks v2 there);
2) keys + remotes/probe; 3) events SSE decision; 4) search door; 5) gc.
Shaped-but-open: patch §9.4 delta vs unified diff, commit files[] pathset, resolve settle UI on
`web/studio.html` (the page knows `conflict` but has no settle affordance), editor §5.9.

## §B — memory side
| item | status | note |
|---|---|---|
| store + lifecycle + read surface + init | S | suite: memdlc 23, storeh 8, memoryctl init cases |
| sessions side table + five doors | S | memsess 22; live-witnessed on the NUC before the history replacement |
| control→memoryd proxy | P | decisions pure + gated; live hop awaits the NUC re-gate |
| judge half of the drain | X | stubs only (`memoryd_svc.cpp:2963-2977` — the judge lane "is NOT here yet"; the old `ops.cpp:13`/`memoryd_svc.cpp:2850` pointers died with the N3 ops machinery, re-measured 2026-12-11); the drain itself runs (startup + 5 s tick) |
| transcripts encrypt-then-destroy | X | no seal in the tree; `crypto.cpp:5` is HMAC integrity, not encryption |
| fleet CA | X | tokens are files today |
| agent MCP hookup | S | memory bundle only (`mcp-bundles/memory`, living door :9121 `/mcp`, url re-read in N4); the control bundle was retired with the dead :9120 `/mcp` door (N1/N4) — history keeps its files |
| memory_spec.md = design spec recovered from the rev-5 ledger payload | S | rewritten 2026-12-11 (topology, claim ladder, MCP+DSH integration, dream cycle, RSI, ck ladder); rev-5 verbatim held beside PLAN.md, never published |
| live store on the NUC | X | `~/memory` measured 2026-12-11: 0 commits, fold-header-only context.md — the 18-claims store did not survive the box reset; re-seed is a D-list item |
| dream-cycle prompt pack pinned in-tree | X | shape law shipped (templated, ck-3b hex-certified, no prose prompts in tree); lane/judge brief text recovered verbatim in corpus, awaiting a pin; judge-window orchestration + UM780 drain socket unchanged above |

## §C — board side
| item | status | note |
|---|---|---|
| board JSON + collector parity | S | percentiles, 60-sample history (`collector.hpp:84`) |
| ops ARM→CONFIRM | C | **RETIRED with the named-ops law (N3, 2026-12-11)**: host control belongs to control-mcp; the board stays a VIEWER. The `/api/op` route, the page's op buttons, and the `[[ops]]` allowlist law are gone; a config still naming `[[ops]]` refuses boot (the loader's unknown-key law — strict by design). The Rescan built-in died with the route by ruling: non-exec capability lost, no replacement door; memoryd owns lifecycle. The Code→HTTP map (`ops::status_for`) STAYS — the studios consume it |
| destructive visual class | X | **RETIRED with the orphan sweep (B1, 2026-12-11)**: the class had no CSS anywhere — `style.css` (4,107 lines, measured) defines neither `.opbtn` nor `.destructive` nor `.armed`/`.lcbtn`/`.tracebtn` — and its only emitter was `web/board.js`, an orphan no page ever loaded (the initial commit's index.html never referenced it), deleted in this unit. The row's old cite (`app.js:1254`) was image-studio reference code, never this class. What died is the page host, not the doors: memoryd's `/api/lifecycle` stays shipped and pinned server-side |
| lifecycle UI + token card | token card S; lifecycle page UI X | Token card: `web/auth.js` mounts the fleet-auth card (loaded by studio.html:1467; probe-gated, per-origin sessionStorage — auth.js:1-60). The lifecycle PAGE UI: its only host was `web/board.js` (orphan, deleted in B1); the string `storecard` occurs nowhere in `web/` (measured 2026-12-11), so the old `#storecard` claim named an element that does not exist in the tree. The lifecycle DOORS remain shipped and pinned server-side; the page that hosted them is gone |
| studio mounts on fleet-control | S | project+image+voice+config door tables print at boot |
| settings doors (configsvc) | S | config/service/webui; POST service refuses in words (403 pinned) |
| SSE on the board | X | same decision as §A events. The decision's record must also carry the cursor door that already ships: `GET /api/events` (registered `control_server.cpp:743-745` → `route_events`; numeric-cursor contract A at `control_server.cpp:348-350`; the ring hint the collector itself advertises at `collector.cpp:1181`) is shipped, token-gated (`test_auth.cpp:211`, :308, :466) and census-pinned (`test_control_routes.cpp:83-89`, one of the eight direct routes), and NO page calls it — the whole-tree grep of `api/events` under `web/` returns zero hits (measured 2026-12-11), while the three sibling doors `board_spec.md:23` lumps with it all have page callers (`/api/monitor`: app.js:3081, common.js:1770, monitor.js:2882, voice.js:2265; `/api/system`: app.js:3129, common.js:1951, :1988; `/api/peers`: common.js:1603). It is the poll half of the same decision — SSE versus cursor-polling versus closing the row — and whichever way the ruling goes, this door is the accounting the ruling must name |
| control full parity (file ops, firewall, network, wake-on-lan, arp) | C | **SUPERSEDED by operator ruling 2026-12-11**: the live control-mcp server (`C:\Projects\local_mcp\control-mcp`) owns host control — these are not fleet-cpp build items |
| control-mcp supersession — remove the duplicated control plane from fleet-cpp | S | ruling 7, PLAN rev 14. **N1 landed 2026-12-11**: `/mcp` route stripped from `control_server.cpp` (route registration, `route_mcp`, `tool_list`/`tools_call`/`tool_text`, `kMcpProtocol`/`kServerName`/`kServerVersion`, startup strings); census citation in `test_auth.cpp` updated. `/mcp` remains in the shared `needs_token` predicate to gate memoryd's memory MCP; fleet-control no longer registers the route (401 unauth / 404 auth there). **N2 landed 2026-12-11**: the collector exec hand-off is removed (`request_exec`, `drain_exec`, `ExecRequest`, `exec_q_`, `done_cv_`, `ids_csv`, three constants; `grep -rn request_exec src/` = 0) — the collector is probe-and-poll only; the probe path (`rt.session.exec(kProbePath, …)`) and the `exec_forbidden` policy table are untouched (the ladder-skip gate keeps its consumer). **INTERIM LAW — read before mistaking the stub for a feature**: a configured `[[ops]]` Live entry can no longer execute anything; it answers one honest `CapabilityUnavailable` refusal ("named ops cannot execute: host control belongs to control-mcp" → 403 + fail ring row). Full named-ops retirement = N3. **N3 landed 2026-12-11**: the named-ops law is retired — `[[ops]]` parse, `OpSpec`/classify/template/render machinery, `finish`/Outcome shaping, the `/api/op` route + `route_op_surface`, the board's op-button UI, and the census entry all deleted (`grep -rn "route_op_surface\|OpSpec" src/ web/ config/` = 0). The interim stub is SUPERSEDED: the honest-refusal narrative it carried now lives in the config law itself — a config naming `[[ops]]` refuses boot with the loader's own unknown-key sentence (a pre-N3 config carrying `[[ops]]` stops at boot, loudly, naming the recognized set). `ops::status_for` (the Code→HTTP map) STAYS for the studios (memory_proxy, gitcore serve, configsvc, imagesvc, projectsvc, voicesvc). Remaining: N4 docs sweep. **N4 landed 2026-12-11 — series closes**: README/AGENTS/board_spec/memory_spec now describe the post-N3 fleet — the board is a VIEWER, host control belongs to the control-mcp server, the MCP door is memoryd's; `mcp-bundles/control/` deleted (its `cordis.patch.yml` targeted the dead :9120 `/mcp` door), the memory bundle re-verified against the living door; the commented `[[ops]]` block in `nuc-board.toml` replaced by a retirement note pointing at a pre-replacement commit (orphaned by the history replacement — §G); 35 stale `docs/PLAN`-family cite lines scrubbed (§G) with the two wire-visible refusal strings kept. The ruling-7 series (N1–N4) is complete |
| nightly + backup + restore | X | unstarted |
| live NUC re-gate of the deployed stack | S | 2026-12-11: user units `control-server` + `memoryd` reinstalled per `systemd/install.md` §2 (ExecStart fixed to `config/nuc-board.toml`), Linger=yes, both active+enabled on pre-replacement binaries — board `/` 200, memoryd `/status` honest 401, listening `10.255.0.9:9120/9121` |
| board network panel polls a door that does not exist | P | Measured live 2026-12-11 through the browser MCP against the deployed board: the authenticated page issues `GET /api/network` on its poll cycle and **every answer is 404** — eleven observed in one session, request-log IDs 46 through 73. The storm is structural, not intermittent: `web/network.js:1869-1872` starts `ui.poll(refresh, offline, 2000)` and `UI.poll` (`web/common.js:1428-1437`) is an unconditional `while (true)`, while `UI.api` returns null on a non-OK answer rather than throwing, so `refresh` returns normally, `onError` never runs, and the loop cannot end. The panel does not **lie** — the chips stay `not read` and the line reads `the network door did not answer`, which is true but reads as a transient fault that will resolve, and it never will. No spec obligation exists: `specs/board_spec.md`'s door list at :15-34 is closed by its own words at :24-25, and :11 assigns host control to control-mcp by operator ruling, so building the door is out for radio control: it would be a new subsystem, and `specs/board_spec.md:11` assigns host control to control-mcp by operator ruling. **One correction to this row as first written, because the correction matters more than the convenience:** it cited `collector.cpp:497` as holding "the honest-null position on link state", and reading the source side disproved the reason that comment gave — `probe.cpp:809 probe_link_mbps` reads `/sys/class/net/<if>/speed` and emits `link_mbps` in the net row at `:837`, while grep finds zero readers of `link_mbps` under `src/servers` and `src/core`. So the null is honest but it is **unmapped, not unmeasurable**: `test_probe.cpp:485` says so outright, pinning that P13-A emitted it and P13-B "did not do it". That makes the link-rate fraction of this panel a mapping whose data source already exists — a `std::optional<std::string>` slot against a numeric source, so P13-B must first decide the representation — while wifi scan, counters and radio control remain the subsystem that ruling assigned away. The three comments carrying the wrong reason were rewritten the same day. My original cost estimate for option (a) was inflated by trusting that comment, and the register says so. Funded fix, no operator ruling needed: name the absence in the panel's own words using the established form, retire the re-scan hand that calls the equally dead `/api/network/scan`, stop the forever poll, and remove the four `kExceptions` entries with `kExceptionCount` 7→3 in the same commit, because a stale entry fails the pin by law. The route pin can witness only the stop-calling half; the wording needs a content case, recorded here so no report claims the scanner proved it |
| board open-models cards cannot tell an empty inventory from no engine standing | S | Measured live 2026-12-11 through the browser MCP against the deployed board: the model region draws two lines — `#model-page-line` reads "this machine names no models" and `#model-cards` reads "No model is open in any engine, and no engine keeps jobs about one." The first is the honest-absence sentence and it already exists in the page. The second is **vacuously true, not false**: with no engine standing, no model is open in any engine. It is recorded here precisely so nobody funds a fix for a true sentence — its imprecision is that it presupposes engines, which is an observation, not a defect. The defect is daemon-side. `src/servers/statussvc.cpp:171` writes `"jobs":[],"models":[],"system":{}` as literals, so nothing a reader holds distinguishes an engine standing with nothing open from no engine standing at all. Ruled shape, and the trace this row was waiting on is now done, answering against the cheaper version: the page's sentence is a JavaScript literal — `monitor.js:2482 drawModelPageCursor` calls `cardEmptyWords()` at `:2488`, which returns `"this machine names no models"` at `:2476` — while the daemon sends nothing about models beyond the empty array, so shape B **does not partly exist**: the field is invented, not filled. Keep `models` an array, add ONE top-level named sentence for the absence, and take its words from the store's own `why_not` so the absence remains the machine's statement rather than a page-side string — and if the page would gain nothing over the sentence it already renders, land the daemon half and its pin only. Voice is out of v1: measured, the voice side carries no jobs-list serializer at all, so a voice card cannot hold its own contract. The enrichment rail reading `page.rows` where the voice door answers `items`, and `bytes`/`on_disk` against `vram_mib`/`holds`, stay one named divergence, unfunded. Pin obligation: assert the field set the consumer enumerates in both directions, and that the absence sentence is present exactly when the array is empty and absent when it is not. **Adopted shape of the work, so the next lane does not re-derive it:** extend the `counts` struct rather than change `monitor_json`'s signature, so the existing case `test_statussvc.cpp:68 monitor_door_states_the_ledger_it_was_handed` compiles untouched and no expected value is weakened; the witness is a NEW case in suite `statussvc`, in-process rather than on a bound port, because no engine library exists in the gate box and a live-port test could therefore only ever witness the absence direction. The sourcing path is measured real, not a stub: `imagesvc.hpp:186 stands()` and `:191 why_not()`, with `why_` populated at `imagesvc.cpp:575`, `:586`, `:612` and `:561`. The field set the consumer actually enumerates is nine: `engine`, `model`, `runs`, `resident_bytes`, `open`, `port`, `quant`, `last_started_at`, `kept` — nothing store-internal may leak into an entry. **Landed this unit — the daemon half, per the row's adopted shape**: `counts` gained `engine_absence` (statussvc.hpp:35) rather than a signature change, so the existing case at test_statussvc.cpp:68 compiles untouched and no expected value moved; `monitor_json` emits the sentence as `"engine_absence"` exactly when words stand and omits the key entirely otherwise (statussvc.cpp:172-173); the wiring takes the words from the engine seam's own `stands()`/`why_not()` (control_server.cpp:721-722; `why_` sites imagesvc.cpp:561/:575/:586/:612, read this session); the witness is the new in-process case `statussvc/monitor_door_states_the_absence_only_when_the_seam_speaks` (test_statussvc.cpp:100), both directions, its fixture words taken from the why_ site at imagesvc.cpp:575, never invented. The page side stays as this row rules it: the door now STATES the distinction on the wire; the card still renders its own literal sentence (monitor.js:2476/:2488), and a card that reads the machine's words is a new funded unit, not this row's remainder. The nine-field entry obligation binds the day the models array fills — this door states no model rows yet, so the "absent when the array is not empty" direction is unreachable through it and the pin does not pretend otherwise |
| board queue clock reads a field no server emits | P | New gap, found while adjudicating the `standing`/`unmeasured` question, measured 2026-12-11: `web/common.js:1774` reads `q.left_s` and **no server code ever emits it** — grep for `left_s` over `src/servers/` returns nothing. Consequence: `drain.left` is always null, so `drainWords` takes the cost-less branch at `:1792-1793` and never renders the counts at all. That dead read is what masks the adjacent defect: `statussvc.cpp:165-166` writes BOTH `queue.standing` and `queue.unmeasured` from the single field `c.active`, while the consumer keeps them as two distinct quantities (`common.js:1778` and `:1780`, rendered as main count at `:1807-1811` versus an additive subset clause at `:1815-1816`, "· M it cannot yet weigh"). Adjudicated, not merely noted: the consumer's data model does distinguish them, so this is not "the same number, confusingly named" — but with no per-job cost tracked anywhere in `counts` (which holds only `retained`, `active`, `last_image_s`, `last_voice_s`), every standing job genuinely IS unmeasured today, so the equality is the only value the daemon could honestly produce, and there is **no observable misrepresentation** while the render path is dead. Severity LOW, latent, no victim today, and **not funded as a fix of its own**: if the queue clock is ever revived, `left_s` must be emitted and the standing/unmeasured distinction must be sourced from real data first, or the page would render a distinction the machine does not hold. Recorded here so the revival does not silently reintroduce it |

## §D — session forensics
| item | status | note |
|---|---|---|
| sessioncat / sessionweb / page six requirements | S | browser-witnessed on the live corpus |
| sessionweb serves only its own page (F0) | S | The tool's static directory is the whole `web/` tree, so before this unit a sessionweb port would happily serve `studio.html`, `index.html` and every other fleet page from a host that registers none of their doors. Landing: an **optional exact-path allowlist on the Server** — `set_static_allowlist` declared at `http_server.hpp:96`, member at `:147`, checked in `serve_static` at `http_server.cpp:510` after the traversal refusals and before the file open, answering a refused path with the same four-key 404 the board gives a path it does not serve. Empty by default, so every other host is unchanged — and the suite witnesses that itself, since every case except the allowlist witness passes under the empty default — 22 stand now, R-3's four-key pin among them — and the allowlist witness is unchanged. The tool's policy is one line in `sessionweb.cpp:599` calling `install_sessionweb_static_policy`, with the literal path list held once in `src/tools/sessionweb_policy.hpp`. **Ruled, not preferred:** a pre-dispatch hook was the obvious design and is wrong, because the hook runs before the route table, so a hook that 404s everything but the page would also kill the tool's five doors — and having the hook decline them would mirror the door set in a second place whose drift no test that stubs its own doors can see. The allowlist sits downstream of routing instead: routes win, so a registered door can never be reached from here, and there is no door list to go stale. `GET /` answers 404 on this host: the tool advertises `/sessions.html` and there is no slash rewrite in front of it. Pin: `httpsrv/restricted_static_serves_only_the_allowlist`, which drives the header's own installer rather than re-implementing it, proves the 200 against the file's own bytes rather than a typed string, keeps the byte-equality checks on the traversal probes, and proves by response body that a registered door still answered. Gate, lead-run: `make sessionweb` exit 0, `make -j8 gate FILTER=httpsrv` → **cases 21, pass 21, fail 0**. Not run by the lead for this unit: Tier-2 full suite, because the working tree carries an in-flight red `webhygiene` pin that is not part of this commit — stated rather than hidden. What F0 does NOT do: it does not touch the board host's own exposure of `sessions.html`, which is the row below. |
| sessioncat recover (writes+edits+reads on one timeline, rename-lineage) | S | 11 pins, NUC gate 1060/1060; first witness: OLS ImageService.cpp 4,145 lines zero gaps from the 485-session corpus → `~/recovered/ols-source/` |
| memoryd session doors | S | see §B |
| fleet-push end-to-end against live memoryd | P | builds via its own target; bounded-latency + kill switch in code; end-to-end unproven from a clone |
| push wire encryption (D-6) | X | plain HTTP today; law = encrypted before bulk production use |
| studio nav link to the sessions page (doc batch unit B) | S | The studio top bar linked `sessions.html` same-origin, where the board host registers none of the five sessions doors. **What the page actually renders, read from source and confirmed live, not paraphrased:** `sessions.html:659-662` throws `body.error` when the answer is JSON and `"HTTP " + res.status` when it is not, so against the board host's bare `text/plain` `404 Not Found` the page shows the literal string `HTTP 404` — an earlier version of this row said the page "threw the door's bare 404 in its own words", which implied the page quoted the machine's sentence, and it does not. Live on `:9120` today the answer is the gate's 401 `{"error":"unauthorized"}` and the list area reads `sessions: unauthorized`; see the row below for why the page never even reaches the missing-door 404. Either way the link was dishonest and the page's wording was faithful. The nav entry is now a non-link element naming where the surface lives: the sessionweb tool on the fleet box's loopback, `http://127.0.0.1:9333/sessions.html` after running the tool with a corpus root (sessionweb.cpp:26-29). The page stays in `web/` because sessionweb serves that same static directory, and it is still reachable by direct address on the board host — re-witnessed through the browser MCP 2026-12-11: `GET :9120/sessions.html` renders the whole chrome, title `Session Forensics — Browse · Extract · Stitch`, every heading and table present, and the list area reads **`sessions: unauthorized`**. See the row below: that wording is not the truth of this host, and this row's earlier claim that the exposure fails honestly was written before the wording was read. Door-pin witness: unaffected — the doctrine extractor reads the web tree's literals against the servers' route tables, not the page's link graph, so `sessions.html`'s five `/api/sessions*` literals still resolve against `sessionweb.cpp`'s registrations (the pin's own source list, test_webhygiene.cpp:238-244); no case added, census unmoved |
| sessions.html reachable on the board host, where its five doors do not exist | P | Measured live 2026-12-11 through the browser MCP: the page loads on `:9120`, renders its full chrome, and reports `sessions: unauthorized` where its data should be. **That sentence is not true of this host.** The gate runs before routing (`http_server.cpp:402-456`: pre-hook, then exact routes, then prefixes, then the static fallback), so a request for a door the board never registered is answered by the gate's 401 and the page is never shown the missing-door 404 it was written to speak. A page cannot name a distinction it is never offered, so this is not fixable page-side: the page's wording is faithful to the only answer it got. It is also not a lie — it reports exactly what the machine answered — which is why it is registered as P rather than cleared. Two host-side answers exist and **both are the operator's to choose**: the board refuses a page it cannot serve, matching the restriction now landing on the sessionweb side, or the board carries the five doors, which means the board hosting a forensics surface it currently does not own. Recorded here as the named disposition. The link pin's ledger carries this as its **one remaining entry** — the two link findings retired when `web/sessions.html:446-447` became a non-link element — so it cannot quietly disappear |

## §E — image studio
| item | status | note |
|---|---|---|
| door tables (16 `/api/image/*` + 13 page-name aliases, `imagesvc.cpp:816-846`) | S | counting: 29 = 16 `/api/image/*` entries + 13 page-name aliases, an entry-prefix reading; live: `/api/image/models` answers `[]` with the token, 401 without |
| engine ABI | S (contract) | `src/engine/engine_api.h`; the implementation stands in-tree and partial — `src/engine/engine.cpp` since the root commit carries handshake, container refusal, device enumeration, quant table and load, while `iea_generate` is not implemented yet and refuses honestly (engine.cpp:10, :461-483); it is an opt-in build (`make engine`), absent from the default one, so the doors answer the honest "no engine standing" refusal until it stands |
| ggml / ggml-vulkan build targets | P | exist, opt-in, outside `all`; the Vulkan target carries no consumer yet |
| engine wiring | X | operator-gated: dlopen seam law — linking statically is a regression |
| last-revision quant law (download top-quality only; rungs made in place, as needed) | P | load-side shipped: rung list rebuilt from the standing file via `iea_quant_count`/`quant_at`, rung produced at open time (`imagesvc.cpp:1225-1310`); the download door itself (§4.4) is not in the door table (`imagesvc.cpp:815-847`, re-measured) — X, see next row |
| download door `POST /api/models/<id>/download` | X | no download entry stands in the door table (`imagesvc.cpp:815-847`, re-measured); the image page's download hand POSTs `/api/models/<id>/download` (`web/app.js:2719-2721`, the `startJob` download arm) and the voice page's "bring its files" hand POSTs `/voice/api/models/<id>/download` (`web/voice.js:1363-1367`), where the models prefix answers only load and unload (`voicesvc.cpp:823-843`). Both hands ride the webhygiene door-ledger with their disposition (`test_webhygiene.cpp:383-387`, :392-396): whether the door ships or the hands are dropped is the operator's decision — recorded, not resolved. When it lands it fetches top-quality files only, per the last-revision law in the spec §2 |
| model-load hands (B15) | S | The two page hands that opened a model — `web/app.js`'s `startJob` load arm and `web/monitor.js`'s board open hand — asked `POST /api/models/<id>/load`, a door the door table never carried (measured: `imagesvc.cpp:815-847`; the image studio spec's "doors at a glance" row for it is the design of record, not a shipped door — annotated as such at B15). Both hands now ask the door the machine actually stands: `POST /api/image/model/load` (`imagesvc.cpp:818`, handler `imagesvc.cpp:2260-2269`), naming the card's `id`, answered `{"ok":true}` or the machine's own refusal words — not a job door, so no 202 and no job id, and the hands read the answer as an `actDoor`/refusal rather than a `postJob`/stream. The board's `entry.model` field is the daemon's to fill (`monitor_json` ships `"models":[]` on this tree, `statussvc.cpp:171`); the voice hand beside it uses the same field for its own door and is untouched. Both dead ledger entries retired with the hands (`test_webhygiene` kExceptionCount 9→7) |
| parity with the OLS-tested ImageService | P | **source RECOVERED 2026-12-11** via `sessioncat recover` from the MSI corpus (485 sessions, dated 10-13→12-01; `~/recovered/msi-corpus/`): `ImageService.cpp` 4,145 lines zero gaps, sha256 4530d15c…7a3fca + `ImageService.h`, held at `~/recovered/ols-source/`. The recovery then widened to the **whole OLS tree: 65 artifacts, inventoried in `~/recovered/ols-source/MANIFEST.json`** (sha256 52721959…98eca) — re-counted on the box 2026-12-11: 125 directory entries, which is 65 artifacts plus 59 per-artifact replay reports plus the manifest, 3,444,819 bytes apparent. An earlier figure here said 59 artifacts and 3,199,322 bytes; 59 is the report-file count, and the byte total was not reproducible, so both are replaced with re-measured numbers rather than adjusted. — core services (openlocalservices 8,162 lines, networkservice, voiceservice, projectservice, projectgit, maintainerservice, deployment, chatservice, apiserver), OLS's OWN gitcore conformance tests (`test_receive.cpp` 123 KB, `test_packfile.cpp` 47 KB — prior art for the §B pins), the full webui (app/monitor/project/chat/tts/ocr/voice.js, style.css), the two mains as the recovery holds them (`main-api.cpp`, `main-src.cpp`), the two build files as recovered (`CMakeLists-api.txt`, `CMakeLists-src.txt`), run/build scripts, and the design docs (`ols-plan.md` 81 KB, `image-model-status.md` 86 KB — hyphenated on disk; an earlier cite here used an underscore and matched nothing). Status caveat kept honest: near-zero LINE gaps (line coverage is complete per the per-file reports); "gapped" status in the manifest counts only unreplayable cross-rename EDITS. Lineage (operator + corpus): **api-server → imagegen (C:\Projects\imagegen) → open-local-services (api/ then src/)** — the rough history is why recovery merges all needle-matching paths into one timeline. The deployed **binary oracle also stands on the MSI** (`C:\Projects\open-local-services\open-local-services.exe` 84,333,568 B, 11-20 + stable-diffusion.dll). Distilled 2026-12-11 (batch B1 / OLS-1): suite `olsconf`, 7 cases in `src/tests/test_ols_conformance.cpp`, pin the page-name surface — `/api/models` object+models-array, the two-envelope card list, the `job_id` envelope (fleet answers 200 where the predecessor answered 202: recorded divergence), the bare newest-first jobs array with the record core fields, cancel→`cancelled` plus the naming refusals for unknown and ended ids, the no-engine 403 carrying the sentence both codebases share, the shared prefs keys (model/tiling/sage_attn) round-trip and rebuild persistence, and the gallery/refs `{items}` envelopes with honest totals. Engine-dependent parity stays X above; still remaining, operator-gated: run the exe as a live behavioral witness. fleet-cpp imagesvc still has never run a real generation |
| OLS page-surface divergences — recorded, not pinned | X | Measured 2026-12-11, each listed with its witness in `specs/image_studio_spec.md` §16: no Range/206/416 and no 2 MiB 413 on the file door (~/recovered/ols-source/imagegen-readme.md:223-225; ~/recovered/ols-source/apiserver.cpp:1722 vs imagesvc.cpp:2145-2153's 64 MiB cap); generate answers 200 where the predecessor answered 202 (~/recovered/ols-source/apiserver.cpp:2949); gallery states no offset window (~/recovered/ols-source/ImageService.h:58-61); prefs lacks blur_adult/offload and adds cpu (~/recovered/ols-source/imagegen-readme.md:220-221); unload of a non-held model is a safe no-op where the predecessor answered 404 "That model holds no memory" (~/recovered/ols-source/apiserver.cpp:2356); residency shape differs from statusJson's `{loaded,generating,resident,bytes,lru}` (~/recovered/ols-source/ImageService.cpp:3353-3395); `/api/jobs/<id>/events` refuses 403 where the predecessor streamed SSE (imagesvc.cpp:2371-2378); the page stopped asking it at B13 (2026-12-11): `streamJob` follows the refusal's own prescription, polling `/api/jobs/<id>` until the state ends and feeding each ending — the machine's own words for a failure, its own output for a render — through the page's event handling from the record (web/app.js:2621-2714) |

## §G — documentation housekeeping
| item | status | note |
|---|---|---|
| repository history replaced 2026-12-11 14:49:34 | S | **Operator action, recorded so a dead commit hash in this ledger is never again mistaken for a hallucinated citation.** Local checkout and remote both now carry a single root commit `32a7a5d "initial"` holding the whole tree as it stood at that moment; the ~113-commit lineage before it resolves nowhere, locally or on the remote. Verified rather than assumed, because content loss was the live question: `git ls-tree -r 32a7a5d` carries `src/tools/sessionweb_policy.hpp`, `git grep set_static_allowlist 32a7a5d` hits both `http_server.hpp` and the policy header, and `git grep every_page_link_points_at_a_destination 32a7a5d` hits `test_webhygiene.cpp`. **F0 and F1 survived the event; the history did not.** Standing consequence for every report in this repo from now on: **cite `file:line`, never a commit hash** — a pre-event hash cannot be checked by the next agent, and an unverifiable citation is indistinguishable from an invented one. No agent attempted recovery and none is to: the operator's rule puts ref creation, update and deletion outside agent hands, and the NUC clone was left untouched including whatever history it may still hold. Two lanes independently stopped rather than write into the changed state, and both were right to |
| specs spine (spec.md anchor + memory/board/sessions specs, studio status blocks) | S | this unit, 2026-12-11 |
| PROGRESS.md retired; README/AGENTS/Makefile/config/page PLAN-cites swept | S | this unit; the meter's meaningful rows live here and in the specs |
| dead `docs/PLAN.md:NNN` / `PLAN §N` cites in `src/` comments | P | the dead docs/ tree cites were scrubbed in N4 (2026-12-11): 34 cite lines de-pointerized or re-pointed across 5 files — collector.hpp 21, collector.cpp 7, test_collector.cpp 4, memory_proxy.hpp 1, imagesvc.cpp 1 (re-measured 2026-12-11 as the removed lines matching the docs/PLAN, docs/serves or docs/state prefixes; the N4 record's "35" also counted this matrix's own replaced row, not a src cite), the `docs/serves.md`/`docs/state.md` comment cites included; the two wire-visible refusal strings keep their cites (collector.cpp:676 cites docs/serves.md:13, :682 cites docs/PLAN.md:257 — changing them changes refusal text, a behavior change outside a docs unit). The bare `PLAN §N` form stands at 31 lines (`git grep -c "PLAN §" -- src/`, measured 2026-12-11; the same 31 measured on the pre-N4 tree, so N4 did not move it — the row's earlier "43" conflated classes). All PLAN-word lines in src/ number 44 = the 31 §-form lines + 13 §-less: the kept wire refusal collector.cpp:682, the boot-log cite control_server.cpp:848, ten comment mentions (collector.hpp:117/:575, memoryctl.cpp:28/:33, imagesvc.hpp:13, engine_api.h:16, sshx.hpp:4, sshx.cpp:4/:71, scrub.hpp:4), and projectsvc.cpp:4875's plain-English "PLANS" (a grep false positive, not a cite). All still point at the pre-reset OLS design doc and await a ruling |
| cite integrity (batch B2) | S | 2026-12-11: scan of 890 file:line cites in src/specs/web flagged 182; 111 repaired (21 out-of-range re-points, 32 refapi re-points to the living headers, stale-content and dead-target rewords), 71 whitelisted with reason (61 OLS-provenance `~/recovered/ols-source/`, 4 external-header, 4 dead-docs law, 2 illustrative); pin: `citelint` suite (2 cases), red/green witnessed |
| cite integrity (batch B4) | S | 2026-12-11: shift-sweep + content-anchor pass over the B2 tree — re-pointed the config.cpp off-by-one family (configured :360, port_in_range :335, host :344; ranges :318-360), store.hpp:79→:87 (memory_proxy ×2), http.cpp:164→:192 (collector.hpp:535), re-anchored the token_file no-I/O law to config.cpp:316-318 (config.cpp self-cite, config.hpp:42, memory_proxy.hpp:18), re-derived the projectsvc +2 cite family per site (historical-shape pointers reworded, not re-pointed), toml no_unknown_keys/field-rule cites → config.cpp:49-59 / :130-162, board_spec kHistoryCap → collector.hpp:84, Makefile CONTROL_SRC → :54; hardened `citelint` (tracked-only scan set via `git ls-files`, config+systemd roots, `Makefile:NN` now a matchable target, inverted-range rejection, `dead_docs_law` anchored to its two citers, `makefile_evidence` whitelist). B4b's content anchor prototyped but not wired — 55 over-capture hits measured on the repaired tree, staged (see Gates). citelint 2/2 green on the repaired tree — later on 2026-12-11 the builder's cold gate at e46576f measured 1059/1058/1 (cases/pass/fail), the one failure being citelint's: stderr's single violation line `cite-lint: config/webd.toml: cite config/memoryd.toml resolves to no tracked file` — the untracked-file class: a cite to a gitignored deploy file (config/memoryd.toml, .gitignore:9) resolves on the edit box, where the file is on disk, and fails on a clean clone, where it is not; the cite is re-pointed to the tracked config/memoryd.example.toml:17-19 and lands in this batch — no green run is claimed here; the tier-1 re-run is the builder's |
| cite integrity — projectsvc law-cites pass | S | 2026-12-11: four `file:line` law-cites in `projectsvc.cpp` repaired, each found by grepping the **quoted law text** rather than trusting the pointer. `:5013` and `:1303` invoked a law at `hpp:199-205`, which is method declarations (`branches_json`…`history_json`); the relative-path law is actually stated in this file at `:6460` and the each-fact-its-own-words law at `:5013-5016`. `:1301` cited `:1478` for "The path law first" — `:1478` is a `hash_blob_hex` call; the sentence lives at `:3237`. `:3182` cited `hpp:87` for the branches door description, which is at `hpp:93`, and `:3183` cited `hpp:135-137`, the ID-not-path law, for a name-field discipline that belongs with `hpp:140-142`. Two process notes, both worth keeping. First: **a "same-words law" does not exist anywhere in the tree** — grep finds the phrase only in the citing comment — so the comment was rewritten to the law's real statement rather than re-pointed at a near-miss. Second: a review pass cleared `:1299-1303` as honest history while the fourth bad cite sat inside that very block, which is why a lead re-reads the lines a report called clean. `citelint` cannot catch any of these: every cited line exists and is in range, so a cite landing on the right file's wrong line is invisible by construction — the known-hard part of this class, as B4b's 55 over-capture hits recorded. Gate: Tier 0 on the NUC exit 0; `citelint` exit 0. Not run: Tier-2, comment-only. Deliberately untouched: six pre-existing clang-format violations at `:9395-9398` and `:9623-9624`, proven to exist at HEAD (`:9393-9396`, `:9621-9622`, offset by this edit's two added lines) — a formatting unit of its own, not smuggled into a cite repair |
| dead `notes.md` cites in `src/` comments | S | swept 2026-12-11 (N4b): 48 dead cite lines across 20 files — the 51-grep census minus the 3 lane-convention mentions in `specs/lane_contract.md:10,15,30`, which stay (they document the convention). Per-site classes: 43 pointer-only drops keeping the law text (probe.cpp 3, fetch.cpp 1, collector.hpp 4, test_collector.cpp 3, collector.cpp 6, memoryd.cpp 2, memoryd_svc.cpp 1, memoryd_svc.hpp 5, session_push_svc.cpp 1, session_push_svc.hpp 1, http_client.hpp 1, http_client.cpp 2, http_server.hpp 2, test_http_client.cpp 1, store.cpp 1, store.hpp 2, test_memoryctl.cpp 2, test_memoryd.cpp 4, test_session_push.cpp 1); 3 pointer-only sentences removed as empty without the dead file (collector.hpp:80 "Deviation documented in notes.md §D2", collector.hpp:520 "Documented as decision D-9 in notes.md", memoryd_svc.hpp:52 "Historical numbered list: notes.md §P3-OQs"); 1 machine-absolute path removed with the V0-contract law kept inline (session_push_svc.hpp:4 `C:\Projects\memory\pusher\notes.md` — also an AGENTS.md:27 violation); 1 absent-sibling cite reworded honestly (test_store_lifecycle.cpp:23 `proof/lc_probe.cpp` + `proof/notes.md`, both absent — the measured-out-of-band law kept, non-carriage stated). Post-sweep `notes.md` grep in src/ = 0 hits (measured 2026-12-11) |

## §F — audio studio
| item | status | note |
|---|---|---|
| doors: 11 exact + 3 segment prefixes + wav byte door | S | 11 exact table doors (`voicesvc.cpp:695-705`, 5 GET + 6 POST) + 3 segment prefixes (`models/<id>/load`+`unload`, `voices/<name>`, `jobs/<id>` — the models prefix carries two actions, hence 4 segment doors under action-counting) + the wav byte door `/voice/audio/` (segment/wav handlers `voicesvc.cpp:806-908`); gate covers `/voice/` like `/api/` (`auth.cpp:210`) |
| TTS engine live on the NUC | S | qwen3-tts built from the operator's tar, load→speak→done→wav (114,134 B RIFF) witnessed 2026-12-10; `engine_standing:true` |
| voice subsystem spec provenance | X | `specs/audio_studio_spec.md` is fleet-RECONSTRUCTED, not stitched (`specs/EXTRACTION-PROVENANCE.md:20-26`): basis is the shipped voicesvc door table plus the corpus voice.html / voice.js / voiceservice.cpp witnesses; no stitch read-result ever existed for any voice-spec path (probes empty). An OLS-era original named `voice_studio_spec.md` is attested only as one line of a historical audit's 331-file withheld catalogue (`specs/EXTRACTION-PROVENANCE.md:24-26`); its bytes never entered any corpus fleet holds and no copy is reachable — the NUC path that catalogue named, `~/ols-final/tree-clean/`, is gone (absence re-measured 2026-12-11, lead). If a copy survives anywhere only the operator can say; until then the reconstruction stands as fleet's spec of record, witnesses-first per R3 |
| OCR studio recovery (OLS) | X | planned recovery item, no code |
| voice door parity vs the recovered predecessor (B5a) | X | The predecessor's WIRED voice doors are `/voice/api/*` (`~/recovered/ols-source/apiserver.cpp:3711-3942`; the page script calls the same names, `~/recovered/ols-source/voice.js:89,268,301,1807`), NOT the `/tts/api/*` block its readme documents (`~/recovered/ols-source/imagegen-readme.md:251-268` — an old prefix the recovered C++ never wires). fleet answered the wired set. Doors the predecessor stood that fleet does NOT (each an honest gap): model list `GET /voice/api/models` (`~/recovered/ols-source/apiserver.cpp:3711`), job list `GET /voice/api/jobs` (`:3726`), model download `POST …/models/<id>/download` (`:3833`), job cancel `POST …/jobs/<id>/cancel` (`:3862`) and the readme's job event stream (`~/recovered/ols-source/imagegen-readme.md:259`), the scripts family (`~/recovered/ols-source/imagegen-readme.md:263-266`, readme-documented but wired by neither codebase), and the preset wav (`~/recovered/ols-source/imagegen-readme.md:268`). fleet's seats: `src/servers/voicesvc.cpp:695-705` + page-name prefixes `:806-908`. Suite `olsvoice` (7 cases, `src/tests/test_ols_voice_conf.cpp`) pins the engine-free shapes; engine-dependent parity stays X. **B6a handler pass** (`~/recovered/ols-source/voiceservice.cpp`, 3,349 lines) upgrades the gap evidence: every listed predecessor door EXCEPT scripts, the preset wav, and the readme's job event stream is backed by a real handler there — model list `modelsListJson:1755`, job list `jobsListText:1414`, download `startDownloadJob:2982`, cancel `cancelJobOf:1436` — so those X rows are handler-backed gaps, not readme phantoms. The scripts family has NO handler (readme-only), the preset wav has no byte door (`serveFileOf:3106-3127` knows only render/voice kinds), and the readme's job event stream (`~/recovered/ols-source/imagegen-readme.md:259`) has no streaming handler either: its only wired route, `~/recovered/ols-source/apiserver.cpp:3851-3873`, answers job state on GET and cancel on POST, never a stream. Envelope divergences the handler revealed that fleet does NOT copy: library is a bare newest-first array (`libraryListJson:3008-3088`), voices is model-scoped `{model,library,presets}` (`voicesListJson:1233-1297`), and the byte-door URL laws are `/voice/files/{voice,render}/…` (`:1250,:2535,:3026`) where fleet narrows to `/voice/audio/<name>`. The predecessor LINKED its engine (`engineStateJson:2086`), so it had no seam-absent state — fleet's seam-absent speak refusal is fleet's own law |
| voice fleet-only doors | S | none: every fleet voice door has a predecessor counterpart. fleet's `/voice/audio/<name>` (`src/servers/voicesvc.cpp:889-907`) narrows the predecessor's `/voice/files/<sub>/<name>` (`~/recovered/ols-source/apiserver.cpp:3935-3942`); the predecessor's `/voice/api/health` alias (`~/recovered/ols-source/apiserver.cpp:3723`) fleet folds into `/voice/api/status` |
| web hygiene: inline `style=` (B7e) | X | The predecessor's static page law (`~/recovered/ols-source/imagegen-readme.md:290-293`) forbids inline `style=`/`onclick=` hiding behind the CSP. The event-handler half is CLEAN and pinned (suite `webhygiene`, `src/tests/test_webhygiene.cpp`); the inline-`style=` half is NOT — measured 2026-12-11: **9 sites** (`web/sessions.html:529,538,973`; `web/studio.html:999,1080,1144,1151,1262,1404`, re-measured 2026-12-11). Pinning it red-first is forbidden and moving the sites into stylesheet classes is a UI refactor, not a trivial fix, so it is deferred with this count |
| web hygiene: class-defined-in-css (B7e) | X | The predecessor's law "every class used is defined in `style.css`" cannot be pinned green yet: a static used-vs-defined census is unreliable on this tree because page-specific classes and script-built markup (`'<td class="…">'`) defeat a simple diff, so a green pin cannot be asserted honestly. Deferred pending a per-page harness; the event-handler and id-existence laws ARE pinned (suite `webhygiene` — 7 cases, measured 2026-12-12 via line-start FLEET_CASE census: B7 landed the two laws, B8 the client-body-cap pin as the third, B11 the door-doctrine pin as the fourth, the doc batch the page-link law as the fifth, WS-1 the credential-carry law as the sixth, and fd9e7da the credential-shape pin as the seventh). The id law's satisfaction is a whole-tree union — an id counts as defined anywhere in `web/` (page markup, an external script, or an inline `<script>` body), not necessarily on the page that reads it; cross-page, comment-token, and never-executed residues are admitted, and a per-page DOM harness is the tightening (B8d) |
| web auth: typed credential locked out by the fetch shim (B14) | P | The wrapped fetch in `web/key-shim.js` overwrote every caller's Authorization header with the stored ols-key and injected X-Api-Key from the same store whenever a key was stored, so the token an operator typed into the auth card never reached the door: auth.js's probe (`web/auth.js:205-208`) carried the stale stored credential instead, the machine answered the stale credential's 401, the card read "auth", and retyping the fresh token was overwritten again — locked out until localStorage was cleared by hand. Fixed by a precedence law: a caller that names an Authorization header owns its credential entirely — no overwrite, and no X-Api-Key injection either, because a door preferring X-Api-Key would otherwise read the stale store while the fresh token rides Authorization; the carry stands unchanged for callers that name no credential, which is the shim's purpose for pages that know nothing of the gate. Measured for the fix: every fetch caller on the shim's pages passes a plain-object headers form or none (no Headers instance, no pair array — grep measured 2026-12-11), so the plain-object scan is the whole of it and no form nothing uses is given handling. Browser witness run 2026-12-11 through the browser MCP against the deployed board, in the browser's own page context: the shim was exercised twice, once with a caller-named `Authorization` carrying a deliberately wrong value and once with no credential at all, and both answered 401 with `{"error":"unauthorized"}`. Two facts fall out, and the first pass of this row got the second one wrong, so it is restated here against the measurement rather than the inference. The profile holds two credentials: `sessionStorage.fleet_token`, which the pages' own calls carry and which the machine accepts — every board, studio, image and voice door in the request log answers 200 — and `localStorage.ols-key`, the legacy store the shim injects, whose value the machine rejects with 401. So the credential the operator actually authenticates with is fine, the shim's legacy store is stale, and a bare call that relies on the shim's injection alone fails while the application's own calls succeed. The no-overwrite half of the precedence law **is now witnessed**, and the witness needs no secret and no token rotation: on the same loaded page, a call naming no credential returns 200 — proving the store holds a credential the machine accepts — while a call naming an `Authorization` header with a deliberately wrong value returns 401. Had the shim still been overwriting the caller's header from the store, that second request would have succeeded with the stored credential, so the pair of answers has only one available explanation: the caller's header rode unaltered. That is the exact failure this row describes — a fresh token reaching the door or not — answered without touching either credential. The other half, that no `X-Api-Key` is injected alongside a caller-borne header, is **not** witnessed and is stated as such: this browser surface reports request lines and statuses and never request headers, and an extra header the machine does not act on cannot change any observable answer, so no status code separates the two cases. Closing that half needs header visibility or a harness this tree does not have — the decision function it would pin is pure and easily tested, but only by a JavaScript runner that does not exist here, and pinning it in C++ would be pinning a copy of the logic rather than the logic. An earlier version of this row asserted the browser surface was unavailable to the harness; that claim was false and is removed — the browser was reachable and the row had simply never been re-tested. The decisive repro stays as written below, and its final step is the operator's: a fresh credential must be typed into the card while a stale one sits in storage, and no agent may handle that token. This row moves when that typed-credential witness lands. unlock once so the bridge (`web/index.html:159-164`) writes ols-key; rotate the daemon token; reload and type the fresh token — pre-fix the probe carries the old stored key and the card reads auth forever; post-fix the probe carries the typed token and the card reads the machine's answer. This row moves when that witness lands |
| credential carry-out exposure window (WS-1; removed+pinned at `08a3d41`) | S | Dated record 2026-12-11, landed from audit-x1's 22:47 draft and measured by the implementer before landing: the machine-picker jump appended the held credential to the destination URL as `?key=` from the root commit `32a7a5d` — the carrier entered with the file and shipped in every build since — until `08a3d41` removed it and pinned it; `git log -S'key=' -- web/common.js` returns exactly those two commits (re-run this entry). Mechanism: `window.olsKey.get()` (a `get: stored` export retired 2026-12-11 by the key-shim dead-shape retirement — it no longer stands) returns the content of `localStorage["ols-key"]` (`web/key-shim.js:13`, the store's name still standing), which in a bridged session is the live fleet bearer token — `web/index.html:164` bridges the validated `fleetAuth.token()` into that store after the door flow — while the as-deployed measurement (B14 row above) found the store holding a rejected legacy value; the exposed class was the ols-key store's content either way. Reachable surfaces had a bridged token been the content: every `needs_token` door (`/api/`, `/git/`, `/voice/`, `/mcp` — `src/core/auth.cpp:201-211`) on any host sharing the daemon secret. Exposure destinations: the destination origin's browser history, Referer, and any access log; no consumer ever read a `key=` parameter (one producer, zero consumers, measured), so nothing authenticated and every exposure was pure credential-in-the-clear. Residual: historical logs on destination hosts — unverifiable from this tree; operator territory, and remediation is reserved to the operator. The legacy strip path (`key=` → replaceState) was retained and re-contextualized; regression pin: `webhygiene/no_web_js_appends_a_credential_query_to_an_outbound_url`. |
