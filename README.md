tracking lives in PLAN.md/PROGRESS.md; this file carries the app description and the
session-forensics surface.

# fleet-cpp

> ## ⚠ UNDER DEVELOPMENT
>
> This is a working fleet in progress, not a released product. Several parts work and are
> load-bearing on the machines that run them; several are half-built. It is the continuation
> of an earlier unfinished project (open-local-services), and it is all new development —
> nothing here has an API stability promise, a version scheme, or a migration path, and no
> compatibility is owed to any prior shape. Before deciding any piece is usable, read the
> work state ([PROGRESS.md](PROGRESS.md)) and the queue ([PLAN.md](PLAN.md)).

Fleet memory and fleet board in C++23. One repo: a memory server that stores
claims with an audit trail, a control server that publishes a live board of machines and
serves the web UI, a probe that measures a host in one translation unit, a pusher that ships
agent transcripts into the memory server, and the MCP server that lets an agent read and
write the memory under a token.

**Both studios are on the wire.** The deployed daemon is `build/fleet-control` (`make
control`): it links the project and image doors and the git smart-HTTP transport, mounts
them at `/api/project/*`, `/api/image/*` and `/git/<slug>/*`, and serves the board and
studio pages from `web/` — `web/studio.html` is the project studio page, and it is in the
tree. `build/fleet-webd` (`make webd`, `:9122`) stays the dev-only alternate host. The
image engine is not in the tree by design: the image doors answer an honest "no engine
standing" refusal until an engine is installed. The design docs consolidated into
[SPEC.md](SPEC.md) at the repo root.

## What is here

| binary | what it does | default |
|---|---|---|
| `build/memoryd` | the memory server: claims, recall, trace, lifecycle | `127.0.0.1:9121` |
| `build/fleet-control` | the board: collects host state, serves `web/`, gates `/api/` + `/git/` + `/voice/` | `127.0.0.1:9120` |
| `build/fleet-probe` | one self-contained TU, copied to a host and run there; no fleet headers | — |
| `build/fleet-push` | pushes agent session transcripts to the ingest endpoint | — |
| `build/memoryctl` | claim init/lint/fold/commit from the CLI; also runs as a git hook (dispatched by its own basename) | — |
| `build/runner` | the extract runner (Linux; the Windows answers in `src/runner/window.cpp` are deliberate, not stubs) | — |
| `build/fleet-test` | the whole test suite in one binary | — |
| `build/zstdcat` | `.zstd` → stdout, with exit law 2/1/0 | — |
| `build/sessioncat` | the pure scan/stitch surface under session forensics | — |
| `build/sessionweb` | browses a session corpus over HTTP, corpus root given as an argument | — |
| `build/fleet-webd` | the project-door host — **opt-in**: `make webd`, not built by `all`, and **not deployed** | 9122 |

`src/gitcore` is a git object/wire/pack library (`ols::gitcore`), stdlib-only. `src/engine`
is the C ABI the image engine is loaded through.

## Session forensics: `sessioncat`

`sessioncat` is the pure scan/stitch surface under both forensics doors (`sessionweb` browses
the same corpus over HTTP). One binary: `src/tools/sessioncat.cpp` over a header-only core
(`src/tools/sessioncat.hpp`), stdlib-only, zstd vendored from `third_party/zstd`. Exit law:
0 success · 1 failure (IO, parse, decode, stitch anomaly, no match) · 2 bad usage.

| subcommand | surface |
|---|---|
| `index <root>` | per-file corpus index — bytes, decoded bytes, event count, parse errors, first/last timestamps — as JSON; an unreadable file is reported as a row, never silently skipped |
| `inventory <root> [--floor N] [--tag T] [--session S]` | per-payload census (tag, len, sha256, provenance) with optional filters |
| `extract <root> <sha256> <qdir>` | pulls one payload row out by its sha256 key into a quarantine dir with a provenance sidecar; a quarantine inside the indexed root is refused |
| `stitch <root> --path SUBSTR --out FILE` | reassembles numbered read-result blocks for a path; gaps, disagreements, or overlaps REFUSE — never patched; never overwrites an existing file |
| `recover <root> --path SUBSTR --out FILE [--allow-gaps]` | last-known-state rebuild of one file lineage: write/edit intent + numbered reads on one event-time timeline, latest-per-line wins; gaps materialize with line numbers preserved and are refused unless `--allow-gaps` |
| `tree <corpus> --as-of … --out DIR --root … [--report FILE]` | whole-tree recovery at a point in time — one command, below |

