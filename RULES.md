# fleet-cpp — RULES

Working folder: `C:\Projects\memory\fleet-cpp` — X1, Windows, no make; gates per SPEC `## gates` through the X1 door: direct clang++ (tier 0), `build\fleet-test.exe` (tiers 1/2), standing as the suite door until the codified link-door unit lands.
Deviations from the orchestrator norm, ruled: single-session, lanes dormant (R-M4); `.secrets`/`.env` shape-only — the tree reads zero env keys (R-M3); endpoint classes CLOSED/PUBLIC/LOCAL-ONLY/REFUSED-IN-WORDS, no SANDBOX (R-M5); instruments speccheck + stalecheck, C++ not python (R-M6); the hasWeather build script (Node, build-time only) stands inside the build-script exception — the two release doors drive it to build the generated weather page, `web/weather.html` (R-M7, 2026-12-14).
Cite rulings by id; re-proposing a ruled ruling is drift.

## rulings

Dated ledger; cite by id, a re-proposal is drift. Dates are measured, never guessed: the R-M family from this file's own commits (all 2026-12-14); R-1..R-3 from the citing tests' own "lead ruling" stamps; the rest carry no date anywhere in the tree and are recorded undated — their ruling record (handoff/lead.md) no longer stands (PLAN header, measured), and a guessed date would be a fabrication.

- **R-M3** — 2026-12-14 — `.secrets`/`.env` shape-only; the tree reads zero env keys; values never enter lane context.
- **R-M4** — 2026-12-14 — single-session, lanes dormant.
- **R-M5** — 2026-12-14 — endpoint classes CLOSED / PUBLIC / LOCAL-ONLY / REFUSED-IN-WORDS; no SANDBOX.
- **R-M6** — 2026-12-14 — instruments speccheck + stalecheck, C++ not python.
- **R-M7** — 2026-12-14 — the hasWeather build script (Node, build-time only) stands inside the build-script exception; the two release doors drive it to build the generated weather page, `web/weather.html`.
- **R-1** — 2026-12-11 — the speak door's absence law: with no TTS seam standing, speak names the absence (403 capability_unavailable, the honesty shape {code,message,detail,hint}). Cited test_voicesvc.cpp:349; container-law half test_engine_seam.cpp:102.
- **R-2** — 2026-12-11 — a locked page issues zero API calls; gated pages inject their main script inside fleetAuth.ready(). Cited test_webhygiene.cpp:1448; container-law half test_engine_seam.cpp:102.
- **R-3** — 2026-12-11 — refusal shapes: an unrouted POST and an unsupported HEAD answer the four-key honesty law {code,message,detail,hint}, never a bare body. Cited test_http_server.cpp:1008.
- **R-12** — undated in tree — speccheck is a C++ tool, not a script; it reports facts, never a verdict; wiring it into a gate is a separate ruling, not taken. Cited Makefile:1166.
- **R-15** — undated in tree — transport privacy (vendor OpenSSH + full TLS). A forge REQUIREMENT, not a ruling: SPEC forge-requirement-15 (SPEC:920); the subject of PLAN's "strike or fund R-15" unit. Cited SPEC:898/920, projectsvc.cpp:6382/6446/6451/11994, projectsvc.hpp:217, test_projectsvc.cpp:683/712.
- **R-26, R-27** — undated in tree — the false-in-tree claim they exist to prevent: a passing case must not read as certifying a law it does not cover. Cited test_webhygiene.cpp:1807.
- **R-29** — undated in tree — a status-only assert behind shared pre-parsing proves only that something refused; a refusal answers the quartet (code/message/hint), never silence. Cited test_projectsvc.cpp:4331, test_projectsvc_issues.cpp:166.
- **R-01..R-16** — not rulings: the forge requirement list (SPEC ## forge-requirements, SPEC:906-921). A cite of the form R-<n> resolves there; R-15 is carved out above.

Slim form, recorded: this file stays slim — the working folder, the X1 door, and the ruled departures above. The orchestrator skeleton's `## gates` / `## instruments` / `## patterns` / `## endpoints` live in SPEC (`## gates`), README and AGENTS, by the operator's deliberate shaping (0abf69c, 2026-12-14: "RULES.md down to the working folder and the deviations: the norm lives in SPEC, README and AGENTS"). The skeleton's absence is a named choice, never an omission.
