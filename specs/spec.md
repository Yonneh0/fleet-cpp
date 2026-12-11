# fleet-cpp — core spec (spec.md)

The anchor of the documentation set. Everything durable about this project lives in `specs/`
and in git history; there is one gap register ([conformance_matrix.md](conformance_matrix.md));
each subsystem doc carries its own status notes and points its incomplete features there.
PROGRESS.md and the private memory-repo lanes are retired (2026-12-11 fat-cut): chronicles live
in commit messages, status lives here, gaps live in the matrix.

## What the product is
Fleet memory, fleet board, and fleet ops in C++23. One repo; a handful of binaries:

| binary | what it is | spec |
|---|---|---|
| `memoryd` | the memory server: git-backed claim store, recall, trace, lifecycle, sessions side table, MCP "memory" | [memory_spec.md](memory_spec.md) |
| `fleet-control` | the board (:9120): host state, collector, settings doors — and the single host of every studio's doors | [board_spec.md](board_spec.md) |
| project studio | the forge: `projectsvc` doors + `/git/<slug>/` smart-HTTP + `web/studio.html` | [project_studio_spec.md](project_studio_spec.md) |
| image studio | `imagesvc` doors over the dlopen'd ggml-Vulkan engine seam | [image_studio_spec.md](image_studio_spec.md) |
| audio studio | `voicesvc` doors (`/voice/api/*`) over the dlopen'd qwen3-TTS seam | [audio_studio_spec.md](audio_studio_spec.md) |
| session forensics | `sessioncat`, `sessionweb`, `fleet-push`, the memoryd session doors | [sessions_spec.md](sessions_spec.md) |
| `fleet-probe` | one self-contained TU copied to a host and run; no fleet headers | board_spec.md §collector |
| `memoryctl` | claim init/lint/fold/commit from the CLI; also runs as the store's `pre-commit` hook | memory_spec.md |
| `runner` | the extract runner (Linux; the Windows answers in `src/runner/window.cpp` are documented truths) | memory_spec.md §6 |
| `fleet-webd` | dev-only alternate studio host (:9122), not deployed | — |
| `fleet-test` | the whole suite, one binary | AGENTS.md harness law |

`src/gitcore` is the ground-up git library (objects, pack, wire, receive, serve, merge, blame,
diff) — stdlib-only, specced through the forge docs and the matrix's git rows.

## House law (enforced in code; the short form)
- **Token gate** (`needs_token`, `src/core/auth.cpp:201-210`): exact `/mcp`, prefix `/api/`,
  prefix `/git/`, prefix `/voice/`. Statics exempt. Token files mode 0600 or the server refuses
  to boot. Token bytes never appear in logs, commits, or reports.
- **Zero-getenv**: nothing under `src/servers/` or `src/core/` calls getenv; every knob
  arrives via argv + one TOML with a strict loader that refuses unknown keys.
- **door-say**: pages render only what doors answered; every absence is a named sentence; state
  words are facts.
- **Honest refusals**: message + hint; an unobserved value prints `--`, never zero.
- **No script files** (R12): anything that runs is compiled C++ from the Makefile.
- **Times are ISO-8601 UTC seconds** on the wire.
- **Forward-only git** (R7); every unit commits and pushes; PROGRESS-era meters do not exist —
  census and gate facts move with their unit into the specs and the matrix.
- **Shutdown order (fleet-control)**: everything a request handler can touch — the studio Stores,
  the collector — is declared before the httpsrv::Server in control_server's main, and srv.stop()
  joins every HTTP worker before main's locals unwind; ~Server calls stop() as the belt. Reordering
  the declarations, or returning between srv.start() and the stop sequence, lets handlers reach
  destroyed Stores. Witnesses: src/servers/control_server.cpp:621,680,689,885-893;
  src/core/http_server.cpp:109,236-260. Pinned by httpsrv/stop_joins_an_inflight_handler_before_returning.

