# Progress

The external meter for this repo. It is deliberately narrower than the working ledger, which
stays out of git: this file claims only what can be checked from a clone, and every row says
how. When a row says *built*, it means the code is in the tree and named by the build; it does
not mean it passes today — run `make test` and read the output, because this file does not
assert a pass count for a tree that has been changing.

**Legend**

| mark | meaning |
|---|---|
| ✅ done | works, and the check in the last column passes on a normal machine |
| 🟡 built | in the tree and named by the Makefile; not proven by a run here |
| 🟶 partial | some of it works; the missing part is named, not hidden |
| ⬜ not started | no code, or contract only |
| ⛔ blocked | cannot proceed for a stated reason, usually a missing input or a dependency |

## Memory side

| item | what "done" means | status | how to check from a clone |
|---|---|---|---|
| core suite | `make test` → `fleet-test` exit 0, and a non-zero case count | 🟡 | the suite measures **851** `FLEET_CASE` sites across `src/tests/*.cpp`, counted by the Makefile's own method (`Makefile:12` — count lines beginning `FLEET_CASE(`); measured on this tree 2026-12-04. That is a count of cases, not a pass state — no result is asserted here. The exit law is in the harness (`src/core/test.cpp:46-48`): exit 0 iff `total > 0 && fail == 0` |
| store + `memoryctl` | claims are written, linted, folded; a git hook named `pre-commit` (a copy of `memoryctl`) refuses a bad line | 🟡 | target `Makefile:127-133`; the hook dispatches on its own basename at the top of `src/servers/memoryctl.cpp`; the suite exercises it by writing a `.git/hooks/pre-commit` |
| `memoryd` | four MCP tools round-trip: write → recall → context → trace, over HTTP with a token | 🟡 | `make memoryd`, start it with `--config`, then `curl -H "Authorization: Bearer …" http://127.0.0.1:9121/status` |
| store lifecycle | enable / disable / flag / unflag / drop, with a refusal rather than a migration | 🟡 | `src/tests/test_memoryd_lifecycle.cpp` counts 21 `FLEET_CASE` lines (Makefile:12 method); run them with `make test` |
| `memoryd` read surface | `/api/claims`, `/api/trace` page honestly: `total` from the store, `--` for what did not answer | 🟡 | `curl` both with and without the token; without it, expect 401 |
| control → memoryd proxy | board-side memory routes are gated and report a downstream failure as a downstream failure | 🟶 | stop `memoryd`, ask the board, and read the status code and the sentence; the decisions are pure functions in `src/core/memory_proxy.cpp` |
| agent MCP hookup | an agent host reads and writes the store through `memory` / `control` MCP servers | 🟡 | install `mcp-bundles/*`, export the two token vars, list tools from the agent |

## Fleet side

