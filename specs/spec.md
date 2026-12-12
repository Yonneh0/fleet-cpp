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
  destroyed Stores. Witnesses: src/servers/control_server.cpp:621,680,689,892-900;
  src/core/http_server.cpp:109,236-260. Pinned by httpsrv/stop_joins_an_inflight_handler_before_returning.

## State of record (measured 2026-12-11)
- **Suite census (measured this session on the working tree)**: **1067 `FLEET_CASE`
  definitions** — line-start definitions only, counted per file over `src/tests/*.cpp`
  (`git grep -c -E '^FLEET_CASE\('` summed). Raw mention counts read higher because comment
  lines mention `FLEET_CASE` without defining a case. **7 are `win_*` probe cases behind
  `#ifdef _WIN32`** (`src/tests/test_probe.cpp:496-630`), so **1060 execute on the Linux
  gate** (1067 − 7 = 1060). The census is re-measured per tree, never recalled from a
  document.
- **Gate truth, stated honestly**: the matrix's Gates block is the ledger and moves with
  its unit (R8). **No full-suite gate has measured this tree.** The two measured runs
  closest to it, both lead-reproduced from the suite JSON: at `e42a414` with `make -j8 all`
  alone — `cases 1059, pass 1050, fail 9, ok:false`, six of the nine being gate composition;
  and at `e46576f` with the full target list (`make -j8 all memoryd control engine tts
  memoryctl`) — `cases 1059, pass 1058, fail 1, ok:false`, the single failure citelint on an
  untracked-file cite (`config/webd.toml` → `config/memoryd.toml`, gitignored at
  `.gitignore:9`), repaired in this batch. That witness predates this batch's new webhygiene
  case, so the next Tier 2 is expected at 1060 executing — **not run**, the builder measures
  it. Any document claiming `ok:true` for a tree this session has run is wrong.
- Door counts (measured against the door tables): project studio **55 rows / 49 paths
  (22 GET / 33 POST)** (`src/servers/projectsvc.cpp:9817-9929`); image **29 rows** — 16
  `/api/image/*` doors + 13 page-name aliases (`src/servers/imagesvc.cpp:852-884`);
  voice **11 exact doors + 3 segment prefixes** (`src/servers/voicesvc.cpp:916-926`);
  configsvc **5 rows / 3 paths** (`src/servers/configsvc.cpp:231-237`).
- **Deployed state (measured-at 2026-12-12 01:54:29Z — audit capture, cross-checked against the
  builder report; two independent measurements of one state):** the NUC carries `~/fleet-cpp`
  at HEAD `112ed04`, worktree clean, `web/` served from that tree. **Both daemons run under
  systemd:** `fleet-control` pid **42875** (unit `control-server`, ExecMainStart 01:51:00,
  proc-start 01:51:00.778, NRestarts=0), binary `build/fleet-control` mtime 01:51:00.554,
  4,053,136 B, must-contain `112ed04`, config `config/nuc-board.toml`, fd1+fd2 →
  `~/.fleet/logs/control-server.log`, written at start-second with the full boot lines
  (55 project doors, 29 image doors, git doors, token auth active, bound); `memoryd` pid
  **42884** (unit `memoryd`, 01:51:04 / 01:51:04.744, NRestarts=0), binary mtime
  2026-12-11 21:35:18 and source-consistent at this HEAD — all 11 files of
  `6d448db..112ed04` enumerated, zero inside memoryd build set — config
  `/home/yonneh/fleet-cpp/config/memoryd.toml`, fd1+fd2 → `~/.fleet/logs/memoryd.log`.
  Listeners on :9120/:9121 are bound to these pids; the prior pair 41996/41997 is
  confirmed gone. The config path is read from the live process, not copied from an
  earlier stamp: `/proc/<pid>/cmdline` of pid 44841, measured 2026-12-12 02:24:08Z —
  the unit opens the gitignored in-repo copy, `config/memoryd.toml` .gitignore:8-9,
  and `~/logs/memoryd.toml` is the origin of that copy, not what the process reads.
  The pids and start-times above stay audit's 01:54:29Z capture — the generation has
  turned over since, 02:24:08Z finding 44830/44841 — and the post-gate refresh carries
  newer ones.
- The audio engine stood live on the NUC (qwen3-tts, load→speak→wav witnessed end to end
  2026-12-10 — a historical record: the engine stood at a NUC checkout path that the
  deletion removed). The image engine library stands in-tree but partial
  (`src/engine/engine.cpp`: handshake, container refusal, device enumeration, quant table
  and load stand; `iea_generate` is not implemented yet and refuses honestly); it is an
  opt-in build (`make engine`), absent from the default one, so the image doors answer the
  honest "no engine standing" refusal until it stands.

## Docs map
- `spec.md` — this anchor.
- `memory_spec.md`, `board_spec.md`, `sessions_spec.md` — subsystem specs (written 2026-12-11).
- `project_studio_spec.md`, `image_studio_spec.md`, `audio_studio_spec.md` — studio specs
  (recovered/reconstructed; provenance in `SPECS-PROVENANCE.md` and `EXTRACTION-PROVENANCE.md`;
  `lane_contract.md` is a retired dev-process draft kept for record).
- `conformance_matrix.md` — **the** gap register: every incomplete feature of every subsystem,
  ranked. A feature is incomplete if and only if it has a row there or a named X/P status.