## State of record (measured 2026-12-11)
- **Suite census (measured at the batch-B11 tree: `93a8db4` + this unit's door-doctrine pin, pre-commit)**: **1063 `FLEET_CASE` definitions** — method
  `git grep -c '^FLEET_CASE(' src/tests/`, line-start definitions only. Raw `git grep -o
  'FLEET_CASE('` reads 1067 because 4 are comment mentions, not cases
  (test_projectsvc_builds.cpp:11, test_projectsvc_issues.cpp:10, test_projectsvc_pulls.cpp:16,
  test_projectsvc_tags.cpp:3). **7 are `win_*` probe cases behind `#ifdef _WIN32`**
  (test_probe.cpp:496), so **1056 execute on Linux** (1063 − 7 = 1056). Case-chain: 1056 defs / 1049 executed at `a4ae381`; batch B6 added buildhygiene 2 at `e1b2ceb`
  (1058 / 1051); batch B7 added webhygiene 2 at `034b9e3` (1060 / 1053); batch B8 added the `httpsrv`
  shutdown canary `stop_joins_an_inflight_handler_before_returning` and a webhygiene
  body-cap pin at its landing (1062 / 1055); batch B11 adds the webhygiene door-doctrine pin
  `every_door_path_the_pages_call_resolves_against_the_server_route_tables` (1063 / 1056).
  Gate anchor: the standing gate in the matrix measured **1056/1056 at the batch-B11 tree**
  (lead-run Tier-2 of batch B11, `cases 1056, pass 1056, fail 0`, exit 0); B8's two cases (the
  httpsrv shutdown canary and the webhygiene body-cap pin) and B11's door-doctrine pin are all
  inside that total. Previous anchor: **1053 at `5308f27`** (batch B7), whose tree carried B8's
  two cases ahead of the next recorded gate — that gate has landed, one batch early: batch B11
  ran it before the batch-B9 ledger close the old anchor anticipated. Project doors: **55 rows /
  49 paths (22 GET / 33 POST)**. Image door table: 29 rows. Voice: 11 exact table doors + 3 segment prefixes (the models prefix carries load+unload, hence 4 segment doors under action-counting) + the wav byte door. Configsvc: 5 rows / 3 paths (rows = `doors()` entries over distinct paths).
- **Gate truth, stated honestly**: the matrix's Gates record is the ledger: the `1d20f97`-era
  sequence ended **981/981**; the phases D..H tree re-gated on the NUC at `35ee2b7` as 1048/1049
  and at `aa0c07b` as 1049/1049; the N1/N2 verdict records stand at 1060/1060 on the
  `f48aea6`-era tree. The standing full-suite gate is now the matrix's Gates top row: **1056/1056,
  `ok:true`, exit 0 — lead-run Tier-2 of batch B11 on the batch tree** (2026-12-11), closing the
  chain **1063 defs − 7 `win_*` = 1056 executed**. The gate before it was `5308f27`: 1053/1053
  (batch B7, on that batch's tree); before that `e1b2ceb`: 1051/1051 (batch B6); before that
  `a4ae381`: 1049/1049 (batch B5) — the earlier "a full NUC make test at HEAD is owed" line was
  retired when that run landed.
- Deployed stack: fleet-control :9120 and memoryd :9121 on the NUC (`config/nuc-board.toml`);
  board `degraded` with `transport=none` rows is the config-correct state (D-4).
- The audio engine stands live on the NUC (qwen3-tts, load→speak→wav witnessed end to end
  2026-12-10); the image engine stands in no tree — its doors answer the honest refusal by design.

## Docs map
- `spec.md` — this anchor.
- `memory_spec.md`, `board_spec.md`, `sessions_spec.md` — subsystem specs (written 2026-12-11).
- `project_studio_spec.md`, `image_studio_spec.md`, `audio_studio_spec.md` — studio specs
  (recovered/reconstructed; provenance in `SPECS-PROVENANCE.md` and `EXTRACTION-PROVENANCE.md`;
  `lane_contract.md` is a retired dev-process draft kept for record).
- `conformance_matrix.md` — **the** gap register: every incomplete feature of every subsystem,
  ranked. A feature is incomplete if and only if it has a row there or a named X/P status.