| item | what "done" means | status | how to check from a clone |
|---|---|---|---|
| `control-server` + board | serves the web page and a JSON board of hosts on `:9120` | 🟡 | `make control && ./build/fleet-control --config config/board.toml`, open `http://127.0.0.1:9120/` |
| probe | one self-contained TU, no fleet headers, linkable alone, copied to a host and run | 🟡 | `make probe && ./build/fleet-probe` on any Linux host |
| monitor parity | `serves[]` carries perf percentiles, cache stats and a 60-sample history | 🟡 | `curl -s …/api/board` and read the `serves` array (`src/servers/collector.cpp:486`) against the p50/p95/p99 triples (`:508-523`) and the history cap `kHistoryCap = 60` (`src/servers/collector.hpp:85`) |
| board ops | an op marked `destructive` is ARM then CONFIRM; the server publishes the flag | 🟡 | `curl -s …/api/op` shows `destructive` per op (`src/core/ops.cpp:327`); the page applies ARM→CONFIRM only to `destructive` ops (`web/app.js:689-709`). Named gap, stated: the destructive *visual* class `.opbtn.destructive` (`web/style.css:439`) is currently applied to the lifecycle Drop only (`web/app.js:804`); host op buttons render plain |
| lifecycle UI | the operator surface for enable/disable/flag/drop, in the page | 🟶 | landed: `#storecard` (`web/index.html:19`) + the STORE LIFECYCLE block (`web/app.js:724-1013`), seven columns (`app.js:869-872`); each control's availability is derived from the server's `state` field alone, so a `dropped` row renders all five buttons inert. Token entry exists: `web/auth.js:213-238` builds the Token card (label, password field, Unlock), and the token enters `sessionStorage` only after the probe validates it (`auth.js:249-256`). `/api/memory/trace` is called (`web/app.js:1140`) and the lineage table renders from its reply (`app.js:1098-1115`) |
| studio pages (image + project) | the studio pages exist and are served | ⬜ | **not shipped.** `web/imagegen.html`, `web/imagegen.js`, `web/project.html` and `web/project.js` are not in the tree. The two header nav links that pointed at them were 404s and have been removed. The studio CSS blocks are present in `web/style.css` for the future pages; no `/api/image*` or `/api/project/*` door answers on `:9120` |
| control full parity | the operator's capability checklist (file ops, firewall, network, wake-on-lan, arp) | ⬜ | — |
| `fleet-push` | transcripts are pushed to ingest within a bounded latency, with a kill switch | 🟡 | `make fleet-push` builds it (bare `make` does not — `all:` is fleet-test only); end-to-end against a live `memoryd` is unproven here |
| `zstdcat` | `.zstd` → stdout, with the exit law 2/1/0 | 🟡 | `src/tools/zstdcat.cpp`: usage error → 2 (`:53`), success → 0 (`:137`), every refusal path → 1 |
| nightly + backup + restore | quiet nights and a restore whose sha matches | ⬜ | — |

## Ports from the earlier incarnation (P16)

This repo's predecessor was unfinished and wrong in several places. The port is deliberate:
good code and good UI thinking come across, the old shape does not. See the law comments at
the top of each new header — they name what was refused and why.

| item | status | honest detail |
|---|---|---|
| ggml vendoring (pin + recipe + licence) | ✅ | `third_party/VENDORED.md` records the upstream, the exact revision, the licence and the reproduce recipe. The subtree itself is reproduced by recipe, not committed |
| ggml opt-in build targets | 🟡 | `make ggml` (`Makefile:419`) and `make ggml-vulkan` (`Makefile:517`) exist and are outside `all` (`Makefile:85`). No build result is asserted here — build them and read the output |
| image engine ABI | 🟡 | `src/engine/engine_api.h` is the contract: devices, per-device quant table asked **at load**, cooperative cancel, no exception across the boundary. No engine implements it yet |
| image studio (server) | 🟡 | implemented and suite-exercised (28 `FLEET_CASE` sites in `src/tests/test_imagesvc.cpp`, Makefile:12 method), and **nothing hosts it**: `imagesvc::register_doors` is defined at `src/servers/imagesvc.cpp:1853` with zero production callers — `grep -rn register_doors src/` finds the definition, the `src/tests/` sites, and `webd.cpp`'s call to the OTHER service's `register_doors` — so no `/api/image*` path answers on the wire. Semantics pinned in the tree: prefs refuses a dishonest `window_max` before applying anything (`imagesvc.cpp:1406-1409`), `/file/stat` shares `derive_file_stat` with the byte door (`:194`, used at `:1701`, `:1730`, `:1751`, `:1762`), and residency answers with `window_stated:false` (`:903-907`) |
| project studio (server) | 🟡 | all fourteen doors exist: `doors()` at `src/servers/projectsvc.cpp:2984-3002`, its 14 entries at `:2986-2999` — 7 GET / 7 POST, with `remote=true` only on fetch/pull/push (`:2997-2999`); `register_doors` builds one route per table row at `:3177-3203`. Pinned by `src/tests/test_projectsvc.cpp:510` (`doors().size() == 14`) and `:543` (paths set size 14); the suite counts 63 cases (Makefile:12 method). Host status: `make webd` builds `build/fleet-webd`, which calls `register_doors` (`src/servers/webd.cpp:400`) — but `webd` is opt-in (`all` is `fleet-test`, `Makefile:85`; rule `Makefile:152-162`), **not deployed**, and the daemon answering `:9120` links neither `projectsvc` nor `gitcore` (`Makefile:104-106`), so no `/api/project/*` path answers on a running box |
| `ols::gitcore` objects / refs / pack / wire / diff / merge | 🟡 | 22 files under `src/gitcore/`, stdlib-only, in the suite (`Makefile:77`; fleet-test prereqs `Makefile:87-88`) |
| `git fetch` over HTTP | 🟶 | the GET-only refusal is gone: `src/core/http_client.cpp` gained `post()` (`:613`) and `src/gitcore/fetch_http_fleet.cpp` posts the `upload-pack` ask. Pinned in the suite as shipped: a thin ref-delta borrow (`src/tests/test_gitcore_fetch.cpp:552`), an answer that fails writes nothing (`:657`), and `inflateZlibSpan` directly (`src/tests/test_gitcore_objects.cpp:323`); the shared chain bound `kMaxDeltaChain = 1024` (`src/gitcore/packfile.h:105`) is enforced in the fetch round loop with +2 slack (`src/gitcore/fetch.cpp:745`). What remains is one real end-to-end fetch — not witnessed here |
| `/git/…` route | 🟶 | the token gate already covers the `/git/` prefix (`src/core/auth.cpp:187-191`: exact `/mcp`, `/api/` prefix, `/git/` prefix) and no server registers a `/git/…` route yet, so the gate stands ready ahead of the route |