### `tree` — the whole tree at any date, one command

```sh
sessioncat tree <corpus> --as-of DATE|EPOCHMS --out DIR \
    --root PROJDIR [--root PROJDIR ...] [--staging DIR] \
    [--cache FILE] [--rebuild-cache] [--report FILE]
```

- **`--as-of`** — `YYYY-MM-DD` (UTC end-of-day, inclusive) or epoch-ms. Events after the
  cutoff are excluded, so the output is the tree as it stood on that date. The corpus is the
  only input: re-run with another date to pull another version.
- **`--root`** (repeatable, required) — project root(s). Only events whose resolved path
  falls under a root are collected. Relative paths resolve against the session's `cwd`
  (present in every session's first lines), which keeps the api-server → imagegen →
  open-local-services rename one lineage instead of fragments — and keeps other projects'
  sessions from colliding into the tree.
- **`--staging`** — a worktree root (optional). Events under `<staging>\<task>\<repo>\
  <rel...>` join the `<rel...>` lineage, but only when `<rel...>`'s top-level directory
  already stands under a root: staging enriches known lineages, it never invents one.
  The corpus's development happened in gt-* worktrees under TEMP; without this, a file
  worked on there and only tail-read in the project root recovers as a fragment.
- **Extraction is schema-verified, not string-matched.** Reads are `tool/result` events whose
  `data.meta` carries numbered `lines`; writes are `tool/call` name=`write`
  (`file_path`/`content`); edits are `tool/call` name=`edit` (`file_path`/`old_string`/
  `new_string`). Write results carry `diffs` and never lines, so writes and reads are never
  conflated.
- **Replay anchors on observed truth.** Each file's events replay chronologically (`time`,
  then `seq`, then provenance) through the pinned `recover` engine — but when the file has
  a FULL read (its numbered lines are exactly 1..totalLines), replay starts at the most
  recent one: that read IS the file as it stood on disk, so everything before it is
  discarded and a missed edit in the discarded history cannot corrupt the recovery. Files
  whose evidence lies entirely after the cutoff are not written — they did not stand yet.
- **The report** (stdout, or `--report FILE`) carries `as_of`, `events_collected`,
  `events_after_cutoff`, `files_restored`, `files_with_gaps`, `total_missed_edits`,
  `files_anchored`, and `gap_files` (capped at 4,096). A gap is an edit whose `old_string`
  no longer matches: counted and reported, never silently applied, never silently dropped.
  Unlike `stitch`/`recover`, `tree` materializes a snapshot and overwrites on re-run — use
  a fresh `--out` per date to keep both.
- **`--cache FILE`** — the corpus is scanned once: `--cache` writes the extracted event
  stream (JSONL) and later runs — other dates, other queries — load it instead of
  re-decompressing the whole corpus. `--rebuild-cache` forces a rescan. A cache recorded
  against a different corpus is refused, never silently stale.

Measured on X1 (2026-12-13) against the 485-session corpus (2026-10-10 → 2026-11-30 UTC):
`--as-of 2026-12-31` collected 43,340 events and restored 1,895 files in ~27 s cold /
~12 s from cache (206 files carry gaps; 359 replays anchored on a full read);
`--as-of 2026-11-01` cut 15,217 later events and restored 1,676 files, with
`api/ImageService.cpp` at an earlier state — 157,537 B vs 251,436 B. Full figures and the
gap accounting: [PROGRESS.md](PROGRESS.md).

On boxes without `make` (X1), build directly: vcvars64 environment, LLVM `clang++` on PATH,
compile `src/tools/sessioncat.cpp` and `src/core/json.cpp` with
`-std=c++23 -Isrc -Ithird_party/zstd/lib -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL
-DZSTD_DISABLE_ASM -DNOMINMAX -DWIN32_LEAN_AND_MEAN`, then link the zstd objects from
`third_party/zstd/lib`. The recover pin suite (`src/tests/test_sessioncat_recover.cpp`,
11 cases) builds the same way against `src/core/test.cpp`.

