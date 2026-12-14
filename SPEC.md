# fleet-cpp — SPEC

## product

fleet-cpp is a personal fleet control plane: a git-backed memory store (memoryd), one web host
(fleet-control) serving the project, image, voice and session-forensics studios, and the toolchain
that moves sessions and engines between boxes. One product; every surface answers the same door law.

---

## stack

| aspect | pinned choice | source |
|---|---|---|
| language | **C++23**, no compiler extensions beyond what the Makefile passes | — |
| build | the official build route is the release doors: `build-rel.bat` (Windows — direct clang++ compilation, artifacts under `Release\`) and `build-rel.sh` (Linux — drives the root `Makefile`); the Makefile carries per-TU objects at `build/obj/<path>.o` with `-MMD`; `TEST_SRCS := $(wildcard src/tests/*.cpp)` so a new test TU links with no Makefile edit | `build-rel.bat`; `build-rel.sh`; `Makefile` |
| build compiler | the doors name the compiler: the Windows door (`build-rel.bat`) compiles with **clang++** (20.1.8 on X1) and nothing else; the Linux door (`build-rel.sh` → `Makefile`) pins **g++** (`CXX := g++`) | `build-rel.bat`; `build-rel.sh`; `Makefile` |
| tests | own harness `src/core/test.hpp` — `FLEET_CASE(suite, name)`, `FLEET_CHECK`, `FLEET_CHECK_EQ`; JSON on stdout; `argv[1]` is a substring filter over `suite.name`; **zero matched cases is a failure** | `src/core/test.hpp`; `src/core/test.cpp` |
| harness vocabulary | JSON on stdout: `cases[]` with per-case `suite`, `name`, `ok`, `failures[]` (file, line, message); top-level `matched`, `passed`, `failed` | `src/core/test.cpp` |
| transport | none |
| vendored | third-party sources (ggml subtree, zstd, libssh2, engine and TTS vendors) |
| secrets | files and headers only, mode `0600`; **zero-getenv** under `src/servers/` and `src/core/` — every knob arrives via argv plus one strict TOML that refuses unknown keys | — |
| wire time | ISO-8601 UTC seconds | `src/servers/voicesvc.cpp::iso_at` |
| git origin | `github.com/Yonneh0/fleet-cpp.git` | — |
| no scripts | absolutely zero scripts in this tree and none used in development: no `.sh`/`.bat`/`.ps1`/`.py`/`.pl` artifacts anywhere, and nothing but C++ in the build, gate and probe path. The only exceptions are the two release doors — the official build route — `build-rel.bat` and `build-rel.sh`, and the weather-page build they drive (`hasWeather/build.js` — Node, build-time only; the doors run it to produce the generated weather page, SPEC#weather-page) | — |

- **style** — flat `if`, no early-return chains for correctness paths, `snake_case` for functions and
  variables, `PascalCase` for types, `FLEET_` prefix for harness macros, error objects carrying
  `message` + `hint` for every refusal — the convention observed across `src/servers/`.

## entry-points

One line per binary. **Target** is the Makefile target.

### binaries

| name | path | what it does | target |
|---|---|---|---|
| `fleet-control` | `src/servers/control_server.cpp` | the board on **:9120**; host state, collector, settings doors, and the single host of every studio's doors; serves `web/` from disk | `control` |
| `memoryd` | `src/servers/memoryd*.cpp` | memory server on **:9121**; git-backed claim store, recall, trace, lifecycle, sessions side table, MCP `memory` | `memoryd` |
| `sessionweb` | `src/tools/sessionweb.cpp` | read-only forensics host for `web/sessions.html` over a corpus root given as argv; `sessionweb <corpus-root> [port] [quarantine-dir] [bind]`; binds **127.0.0.1:9333** unless a bind address is given; widening the bind is an operator decision, and the tracked unit shape passes none | `sessionweb` |
| `memoryctl` | `src/servers/memoryctl.cpp` | claim init / lint / fold / commit from the CLI; also runs as the store's `pre-commit` hook | `memoryctl` |
| `fleet-probe` | `src/probe/` | one self-contained TU, no fleet headers, linkable alone, copied to a host and run by the collector | `probe` |
| `fleet-push` | `src/servers/session_push.cpp` | the session pusher — ships session files into the store's queue | `fleet-push` |
| `runner` | `src/runner/` | the llama-aware extract/judge/chat runner; model paths arrive as `--model1b` / `--model2b` argv, required, never hardcoded | `runner` |
| `sessioncat` | `src/tools/sessioncat.cpp` | the pure scan/stitch surface under both forensics doors | `sessioncat` |
| `zstdcat` | `src/tools/zstdcat.cpp` | decompress session archives | `zstdcat` |
| `safetensors2gguf` | `src/tools/` | converts safetensors weights into the GGUF container the engine accepts | `safetensors2gguf` |
| `fleet-webd` | `src/servers/webd.cpp` | **dev-only** alternate studio host on :9122, never deployed | `webd` |
| `fleet-test` | `src/tests/*.cpp` | the whole suite as one binary; `./build/fleet-test [filter]` | `all` |

### libraries-and-seams

| name | path | what it does | target |
|---|---|---|---|
| `libfleet-engine.so` | `src/seam/sd_backend.cpp` over `src/engine/engine_api.h`, on the vendored stable-diffusion.cpp | the image engine seam: container refusal by name, device enumeration, quant table, load, still generation | `engine` |
| `libfleet-tts.so` | `src/tts/` over `src/tts/seam.hpp` | the qwen3-TTS seam — **qwen3-TTS only**, no second engine, no STT spine | `tts` |
| `libggml.a` / `libggml-vulkan.a` | `third_party/llama.cpp/ggml` | tensor library for the engine test fixtures (`ggml-quants`) and the runner llama link | `ggml`, `ggml-vulkan` |

- **seam-law** — linking either seam statically into a server is a regression of the seam law,
  regardless of what the tests then allow.
- **engine-opt-in** — the engine library is an opt-in build (`make engine`), absent from the default
  `all`, so the image doors answer the honest "no engine standing" refusal until it stands.

### web-pages

| page | path | what it is |
|---|---|---|
| board | `web/index.html` | machine panel, open-models cards, fleet activity chips, network panel, log |
| audio studio | `web/voice.html` | speak, library, saved voices |
| image studio | `web/imagegen.html` | model picker, ask, run following, gallery |
| project studio | `web/studio.html` | code and docs browsing, file-pinned issues, pull approvals, build control, settings |
| session forensics | `web/sessions.html` | every session, chat previews, user-message and tool-call tables, file table and tree |
| weather | `web/weather.html` (generated) | the hasWeather dashboard — city cards, charts, radar, the Donkey Runner — built by `hasWeather/build.js` into a self-contained single file; the release doors build and place it; generated output, gitignored (SPEC#weather-page) |

- **supporting-assets** — the five sheet pages are served by `fleet-control` from `web/` on disk, with
  `web/style.css` as the one shared sheet; the supporting assets are `web/common.js`, `web/auth.js`,
  `web/key-shim.js`, `web/status-cache.js`, `web/config.js`, `web/monitor.js`, `web/network.js`,
  `web/app.js` (image studio), `web/voice.js`, `web/board-graphs.js`, `web/ps-editor.js` (project
  studio editor), `web/favicon.ico` — 18 tracked files in `web/`. The weather page is the sixth page
  and not one of them: generated by `hasWeather/build.js` through the release doors, gitignored,
  carrying its own sheet inline.
- **app-js-ownership** — `web/app.js` belongs to the image studio, not the board.

### boot-units

| unit | tracked shape | note |
|---|---|---|
| control-server | `systemd/control-server.service.example` | the board's unit shape |
| memoryd | `systemd/memoryd.service.example` | the memory server's unit shape |
| sessionweb | `systemd/sessionweb.service.example` | the forensics host's unit shape |

- **deployment-law** — fleet-cpp runs as **proper system services installed under `/usr/local`**, not
  as userspace applications launched from the build directory. `WorkingDirectory=/usr/local/share/fleet`
  is load-bearing, because `sessionweb` and `fleet-control` resolve their `web/` static directory
  relative to the current directory.

## files

Planned footprint — the complete public surface this spec owns. speccheck diffs this table against the tree; a tree file the table does not declare is a finding, never an automatic line. What the table intentionally omits, by ruling: the gate and the plumbing — test TUs (src/tests/**; the gate stands through the Makefile door and the harness rows above), portability shims (src/core/compat/**), and internal files that own no door, page, seam, contract, or build door (src/core internals, tool-internal headers, service cores behind their host rows). Directory rows (src/gitcore, web/vendor/) cover their contents.

| path | purpose | public symbols |
|---|---|---|
| src/servers/control_server.cpp | fleet-control daemon (:9120): board, collector wiring, settings doors; single host of every studio door; serves web/ from disk | none |
| src/servers/memoryd.cpp | memoryd daemon (:9121) door surface | none |
| src/servers/memoryd_svc.cpp | memoryd service core: git-backed store, recall, trace, lifecycle, sessions side table, MCP | none |
| src/servers/memoryd_svc.hpp | memoryd service-core API | none |
| src/servers/memoryctl.cpp | claim init / lint / fold / commit from the CLI; runs as the store pre-commit hook | none |
| src/servers/imagesvc.cpp | image studio doors — census 29 rows: 16 /api/image/* doors + 13 page-name aliases; the table is the surface | none |
| src/servers/projectsvc.cpp | project studio doors — census 69 rows / 60 unique paths (29 GET / 40 POST); the table is the surface | doors, kDoors, register_doors |
| src/servers/voicesvc.cpp | voice studio doors: /voice/api/* + the /voice/audio/ byte door; qwen3-TTS only | none |
| src/servers/voicesvc.hpp | voice studio doors API | none |
| src/servers/configsvc.cpp | settings + service doors (5 rows / 3 paths) | none |
| src/servers/collector.cpp | board collector: host telemetry, percentile computation | none |
| src/servers/collector.hpp | collector API | kHistoryCap |
| src/servers/session_push.cpp | fleet-push: ships session files into the store queue | none |
| src/servers/webd.cpp | dev-only alternate studio host (:9122), never deployed | none |
| src/core/auth.cpp | the Bearer-token gate for /mcp, /api/, /git/, /voice/ | needs_token |
| src/core/http_server.cpp | HTTP server transport (v1) carrying every door | none |
| src/core/http_server.hpp | HTTP server transport routing API | none |
| src/core/memory_proxy.cpp | control-to-memoryd same-origin forwarding hop; pure decisions separate from the one I/O function | none |
| src/core/store.cpp | git-backed claim store | none |
| src/core/store.hpp | store contracts | none |
| src/core/test.cpp | test-harness implementation behind fleet-test | none |
| src/core/test.hpp | FLEET_CASE harness API | none |
| src/core/version.hpp | the version law: the commit a binary stands on and the moment of its build | commit, moment, version_string, stamped |
| src/gitcore | git object/wire/serve library under the /git/<slug>/* smart-HTTP wire | none |
| src/engine/engine_api.h | the dlopen seam to the image-engine library — never linked into the server | iea_quant_count, iea_quant_at |
| src/seam/sd_backend.cpp | image engine seam source; builds libfleet-engine.so (make engine) over vendored stable-diffusion.cpp | none |
| src/tts/seam.hpp | qwen3-TTS dlopen seam; builds libfleet-tts.so, qwen3-TTS only | none |
| src/tts/wav.hpp | the RIFF/WAVE byte-shape helper of the voice surface — one fmt chunk, one data chunk, 16-bit LE PCM mono; header-only, owns no door | none |
| src/runner/main.cpp | runner entry: llama-aware extract/judge/chat; model paths arrive as required argv | none |
| src/runner/route.cpp | runner model routing | none |
| src/runner/route.hpp | runner routing API | none |
| src/runner/window.cpp | runner context window | none |
| src/runner/window.hpp | runner window API | none |
| src/runner/engine.hpp | runner engine interface | none |
| src/probe/probe.cpp | fleet-probe: one self-contained TU, no fleet headers, linkable alone, run by the collector | none |
| src/tools/sessioncat.cpp | sessioncat: the pure scan/stitch surface under both forensics doors | none |
| src/tools/sessionweb.cpp | sessionweb: read-only forensics host for web/sessions.html over a corpus-root argv, 127.0.0.1:9333 | none |
| src/tools/sessionweb_policy.hpp | sessionweb allowlist (membership-gated) | none |
| src/tools/zstdcat.cpp | zstdcat: decompress session archives | none |
| src/tools/stalecheck.cpp | the release door's staleness oracle and UTC clock — one TU, stdlib only, compiled by build-rel.bat | none |
| src/tools/speccheck.cpp | the footprint instrument: diffs this table and the surface/endpoint tables against the tree; one TU, stdlib only, the make speccheck door | none |
| src/tools/safetensors2gguf.cpp | safetensors-to-GGUF conversion for the engine container | none |
| web/index.html | board page: machine panel, open-models cards, fleet activity chips, network panel, log | none |
| web/voice.html | audio studio page: speak, library, saved voices | none |
| web/imagegen.html | image studio page: model picker, ask, run following, gallery | none |
| web/studio.html | project studio page: code and docs browsing, file-pinned issues, pull approvals, build control, settings | none |
| web/sessions.html | session forensics page: every session, chat previews, message and tool tables, file table and tree | none |
| web/style.css | the one shared stylesheet across all five pages | none |
| web/favicon.ico | the board's favicon | none |
| web/app.js | image studio script (belongs to the image studio, not the board) | none |
| web/voice.js | audio studio script | none |
| web/board-graphs.js | board graphs script | none |
| web/common.js | shared page support | none |
| web/auth.js | page auth: FLEET_AUTH_PROBE before auth.js; boot only inside fleetAuth.ready() | none |
| web/key-shim.js | shared page support (key shim) | none |
| web/status-cache.js | shared page support (status cache) | none |
| web/config.js | shared page support (config) | none |
| web/monitor.js | shared page support (monitor panel) | none |
| web/network.js | shared page support (network panel) | none |
| web/ps-editor.js | project studio editor component: mounts the vendored CodeMirror view in #ps-editor; the viewer's edit mode, never touches the wire (SPEC#editor-codemirror-core) | none |
| web/vendor/ | vendored browser assets | none |
| systemd/control-server.service.example | tracked unit shape for the board service | none |
| systemd/memoryd.service.example | tracked unit shape for the memory service | none |
| systemd/sessionweb.service.example | tracked unit shape for the forensics host | none |
| Makefile | the build doors: all (fleet-test), control (daemon), engine, tts, gate tiers, the version stamp | none |
| build-rel.bat | the Windows release door: committed-code check, version stamp, artifacts under Release\ with sha256 sums | none |
| build-rel.sh | the Linux release door, the same laws | none |
| hasWeather/ | the weather dashboard source tree: the page sources (index.html, donkey.html), css/, js/, docs and build.js — the release doors build web/weather.html from it | none |
| web/weather.html | the generated weather page — built by hasWeather/build.js through the release doors and placed here; gitignored, the doors carry the output (SPEC#weather-page) | none |

## surface

Kind | name | locator. The locator is an object anchor — `file::symbol` (function, constant, table or test case) — so a cite survives edits that move lines; where no symbol owns it, the declaring section.

| kind | name | locator |
|---|---|---|
| route | /api/board | src/servers/control_server.cpp::route_board |
| route | /api/system | src/servers/control_server.cpp::main |
| route | /api/peers | src/servers/control_server.cpp::main |
| route | /api/monitor | src/servers/control_server.cpp::main |
| route | /api/events | src/servers/control_server.cpp::route_events |
| route | /api/memory/claims | src/servers/control_server.cpp::route_memory_claims |
| route | /api/memory/trace | src/servers/control_server.cpp::route_memory_trace |
| route | /api/memory/op | src/servers/control_server.cpp::route_memory_op |
| route | /api/config (GET/POST) | src/servers/configsvc.cpp::Store |
| route | /api/service — GET answers the truth of a shell-started build; POST refuses every hand | src/servers/configsvc.cpp |
| route | /api/webui/expand | SPEC.md#endpoints |
| route | /api/project/* — 69 rows / 60 paths; nine dual-verb: pulls, issues, meta, builds, settings, tags, keys, trust-host, tree | src/servers/projectsvc.cpp::kDoors |
| route | /api/image/* + page-name aliases — census 29 rows (16 + 13); the table is the surface | src/servers/imagesvc.cpp::k_doors |
| route | /api/image/model/load | src/servers/imagesvc.cpp |
| route | /api/generate + studio twin /api/image/generate | src/servers/imagesvc.cpp |
| route | /api/jobs/<id>/events — 403; no event stream | src/servers/imagesvc.cpp |
| route | /api/jobs/<id>/cancel | src/servers/imagesvc.cpp |
| route | /api/refs + /api/image/refs — two envelopes | src/servers/imagesvc.cpp |
| route | /api/timings | src/servers/imagesvc.cpp |
| route | /api/gallery + /api/image/gallery — two envelopes | src/servers/imagesvc.cpp |
| route | /api/gallery/<name> — GET and DELETE onto one hand | src/servers/imagesvc.cpp |
| route | /api/image/file?kind=outputs | src/servers/imagesvc.cpp |
| route | /api/models | src/servers/imagesvc.cpp |
| route | /api/prefs | src/servers/imagesvc.cpp |
| route | /api/models/<id>/download — the named download door: refuses in words; weights arrive by hand | SPEC.md#image-studio |
| route | /voice/api/status | src/servers/voicesvc.cpp::Store::status_doc |
| route | /voice/api/model-cards | src/servers/voicesvc.cpp::Store::model_cards_json |
| route | /voice/api/model-stats | src/servers/voicesvc.cpp::Store::model_stats_json |
| route | /voice/api/library | src/servers/voicesvc.cpp::Store::library_json |
| route | /voice/api/voices | src/servers/voicesvc.cpp::Store::voices_json |
| route | /voice/api/library/delete | src/servers/voicesvc.cpp::Store::library_delete |
| route | /voice/api/voices/save | src/servers/voicesvc.cpp::Store::voice_save |
| route | /voice/api/voices/rename | src/servers/voicesvc.cpp::Store::voice_rename |
| route | /voice/api/voices/delete | src/servers/voicesvc.cpp::Store::voice_delete |
| route | /voice/api/speak | src/servers/voicesvc.cpp::Store::speak |
| route | /voice/api/listen — refuses in words; no second engine | src/servers/voicesvc.cpp::serve_post |
| route | /voice/api/models/<id>/load and /unload | src/servers/voicesvc.cpp::Store::model_load / ::Store::model_unload |
| route | /voice/api/voices/<name> | src/servers/voicesvc.cpp::Store::voice_named |
| route | /voice/api/jobs/<id> | src/servers/voicesvc.cpp::Store::job_doc |
| route | /voice/audio/ — byte door, audio/wav, no-store | src/servers/voicesvc.cpp::Store::audio_bytes |
| route | /git/<slug>/* smart-HTTP — read path and receive path, same port, same token gate | src/gitcore; SPEC.md#project-studio |
| route | /mcp — JSON-RPC 2.0 subset; four MCP tools; the only MCP door of the fleet | src/servers/memoryd.cpp |
| route | /api/claims — browse-only claim forensics; includes disabled claims | src/servers/memoryd.cpp |
| route | /api/sessions — full list, no paging | src/servers/memoryd.cpp |
| route | /api/sessions/detail | src/servers/memoryd.cpp |
| route | /api/sessions/inventory — metadata only | src/servers/memoryd.cpp |
| route | /api/sessions/extract — ARM then CONFIRM | src/servers/memoryd.cpp |
| route | /api/sessions/stitch — refused on gaps | src/servers/memoryd.cpp |
| route | /ingest — session intake with queue drain (drain_and_rewrite) | src/servers/memoryd.cpp |
| route | /api/ingest — the fleet-push envelope target | src/servers/memoryd.cpp |
| route | /api/lifecycle — POST lifecycle hands | src/servers/memoryd.cpp |
| route | /api/trace — evidence + lineage for one claim (`claim_id=c-<10hex>`) | src/servers/memoryd.cpp::route_trace |
| route | /api/sessions/search — query over the side table | src/servers/memoryd.cpp::route_sessions_search |
| route | /api/sessions/export — the 8 MiB export, truncation flagged | src/servers/memoryd.cpp::route_sessions_export |
| route | /api/sessions/coverage — corpus coverage of the side table | src/servers/memoryd.cpp::route_sessions_coverage |
| route | /api/sessions/<id-encoded>/files — one session's files; the id percent-encoded | src/servers/memoryd.cpp (prefix route) |
| route | /status — store status; the gate checks it under its `/api/status` name | src/servers/memoryd.cpp::route_status |
| route | board page | web/index.html |
| route | audio studio page | web/voice.html |
| route | image studio page | web/imagegen.html |
| route | project studio page | web/studio.html |
| route | session forensics page — LOCAL-ONLY host 127.0.0.1:9333 | web/sessions.html |
| route | weather page — generated by hasWeather/build.js through the release doors | web/weather.html |
| key | control token — mode 0600 or the server refuses to boot | /etc/fleet/control.token |
| key | memoryd token — mode 0600 | /etc/fleet/memoryd.token |
| key | FLEET_BIND | <studio root>/fleet.env |
| key | FLEET_PORT | <studio root>/fleet.env |
| key | FLEET_CONFIG | <studio root>/fleet.env |
| key | FLEET_TOKEN_FILE | <studio root>/fleet.env |
| flag | --model1b — required; never hardcoded | src/runner/main.cpp |
| flag | --model2b — required; never hardcoded | src/runner/main.cpp |
| flag | sessionweb argv — corpus-root, port, quarantine-dir | src/tools/sessionweb.cpp |
| table | sessions side table — under the store root, served at /api/sessions* | SPEC.md#memory |
| table | model cards — runtime scan of the weights directory; no model table in this tree | SPEC.md#image-studio |
| manual | store pre-commit hook — runs as a git hook, not a door | src/servers/memoryctl.cpp |

## endpoints

### auth-classes

- **gate-law** — the token gate is `needs_token` in `src/core/auth.cpp`: exact `/mcp`, prefix
  `/api/`, prefix `/git/`, prefix `/voice/`; statics exempt.

| class | covers | rule |
|---|---|---|
| **CLOSED** | exact `/mcp`; prefix `/api/`; prefix `/git/`; prefix `/voice/` | Bearer token required. Token files mode `0600` or the server **refuses to boot**. Token bytes never appear in logs, commits, or reports — they travel read into headers only |
| **PUBLIC** | static pages and assets under `web/` | served without a token, so the token gate itself can render |
| **LOCAL-ONLY by default** | `sessionweb` :9333 | bound to `127.0.0.1` unless the unit passes a bind address (a deployed unit may pass its LAN address; the operator owns that exposure); a separate, narrower allowlist (`src/tools/sessionweb_policy.hpp`) — membership-gated, and proven so: `/`, `/favicon.ico`, `/config.js` answer 404 |
| **REFUSED-IN-WORDS** | any door that does not exist, and any hand a service cannot do | answered with `code`, `message`, `hint` — never a silent 404 and never an approximation |

- **auth-order** — a page's own auth order is fixed: `window.FLEET_AUTH_PROBE` runs **before**
  `auth.js`, and boot happens **only inside** `fleetAuth.ready()`. There is no
  `if (window.fleetAuth) … else boot()` escape hatch anywhere in the tree, pinned by the
  webhygiene suite.
- **page-to-door** — a page may only ask doors that stand, with the shape the door reads. Wire
  mismatches found from one side only are defects, not assumptions.
- **nav-law** — header links name only pages that exist; a link to a page that never shipped is a
  defect.

### fleet-control-9120

| class | path | auth | expected | handler |
|---|---|---|---|---|
| CLOSED | `/api/board` | token | whole board: hosts with cpu/mem/disk/net/gpus/serves, nulls paths, event tail, meta; `serves[]` carries p50/p95/p99 and a 60-sample history | `src/servers/control_server.cpp::route_board` |
| CLOSED | `/api/system`, `/api/peers`, `/api/monitor` | token | poll-based page feeds. **No SSE** — poll only | `src/servers/control_server.cpp::main`; bodies `src/servers/statussvc.cpp` (`system_json`, `peers_json`, `monitor_json`) |
| CLOSED | `/api/events` | token | poll-based page feed. **No SSE** — poll only | `src/servers/control_server.cpp::route_events` |
| CLOSED | `/api/memory/claims`, `/api/memory/trace`, `/api/memory/op` | token | the memory hop, gated and proxied to :9121; decisions are pure functions in `src/core/memory_proxy.cpp`, and a downstream failure is reported **as a downstream failure** | `src/servers/control_server.cpp::route_memory_claims` / `::route_memory_trace` / `::route_memory_op` |
| CLOSED | `/api/config` (GET/POST) | token | four `.env`-style rows (`FLEET_BIND`, `FLEET_PORT`, `FLEET_CONFIG`, `FLEET_TOKEN_FILE`) in `<studio root>/fleet.env` — **paths and addresses only, never token bytes**; each value one line within 4 KiB, and the studio root is single-writer (the door's mutex is per-process — two daemons on one root race) | `src/servers/configsvc.cpp::Store` |
| CLOSED | `/api/service` (GET) / POST | token | GET answers the truth of a shell-started build; **POST refuses every hand** with `CAPABILITY_UNAVAILABLE`, pinned 403 | `src/servers/configsvc.cpp` |
| CLOSED | `/api/webui/expand` | token | states that pages are served from `web/` on disk | `src/servers/configsvc.cpp` |

- **board-door-locations** — the board surface registers in `src/servers/control_server.cpp`'s
  `main`: `/api/board` via `route_board`, `/api/events` via `route_events`, the memory hop via
  `route_memory_claims` / `route_memory_trace` / `route_memory_op`; `/api/system`, `/api/peers`,
  `/api/monitor` register inline there (their bodies are `statussvc`'s `system_json`, `peers_json`,
  `monitor_json`); the studio mounts are the `register_doors` calls (project, image, voice) plus
  `git->mount`, and configsvc registers via `fleet::configsvc::register_doors`. Settings doors:
  `src/servers/configsvc.cpp::doors()` (**5 rows / 3 paths**).
- **board-percentiles** — the perf triples are computed collector-side in
  `src/servers/collector.cpp::host_to_entry_json`; the 60-sample history cap is
  `src/servers/collector.hpp::kHistoryCap`.

### memoryd-9121

| class | path | auth | expected | handler |
|---|---|---|---|---|
| CLOSED | `/mcp` | token | JSON-RPC 2.0 subset over streamable-http; **four MCP tools**; the fleet's only MCP door | `src/servers/memoryd.cpp::route_mcp` |
| CLOSED | `/api/claims` | token | browse-only claim forensics; **includes disabled claims**, which is deliberate (the two-index law) | `src/servers/memoryd.cpp::route_claims` |
| CLOSED | `/api/trace` | token | evidence + lineage for ONE claim (`claim_id=c-<10hex>`); one claim per call | `src/servers/memoryd.cpp::route_trace` |
| CLOSED | `/api/lifecycle` | token | POST lifecycle hands — the operator path, riding the same event sequence `memory_write` uses | `src/servers/memoryd.cpp::route_lifecycle` |
| CLOSED | `/api/sessions` | token | the full side-table list, no paging | `src/servers/memoryd.cpp::route_sessions_list` |
| CLOSED | `/api/sessions/search` | token | query over the side table | `src/servers/memoryd.cpp::route_sessions_search` |
| CLOSED | `/api/sessions/export` | token | the 8 MiB export; truncation flagged, never silent — `cap_bytes` + `truncated` | `src/servers/memoryd.cpp::route_sessions_export` |
| CLOSED | `/api/sessions/coverage` | token | corpus coverage of the side table | `src/servers/memoryd.cpp::route_sessions_coverage` |
| CLOSED | `/api/sessions/<item>` | token | the prefix door: `detail`, `inventory`, `extract` (ARM then CONFIRM), `stitch` (refused on gaps), `<id-encoded>/files` | `src/servers/memoryd.cpp` (route_prefix) |
| CLOSED | `/status` | token | store status; the gate checks it under its `/api/status` name | `src/servers/memoryd.cpp::route_status` |
| CLOSED | `/ingest` | token | session intake, one envelope per POST, with queue drain (`drain_and_rewrite`); the gate checks it under its `/api/ingest` name — the fleet-push envelope target | `src/servers/memoryd.cpp::route_ingest` |

- **one-writer** — `memoryd` is never signalled, and `~/memory` is never re-initialised or
  deleted; the drain side of that law is pinned by test.

## ui

- **design-law** — the web surface keeps the **deployed baseline page design, layout and style**.
  The baseline is held outside the tree; the tree carries no copy of it.
- **baseline-readonly** — look-and-feel units measure only against the held baseline;
  recovery artifacts are never a measuring stick, and the baseline is never written to, copied
  into the tree, or committed.
- **additive-only** — work is **additive only**: the status page carries the inference and memory
  graphs and activity monitors with no content, details or controls there, and the header
  navigation gains entries for the session tooling, the fleet board, and the memory controls.
- **no-redesign** — re-designing is not an available move: no new layouts, no restyling, no
  modernising pass. A unit that changes look or layout without an explicit request is a defect
  **even when its tests pass**.
- **conformance-vocabulary** — the shared sheet provides `section.panel` with `.panel-title`,
  `.machine-chips` / `.chip`, `.pill-row` / `.pill`, `.log-panel`, and
  `<link rel="stylesheet" href="style.css">`; pages must therefore use them. The sheet is
  `web/style.css`.
- **style-single-sheet** — `web/style.css` is the single sheet, carrying the baseline plus the
  fleet's additive rules, including a global `[hidden] { display: none !important }` (without it
  a `.panel { display:flex }` beats the UA `[hidden]` and renders a hidden section visible).
- **no-inline-style** — zero inline `<style>` blocks and zero `style=` attributes tree-wide, across
  the five sheet pages — enforced by the `webhygiene` suite, not by convention. The generated weather
  page is named generated in the suite and declared in SPEC#weather-page: it carries its own sheet
  inline by design, and is not one of the five.
- **nav-existence** — every header link names a page that **exists**. A link to a page that never
  shipped is a defect — which is why the nav carries **no memory-controls entry yet**: the page does
  not exist.
- **verification-law** — web surfaces are verified **through the browser MCP against what the live
  page renders, read from the DOM** — not against a reading of the markup. No external image set is
  evidence: only a capture taken in the verifying session counts, and **no row, plan, or report may
  claim validation against a reference it never captured**. A locked page is honest unauthenticated
  state — **neither pass nor defect** — and the typed-credential step is a manual, offline act,
  never reported as passed.

## behaviour

These are product requirements, not implementation notes; each is pinned by named cases.

- **behaviour-door-say** — pages render only what doors answered; every absence is a named sentence;
  state words are facts.
- **behaviour-honest-refusals** — `message` + `hint`; an unobserved value prints `--`, never zero. A
  refusal is a correct answer and is *recorded as a pass of the door*, not as a failure of the
  product.
- **behaviour-degraded** — the board reporting `status:"degraded"` while exactly one host row is
  stale is the specified reading; **do not weaken it to hide a down host.** The pin stands at
  `src/tests/test_collector.cpp`'s `collector/staleness_with_injected_clock`.
- **behaviour-transport-none** — `transport=none` is legal: a host row with no serve is a valid
  configuration; the collector may mark such a host ready from its memoryd slot, and `scrape_memory`
  deliberately never stamps serve state.
- **behaviour-staleness** — staleness is 3 × the scrape interval, applied by the collector's
  staleness pass; aging is measured, not assumed.
- **behaviour-queued-forever** — a generate for a real-but-unloaded card receipts a job and waits;
  the worker never loads on a job's behalf. See `SPEC.md#image-studio`.
- **behaviour-save-refusal** — a save that could never be used is refused: voice references must
  carry the ending the resolver looks for.
- **behaviour-shutdown-order** — everything a request handler can touch — the studio Stores, the
  collector — is declared **before** the HTTP server in `control_server`'s main
  (`src/servers/control_server.cpp`: `coll`, then `studio`, then `srv`); `srv.stop()` joins every
  worker before locals unwind, and `~Server` calls `stop()` as the belt. Reordering those
  declarations, or returning between `srv.start()` and the stop sequence at the end of `main`,
  lets handlers reach destroyed Stores.
- **behaviour-no-model-names** — no model names in the tree: model identity is an input and
  selection arrives as argv; a hardcoded model name is a defect.
- **behaviour-zero-getenv** — zero-getenv under `src/servers/` and `src/core/`: every knob arrives
  via argv plus one strict TOML.

## deploy

| aspect | pinned form |
|---|---|
| **form** | **proper system services** — `fleet-control`, `memoryd`, `sessionweb` as systemd-shaped units; binaries in `/usr/local/bin`, web tree at `/usr/local/share/fleet/web`, configs in `/etc/fleet/` |
| **mechanics** | the deployment tree moves only by `git pull --ff-only` from origin, never by hand; it changes by no other route |
| **no transfers** | **No out-of-band file transfers of any kind** — the tree moves only by git. The build directory is not a deployment. |
| **history** | **Forward-only**: no revert, reset, rebase, amend, force-push, or reference delete, ever |
| **restart authority** | `fleet-control` and `sessionweb` may be restarted **only under explicit authorization**; `memoryd` is **never** signalled (one writer). Nothing changes what starts at boot without an explicit brief. |
| **daemon build** | `make -j8 control` builds the daemon — `make all` builds only `fleet-test`. **Staleness is proven by binary mtime against the commits it must contain.** |
| **install** | replace via **cp-new-then-mv**; a direct `cp` onto a running image fails `ETXTBSY`, and a restart issued after that failed copy runs the **old** binary |
| **token** | `/etc/fleet/control.token`, `memoryd.token`, mode `0600`; read into headers only; **never echoed into logs, commits, reports, or a browser** |
| **corpus** | corpora are **read-only** territory; the store root is never re-initialised or deleted |
| **unit shape** | every service the fleet runs has a **tracked unit shape** at `systemd/<name>.service.example`; the installed copy is machine state and is ignored with the install report, so a rebuilt box is assembled from the tracked shape rather than from memory |

- **measured-deployment** — the live deployment state (which units are active, installed-binary
  parity, restart counts, restart downtime) is a dated deployment fact; it lives in the run records,
  not here.

## versioning

- **version-law** — there are no version numbers. The version a binary carries is the commit
  its code stands on, stamped with the moment of the build; the commit hash is embedded in the
  executable and IS the version. A build that cannot reach git stamps "unknown" and says so;
  a release refuses an uncommitted tree, because a released binary carrying a commit older
  than its own code would lie about what it is.
- **version-stamp** — the stamp is a generated translation unit (`build/version_stamp.cpp`),
  written by each build door: the Makefile rule (always-fresh edge — a no-change run recompiles
  the one stamp TU and relinks, never the rest of the tree), `build-rel.bat` and `build-rel.sh`.
  Every binary links it except `fleet-probe`, whose law (one self-contained TU, no fleet
  headers) exempts it; the probe's version is the tree it was copied from, stated by the
  release record.
- **version-surface** — a binary states its version at startup (the daemons' first diagnostic
  line); `/api/system` carries `version` and `commit`; `sessioncat --version` prints the stamp.
- **release-doors** — `build-rel.bat` (Windows) and `build-rel.sh` (Linux) are the release
  build: committed code first, the version stamp, artifacts under `Release/` with their sha256
  sums and a build-info note naming what the box did not build and why. What a box cannot
  build is named with its reason; silence about a missing target is the defect. The repository
  carries source, not binaries; an archive is committed with `git add -f` only when publishing
  a release is meant. The scripts never commit.

## done

| verifiable | progress |
|---|---|
| the board renders machine panel, memory hop, open-models cards, network panel and log from live doors on :9120 | board |
| the project studio answers /api/project/* — census 69 rows / 60 unique paths — under the door law | project studio doors |
| every branch of a project stands a persistent writable tree, and several dirty trees are tracked independently and honestly | branch trees |
| the studio page runs in parallel tabs across projects and branches with no state bleeding between them | parallel studio |
| /git/<slug>/* smart-HTTP serves clone, fetch and push over the wire behind the same token gate | project studio git wire |
| the image studio answers its census — 29 rows: 16 /api/image/* doors + 13 page-name aliases | image studio doors |
| the engine seam dlopens libfleet-engine.so; an absent engine answers the honest refusal by name | image engine seam |
| the voice studio answers /voice/api/* doors; qwen3-TTS only, no second engine | voice studio doors |
| the tts seam dlopens qwen3-TTS through src/tts/seam.hpp | tts seam |
| memoryd serves session forensics at the /api/sessions* doors | sessions forensics |
| sessionweb hosts the forensics browser at 127.0.0.1:9333 | sessionweb host |
| sessioncat stands the pure scan/stitch surface under both forensics doors | sessioncat |
| the store persists claims through the git-backed lifecycle | memory store |
| memoryd exposes four MCP tools at /mcp — the only MCP door of the fleet | mcp memory surface |
| fleet-push ingest lands at the /api/ingest envelope | fleet-push ingest |
| memoryctl stands store init / lint / fold / commit plus the pre-commit hook | memoryctl cli |
| fleet-probe is one self-contained TU the collector runs | fleet-probe |
| the runner performs extract/judge/chat duties with model paths by argv only | runner |
| zstdcat decompresses session archives; safetensors2gguf converts weights | zstdcat + safetensors2gguf |
| the gitcore library carries objects, wire and serve under the git wire | gitcore library |
| the web surfaces stay additive on the measured baseline | web baseline conformance |
| tracked unit shapes at systemd/<name>.service.example carry the boot units | boot-units |
| the suite gates at tier 1: make -j8 gate | suite gate tier 1 |
| the suite gates at tier 2: make -j8 gate-full, exit code captured | suite gate tier 2 |
| the release doors build and stamp: `build-rel.bat` and `build-rel.sh`, artifacts under `Release/` with their sha256 sums | release doors |
| the weather page builds from hasWeather/ through the release doors and stands at /weather.html | weather page |

## gates

- **gate-tiering** — iteration must be seconds; the full suite is a milestone. **Never stack
  unverified edits.**

| tier | when | command |
|---|---|---|
| **0** | every edit, seconds | `clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc <file.cpp>` |
| **1** | per iteration, seconds | build the suite, then `./build/fleet-test <substr>`. Filter is a **substring** of `suite/name`; **zero matched cases is a failure** |
| **2** | once per unit, at handoff | full-suite run, **exit code captured on the next line**, totals quoted verbatim, **prediction written before the run** |

- **uid-law** — gate output names the user that ran it. A case whose premise is "the OS refuses
  this write" does not bind under root.
- **gate-not-captured** — a gate not captured is a gate not run, whatever the shell prints afterwards.
  The suite build produces `fleet-test`, not the daemon. Never claim a gate that did not run: **"not run" is
  a complete sentence.**
- **gate-record** — the authority is the **captured run output** — every full-suite run lands with
  its method and its verbatim totals. Concrete gate results and case counts are run records,
  not this file's.

## image-studio

- **image-studio-purpose** — the image surface is **wider than making pictures**: it exists to examine
  what image models can do and how they are built, which is why the weights it holds are full-precision
  originals quantized at load — the subject is the architecture, not only the output.
- **image-named-not-owed** — the two named directions, **LoRA wiring** and **automated image-product pipelines**, are named and not owed: outside the funded scope, no door claims either, and nothing is reserved for them until they are funded. They are recorded so their absence reads as a named choice, never as an omission.
- **data-root-creates-nothing** — building the store reads the persisted prefs and **creates no directory**; directories come into being with the first thing written into them.
- **run-inherits-page-switch** — the three switches (`tiling`, `sage_attn`, `cpu`) are stored by `POST /api/prefs`, and
  a run that names none of them takes **the switch the page left standing**: the server reads them when it builds the
  run and hands them to the engine through the load options (`iea_load`'s `opts_json`,
  `src/engine/engine_api.h::iea_load` — the load door composes them from the standing switches through
  `switches_opts_json` in `src/servers/imagesvc.cpp::Store::load`, and the run-build path `Store::enqueue`
  reads the same standing set and refuses a run the resident context cannot honour). A switch that only
  works when a run happens to name it is a defect. `page-law`'s sentence — that the page posts the
  switches to `/api/prefs` and not into the generate body — states the same obligation from the page's
  side; it does not license the server to drop them.


- **engine-seam** — the image engine stands behind one library, as a separate library, never
  in-process: `libfleet-engine.so`, built by `make engine` from `src/seam/sd_backend.cpp` over the vendored stable-diffusion.cpp, reached
  through the dlopen seam `src/engine/engine_api.h`, **never linked into the server**, absent by
  default so every dependent door answers the honest refusal. There is no second executable, no
  python, no subprocess for drawing; what the engine hands back, this machine writes to disk itself.
- **cards-are-weights-dir** — cards are the weights directory: there is no model table in this tree —
  the card list is a runtime scan of the weights directory, one card per file, `holds` set only by
  residency recompute.
- **door-census** — door census: 29 rows — 16 `/api/image/*` doors plus 13 page-name aliases — table
  `src/servers/imagesvc.cpp::k_doors`, wiring in `serve_post` (verbs) and `register_page_names`
  (aliases). The table **is** the surface; one handler per unique path, verb gate inside.

### forms-and-quantization

- **quant-policy** — forms and quantization:
  downloads take the top-quality package; a rung is never fetched as a separate file; the rung list
  is **rebuilt per file from the engine itself** (`iea_quant_count`/`iea_quant_at`), and opening with
  a rung makes it **in place at open time** from the best bytes on disk. Omitted, or "as shipped",
  means native — and **NULL, never the word, crosses the seam**. A rung the engine did not name is
  refused in words naming what it does answer to.

### opening-a-model

- **open-law** — opening a model is one door, `POST /api/image/model/load`, answered by
  `Store::load`: the card must be named and the file must stand (a missing file moves the card and
  says so); **the container is refused by name before anything is resident**, the accepted set being
  `container-law` below — safetensors, gguf and ckpt open, anything else is turned away by name; the rung list is
  the engine's, rebuilt per file, keeping only rungs it says it can run at open time; **one model stands at a
  time** (a full window releases the least-recently-used **idle** model — never the in-use card,
  never one a job is drawing on — and when nothing idle can leave, the refusal names the window
  rather than dropping a model the page is using; **no heap-fraction eviction law exists here**);
  what stands is read back from the engine (`vram`, quant in use, `holds` recomputed, moment
  stamped) and the load's cost goes to the timings ledger. `unload` returns one card's memory and
  keeps the files; a card a job is drawing on cannot be released under it; a card with nothing
  resident answers that there is no memory to return.
  - **container-law** — the engine accepts **safetensors, gguf and ckpt by name** and refuses any other container by name at
  `src/seam/sd_backend.cpp::iea_can_open`; the on-disk safetensors checkpoints are supported input directly —
  the vendored engine reads them without a bridge.

### the-run

- **run-law** — `POST /api/generate` and its studio twin `POST /api/image/generate` take a JSON body,
  enqueue one job, answer **200** with `{"job_id":"j<N>"}` — `"j"` plus a per-boot sequence. **A
  receipt, not a picture.**

| field | law |
|---|---|
| `prompt` | required, non-empty; nothing else is defaulted in |
| `kind` | `still` or `clip`, default still |
| `model` | required; must name a card the store holds |
| `negative` | optional string — the name at **both** ends |
| `width`/`height` | optional numbers; the `"WxH"` string is read too, an unparsable one leaves the defaults |
| `steps`/`guidance`/`seed` | optional, taken as given |
| `reference` | one optional plain name under the refs directory; a path, an absolute, or a name not on disk is refused |

- **run-defaults** — absent numbers keep the defaults **512×512, 20 steps, guidance 7.0, seed 0**.
  Output is `<job>.png` / `<job>.mp4` under the outputs directory, and the **full path** is handed to
  the engine because the server owns the directory. **No range law stands**: no side, step, guidance
  or batch validation exists anywhere in the tree, and no refusal sentence for an out-of-range ask
  exists. Fields the door does **not** read: `count`, `frames`, `fps`, `strength`, `references`
  (plural), `tiling`, `cache`, `sage_attn`, `cpu`, `quant`.
- **worker-law** — one worker (`Store::run`), polling every **60 ms**; it claims a queued job **only
  when that job's model is already resident** — so **a queued job whose model was never loaded waits
  forever**, the worker never loading for a job. The engine call runs with the store lock
  **released**. Success is claimed **only when the output file actually stands**; a success with no
  file fails with the server's own named sentence; a nonzero return fails with **the engine's own
  sentence verbatim**; a job the cancel door moved to `cancelling` ends **cancelled, not failed**.
- **progress-law** — the seam carries a progress callback; the server's thunk stores
  percent/stage/seq under the running job's own mutex and the jobs door merges it onto the running
  row. The engine's word is relayed verbatim, so with `iea_generate` refusing, **no progress is
  produced**. Cancel: a queued job is cancelled at once with its run params dropped; a running job
  takes the engine's cooperative cancel and moves to `cancelling`, the generate's return deciding the
  end; an already-ended job is refused in words naming its state; an unknown id is refused.
- **job-record** — one `Job` struct: `id`, `model_id`, `kind`, `state` ∈ {`queued`, `running`,
  `cancelling`, `done`, `failed`, `cancelled`}, `percent`, `stage` (the engine's word), `output`,
  `error` (the engine's sentence), `seq` (monotonic per boot, the page's dedupe key), `created`
  (ISO-8601 UTC seconds), `request` (the ask kept verbatim), and the instant the engine took it.
  **Doors answer less than the struct keeps**: `id`, `model_id`, `kind`, `state`, `percent`, `stage`,
  `output`, `error`, `seq`, `created`. `ended_at`, `elapsed_ms`, `notes[]`, `done`/`max`, `urls[]`,
  `settings`, `queue_pos` and a download's `bytes`/`total_bytes`/`speed`/`avg`/`file` **stand on no
  field and answer on no door**.
- **no-event-stream** — no event stream: `GET /api/jobs/<id>/events` answers **403
  CapabilityUnavailable** — "no event stream stands behind this server; the record door answers the
  job's state" — and the refusal names its own fallback: **ask the record until the state ends**. The
  response type is buffered and dumped once; the page does exactly that, polling every two seconds,
  bounded, feeding each ending into its own event handling. The page names those endings
  (`progress`, `image`, `video`, `fetch`, `error`, `cancelled`) because it builds them from the
  record's state words.

### kept-pictures-prefs-timings-gallery

- **refs-law** — kept pictures (refs) are a copy law, not a library, in the Store's own refs room.
  `POST /api/refs` answers **two** hands: the promote hand `{"source":"<name>"}` requires a plain
  name of something already in the outputs directory, then copies, overwriting an existing
  destination; the browser hand `{"name":…,"image_b64":…,"format":"jpg"}` keeps the page's own bytes
  under the page's name, after the same name law and a base64 decode that names its two failures
  separately. `format` is kept to the one shape the page's import writes, **jpg**; anything else is
  refused in words; when a body names both hands, the source hand answers first. The bytes ride
  base64 inside the transport's body cap because the HTTP layer has no multipart decoder. **Both POST
  hands answer `{items:[...]}`** — a shape unique to this door. `GET /api/image/refs` answers the
  bare array; `GET /api/refs` answers `{items:[...]}`. Rows are the directory scan: `id`, `file`,
  `bytes`, `since`, `unreadable` where a fact was refused — **no `name`, `created`, `source` or
  `url`**, and no newest-first sort. Deletion names one file, plainly, and answers an illegal name
  and a legal-and-absent name in **different words**.
- **prefs-law** — prefs live on the server so a reload shows the same page: `tiling`, `sage_attn`,
  `cpu` (stored as "1"/"0") and `model` (the last chosen, which must be one this machine knows). A
  switch this machine does not keep, or a value worded no way a switch speaks, is **passed over
  rather than answered as a failure**; nothing touched → the door answers the refusal.
- **timings-law** — timings are a ledger, not a statistics engine: every row appended verbatim,
  **no key, no aggregation, no row ceiling, no eviction**, in `timings.json` beside the prefs. Two
  kinds of row — **loads** `{model, ms, at}` per successful load, and **generations** `{model,
  steps, width, height, ms_per_step, at}` filed **only inside the success branch**, only when steps
  were asked and the file stands, so **a cancelled or failed run is never filed**. `GET /api/timings`
  answers `{generations:[…], loads:[…]}` in file order, oldest first — **no `row_count`, no
  mean/min/max, no grouping**; no door invents a number.
- **gallery-law** — the gallery is a listing of the outputs directory, **not a ledger beside it**.
  One listing law, two envelopes: `GET /api/gallery?limit=&offset=` answers `{items, total}` (the
  page's door), and `GET /api/image/gallery?before=&page=` answers the bare array (`before` cuts at
  a write time; a count of zero or fewer takes the default 20). **`total` is the whole room's count,
  stated from the listing** so a reader that took a shorter window can say what it left out. **A
  failed directory read answers `{"error": …}` with the OS's own sentence** — a listing that could
  not be read is never an empty listing. Cost: every answer enumerates the whole directory and stats
  every regular file, then sorts the whole listing; **the work grows with the room, not the window**
  — and no file's *content* is read at any depth. `GET /api/gallery/<name>` matches the name exactly
  (the record's `id` **is** the file name, so one exact name is the whole key). Removal:
  `DELETE /api/gallery/<name>` and `POST /api/image/gallery/delete {"ids":[…]}`, both onto one hand,
  name law first.
- **name-law** — the name law is the one rule every door that names a file shares (`name_is_plain`):
  empty, a NUL, absolute (`/`-first), a colon (a drive letter), a separator (`/` or `\`), a parent
  step (`..`) — each refused in its **own** words; legal-and-absent is a different fact, answered
  elsewhere. No leading-dot rule stands: a name that begins with a dot is not refused here.
- **run-leaves** — what a run leaves: only the file the server named, verified to stand before the
  job is called done, its name carried on the record. **Named so no reader comes looking for it:** no
  per-output `.json` record beside an output (and no such field list); no clip part family
  (`.avi`, `.raw.avi`, `.poster.png`, `.preview.apng`, `.wav`), no byte-for-byte AVI writer, no
  motion number; **no room-depth law** — no ceiling, no trim pass, no `OLS_GALLERY_MAX`; and no
  exception law beyond the worker's three end states.

### design-of-record

- **weights-room-design** — carried as **design**, never as law, so a reader does not go looking:
  the **weights room** (`.hf-tree-<repo>.json` listings, `VerifiedRoom` prove-once-and-never-again,
  safetensors/GGUF header-wholeness readers) and **fetching** (`hf:<repo>/<path>` spellings,
  `-00001-of-` shard expansion, civitai/HF URLs with per-host keys, 20-second resuming rounds, five
  stalled rounds giving up, `POST /api/models/<id>/download`) stand in **no law of this product** — and
  **the download door is not in the door table: weights arrive by hand.** Likewise the weights story's
  open questions — slot tables, a device law, a flash-attention cutoff, a GiB-minus-four VRAM budget,
  three-quarters-of-heap eviction, a streaming retry recipe, a device mutex shared with the voice
  engine — stand nowhere: no device choice, no budget and no retry exist in `Store::load`; the
  engine only enumerates devices and reports them.
- **files-decision-open** — the `/files/` decision, open. Cards build `/files/outputs/<file>` and
  **no such door stands** — the table carries no `/files/` route and no other host mounts one.
  Outputs are served only through the gated `GET /api/image/file?kind=outputs&name=<file>`, and
  **an `<img>` or `<a download>` cannot carry the bearer token that door requires**, with **no
  cookie-credential mechanism anywhere in the tree**. So landing `/files/` is a decision, not a fix:
  ungated it breaks the content-door-carries-token law; gated it needs a credential mechanism that
  does not exist.

### the-page

- **page-law** — `web/imagegen.html` + `web/app.js` boot `app.js` after the credential gate,
  alongside `common.js` and `config.js`. It reads `/api/models` and draws one card per record;
  **tapping a card writes the page's prefs — it does not call `/api/image/model/select`, which no
  script calls**; the card face reads fields the door does not answer (`specialty`, `steps`,
  `guidance`, `negative`, `on_disk`, `unchecked`) so the card **degrades to name, holds and in-use
  marks**; the ask goes to `POST /api/generate`; the three switches go to `POST /api/prefs` and
  **never reach the engine**; a run is followed by polling the record door every two seconds, bounded
  to three hundred reads, per the events door's 403 prescription; a stop is `POST /api/jobs/<id>/cancel`;
  keeping pictures uses the two hands above, shrinking an imported file on a canvas ladder (1280,
  960, 704) as JPEG q0.85 inside a 1 MiB body budget; the gallery is **filled rather than windowed**
  — pages of 100 in six concurrent asks; and the page caps one ask at 16 pictures, filling 4 —
  **caps that bind the page only**, since the door reads no `count`. There is **no reorder hand**,
  because no reorder door stands.

### constants-that-stand

| name | value | where it bites |
|---|---|---|
| run defaults | 512×512, 20 steps, guidance 7.0, seed 0 | a run that names none |
| job id | `"j"` + per-boot sequence | every generate receipt |
| file door cap | 64 MiB | one answer through `/api/image/file` |
| gallery page default | 20 rows | a page that names no size |
| worker poll | 60 ms | wait between passes |
| residency window | 0 stated — one model at a time | what a full window releases, and its refusal |
| engine ABI | 1; 512-byte error sentence | the handshake and the refusal room |
| engine rung table | 2 rungs — native, q2 | what a load may be asked for |

### conformance

- **olsconf-law** — pins live on the **page-name** surface, where shapes can match: the models door
  answers the object with a `models` array; **the two models paths answer one card list under two
  envelopes**; generate answers the `job_id` envelope and the list is newest-first; cancel lands
  `cancelled` and unknown or already-ended ids are refused **in words naming the job**; **load with
  no engine is 403, never a blanket 400**, carrying the shared not-standing sentence; prefs
  round-trip and **survive a store rebuild**, a non-boolean switch refused in words; gallery and refs
  answer their `items` envelopes **with honest totals, never guessed**. Run it as `FILTER=olsconf` —
  the bare substring `ols` also matches `controlsrv`.
## project-studio

- **scope-law** — the project studio is a **local GitLab-class forge for one person**, on the same
  port and behind the same token gate as everything else: browsing code and docs, file-pinned
  issues, pull approvals, a CI-style build runner, remotes with explicit identity, and
  clone/fetch/push over the git wire. Conformance is measured against the key functionality of the
  spec, not against a door count.
- **census** — the shipped door table is `src/servers/projectsvc.cpp::doors()` (the accessor over
  its `kDoors` array; `register_doors` is the wiring that consumes it) — **69 rows / 60 unique
  paths (29 GET / 40 POST)**.
  Counting method: one row per `{path, method}` pair, `paths` counting distinct paths, so the
  **nine** paths carrying both verbs are `/api/project/pulls`, `issues`, `meta`, `builds`,
  `settings`, `tags`, — added with the ssh doors — `keys` and `trust-host`, and — added with
  the branch trees — `tree`. Wiring is exact-match
  with the allow-list built **from the table** (in `register_doors`), and a table row whose verb has no
  body answering it is caught as table-vs-wiring drift (GET in `serve_get`, POST in `serve_post`).
  What a page **names** and what a page **calls** are two different measurements: named is what a
  literal grep finds in `web/*.html` or `web/*.js`; called is what the browser sends — a call
  assembled from the bare `/api/project/` prefix plus a quoted tail is real and invisible to a
  literal scan. The standing split between named and called is an audit measurement, not a law
  carried here; the table is the surface either way.
  **The census is pinned twice and both pins move with the table**:
  `projectsvc/the_door_table_holds_the_census_and_no_sibling_answers`
  (`src/tests/test_projectsvc.cpp`) and
  `tags/every_tag_door_row_answers_the_quartet_and_the_table_counts_the_new_rows`
  (`src/tests/test_projectsvc_tags.cpp`). Moving one and not the
  other reds the `tags` suite — measured, not hypothetical: the four numbers independently recounted
  from the table text, agreeing.
- **prefix-correction** — a design document's door map may spell doors under `/project/api/…`.
  **That prefix is not in the tree** — the prefix the doors carry is **`/api/project/*`**. Anything
  carried forward from such a design must be read against the table that stands, not the
  design's spelling. Sample of what stands: `/api/project/{index?, blame, branch, branches, builds,
  builds/get, builds/run, builds/run/get, builds/run/kill, builds/runs, commit, diff, fetch, file,
  history, issues, issues/close, issues/comment, issues/edit, issues/get, …}`.

### ground-rules

- **ground-rules** — **ground-up git**: a `src/gitcore` library implements the object model,
  packfiles, refs, diffs, merges and the wire protocols directly — **`git.exe` stays on the machine
  as a test oracle only; the server never invokes it**. **One port** answers pages, API, and git
  smart-HTTP. **Honesty rule**: pages show only what doors answered, absent fact → field absent plus
  "the machine says nothing here", errors in the module's own words. **The wire is expensive** —
  treated as a subsystem, not an afterthought.

### storage-layout

```
data/projects/
  index.json          project registry (atomic temp+rename; the only cross-project file)
  .ssh/               studio-owned identity: id_deploy(.pub), known_hosts, config
  remotes.json        named remote endpoints + credential refs (secrets stay in config)
  builds.json         kept build records per project (cap ~200, newest-first)
  <slug>/             slug = [a-z0-9._-]{1,64}, unique, never reused
    repo/             BARE git repository — THE source of truth
      hooks/          studio-managed (see enforcement below)
      ols/            studio sidecar that travels with the bundle:
        meta.json  issues/<id>.json  pulls/<n>/record.json  notes.json
        worktrees/    disposable trees builds materialize (build-*), never branch trees
      worktrees/      per-branch administration: <branch>/ holds index, HEAD, commondir
    <branch>/         the branch's persistent working tree — writable; a branch name
                      carrying slashes nests (feat/x → <slug>/feat/x/)
      .git            a file: gitdir: ../repo/worktrees/<branch>
      <files…>        the branch's files, persisting as <folder>/<project>/<branch>/<file>
    logs/             fetch/push/build transcripts, capped by size
```

- **storage-law** — bare repos mean browsing checks content **out of objects**, with no permanent
  working tree — immune to someone editing files behind the server's back, and receive is trivial. A
  project folder is **portable**: copy it to another machine and adopt it, repo, issues and PRs
  included — "'not tied to GitHub' made physical". `data/` stays gitignored so project repos never
  leak into the outer repo.

### branch-trees

- **tree-law** — every branch stands a **persistent working tree** at `<slug>/<branch>/`: the files
  of a project persist as `<folder>/<projectname>/<branchname>/<filename>`, and every branch is
  writable — not only the one HEAD happens to name. The bare repo stays the source of truth; a tree
  is a materialization of its branch, and a tree that stands is the branch's writable face.
- **tree-shape** — a tree is a real git worktree of the bare repo: its administration (index, HEAD,
  commondir) stands at `repo/worktrees/<branch>/`, its `.git` file points there, and its files are
  ordinary files on disk. A branch name carrying slashes nests as directories (`feat/x` →
  `<slug>/feat/x/`); git's ref namespace forbids a branch and a branch-directory of the same name, so
  the nesting is collision-free by construction. The studio's own directories (`repo/`, `logs/`,
  other branches' trees) never stand inside a tree, so a tree's dirt is the author's dirt and nothing
  else.
- **tree-birth** — a tree comes into being through the tree door (`POST /api/project/tree` with
  `{branch, ask}`): `materialize` checks the branch's HEAD out through gitcore's object road — the
  same road the build trees walk — and writes the administration; `refresh` re-syncs a clean tree to
  its branch's moved HEAD; `remove` takes a tree down. Birth is idempotent: a tree that already
  stands answers what stands, never a second materialization. The save road can also birth a tree:
  `file/set` against a branch with no tree materializes one first, so the editor never meets a bare
  refusal for want of a tree.
- **tree-dirt** — a tree's state is measured, never assumed: `absent` (no tree stands), `clean` (the
  tree matches its branch's HEAD exactly), `dirty` (files stand that HEAD does not carry, or that
  differ from it), or `partial` (the walk could not finish — the `kMaxWalkFiles` bound or an
  unreadable file — and the state is named as not-stated, never as clean). The walk is the one the
  dirty law already keeps: bounded, honest, every skip named. Ahead/behind against the default
  branch rides the same answer from the refs.
- **tree-many** — multiple dirty trees stand side by side and are tracked independently: the branches
  door answers every branch with its tree state, and no branch's state is ever derived from another's.
  Per-tree locks serialize what a tree can take: a commit, a `file/set`, and a build against a tree
  never interleave on one tree, and two branches' trees never contend.
- **tree-discard** — nothing discards a tree's work silently. `remove` against a dirty tree refuses
  in words naming what stands; a removal that names the discard (`{"discard": true}`) is the only
  hand that takes a dirty tree down, and the refusal words of every lesser hand name that door.
- **tree-builds** — build trees stay disposable (`repo/ols/worktrees/build-*`) and never stand in for
  a branch tree: a build runs against a committed ref, and a build asked of a dirty branch runs
  against the branch's HEAD commit — the dirt stands untouched in its tree and the run's words say
  the dirt was not built.
- **tree-legacy** — the shapes that stand before this law keep working: a bare project answers its
  branches read-only until a tree is asked of it, and a non-bare project's root stands as its HEAD
  branch's tree. A legacy non-bare project materializes other branches' trees only after migration —
  a tree standing inside the HEAD worktree would dirty it. The migrate door
  (`POST /api/project/migrate`) restructures either shape into the canonical one — objects and refs
  copied, every branch's tree materialized, every tree verified against its HEAD, and only then the
  old shape renamed aside, never deleted — and refuses in words naming what it would move.
  Forward-only: a migration's undo is a new migration, never a rewind.

### gitcore

- **gitcore-tus** — 19 translation units, counted from the tree: `blame`, `bundle`, `diff`, `fetch`,
  `fetch_http_fleet`, `fetch_wire`, `merge`, `objects`, `objectstore`, `packfile`, `receive`, `refs`,
  `sendpack_ask`, `sendpack_wire`, `serve`, `serve_receive`, `wire`, `zip_store`, `zlibwrap`, with 18
  headers beside them; `httpfetch.h` stands with no translation unit of its own.
- **gitcore-laws** — its laws, each a design statement the library is held to: loose objects with
  size pre-check and `objects/info/alternates` respected; **packfile v2 with idx v2 read *and
  write***, a multi-pack reverse index for lookup order, and **delta chains (OFS + REF) resolved
  iteratively with a bounded working set — never recursion depth equal to chain length**; `gc`
  repacking loose→pack and pruning unreachable after a grace window, with a **commit-graph-lite
  `.ols-cg` sidecar that is rebuilt any time and is never authoritative**; object access
  **streaming/callback so huge repos never materialize**; packed + loose refs, symrefs, and a
  **reflog per ref kept, shown as "ref history", used by undo**; **atomic ref transaction
  (all-or-nothing)** with a force-with-lease equivalent enforced server-side where the PR flow
  demands it; tree walk with per-entry metadata; **byte-budgeted Myers-family diff that switches to
  a histogram fallback and reports `approx:true` honestly**; rename detection by content-hash
  similarity at tree level; unified and side-by-side hunk JSON with word-level intra-line spans;
  **three-way merge that answers `conflict:true` with per-file ours/theirs/base blobs — and never
  auto-commits conflicted garbage**; smart-HTTP `info/refs?service=`, `git-upload-pack`,
  `git-receive-pack` with **pkt-line framing and v2 (want/have/depth) negotiation against the
  client's haves**, so a clone of an existing project transfers only missing objects; and
  server-side receive that unpacks to temp, checks integrity and policy, updates refs atomically,
  **then** fires the studio's own hooks. The answered pack is materialized whole: the
  transport admits no Transfer-Encoding (`http.hpp:14`) and v1 carries no chunked encoding
  (`http_server.hpp:7`), so an upload-pack answer over the **256 MiB answered-pack cap**
  (`serve.cpp:49`, enforced `:628`, `:722`) is **refused by name, not streamed** — a response
  that streams is not available to any door.

### issues

- **issues-law** — one JSON record per issue, named `issue-<12hex>-<8hex>`, carrying `state`
  (open/closed), `severity` ∈ {`note`, `bug`, `want`, `blocker`}, `files[]` of
  **`{path, line, commit}`**, `labels[]`, `comments[]`, `links` to PRs and commits, and
  created/updated stamps. **The anchor law is the whole point:** file tags are paths plus an
  optional line **plus the commit they were seen at**, and when browsing another commit the studio
  re-anchors by path and shows a "moved/renamed since" note via rename detection — so issues stay
  honest across history instead of pretending lines are stable. Doors: list with a `file=` filter
  (what the code view calls), item get/edit, comment, close/reopen; mutations answer `{did, words}`;
  and a **compact index variant exists for AI agents**.

### builds

- **builds-law** — a detached job thread, **serialized per project** under a mutex (git index habits
  are serial) unless a definition is marked parallel, which takes a **fresh worktree**. Execution is
  a constrained shell with cwd = the worktree, environment from an allow-list plus named refs, a
  wall timeout, and output capped per run with the full transcript to `logs/`; **child handles are
  non-inheritable** — the listener-socket lesson, so a build cannot hold the serving socket open.
  Status chips post to PRs automatically by head-commit oid. **Build definitions are data, never
  committed hooks that execute arbitrary files.**

### the-studio-as-a-git-server

- **server-law** — smart HTTP at `/git/<slug>/…` under the same port and the same token gate, read
  and write behind the gate, streaming both ways. **Policy lives in receive, not in hooks alone**:
  reject non-fast-forward without a lease unless the branch is unprotected; reject pushes to
  protected branches except by PR merge; reject commits whose trees contain banned paths (absolute
  paths, `..`); size caps per object and per push. The installed `post-receive` **only ever calls
  back into the local API loopback** — kept as interop surface for external tooling, **never trusted
  for the studio's own logic**.

- **git-doors-stream-their-bodies** — a git door answers with a **streamed body** when the answer is a
  stream: chunks written until done, never a whole packfile buffered in order to size it. A door that can
  only answer with one pre-built string cannot serve the wire.
- **request-bodies-stream-to-disk** — over the threshold, and only under `/git/`, a request body arrives
  **streamed straight into a temp file handed to the receiver — never all in memory**; the cap is
  configurable with **512 MiB for git doors and 1 MiB everywhere else**, and the git doors bypass the JSON
  body cap by exactly that mechanism, additively, so no other door's limit moves.
  Caps at `src/core/http_server.cpp::kMaxBodyBytes` and `::kGitMaxBodyBytes`

### testing-law

- **testing-law** — golden fixtures generated **from a real git once and committed**
  (packfile round-trips, delta resolution, diff correctness, merge cases clean/conflict/rename,
  pkt-line and v2 framing vectors); protocol tests scripting a **real clone/fetch/push** against the
  running studio, with refuse-cases (oversized push, protected branch, non-ff without lease); a
  per-door matrix of happy/400/401/404/405; **every phase proven through the running server in a
  real browser with a clean console before commit**; and the same suite green on both a Windows and a
  Linux box.

### design-of-record

- **design-rationale** — decisions carried as design rationale (they explain why the tree is shaped
  as it is, and are not claims of a working state): D-1 ground-up GitCore with git as oracle only and
  **no libgit2 anywhere**; D-2 TLS in-process rather than a proxy; D-3 OpenSSH for transport only,
  with git's crypto and protocol logic staying ours; **D-4 bare repos plus disposable worktrees**;
  D-5 rev + content-addressed cache + probe invalidation; **D-6 issues anchored at (path, line@commit)**;
  D-7 build definitions are data run through a constrained shell, never committed hooks.
- **tls-wrapping** — the requirement is TLS in-process (D-2) with modern certificates and automatic
  self-signed generation (R-15 of the requirement list); **the library is not decided here** — the
  wrapping choice stays open.
- **open-parameters** — open parameters: **O-1** which OpenSSH port and tag to pin; **O-2** whether
  `/git/` should accept a weaker credential than the API key for read-only clones (v1: same key,
  noted as a future split); **O-3** whether TLS defaults on for the live serve.

### user-requirements

- **forge-requirement-01** — R-01: projects folder under `data/projects/`, one subfolder per project.
- **forge-requirement-02** — R-02: header project dropdown; changing it re-renders the page to that project.
- **forge-requirement-03** — R-03: [+] button → quick slide-out dialog: create new (with options) **or** attach a remote.
- **forge-requirement-04** — R-04: accept GitLab/GitHub/other clone link, optional PR/branch selection; remember as source for updates.
- **forge-requirement-05** — R-05: Code tab: README/doc parsing, interactive file list, project facts (languages, architectures, purpose, license, description, planned features, dependencies), CI/CD-style build control.
- **forge-requirement-06** — R-06: Issues: issues tag specific files; viewing a file shows all its known issues.
- **forge-requirement-07** — R-07: AI-assistant navigability through the browser (ids, stable DOM, machine-readable views).
- **forge-requirement-08** — R-08: functions as a git remote / git server for others.
- **forge-requirement-09** — R-09: full pull-request system with approvals, managed from the same webui; branch list with status, diff links, PR links.
- **forge-requirement-10** — R-10: every UI action has an API handler; instant effect; feedback comes from the real server answer.
- **forge-requirement-11** — R-11: everything cached in browser localStorage; downloaded only when changed (treat the wire as expensive).
- **forge-requirement-12** — R-12: push to GitHub/GitLab via ssh or username:password, with validation/help (green check on a valid key).
- **forge-requirement-13** — R-13: fill the gaps — more functionality where cheap.
- **forge-requirement-14** — R-14: careful UI/layout design: every control considered, functional, sensible placement; code view has syntax highlighting and an outline tree; large files get efficient patching.
- **forge-requirement-15** — R-15: vendor OpenSSH; full TLS on the API with modern certs + automatic self-signed generation. **Dated plan, 2026-12-14:** the promise stands on no code — measured this session: zero hits in `src/` for `mbedtls`, `OLS_TLS`, `OLS_HTTPS_ONLY`, `HSTS`, `OLS_SSH_GIT`. The five anchors that carry it — this row, `tls-wrapping`, `remotes-tls-api`, `remotes-tls-modern-config`, `remotes-vendored-openssh-pipe` — are one decision, not five, and the decision is the operator's: to fund means licensing and real cost (a vendored TLS library, a vendored OpenSSH pipe); to strike removes the promise and its anchors. Until that ruling lands, the anchors stand as design-of-record, the register holds R-15 as this dated plan rather than a bare promise, and no lane funds either vendor.
- **forge-requirement-16** — R-16: the editor is an IDE: the file editor reaches feature parity with VS Code's *editor itself* (not its plugin ecosystem) — full syntax highlighting, beautification/indent controls, git change markers showing both previous and pending changes; and it works as a fully functional IDE: create files, compile, and run most common languages from inside the studio (detail in studio-editor).

### studio-shell-header

- **shell-nav-entry** — a fourth NAV entry (📁, "project studio"); same chrome: topbar state line, clock, host pick, config gear.
- **shell-studio-bar** — the project selector sits in a second row under the nav (the *studio bar*): project dropdown on the left, [+] button beside it, then per-project quick facts (branch chip, dirty/PR counts).
- **shell-tab-strip** — then the tab strip: **code · issues · pulls · builds · remotes · settings**; the tab strip is in-page state (not URL routes); selection persists to `ols-project-tab`.
- **shell-deeplink** — deep-linking via `?project=<slug>&branch=<name>&tab=<name>` so an AI agent or a bookmark lands exactly right; the branch ask reconstructs the view the branch selector would give, and the URL wins over every held key.
- **shell-swap-on-change** — changing the dropdown swaps all panels from cache instantly, then validates against the server (studio-caching); no full page reload — same page, re-rendered; the URL and every door call carry the slug.
- **parallel-use** — the studio runs in parallel: several tabs, several projects, several branches, open at once. No persisted state is shared between two (project, branch) pairs except the oid-keyed blob store, where the same oid is the same bytes for everyone; every tab addresses its own namespaced state, and a mutation in one pair reaches another's cache only through the door that owns the fact. A project or branch switch that would leave an unsaved buffer behind refuses in words naming the buffer, never dropping it.

### studio-slide-out

- **slideout-sheet-component** — a right-side sheet: a new reusable `.sheet` component — fixed right panel, backdrop, ESC closes, focus-trapped.
- **slideout-new-project** — new project: name → slug preview/validation; default branch; checkbox init README; license picker (MIT/Apache-2.0/GPL-3.0/BSD-3/none) writes the file in-project via one commit door; optional "import from folder on this machine" (path must be inside the server's roots; copy-in, first commit).
- **slideout-from-link** — from a link: paste any clone URL (github/gitlab/gitea/ssh/https recognized — host + owner/repo parsed and echoed back for confirmation); optional **branch** picker and **PR number** picker — both fetched live from the remote via GitCore ls-remote/fetch once the URL validates (spinner honest about which step).
- **slideout-source-memory** — the source is remembered in `index.json` (`source:{kind,url,pr,branch}`) and drives the remotes tab's "update from source" button forever after; credentials: pick a stored credential (studio-remotes-identity) or none (public repo).
- **slideout-real-door-results** — everything in the dialog answers with real door results: validation ticks appear only when the server says so.

### studio-code-tab

- **code-three-columns** — three columns `files | viewer | facts`, resizable via CSS grid; each column collapsible under narrow widths.
- **code-files-column** — files column: lazy tree (folders open on demand, `?dir=` door), gitignore-aware dimming, per-entry badges: issue count dot (n issues touching this file), last-modified age chip, "in current PR" mark; search box filters by path substring with debounce (`watchFieldWords` idiom); keyboard arrows move the selection, Enter opens — navigable without a mouse (R-07).
- **code-viewer-header** — viewer column header strip = path + commit selector (branch/PR dropdown) + actions row [`blame` `history` `raw` `download` `copy` `find`].
- **code-syntax-highlighting** — syntax highlighting is deferred: no highlighter is vendored, and the code view names the absence in the page rather than rendering a known-language file plain in silence. Vendoring highlight.js (pinned under `web/vendor/`, no build step; CSP allows self-hosted script) is an open operator decision; until then R-14's highlighting bullet is a named absence, not a silent one.
- **code-outline-tree** — outline tree (the object-oriented view): a symbol index computed **server-side** per blob (`/project/api/file-outline`) — classes/functions/methods/sections for C/C++/JS/TS/Python/Rust/Go/shell/markdown headings, a deliberately simple scanner not a parser, cached by blob oid forever (content is immutable); shown as a collapsible tree beside the gutter; click jumps + anchors (`#L123`), current line's symbol highlighted while scrolling.
- **code-line-anchors-and-diff** — line numbers + anchors; clicking a line number copies a `file:line` reference (the issue system eats these — the issues law); diff mode renders hunks with +/- gutters, word-level emphasis, collapse-context controls.
- **code-blame-and-history** — blame view: per-line commit chips → click → commit page; history view: file log with mini-graph.
- **code-long-files** — long files: virtualized render (only visible lines in DOM); the patch protocol (cache-patch-protocol) keeps re-reads cheap.
- **code-facts-panel** — facts panel: what the machine parsed — *never* hand-typed unless edited through the edit door: purpose + description (README first paragraph / `meta.json`), **license** (detected by LICENSE file hash against a small built-in table; editable dropdown writes the file), **languages** with byte-share bars (extension map over tree), **architectures/platforms** (from CI files, CMakeLists, package.json engines, manifest hints — each row cites the file it came from), **dependencies** grouped by ecosystem (package.json / requirements / Cargo.toml / go.mod / CMake `find_package`), **planned features** = a real editable checklist stored in `meta.json` (rows can convert to issues with one press); every row that could not be determined says "the machine says nothing here" rather than guessing.
- **code-build-chip** — build control (CI/CD-style) lives as its own tab (builds) but the facts panel wears a build-status chip for HEAD and offers the run button — one press, same door as the builds tab.

### studio-issues-tab

- **issues-list** — list: filter chips (open/closed/all, severity, file-tagged), sort by updated; each row = id, title, tags (file chips!), state dot, age.
- **issues-new-form** — new-issue form: title, body, severity (note/bug/want/blocker), **file picker** (type-ahead over the tree door) + optional line ref; a pasted file path carrying a line number — the shape the page shows in its own placeholder — is parsed automatically.
- **issues-detail** — detail: comments thread (markdown-lite rendered server-side — headings/bold/code only, sanitized), state changes as `{did,words}` doors, **linked PRs** (auto-detected when a PR branch name or commit message mentions `#<issue-id>`; manual link button too).
- **issues-file-pinning** — file pinning is the spine: every issue carries `files:[{path,line?}]`; the file viewer shows a gutter badge + a "issues here" drawer listing them (open and closed, dimmed); clicking jumps to the issue; the facts panel shows per-directory rollups; an issue on a deleted path stays findable (marked orphaned).

### studio-pulls-tab

- **pulls-branch-list** — branch list first-class: every ref with ahead/behind vs default branch, last commit age, author, status pill (`merged` `open-pr` `stale` `protected`), hands: [diff vs base] [new PR] [delete (with confirm + lease check)]; protected branches refuse force-push server-side (server-law).
- **pulls-pr-list** — PR list: open/merged/closed filters; row = #, title, branch → base, approvals dot (`2/1`), CI chip (last build on the head commit), conflict warning icon.
- **pulls-pr-detail** — PR detail page: description (editable), commits list (clickable), **Files changed** (the diff viewer, per-file expand, comment-on-line → creates a review comment that also becomes an issue tag optionally — one checkbox), conversation thread, and the approval bar: [approve] [request changes] [comment-only]; approvals are records `{who, verdict, at, body}`; merge button lives only when threshold met (server-law rules) else explains itself in its title.
- **pulls-merge-options** — merge options: ff / merge-commit / squash (all gitcore-laws); on conflict → resolve-in-UI editor (three panes, pick-a-side + edit, then commit).
- **pulls-close-and-create** — closing a PR refuses with words if the branch has unmerged commits not seen elsewhere; branch/PR creation: [new branch] and [new PR from <branch>] dialogs; branch names validated server-side.

### studio-builds-tab

- **builds-definitions** — definitions per project, stored `builds.json`: name, command line (validated against the refuse-set; run through a constrained shell), env additions (no secrets inline — reference `.env` keys by name), timeout, worktree policy (`fresh` = throwaway worktree at a ref; `reuse` = keep); seeded with detected candidates (cmake present → configure+build suggestion etc.) but nothing runs without a press.
- **builds-runs** — runs: job records in the house shape (202 + job_id); git/build jobs join the existing job system so badges/queue/header all work for free; run state is polled through the record door — no event stream stands (the jobs events door answers 403); exit code, duration, artifact list; history table with [re-run] [kill] [show log]; a build on a PR head commit posts a status chip onto that PR automatically.

### studio-remotes-tab

- **remotes-endpoints** — endpoints: list of configured remotes per project (`origin` = remembered source); row: name, URL, kind badge (github/gitlab/gitea/custom), transport (ssh/https), last fetch/push stamp, hands: [fetch] [push all branches] [push tags] [update from source] (remotes-update-from-source).
- **remotes-credentials** — credentials panel: named credentials — ssh key path + passphrase? (no: passphrase-less deploy keys, enforced with an explanation) or username + token/password stored in `.env` (`OLS_GIT_CRED_<NAME>`).
- **remotes-green-checks** — validation & help (the green checks), each a real door result: *key* — file exists, parses as private key (crypto check in-tree), public half derived → ✅, copy of the public key offered with one-click select; *host trust* — hostname present in studio `known_hosts` → ✅ else ⚠️ with [trust this host] which does a TOFU probe and shows the fingerprint before storing; *auth probe* — `ls-remote` against the URL → ✅ lists refs it can see, ❌ shows the server's own words (publickey refused / auth failed / not found), never a guess; *credential completeness* for https — username+token present and probe passes → ✅; push button disabled with the failing check named in its title until probes pass.

### studio-settings-tab

- **settings-fields** — per-project: default branch, PR approval threshold (1..n), protected-branch list, merge-style policy, issue-label vocabulary, repo size stats + [gc now] (packfile housekeeping door), bundle export/import (studio-bundles).

### studio-editor

The editor's standing scope: the editor-mode bullet, the save-door bullet and the vendored-core bullet — edit mode in the viewer column, the CodeMirror 6 ESM under `web/vendor/`, the buffer held in the browser until a save, and the two-door save road with its fences pinned. The later bullets (syntax parity, editing features, beautification, change markers, problems panel, compile-and-run) are product vision the finish line does not carry: they are named here so the product knows them, and a half-built IDE surface is a worse defect than a named absence.

- **editor-mode** — the viewer's read mode stays exactly as the code tab's viewer stands; editing is a **mode** of the same column, entered by [edit] on any file (or `e`); one buffer at a time per browser tab (multi-file tabs are a later checkbox); the buffer carries `{path, baseOid, text}` and nothing leaves the browser until a save.
- **editor-save-door** — the save road is two doors, not one, and both take the branch ask: `POST /api/project/file/set` writes the buffer whole into the named branch's tree (atomic, tree-relative, path-validated like every door; a branch with no tree yet materializes one first, so the bare refusal is gone and a tree that cannot be written refuses in its own words), and `POST /api/project/commit` records that tree on its branch. The page sends the branch the viewer stands on. Until a save the buffer never leaves the browser; after one the commit is the truth and the viewer reloads from the doors.
- **editor-codemirror-core** — the vendored editor is **CodeMirror 6**, pinned under `web/vendor/` as a pre-bundled single ESM build (one file, no build step — same rule as highlight.js); rationale for not hand-rolling: a real editing surface (IME, selection model, multi-cursor, input methods) is the one component whose correctness is measured in user-hours; everything *around* it stays ours; the editor pane gets stable ids (`ps-editor`, `ps-editor-gutter`, `ps-editor-status`) per R-07.
- **editor-syntax-parity** — syntax highlighting: full language pack for the vendored set — C/C++, JS/TS/JSX, Python, Rust, Go, Java, C#, shell, cmake, make, JSON/YAML/TOML, markdown, html/css; same extension map the outline scanner uses; unknown extension → plain text, said honestly in the status strip.
- **editor-editing-features** — editing: multi-cursor (`Alt+click`, `Ctrl+D` word-select), rectangular/block select, find & replace with regex + case/word options and replace-all preview, jump to line (`Ctrl+G`), bracket match + auto-close, comment toggle (`Ctrl+/`), line move up/down, line duplicate/delete, undo/redo tree (CM6's own), tab-vs-spaces per language default with an override chip.
- **editor-beautification** — beautification: a whole-file format button per language — JS/JSON/CSS/HTML through vendored **js-beautify**; C-family, Python, and the rest through a house re-indenter (brace/indent-token scan that preserves strings/comments verbatim); every formatter takes options (indent width, tabs vs spaces, max column where meaningful) from a small per-project `.editorconfig`-style door read; formatting is deterministic and diff-visible; the save preview shows the line-delta before anything commits.
- **editor-git-change-markers** — git change markers — the gutter wears two kinds at once: *pending* (against the file's `baseOid`, what HEAD holds — added/modified/deleted bands computed client-side with GitCore's diff algorithm (gitcore-laws) ported to JS, live on every edit, exactly VS Code's green/blue/red gutter behavior; a click on a band shows the hunk inline) and *previous* (against the file's **last commit** — which lines that commit touched, from the `blame` door, dimmer than pending); so the gutter answers both questions at once, and a status dot per file in the tree column (M/A/D) follows from the same diff.
- **editor-problems-panel** — problems panel: diagnostics land as squiggles + a bottom panel; where no language server runs, the runner's own compiler errors are parsed into `{file,line,col,message}` and attached — for C/C++/Rust/Go/Java/gcc-family output this is reliable in-tree (regex over `path:line:col: message`), and the panel says which compiler spoke; unknown output → raw log tab, never dropped.
- **editor-compile-run-toolchain** — compile & run (the IDE half): a *toolchain* is a named entry in `builds.json` (builds-law) with an added `run:` line and a `lang:` tag; builds-law's constrained runner does the work — the editor only drives it; run/build buttons (`Ctrl+Enter`, `F5`) on the editor strip resolve a toolchain by language (a small built-in table: gcc/g++ → `gcc -o out src && ./out`, clang, cl, python, node, deno, bun, rustc/cargo, go run, javac/java, dotnet run, sh/bash, make/cmake targets); if the project defines one it wins; none found → the button explains which toolchain is missing and offers the definition form; detection at project open (which compilers answer `--version` on this machine) feeds the picker — facts read from the machine, never assumed.
- **editor-run-buffer** — run buffer: live stdout/stderr answered through the job record (no event stream stands), capped ring + full transcript to `logs/`, exit code and duration worn in the status strip; [stop] kills the job tree (the non-inheritable handle rule of builds-law applies); stdin: a small input box for interactive runs, sent as one chunk.
- **editor-create** — create: new file / new folder from the tree column — path validation like every door, parent dirs auto-created in the commit; deleting through the UI asks once.
- **editor-save-is-commit** — save = commit (house rule, unambiguous): [save] opens a one-line commit message field (prefilled with `Update <path>`); the file door writes the tree (`POST /api/project/file/set`) and the commit door records it (`POST /api/project/commit`) — the two-door save road, the branch ask riding both; on success the buffer's `baseOid` moves and the pending markers clear; a save that raced a push to the same file refuses with words ("HEAD moved under you — rebase your edit?") and offers reload-with-diff.
- **editor-safety** — safety: editing is behind the same auth gate as everything; the runner stays inside builds-law's refuse-set and worktree rules (runs happen in `worktrees/`, never a permanent tree); the editor never holds secrets beyond what the door already saw.
- **editor-cost-bounds** — cost bounds: buffers ≤ 2 MB to edit (bigger opens read-only with the reason — VS Code draws the same line); diff-markers recompute debounced 150 ms; on huge files markers degrade to "markers off for this file" rather than stuttering, and say so.
- **editor-checkpoint-additions** — checkpoint additions: CD's gate gains one editor proof — edit a C file in the browser, watch the gutter mark the pending change, press Run, see the compiler output stream into the run buffer, save as a commit, and confirm blame/history show it; CF gains: format a 500 KB JS file → diff shows only formatting; and markers recompute stays under one frame budget on a 10k-line file.

### studio-caching

- **cache-change-stamps** — change stamps everywhere: every project door answer carries `rev` — a monotonic per-project revision bumped by any mutation (commit, issue write, PR change, build finish) and exposed in `index.json`; the browser sends nothing, it compares its held `rev` against the dropdown read; **if rev matches, zero further fetches for that project** — the cheap global change detector the studio adds on top of per-path max-age.
- **cache-localstorage-tiers** — localStorage tiers (new: `ols-project-cache-v1`): tier M (metadata) — index, facts, issue list, PR summaries, branch list, localStorage with server TTL like today, keyed by `(path, rev)`, boot = replay from localStorage first paint always; tier B (blobs) — file contents by `oid`, content-addressed → **immutable, stored until LRU-evicted**, never re-fetched while present, size-capped store (~32 MB default, per-entry cap ~2 MB with honest "too big to cache" fallback), eviction = LRU on read-touch, keying by oid means zero invalidation logic; tier D (derived) — outlines, diffs, keyed `oid+kind`, same immutability rules as B; quota discipline per house style: every setItem try/catch, failure degrades to memory-only + one log line. The keys stand: M keys carry the base path without the rev parameter and refuse oid-scoped reads outright; B keys on the file door's canonical `rev` field and is stored on the first oid-carrying fetch; D keys `rel|kind|oid` and is stored the same way; history rows pin reads by oid so a pin is a real read and its second arrival is served from B with D answering beside it.
- **cache-namespacing** — every persisted studio key is namespaced by project, and no tab's writes ride another's container: tier M and tier D live in the project's own container (`ols-project-cache-v1:<slug>`), tier B in the one shared blob store (`ols-project-blobs-v1` — oid-keyed, immutable, the same bytes for every project, so sharing is safe), the rev map keyed by slug holding the project's stamp, and the page's memory — selected tab, last branch — keyed per project (`ols-project-tab:<slug>`, `ols-project-branch:<slug>`). Invalidation deletes the project's own entries by exact key, never by substring: one project's mutation never reaches another's cache, and one branch's movement never retires a sibling's held bytes. The URL wins over every held key.
- **cache-live-invalidation** — live invalidation without polling: every project mutation (UI action, git push from outside, build finish) bumps `rev`. No stream stands — the http server is v1 (no chunked encoding, no streaming; its own header's law) and no page stream exists to build — so the change model's heartbeat is a no-store status probe on tree-load and on return to the tab: a stamp that has moved retires the project's rev-keyed entries in one stroke and the next read fetches again. Mutations from the page retire their own entries at once.
- **cache-patch-protocol** — the patch protocol for large files (R-14): when the browser holds blob `oid_old`, it POSTs `{path, have: oid_old, want: oid_new, sigs:[rolling-checksum-per-block]}`; the server diffs old-blob-signatures against the new blob's blocks and returns only missing blocks + copy instructions (rsync-style; GitCore's delta machinery — gitcore-laws — is reused); the browser reconstructs, verifies sha of `oid_new`, stores under tier B; if signatures don't match anything held (browser cache was LRU'd), plain fetch by oid — still one request, content-addressed; typical case: a 500 KB source file edited in the UI → tens of bytes on the wire. **Named, not owed:** the content-addressed tiers already make every paid fetch either a hit or one whole-file request; no measured wire-scale need stands, and a delta path over JSON doors would be machinery in search of a measurement. Revisit with a measured case.
- **cache-freshness-law** — the server answers `Cache-Control: no-store` at every door it stands; freshness lives client-side, in the tiers above and in the rev stamp — no http-level freshness table stands in this product. The intent (cheap doors stay cheap, immutable doors immutable) is kept by the client tiers' keying: tier B answers oid-keyed bytes as immutable, the rev stamp answers change.

### studio-remotes-identity

- **remotes-credstore-ssh** — credential store (ssh): `data/projects/.ssh/id_deploy` (+ any named keys), created by a door (`POST /api/project/keys` generates an ed25519 pair in-tree, returns the public half); passphrase-less (enforced; UI explains why — unattended probes).
- **remotes-credstore-https** — credential store (https): `username` + token/password stored as `.env` keys (`OLS_GIT_CRED_<NAME>`, secret rows in the config panel) — house secrets rule respected; basic auth over TLS only.
- **remotes-known-hosts** — known_hosts: studio-owned file; TOFU probe door shows fingerprint before storing (remotes-green-checks).
- **remotes-tls-api** — TLS for the API (R-15), carried as design-of-record, never as a standing fact: `OLS_TLS=off|on|auto` — **auto** = if no cert exists, generate a small local CA + leaf on first start: a signing key, SANs for localhost, machine hostname, and the LAN addresses it binds, ~825-day validity; leaf signed by the studio CA; files under `data/tls/`; cert panel shows fingerprint/expiry/SANs + [regenerate] + download-CA button (so browsers/boxes trust once). The TLS library is not decided here (tls-wrapping); no vendored TLS tree stands in this product until that ruling funds one.
- **remotes-tls-modern-config** — modern config: TLS 1.3 with 1.2 floor, AEAD suites only, no RC4/3DES/CBC-SHA1; HSTS header when TLS on; HTTP keeps answering unless `OLS_HTTPS_ONLY=on` (then plain port answers a redirect + the key-gate page); git smart-HTTP rides the same listener — `git clone https://<host>:8765/git/<slug>` works once the CA is trusted (or `-c http.sslCAInfo=data/tls/ca.pem`).
- **remotes-update-from-source** — "update from source" (R-04): one button per project + a global one in the dropdown row; for each remembered `source`, fetch → fast-forward the matching local ref (branch or PR head), report `{did, words}` with real counts ("took 3 commits into main"); branch changes on the source are seen via ls-remote diff (refs added/removed/moved listed); scheduled auto-fetch is a later checkbox — deliberately not in v1.
- **remotes-vendored-openssh-pipe** — vendored OpenSSH (R-15), carried as design-of-record: a pinned portable OpenSSH build on Windows, Linux source built from a pinned tag, vendored into the tree the way every other vendor is; the server would use it for outbound ssh transport via a **pipe protocol** (subprocess of the vendored binary speaking stdio to GitCore's client — acceptable because the *library* logic stays ours; only the crypto transport is outsourced) and, when `OLS_SSH_GIT=on`, run its sshd on `OLS_SSH_PORT` with a keys-only subsystem; the validation panel (remotes-green-checks) would probe through this exact path — what it checks is what will run. No OpenSSH vendor stands in the tree until R-15 is funded.

### studio-bundles

- **bundles-folder-copy** — portability: folder copy = migration (bare repos + sidecars are self-contained); `POST /api/project/projects/adopt` registers.
- **bundles-export** — bundle export: GitCore writes a real git bundle (`*.bundle`, packfile v3-style index); the door ships it as `bundle_b64`, and with `format=zip` ships the bundle and the `ols/` sidecar as one zip — store-method members `bundle.bundle`, the sidecar under `ols/`, and a root `manifest.json` — which moves a project with issues/PRs to any other OLS box; import reverses, accepting `bundle_b64` or `zip_b64`; cheap because the gitcore machinery already stands.

### studio-navigability

- **nav-stable-ids** — stable ids: every interactive element gets a semantic kebab id (`proj-dropdown`, `pr-merge-btn`, `issue-new-open`); the house idiom is `ui.E(id)` — enforced by checklist, not convention.
- **nav-url-state** — URL state: `project.html?project=<slug>&tab=code&file=<path>#L123` fully reconstructs a view, so any state is nameable by its exact address.
- **nav-tooltips** — tooltips everywhere (house style) describe what a press does and what answer to expect — the DOM is self-documenting to `snapshot -i`.
- **nav-machine-views** — machine views: `?compact=1` JSON variants for issues/search; every door's response documented in this file; a `GET /api/project/doors` answers the live route table (path, method, params) so an agent can discover without reading source.
- **nav-status-lines** — status lines are sentences (`{did,words}`), never codes-only; failures name the failing check (remotes-green-checks).

### studio-decisions

- **decision-d8-codemirror** — D-8: the editor is vendored CodeMirror 6 (one pre-bundled ESM file, no build step) with the house diff-marker JS around it; the editing surface's correctness is measured in user-hours, so the editor itself is vendored while everything around it stays ours.

## audio-studio

- **audio-scope** — the audio studio is the `/voice/api/*` doors in `src/servers/voicesvc.cpp`,
  mounted on fleet-control and gate-covered like `/api/`; scope law: **qwen3-TTS only** — no second
  engine, no STT spine, nothing resembling the old multi-engine surface.
- **door-table** — door table `src/servers/voicesvc.cpp::doors()`; the 11-entry literal stands
  inside it. Census: **11 exact doors + 3 segment prefixes**. The prefix
  routes add `/voice/api/models/`,
  `/voice/api/voices/`, `/voice/api/jobs/` (registered in `register_page_names`) plus the byte door
  `/voice/audio/` (also `register_page_names`).

| exact door | verb | answers | dispatch |
|---|---|---|---|
| `/voice/api/status` | GET | `engine_standing`, `why`, the three directories, and counts for `cards`, `library`, `presets`, `resident` (`voicesvc.cpp::Store::status_doc`) | `serve_get` |
| `/voice/api/model-cards` | GET | one card per model dir under `voices/models` — a flat card list; the paginated alternative is known and kept as-is (`voicesvc.cpp::Store::model_cards_json`) | `serve_get` |
| `/voice/api/model-stats` | GET | per-model `files`/`bytes`/`resident` and `total_bytes` (`voicesvc.cpp::Store::model_stats_json`) | `serve_get` |
| `/voice/api/library` | GET | every finished wav, each row carrying its byte-door path (`voicesvc.cpp::Store::library_json`) | `serve_get` |
| `/voice/api/voices` | GET | saved voice presets (`voicesvc.cpp::Store::voices_json`) | `serve_get` |
| `/voice/api/library/delete` | POST | `{name\|id\|file}` — one render gone (`voicesvc.cpp::Store::library_delete`) | `serve_post` |
| `/voice/api/voices/save` | POST | preset body → `voice_save`; refuses a name carrying no `.wav` in words: `…carries no .wav: saved this way the voice can never speak` (`voicesvc.cpp::Store::voice_save`) | `serve_post` |
| `/voice/api/voices/rename` | POST | `{from, to}` (`voicesvc.cpp::Store::voice_rename`); refuses a new name carrying no `.wav` — the save door's orphan law carried across | `serve_post` |
| `/voice/api/voices/delete` | POST | `{name}` (`voicesvc.cpp::Store::voice_delete`) | `serve_post` |
| `/voice/api/speak` | POST | text + voice + model → `{job_id, state:"done", wav:"/voice/audio/<name>"}` (`voicesvc.cpp::Store::speak`) | `serve_post` |
| `/voice/api/listen` | POST | refuses in words: `this board carries no speaker you can listen through; the render stands in the library` (`voicesvc.cpp::serve_post`) — there is no second engine | `serve_post` |

- **segment-doors** — segment-shaped doors are prefix routes because the exact table answers
  same-path only (`http_server.hpp::route`); the registrations stand in the prefix table below.

| prefix | registered | answers |
|---|---|---|
| `/voice/api/models/` | `register_page_names` | `<id>/load` and `<id>/unload` — model cards and residency (`Store::model_load` / `Store::model_unload`). **Note the trailing slash** — this router does not redirect, and `GET /voice/api/models` is a wrong request shape, not a missing door |
| `/voice/api/voices/` | `register_page_names` | `<name>` — one saved voice (`Store::voice_named`) |
| `/voice/api/jobs/` | `register_page_names` | `<id>` — the job doc (`Store::job_doc`); a job that never stood is answered with a refusal in words |
| `/voice/audio/` | `register_page_names` | the byte door (`Store::audio_bytes`): finished render bytes, `Content-Type: audio/wav`, `Cache-Control: no-store` |

- **byte-door-law** — the byte door serves exactly those files and nothing else — the law comment at
  the top of `voicesvc.cpp`; a name that travels is a door out of the directory this server keeps
  (`voicesvc.cpp::plain_name`: no path, no `.`/`..`); base64 garbage decodes empty and the door refuses
  in words rather than writing (`voicesvc.cpp::b64_decode`). Every non-2xx answers the honesty shape
  `{code,message,detail,hint}` via `voicesvc.cpp::honesty_json` + `ops::status_for`.
- **frozen-defaults** — the frozen generation defaults: when a caller sets nothing, the door passes
  the seam's own defaults — `max_audio_tokens` 4096, `temperature` 0.9, `top_p` 1.0, `top_k` 50,
  `n_threads` 4, `repetition_penalty` 1.05, `language_id` 2050 (en), `ref_code_path` null — and a
  body carrying none of the fields yields that frozen set byte-for-byte. The door loads them through
  `speak_params_from` (`src/servers/voicesvc.cpp::speak_params_from`, called from `Store::speak`):
  the frozen set comes from the seam's `defaults()` and is never copied, and the body may set seven
  of the eight fields within the door's ranges — `temperature` [0,1] (0 = greedy), `top_p`
  (0,1], `top_k` >= 0 (0 disables), `n_threads` >= 1, `max_audio_tokens` >= 1, `repetition_penalty`
  > 0 (the door's law), `language_id` any integer the C type holds. The eighth, `ref_code_path`, is
  refused through the door — "the engine's escape hatch, not a door's" — a shape choice,
  not a permanent no. ICL lands as a voice-library reference the server resolves. An omission is
  never range-checked — "omitted means default" is the law the page reads.
- **seam-table** — the seam resolves twelve of its fifteen vendor functions — `src/tts/seam.hpp` over
  the dlopen'd `qwen3tts_c_api.h`. Three symbols are marked "resolved, called by no door": they are
  required at open (`seam.hpp::Seam::open`) but no door calls them — the status door reads `seam_.h`
  (`voicesvc.hpp::Store::engine_standing`), the wav header reads the audio struct's own
  `sample_rate` field (`voicesvc.cpp::Store::speak`), and refusal text is the Store's own
  `engine_why_` (`voicesvc.cpp::Store::status_doc`, `voicesvc.cpp::Store::speak`).

| vendor C API | header | in seam | reached by a door |
|---|---|---|---|
| `qwen3_tts_default_params` | `qwen3tts_c_api.h` | yes `seam.hpp` | `speak` via `speak_params_from` |
| `qwen3_tts_create` | `qwen3tts_c_api.h` | yes `seam.hpp` | model open (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_is_loaded` | `qwen3tts_c_api.h` | yes `seam.hpp` | resolved, called by no door (required at open) |
| `qwen3_tts_synthesize` | `qwen3tts_c_api.h` | yes `seam.hpp` | `POST /voice/api/speak` |
| `qwen3_tts_sample_rate` | `qwen3tts_c_api.h` | yes `seam.hpp` | resolved, called by no door — the wav header reads the audio struct's field (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_free_audio` | `qwen3tts_c_api.h` | yes `seam.hpp` | cleanup (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_destroy` | `qwen3tts_c_api.h` | yes `seam.hpp` | cleanup (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_get_error` | `qwen3tts_c_api.h` | yes `seam.hpp` | resolved, called by no door — refusals carry the Store's `engine_why_` |
| `qwen3_tts_synthesize_with_voice_file` | `qwen3tts_c_api.h` | yes `seam.hpp` | `speak` with `voice` naming a preset (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_extract_embedding_file` | `qwen3tts_c_api.h` | yes `seam.hpp` | — |
| `qwen3_tts_synthesize_with_embedding` | `qwen3tts_c_api.h` | yes `seam.hpp` | — |
| `qwen3_tts_synthesize_in_context` | `qwen3tts_c_api.h` | yes `seam.hpp` | `speak` with a reference pair via the in-context dispatch (`voicesvc.cpp::Store::speak`) |
| `qwen3_tts_synthesize_with_voice_samples` | `qwen3tts_c_api.h` | **no** | — |
| `qwen3_tts_synthesize_streaming` | `qwen3tts_c_api.h` | **no** | — |
| `qwen3_tts_synthesize_in_context_streaming` | `qwen3tts_c_api.h` | **no** | — |

- **named-not-owed** — named, not owed: `synthesize_streaming` and `synthesize_in_context_streaming`
  (they change the transport contract, and the surface is file-over-byte-door today) and
  `synthesize_with_voice_samples` (no page flow uploads raw PCM).
- **owed-order** — the owed order: ICL cloning, then embedding extract/cache, then
  the frozen params. The first rank stands through the door: `speak` resolves a voice reference —
  audio standing at `<stem>.wav` in the presets directory, a transcript beside it at `<stem>.txt`
  (`voicesvc.hpp::VoiceReference`, `voicesvc.cpp::resolve_voice_reference`) — and dispatches through
  `speak_with_reference`, which answers the absence of the symbol in words rather than calling
  through it. The order's owed ranks: the live witness — a real reference speaking through the engine on a
  box that holds one — then the embedding rank, whose doors no page flow asks for.
- **data-root** — the data root: three directories under the studio's `data_root`, the same Option A
  derivation control_server applies to `images/` and `projects/`; no getenv, no second knob — paths
  arrive ready-made from the caller (`voicesvc.hpp::Store::Paths`) and the status door reports the
  three directories (`voicesvc.cpp::Store::status_doc`); table below.

| directory | what lives in it |
|---|---|
| `<data_root>/voices/models` | one subdirectory per installed voice model; `qwen3_tts_create()` wants the directory holding the two GGUF files (`qwen3tts_c_api.h::qwen3_tts_create`) |
| `<data_root>/voices/library` | every finished wav kept, named by its job (`v<seq>.wav`, `voicesvc.cpp::Store::speak`) |
| `<data_root>/voices/presets` | saved voice references the page may speak with |

- **job-model** — the job model: `Job {id, state done|failed, output, error, text, voice, model}`
  (`voicesvc.hpp::Store::Job`); sequential `v<seq>` ids (`voicesvc.hpp::Store::next_seq_`, minted in
  `voicesvc.cpp::Store::speak`). **Speak is synchronous
  end-to-end**: a done render lands in the library under its job name and the speak door answers with
  its byte-door path immediately (`voicesvc.cpp::serve_post`'s speak branch). A job-poll door would be the smallest
  honest extension if renders ever outlive a request — **named, not owed**: consumers depend on the synchronous answer.
- **closed-seam-law** — the seam resolves its symbols
  optional (`seam.hpp::Seam::open`), and a library-less box keeps the seam closed: a wrong
  library path is a reported absence, never a boot failure (`voicesvc.cpp::Store::Store`). The
  law stands at three points: `speak_params_from` never calls through a null
  `defaults` (`voicesvc.cpp::speak_params_from`); the params law runs before the machine is
  consulted but the engine-stood guard answers the absence (`voicesvc.cpp::Store::speak`); and the
  pin `a_well_formed_speak_against_a_closed_seam_answers_the_absence_sentence`
  (`test_voicesvc.cpp`) runs both directions.
- **page-wav-law** — the page's wav law: every name the page posts to the keep door carries the
  `.wav` ending the resolver needs: `web/voice.js::wavVoiceName` keeps `web/voice.js::safeVoiceName`'s
  plain-name law — no path, no traversal, the page's characters, the page's 64-name cap — and
  appends the ending, trimming the stem so the cap stays whole. The three save
  hands route through it: the file keep hand converts and posts in `web/voice.js::keepFile`; the
  recording hand posts `wavVoiceName("take-" + Date.now())` in `web/voice.js::keepTheTake`; the create-keep hand
  converts and posts in `web/voice.js::createNow`. The rename hand posts the rename door's own body —
  `{from, to}` from the voice library's rename hand, the new name formed by `wavVoiceName` — and the rename door refuses a
  new name carrying no `.wav`, the save door's orphan law carried across (`voicesvc.cpp::Store::voice_rename`).

- **resident-handle-law** — resident models are a **strict map**: a handle is destroyed **exactly** when
  the unload door says so or the `Store` dies, and nothing else may free one.

## weather-page

The weather dashboard — hasWeather — stands as the fleet's sixth page and the only generated one.
Its source tree is `hasWeather/`, moved in whole from the standalone `Yonneh0/hasWeather` repo
(whose history stands there as the archive); the page is built into a self-contained single file
and placed by the release doors.

- **weather-build** — `hasWeather/build.js` (Node, `html-minifier-terser`, build-time only — inside the
  build-script exception, RULES R-M7) inlines the CSS (resolving `@import`) and the JS into
  `hasWeather/index.html`, injects `README.md` into the about panel, and writes the artifacts under
  `hasWeather/build/`: `weather.html`, `weather-full.html` (favicon embedded), `weather-prod.html`
  (minified), and the Donkey Runner page's `donkey-full.html` / `donkey-prod.html`. The artifacts
  are gitignored: the repository carries source, the doors carry the outputs.
- **weather-placed-page** — `build-rel.bat` and `build-rel.sh` run the build and copy
  `hasWeather/build/weather-full.html` to `web/weather.html` (gitignored), where `fleet-control`
  serves it; the release folders carry it with the pages. A box without Node names the miss in its
  build-info, as every unbuilt target is named.
- **weather-fleet-chrome** — the page carries the fleet's bar and nav (`hasWeather/css/fleet-nav.css`,
  matched to the fleet pages in position, size and layout: the 50px bar, the 12px nav, the tab
  padding, the emoji marks), the weather tab standing current. The sheet pages carry the weather
  navitem through `web/common.js`'s NAV and `web/style.css`'s mark rule. The chrome is matched, not
  merged: the page keeps its own sheet and its own header below the nav.
- **weather-generated-not-sheet** — the page is a generated artifact, not one of the five sheet pages: it
  carries its own sheet inline by design (it runs from `file:///` with no server), so the
  shared-sheet markup laws name it as a generated page (`src/tests/test_webhygiene.cpp`'s
  `generated_pages()`), and its markup answers to `hasWeather/`, not to `web/style.css`.
- **sub-features** — the multi-city grid (Open-Meteo base, NWS supplemental with the ghost overlay),
  canvas charts, the radar background (NOAA/NCEP WMS) with the marker toggle and overlay select, the
  local-sensor bar, the network outage panel, the °F/°C unit toggle, the debug-location select, the
  about panel (README injected at build time), the Donkey Runner minigame (`donkey.html`, in-app
  from the weather header), and `weather-local.js` local overrides (`weather-local.js.example` the
  template). Data: Open-Meteo, NWS, Open-Meteo Air Quality, NOAA/NCEP WMS radar, Nominatim
  geocoding, ipinfo.io — the only outbound traffic the page makes.

## memory

| plane | what lives there | where |
|---|---|---|
| **store** | git-backed event log → folded context; the claim ladder | configured store root |
| **surface** | MCP tools over `/mcp`, honest JSON API, sessions side table | `memoryd :9121` |
| **dream machinery** | ingest → extraction → judging → consolidation, run when idle or fast-forwarded | runs on the host; scheduling lives outside the product |

- **memory-purpose** — memory gives fleet agents **persistent, provable recall**: anything an agent
  or a session learns can be asserted as a *claim*, judged, folded into a *context* view, and read
  back by every future agent — while the raw evidence (sessions, events) stays queryable underneath.
  It is not a database with tools bolted on; it is the loop by which the fleet's learning survives
  between sessions and drives later behavior (the RSI loop below).
- **memory-planes** — the three planes: store, surface, dream machinery.

### topology

- **memory-topology** — single-host operation; no cross-box doctrine is in force.
- **memory-determinism** — extraction results are certified per build; every claim carries the
  provenance tag of the build that minted it, so a mix is always attributable.
- **memory-toggle** — the toggle mechanism is the **drain loop** (`Queue::drain_and_rewrite`) pointed
  at a second consumer. The ingest half is `memoryd`'s own drain. The judge half has a consumer: the drain routes a drained `research_note` or `fuel` entry to `Service::judge_entry`,
  which **runs** on the entry and answers the measured absence — with no runner window standing in that
  process nothing is judged and nothing is faked — the entry stays queued for the judge window, the
  drain's answer carries a `judge` section that appears **only** when the judge ran, and `stopped_at`
  names the verdict while still containing the kind name. A kind with no consumer at all still stops the
  drain with *"kind … has no consumer yet (extraction lane / P4)"*. What stays open is the half that
  produces **content** verdicts: the runner-side judge.

### the-store

- **store-event-log** — event log first: every mutation is an event; the store is a git tree, so the
  log has an external, checkable identity. `memoryctl` initializes and controls it.
- **store-hook-dialect** — the hooks are **copies of `memoryctl` — one binary, no second dialect**
  (the hook is the same binary under the name `pre-commit`, and the dispatched mode is the name;
  `src/servers/memoryctl.cpp::main` dispatches on the binary's own basename)
- **store-fold** — the fold compiles events into `views/context.md` — agents read the fold; the raw
  log answers audit. Published identity is the **fold sha**: `memory_status` reports "last fold sha",
  and byte-identical fold output is the golden gate — a fold that changes without its events changing
  is a red run.
- **store-fold-witness** — the fold path and its "do not edit" header stand in the store core
  (`src/core/store.cpp::fold_collect`).
- **store-scopes** — scopes: claims carry a scope; the fixed set is `fleet` (shared), `prefs` (this
  host/agent's own) and the eight boxes `x1`, `r9`, `um780`, `nuc`, `msi`, `n100`, `r9under`, `r1`,
  with a `project:<token>` family above them (`src/core/store.cpp::kFixedScopes`; the validation
  sentence lives in `collect_event_shape`) — a `prefs`-scoped
  recall returns only the prefs claim while an unscoped recall returns both.
- **store-scopes-pin** — the scope separation is pinned apart by test.
- **store-shape** — store shape: `events/*.jsonl` → `views/claims/<scope>.jsonl` +
  `views/context.md` (`src/core/store.hpp::fold_collect`); the sessions side table lives under the store
  root at `store_root/sessions/` (append-only `index.jsonl` + content-addressed blobs).
- **store-sessions-side-table** — sessions side table: pushed session deltas (from
  `src/servers/session_push.cpp`) land in a store-managed table served at `/api/sessions*` — the
  production forensics surface. The session corpus is never folded as text; it is the fuel the dream
  machinery reads and the evidence the recall ladder answers from: session deltas reach recall as
  claims, not as transcripts spliced into context.

### claim-ladder-lifecycle-and-provenance

- **claim-definition** — a claim is one asserted sentence with its quote, source (`file:` reference),
  scope, and tier.
- **claim-event-shape** — the source/quote/scope fields are read off the event shape.

The claim ladder:

| tier | meaning |
|---|---|
| T0 | raw event, unjudged |
| T1 | asserted through `memory_write` — **provenance duty**: source named, quote held |
| T2 | judged/consolidated (the dream machinery's product) |
| T3 | folded into context — what agents act on |
| T4 | golden — the record reruns bit-identical; the determinism anchors |

- **claim-ladder** — the claim ladder runs T0..T4.
- **claim-t4-witness** — the T4 leg is code-witnessed: *"a dropped claim reads t4 wherever its actor
  pointed"* and the browse filter answers `tier ∈ t1 | t2 | t3 | t4 (dropped = t4)`.
- **claim-lifecycle-ops** — lifecycle ops, pinned: `assert`, `retire`, `demote`, `disable`, `enable`,
  `flag`, `unflag`, plus the operator-only `drop`. The event dispatcher stamps each into a state:
  `assert`/`amend` birth the claim **enabled**; `demote`/`retire` stamp `dropped` (terminal: no
  un-drop op exists); `disable` stamps `disabled`; `enable` stamps `enabled`; `flag` stamps `review`
  (live throughout — visible-but-inert); `unflag` returns to `enabled`. The operator path
  `Service::lifecycle_op` (`src/servers/memoryd_svc.cpp::Service::lifecycle_op`) rides the **same event sequence**
  `memory_write` uses — "One action, one event, applied through the SAME sequence memory_write's"
  (the law comment above `lifecycle_op`) — no out-of-band mutations.
- **claim-disable-now** — disable is now, not after a fold — a disabled claim is gone from
  `memory_recall` immediately and never folded.
- **claim-disable-pin** — the exclusion is pinned in both directions and back: disable excludes
  recall and context (`memdlc/disable_excludes_recall`, `memdlc/disable_excludes_context`), enable
  returns to both (`memdlc/enable_returns_to_both`) — `src/tests/test_memoryd_lifecycle.cpp`.
- **claim-drop-f1** — drop is refused while a claim is **disabled** or already dropped, and a live
  claim (enabled or review) goes to T4, mirrored exactly by memoryd_svc's accept/reject matrix and
  pinned by `drop_is_terminal_counted_t4`; disable takes effect now, not after a fold, so a disabled
  claim is gone from `memory_recall` immediately and never folded; and every lifecycle op rides the
  same event sequence `memory_write` uses — **no out-of-band mutations**.
- **claim-op-matrix** — model-submittable op matrix: `memory_write` accepts
  `assert` (T1 propose) and queues `demote`/`retire`/`disable`/`flag`; `disable` and `flag` are
  **queued, not applied** — a model may PROPOSE them, applying them is the operator path
  (`POST /api/lifecycle`); `amend`/`link`/`note` refuse with the sentence *"the model-submittable op
  matrix is plan-OPEN (OQ-21) … Ask the operator to rule OQ-21."* The refusal's question is carried here: whether `amend`/`link`/`note` join the model-submittable matrix is an operator ruling; until it lands, the refusal is the law.
- **claim-provenance-tags** — provenance tags mint **box + build** with every machinery-produced
  claim, so a CUDA-made judgment is never silently mixed with a Vulkan-certified gold.

### mcp-interface-and-harness-integration

- **mcp-transport** — transport: `memoryd` speaks streamable-http: `POST /mcp` is a JSON-RPC 2.0
  subset — `initialize | tools/list | tools/call | ping`.
- **mcp-parsed-200** — the parsed-200 law: a PARSED request answers 200 with an in-body error — a
  protocol-level lie is worse than a refusal; the honesty quartet (`code`/`message`/`detail`/`hint`)
  carries the verdict and there is no status-code second truth to drift against.

The four tools:

| tool | what it does |
|---|---|
| `memory_write` | the ops matrix above; success RETURNS `claim_id` |
| `memory_recall` | query + scope + k, **live claims only**; results carry claim_ids |
| `memory_context` | the budgeted fold view agents load — `budget` honored, scope-aware |
| `memory_status` | store census, fold sha, honest runner-dependent fields |

- **mcp-two-index** — two-index separation law: `memory_recall` answers the recall corpus (live
  claims only); a **separate browse-only index** serves `/api/claims` forensics and **includes
  disabled claims** — `/api/claims` browses EVERY lifecycle state (`enabled|disabled|review|dropped`)
  through BM25 over `index_all_`, which is built from the FULL lifecycle set beside the live `index_`,
  and the live corpus is **never widened**. The two indexes are pinned apart by test, never by
  comment: with the SAME query text the browse index returns the disabled claim and `memory_recall`
  returns nothing (the door map at the top of `src/servers/memoryd.cpp`; the `/api/claims`
  two-index law comment and the `index_` / `index_all_` members in `src/servers/memoryd_svc.hpp`).
- **mcp-harness** — harness integration: the fleet's DSH agents connect through the repo-carried
  bundle `mcp-bundles/memory`: every harness session gets `memory__memory_write|recall|context|status`
  as first-class tools.
- **mcp-fold-replacement** — the folded `context.md` is the **replacement for the hand-maintained
  local.md**: the harness's project-context file becomes the fold's published view, so what agents
  believe is auditable down to its event.
- **injection-named-enemy** — injection is a **named enemy**: the templated-prompt boundary is
  guarded — marker-shaped stop bytes are **constructed from hex, never spelled**
  (`src/runner/route.cpp`'s hex-built stop-byte family: `mk`, `kImStart`, `kImEnd`, `kImSep`,
  `kThinkOpen`, `kThinkClose`), so nothing in the stop list ever derives from fuel or prompt
  bytes — and a `session_delta` payload is stored verbatim as opaque data: the tree ships no
  marker-syntax refusal of a forged role line, because no ingest law in this tree parses or
  forges role-shaped lines inside stored payload text; the enforcement point is the consumer,
  which treats stored payload text as data and never as instruction.

### dream-cycle

The design's beating heart. While the fleet sleeps, queued
session deltas and unjudged claims are processed in bulk, in four stages:

- **dream-stage-ingest** — ingest: queued session deltas/fuel are handed to the extraction lane;
  claim JSONL lines are produced and posted as the ingest payload text; the runner builds the fuel
  per claim and POSTs `/ingest` (sha12 law: first 12 hex of SHA-256 over the exact text bytes —
  per-envelope unique, crash-retry idempotent, the queue dedups by sha).
- **dream-stage-extraction** — extraction: the engine runner (`src/runner/`, llama-aware: ingest,
  judge, chat duties) turns fuel into claims under a **templated prompt**: the prompt is assembled
  through the model's chat template and **generation-prompt-terminated**
  (`add_generation_prompt = true`, jinja templates, thinking disabled on the extraction route).
- **dream-stage-judging** — judging: the **judge window** — a bounded run in which judging (and,
  once `ck-3d` passes, heavy extraction) is bulked — when toggled, "enabled during the
  judge window, to handle bulk judging and dream cycles". The ingest and judging agent is whatever
  model the runner names: model identity is an input, never a fact of this document.
- **dream-stage-consolidation** — consolidation: judged claims land through the same `memory_write`
  sequence (above), flags/demotions queue honestly (the model-submittable op matrix — above), and the next fold carries the fleet's new beliefs with their provenance.

- **dream-templated-certified** — the templated shape is certified, not trusted. `--print-prompt-hex`
  dumps the fully-templated prompt (hex only, ever) for the suite smoke hook and the `ck-3b` cert:
  after model load, BEFORE any generate, zero network, zero generation, and the dump is hex bytes
  only. The template never leaks into generated output text (`src/runner/engine.hpp::Engine::generate`'s contract).
- **dream-no-prose-prompts** — there are no prose prompt strings in the tree — the prompt *is* the
  claim/fuel JSONL under the model's template; a design decision of record. Negative form: a grep for
  prose-prompt shapes (`You are`, `system prompt`, `prompt = "`) under `src/runner` returns no
  matches.
- **dream-dmn** — the default-mode-network framing: the machinery is the fleet's DMN — offline,
  associative, consolidating, always fed by the store's queue.

### rsi-loop

- **rsi-loop** — memory is the recursive step: agents act **through** `memory_context` (their beliefs
  are the fold), sessions record what they did, `session_push` lands the deltas on the store, the
  dream machinery judges them back into claims, the fold moves, and the next agent acts on a better
  world-model than the last. Nothing in the loop is manual and nothing is invisible: every belief has
  an event, every event a fold, every fold a sha. The judge window is where the fleet decides what it
  believes; the provenance tag is what makes that decision auditable across boxes.

### verification-ladder

The `ck-` certs:

| cert | what it certifies | witness |
|---|---|---|
| hook proof | store update through the hook binary round-trips (P2 gate) | `src/servers/memoryctl.cpp::main`'s basename dispatch |
| fold sha identity | re-fold byte-identical; golden records never drift | `src/core/store.hpp::sha256_hex`'s published-identity law |
| `ck-3a` | runner input discipline — fuel/prompt bytes never in the stop path | `src/runner/route.cpp`'s file-header G16 law |
| `ck-3b` | templated-prompt shape certified via `--print-prompt-hex` + suite smoke | `src/runner/main.cpp`'s `--print-prompt-hex` hook; `src/tests/test_runner_route.cpp`'s file-header suite law |
| `ck-3c` | extraction/judge output discipline on the host (Vulkan, MiniCPM era) | `src/tests/test_runner_window.cpp`'s file-header law |
| `ck-3d` | **cross-build parity**: gold records rerun through the alternate runner build — or a documented tolerance. **Until it passes, heavy extraction stays on the certified path** | the rerun's own records: the gold set replayed through the alternate build, standing where the cert's witness stands |
| zero-migration golden gate | lifecycle never rewrites history; drop is gated on liveness | `src/servers/memoryd_svc.cpp::Service::lifecycle_op`; `memdlc/drop_is_terminal_counted_t4` in `src/tests/test_memoryd_lifecycle.cpp` |

## sessions

- **sessions-purpose** — session forensics is the ability to go back through previous agent sessions
  and recover instructions, messages, tool calls and files — the point, in one sentence: *"easily
  recover your instructions, when you forget them"*.
- **sessions-two-corpora** — the two-corpora law — never conflated (table below).
- **sessions-production-pin** — the store-side side table is the production surface; its doors are
  witnessed in the memoryd source.

| corpus | what it is | who serves it |
|---|---|---|
| raw DSH session store | `.zstd` session files on disk | `sessioncat` / `sessionweb`, over a corpus root given as an argument |
| store-side side table | pushed deltas under the store root | `memoryd`'s `/api/sessions*` doors — **the production surface** |
- **sessions-corpus-law** — corpus law: nothing hard-codes a corpus root — `sessioncat` and
  `sessionweb` take it as an argument. On a development machine it is the DSH session directory; in deployment it
  is the ingest output inside the store. The synthetic suite fixtures are a TEST corpus, never the
  browse target. `~/recovered` is read-only territory.

### sessioncat

- **sessioncat-role** — `sessioncat` is the pure scan/stitch surface under both forensics doors.
- **sessioncat-exit** — exit-code law: 0 success; 1 failure (IO, parse, decode, stitch anomaly, no
  match); 2 bad usage.
- **sessioncat-subcommands** — subcommands: `index`, `inventory`, `extract` (→ quarantine with
  provenance sidecar), `stitch`, `recover`.
- **sessioncat-stitch** — stitch refusal law: numbered read-result blocks are reassembled; gaps,
  overlaps-with-disagreement, or conflicts **REFUSE output — never patched**.
- **sessioncat-stitch-pin** — the refusal is pinned by the suite at two points.
- **sessioncat-recover** — recover law: the last-known-state rebuild on ONE
  event-time timeline, sorted by (time, seq, provenance); `write`/`edit` tool calls count as INTENT
  (arguments decoded) plus numbered reads as DISK TRUTH; a write replaces, an edit patches (an
  ambiguous `old_string` is a REPORTED miss, never a picked winner); a later read overwrites its
  lines; every path matching the needle joins one lineage — a recovered file's project may have been
  renamed along the way, and renames are evolution; gaps
  materialize with line numbers PRESERVED (empty line, never a silent shift) and the CLI refuses them
  unless `--allow-gaps`.
- **sessioncat-recover-pin** — the recover law is pinned by the suite.
- **sessioncat-snap** — SHA-256 FIPS vectors are pinned in the suite
  (`src/tests/test_sessioncat.cpp`'s `sha256_*` cases); base64 decoding and image-magic sniffing are pinned
  by nine cases (`b64_*` and `image_b64_*`), the data-URL prefix branch included:
  the documented prefix sniffs clean, every other prefixed shape refuses.

### sessionweb

- **sessionweb-role** — `sessionweb` (`make sessionweb`, bound `127.0.0.1` only) serves
  `web/sessions.html` behind exactly five doors; the table is the whole surface, and anything not in it
  is refused in words.

| door | contract |
|---|---|
| `GET /api/sessions` | the **FULL** session list — no paging, no sampling — served from an index cache keyed by file size and mtime, carrying per-session previews plus user-message and tool-call counts |
| `GET /api/sessions/detail` | the parsed conversation: user and assistant messages with **reasoning excluded**, tool calls with decoded `file_path`, result previews, and the files-plus-tree view |
| `GET /api/sessions/inventory` | metadata only — never payload bytes |
| `POST /api/sessions/extract` | one payload written to disk, **ARM then CONFIRM** |
| `POST /api/sessions/stitch` | reassembled output, **refused on gaps** |

- **sessionweb-outside-root-refusal** — every path the detail door is asked to read must sit **inside the
  corpus root**; a path outside it is a refusal, not a normalization.
- **sessionweb-index-cache** — the list is served from a cache keyed by **size and mtime**: an unchanged
  file is answered from cache, a changed one re-indexes, and a file whose mtime cannot be read says so
  rather than serving stale bytes (`src/tools/sessioncat.hpp::index_cached`; the list door reports an
  unreadable file in its row, never silently dropping it).
- **sessionweb-forensic-law** — **payload bytes reach disk only through `extract` into the quarantine
  dir**, and derived content — stitched output included — lands there too, never in the tree; the
  quarantine dir may not sit inside the indexed root, because that is the accident class where the
  surface indexes its own output (the law comment at the top of `src/tools/sessionweb.cpp`).
- **sessionweb-arm-confirm** — export is a two-step door: **ARM** names what would be written, **CONFIRM**
  writes it, and a payload is never written on the first hand.
- **sessionweb-caps-flagged** — the surface is bounded by **documented caps and capped row counts**
  (the law comment at the top of `src/tools/sessionweb.cpp`), and **truncation is flagged per row** on the wire — every
  truncated message, tool argument, and result preview carries its own flag
  (`src/tools/sessioncat.hpp::truncate_flagged`), so a shortened view is never mistaken for the whole record.
- **sessionweb-six-requirements** — the page renders the **six** requirements: every session,
  chat previews, the tool-call table, the user-message table, the file table, and the file tree.

### side-table-caps-and-flagged-truncation

- **sessions-drain** — the drain applies `session_delta` to `store_root/sessions/` (append-only
  `index.jsonl` + sha12 blobs); the doors are list, search, detail, files, export.
- **sessions-export-cap** — the 8 MiB export cap: `kSessExportMaxBytes = 8ull << 20`.
- **sessions-truncation** — truncation is always marked: the cap **never splits a chunk** — "the
  first chunk that would overflow ends the export, truncated named, never half a chunk" — and the
  answer carries `cap_bytes` and a `truncated` boolean; the export door's own header says "truncation
  is flagged, never silent" (the `/api/sessions/export` line in the door map at the top of
  `src/servers/memoryd.cpp`).
- **sessions-push-chunk** — `fleet-push` chunks REAL TEXT ≤ 16,384 B, UTF-8-safe
  (`src/servers/session_push_svc.hpp::kMaxTextBytes`), and the per-file bound is applied to the chunk size so no
  whole chunk of overshoot is ever pushed beyond the 8 MiB mark.
- **sessions-web-law** — `sessionweb`'s forensic law: payload bytes reach disk only via
  extract→quarantine; caps are named constants and truncation is FLAGGED per row.

### fleet-push-and-the-push-wire

- **fleet-push-law** — `fleet-push` (`src/servers/session_push.cpp`) walks the session directory,
  chunks real text, and POSTs the `/api/ingest` envelope with the bearer; the endpoint arrives as an
  argument (`--endpoint` dial).
- **fleet-push-selfheal** — the pusher self-heals on `endpoint-absent` — an HTTP 404 before memoryd
  learned the door — logging *"endpoint not live yet … self-heals when memoryd lands"*.
- **push-wire-d6** — the push wire is plain HTTP by default: the endpoint arrives as an argument
  (`--endpoint` dial), defaulting to a local ingest address. The law: encrypted end-to-end before
  bulk production use; until then session forensics stays local-to-corpus and the push carries no
  payload widening.

## board

- **board-serveless-pin** — the serveless-memoryd-slot pin behind behaviour-transport-none:
  `collector.serveless_transport_none_host_fresh_from_its_memoryd_slot`
  (`src/tests/test_collector.cpp`); the slot check is `memoryd_slot_observed_up`
  (declared in `src/servers/collector.hpp`, defined and used in `src/servers/collector.cpp`).
- **board-no-sse** — no SSE anywhere: every page is poll-based.
- **board-lifecycle-doors** — the lifecycle doors remain server-side (memoryd `POST /api/lifecycle`,
  routed to `Service::lifecycle_op` in `src/servers/memoryd_svc.cpp`); no page hosts them — the nav
  carries no lifecycle entry because no page stands (nav-existence).
- **board-destructive-class** — no destructive visual class stands: `style.css` defines no
  `.opbtn.destructive` or sibling tokens.

## toolchain

- **toolchain-sessioncat** — `sessioncat` (`src/tools/sessioncat.cpp`) is the pure scan/stitch
  surface under both forensics doors; see `SPEC.md#sessions`.
- **toolchain-sessionweb** — `sessionweb` (`src/tools/sessionweb.cpp`) is the read-only forensics
  host for `web/sessions.html` over a corpus root given as argv, bound `127.0.0.1:9333`.
- **toolchain-memoryctl** — `memoryctl` (`src/servers/memoryctl.cpp`) is claim init / lint / fold /
  commit from the CLI, and also runs as the store's `pre-commit` hook.
- **toolchain-probe** — `fleet-probe` (`src/probe/`) is one self-contained TU, no fleet headers,
  linkable alone, copied to a host and run by the collector.
- **toolchain-runner** — `runner` (`src/runner/`) is the llama-aware extract/judge/chat runner; model
  paths arrive as `--model1b` / `--model2b` argv, required, never hardcoded. The runner's Windows
  answers are documented in `src/runner/window.cpp`.
- **toolchain-zstdcat** — `zstdcat` (`src/tools/zstdcat.cpp`) decompresses session archives.
- **toolchain-safetensors2gguf** — `safetensors2gguf` (`src/tools/`) converts safetensors weights
  into the GGUF container the engine accepts.
- **toolchain-gitcore** — `src/gitcore` is the ground-up git library — objects, pack, wire, receive,
  serve, merge, blame, diff — stdlib-only.

## not-doing

Named so no one rediscovers them as "obvious work":

- **not-doing-ocr** — OCR recovery is out of scope for the finished product. No loader exists for the
  stashed OCR GGUF weights and no unit is packaged for it.
- **not-doing-second-tts** — a second TTS engine, any STT spine, or the old multi-engine audio
  surface — qwen3-TTS only.
- **not-doing-host-control** — host control from the board — host control belongs to the operator's
  control-mcp server.
- **not-doing-redesign** — re-designing the web surface — not an available move, and not a question
  to ask.
- **not-doing-invented-endpoint** — inventing an endpoint to make a page work — a page may only ask
  doors that stand.