## Search, corpus, judgment

| item | status | honest detail |
|---|---|---|
| `websearch-server` | ⬜ | no code in the tree; the only mentions in `src/` are law-comments naming it as a future consumer (`src/core/auth.hpp:6`, `:81`). The dependency ruling (HTTP client vs libcurl) is open |
| search-MCP hardening | ⬜ | deferred until the memory side is green end to end |
| extraction primitives + runner | 🟡 | in the tree; the runner is Linux-only by design, and the Windows answers in `src/runner/window.cpp` are documented truths, not stubs |
| judge + queue drain | 🟶 | the drain runs in production: once at startup (`src/servers/memoryd.cpp:567`, refusal path `:569`) and on a 5 s tick in a `drainer` thread (`:574-579`) with an explicit stall path (`:585-591`); `:558-563` states why. What remains is the **judge** half wired onto that drain — stubs only today (`src/core/ops.cpp:13`, `src/servers/memoryd_svc.cpp:2819-2822`) |
| transcripts: encrypt then destroy | ⬜ | **not implemented.** There is no seal or encryption code in the store layer; `src/core/crypto.cpp` is HMAC over the store's SHA-256 (`crypto.cpp:5`), which is an integrity check, not a transcript seal. Encryption-at-rest is future work, and the destroy step is not wired either |
| fleet CA | ⬜ | tokens are files today |

## House rules, checked by inspection

| rule | how to check |
|---|---|
| no script files anywhere in the deliverable | `find . -name '*.sh' -o -name '*.ps1' -o -name '*.py' -o -name '*.cmd' -o -name '*.bat' -o -name '*.vbs'` → only vendored third-party sources, if any |
| servers read no environment | `grep -rn 'getenv\|environ' src/servers src/core` → no `getenv()` call in any module; every hit is the law-comment itself |
| a refusal carries a message and a hint | `src/core/honesty.hpp`, and the suite cases that pin it |
| times are ISO-8601 UTC on the wire, labelled in the UI | `web/app.js` (`showTs`, `fmtClock`, `zoneTag`) |
| forward-only git | process rule, no command in this tree rewrites history |