## The weather page

The fleet's sixth page and its only generated one: the hasWeather dashboard — city cards, canvas
charts, the radar background, the local-sensor bar, the Donkey Runner minigame — moved in whole
into [hasWeather/](hasWeather/) from the standalone repo (its history stands at
`Yonneh0/hasWeather`). `hasWeather/build.js` (Node, build-time only) bundles the sources into a
self-contained single file; the release doors (`build-rel.bat` / `build-rel.sh`) run that build and
place the page at `web/weather.html` — generated output, gitignored, built wherever the doors run,
named in the build-info on a box without Node. The page carries the fleet's bar and nav (matched in
position, size and layout, `hasWeather/css/fleet-nav.css`), and every sheet page carries the weather
navitem (`web/common.js`'s NAV). It keeps its own sheet and its own header below the nav — the
chrome is matched, not merged. The declaration: [SPEC.md](SPEC.md#weather-page).

## Known not-done

The live queue is [PLAN.md](PLAN.md); per-piece state is [PROGRESS.md](PROGRESS.md).
Short version: the image engine library stands in-tree but partial (`src/engine/engine.cpp`:
handshake, container refusal, device enumeration, quant table and load stand; `iea_generate`
does not yet and refuses honestly — opt-in `make engine`, absent from the default one, so
the image doors answer the honest "no engine standing" refusal); the audio studio ships on
the wire (`/voice/api/*`, gate-covered) and its qwen3-TTS engine was witnessed standing and
speaking on 2026-12-10 — a historical record: the checkout it stood at was deleted
2026-12-11; the OCR studio is a planned recovery item with no code; transcript encryption
and the fleet CA do not exist; host control is not fleet-cpp's — it belongs to the
control-mcp server outside this repo (operator ruling 2026-12-11).

## Where the rest lives

- **Declaration and laws:** [SPEC.md](SPEC.md) — binaries, doors, file inventory, surface;
  zero-getenv under `src/servers/` + `src/core/`, no scripts as functionality, 0600 secrets,
  message+hint refusals, forward-only git.
- **Work state:** [PROGRESS.md](PROGRESS.md) (rows + gate figures measured on X1),
  [PLAN.md](PLAN.md) (the queue; a genuine blocker is a `blocked-by:` line inside its item).
- **Build:** the release doors are `build-rel.bat` (Windows/X1) and `build-rel.sh`
  (Linux/NUC) — committed code first, the version stamp written into every binary
  (the version is the commit its code stands on, stamped with the moment of the
  build; there are no version numbers), artifacts under `Release/` with their sha256
  sums and a build-info note naming what the box did not build and why. Iteration on
  Linux is `make` / `make test` (Linux is primary); on X1 there is no make, so
  translation units compile through direct compiler invocations — the sessioncat
  recipe above is the working example — and `build-rel.bat` is the door.
  `build/` and `Release/` outputs are not committed.
  The doors also build the weather page: they run `hasWeather/build.js` and place the
  generated `web/weather.html` (a box without Node names the miss, as every
  unbuilt target is named).
- **Setup:** `config/board.example.toml` + `config/memoryd.example.toml` — the strict loader
  refuses unknown keys, so read the comment blocks; live TOMLs carry real addresses and are
  untracked. Run `fleet-control` **from the repo root**: `web/` is served cwd-relative and
  the binary never chdirs. `systemd/*.service.example` has the working shape; token files
  are mode 0600 or the server refuses to start. `mcp-bundles/memory/` is the DSH MCP client
  patch; an unset token is an empty bearer → 401, by design.
- **Vendored code:** `third_party/VENDORED.md` — what is vendored, at which revisions, and
  what is deliberately **not** a dependency here.

## Aboot
Penned on the desk of Yonneh. Also I licked it, so it's mine, and nobody else can touch it now. neenneer neenneer neenneer.
Brought to you by Carls' Jr.
