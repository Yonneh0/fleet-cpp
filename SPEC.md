# fleet-cpp — SPEC

**Status of this document.** Written 2026-12-12 by the lead as the single top-level specification,
in the shape of the continuous-app-builder contract (a design document kept outside this repository by
its author, so it is named here as shape only and is never a citable witness). It is
**consolidating, not replacing**: every subsystem's detail stays in `specs/`, and where this file
states a number it states how it was measured. Nothing here is invented — each line is read from
this tree, from a live box, or from a spec cited at its line. Claims carry their kind:
**[measured]** (run this session against code or a live host), **[read]** (from a tracked document
or source read this session), **[open]** (an operator decision, never funded by a lane).

---

## product

Fleet memory, fleet board, and fleet operations for one operator's own LAN, in C++23 — a git-backed
claim store that remembers, a board that shows the fleet honestly, and four studios (project, image,
audio, sessions) that do the work. One repo; a handful of compiled binaries; nothing that runs is a
script.

Three load-bearing product laws, because they define what "correct" means here:

- **door-say** — a page renders only what a door answered. Every absence is a named sentence; an
  unobserved value prints `--`, never zero. **[read]** `specs/spec.md:35-37`
- **honest refusal** — a door that cannot do a thing says so with a message and a hint, in its own
  words, rather than approximating success. A refusal is a correct answer. **[read]** `specs/spec.md:37`
- **facts are the currency** — nothing claimed that was not measured this session; a filter matching
  zero cases is a failure, never a silent pass. **[read]** `AGENTS.md` §3 R5

The board is a **viewer**: host control belongs to the operator's control-mcp server, and the
fleet's MCP door belongs to `memoryd`. A board that could drive hosts is out of scope by ruling.
**[read]** `AGENTS.md` §2; `specs/board_spec.md:16-17`

---

## stack

| aspect | pinned choice | source |
|---|---|---|
| language | **C++23**, no compiler extensions beyond what the Makefile passes | `AGENTS.md` §1 |
| build | root `Makefile`; per-TU objects at `build/obj/<path>.o` with `-MMD`; `TEST_SRCS := $(wildcard src/tests/*.cpp)` so a new test TU links with no Makefile edit | `AGENTS.md` §1 |
| gate compiler | GCC on the NUC (Linux x86_64) | `AGENTS.md` §1 |
| edit box | Windows; clang-format 20.1.8 from `C:\Program Files\LLVM\bin`, on PATH | `AGENTS.md` §1 |
| tests | own harness `src/core/test.hpp` — `FLEET_CASE(suite, name)`, `FLEET_CHECK`, `FLEET_CHECK_EQ`; JSON on stdout; `argv[1]` is a substring filter over `suite.name`; **zero matched cases is a failure** | `AGENTS.md` §1; `src/core/test.cpp` |
| harness vocabulary | `{"cases":N,"pass":n,"fail":m,"skip":s}` with per-case `"status": "skip"` and a named `"reason"`; **`ok` is false if any case failed or skipped** | **[measured]** landed `3741f0b`, `src/core/test.cpp` catch ladder |
| transport | SSH to the NUC (`yonneh@10.255.0.9`, key `~/.ssh/id_ai`); long scripts travel as base64 here-strings | `AGENTS.md` §1 |
| vendored | `third_party/llama.cpp/ggml` at fleet pin `ff5a2337` (`Makefile:343-345`, `third_party/VENDORED.md:12`, `third_party/llama.cpp/.pin`); `third_party/zstd`; `third_party/libssh2`; `third_party/stable-diffusion.cpp` stands in the tree **present but unbuilt** — the Makefile carries no target for it and never names it (measured 2026-12-12: zero `stable-diffusion` matches in the Makefile); the leejet fork pin `1f843098` is recorded in-tree at `third_party/VENDORED.md:41-42` and `third_party/stable-diffusion.cpp/.pin` | **[measured]** tree listing 2026-12-12; **[read]** `third_party/VENDORED.md`, pin files; engine route open below |
| secrets | files and headers only, mode `0600`; **zero-getenv** under `src/servers/` and `src/core/` — every knob arrives via argv plus one strict TOML that refuses unknown keys | `specs/spec.md:33-34` |
| wire time | ISO-8601 UTC seconds | `specs/spec.md:39` |
| git origin | `github.com/Yonneh0/fleet-cpp.git`; the NUC checkout follows by `git pull --ff-only` only | `AGENTS.md` §1 |
| no scripts | **R12** — no `.ps1`/`.py`/`.sh`/`.pl` as functionality anywhere in the tree; build steps, probes, witnesses and gates are C++ | `AGENTS.md` §3 |

**Style.** Flat `if`, no early-return chains for correctness paths, `snake_case` for functions and
variables, `PascalCase` for types, `FLEET_` prefix for harness macros, error objects carrying
`message` + `hint` for every refusal. **[read]** convention observed across `src/servers/`.

---

## entry-points

One line per shipped thing. **Target** is the Makefile target; **deployed** says whether it runs on
the live NUC (verified 2026-12-12 by the lead reading `systemctl` and `/proc`).

### binaries

| name | path | what it does | target | deployed |
|---|---|---|---|---|
| `fleet-control` | `src/servers/control_server.cpp` | the board on **:9120**; host state, collector, settings doors, and the single host of every studio's doors; serves `web/` from disk | `control` | **[measured]** active system service |
| `memoryd` | `src/servers/memd*.cpp` | memory server on **:9121**; git-backed claim store, recall, trace, lifecycle, sessions side table, MCP `memory` | `memoryd` | **[measured]** active system service |
| `sessionweb` | `src/tools/sessionweb.cpp` | read-only forensics host for `web/sessions.html` over a corpus root given as argv; `sessionweb <corpus-root> [port] [quarantine-dir]`; binds **127.0.0.1:9333** | `sessionweb` | **[measured]** active system service |
| `memoryctl` | `src/tools/memoryctl.cpp` | claim init / lint / fold / commit from the CLI; also runs as the store's `pre-commit` hook | `memoryctl` | not deployed (CLI) |
| `fleet-probe` | `src/probe/` | one self-contained TU, no fleet headers, linkable alone, copied to a host and run by the collector | `probe` | **[measured]** **absent on UM780** (open item, see gaps) |
| `fleet-push` | `src/servers/session_push.cpp` | the session pusher — ships session files into the store's queue | `fleet-push` | not deployed (invoked) |
| `runner` | `src/runner/` | the llama-aware extract/judge/chat runner; model paths arrive as `--model1b` / `--model2b` argv, required, never hardcoded | `runner` | not deployed (Linux side) |
| `sessioncat` | `src/tools/sessioncat.cpp` | the pure scan/stitch surface under both forensics doors | `sessioncat` | not deployed (CLI) |
| `zstdcat` | `src/tools/zstdcat.cpp` | decompress session archives | `zstdcat` | not deployed (CLI) |
| `safetensors2gguf` | `src/tools/` | converts safetensors weights into the GGUF container the engine accepts | `safetensors2gguf` | not deployed; the reason safetensors-on-disk is not a dead end |
| `fleet-webd` | `src/servers/webd.cpp` | **dev-only** alternate studio host on :9122, never deployed | `webd` | never |
| `fleet-test` | `src/tests/*.cpp` | the whole suite as one binary; `./build/fleet-test [filter]` | `all` | run on the gate box |

### libraries and seams (dlopen'd, never linked into a server)

| name | path | what it does | target |
|---|---|---|---|
| `libfleet-engine.so` | `src/engine/engine.cpp` over `src/engine/engine_api.h` | the image engine seam: GGUF container refusal, device enumeration, quant table, load. **`iea_generate` is not implemented and refuses honestly.** | `engine` |
| `libfleet-tts.so` | `src/tts/` over `src/tts/seam.hpp` | the qwen3-TTS seam — **qwen3-TTS only**, no second engine, no STT spine | `tts` |
| `libggml.a` / `libggml-vulkan.a` | `third_party/llama.cpp/ggml` | tensor backend for the engine seam | `ggml`, `ggml-vulkan` |

**Linking either seam statically into a server is a regression of the seam law.** **[read]** `AGENTS.md` §2

### web pages (all five served by `fleet-control` from `web/` on disk)

| page | path | what it is |
|---|---|---|
| board | `web/index.html` | machine panel, open-models cards, fleet activity chips, network panel, log |
| audio studio | `web/voice.html` | speak, library, saved voices |
| image studio | `web/imagegen.html` | model picker, ask, run following, gallery |
| project studio | `web/studio.html` | code and docs browsing, file-pinned issues, pull approvals, build control, settings |
| session forensics | `web/sessions.html` | every session, chat previews, user-message and tool-call tables, file table and tree |

Supporting assets: `web/style.css` (the one shared sheet), `web/common.js`, `web/auth.js`,
`web/key-shim.js`, `web/status-cache.js`, `web/config.js`, `web/monitor.js`, `web/network.js`,
`web/app.js` (image studio), `web/voice.js`, `web/board-graphs.js`. **[measured]** 17 files in `web/`.

**`web/app.js` belongs to the image studio, not the board.** **[read]** `AGENTS.md` §2

### boot units

| unit | where | note |
|---|---|---|
| `systemd/control-server.service` | **tracked in-tree** | the board's unit file |
| `systemd/memoryd.service` | **tracked in-tree** | the memory server's unit file |
| `sessionweb.service` | **lives on the NUC only** (`/etc/systemd/system/`) | authored by the deployment lane 2026-12-12; **not tracked in the repo — a real gap**, see `## gaps` |

Deployment law: fleet-cpp runs as **proper system services installed under `/usr/local`**, not as
userspace applications launched from the build directory. `WorkingDirectory=/usr/local/share/fleet`
is load-bearing, because `sessionweb` and `fleet-control` resolve their `web/` static directory
relative to the current directory. **[measured]** on the live NUC

## endpoints

### auth classes (the gate is `needs_token`, `src/core/auth.cpp`)

| class | covers | rule |
|---|---|---|
| **CLOSED** | exact `/mcp`; prefix `/api/`; prefix `/git/`; prefix `/voice/` | Bearer token required. Token files mode `0600` or the server **refuses to boot**. Token bytes never appear in logs, commits, or reports — they travel read into headers only. **[read]** `specs/spec.md:30-32` |
| **PUBLIC** | static pages and assets under `web/` | served without a token, so the token gate itself can render |
| **LOCAL-ONLY** | `sessionweb` :9333 | bound to `127.0.0.1`; a separate, narrower allowlist (`src/tools/sessionweb_policy.hpp`) — membership-gated, and proven so: `/`, `/favicon.ico`, `/config.js` still 404. **[read]** `sessionweb_policy.hpp:42-44` |
| **REFUSED-IN-WORDS** | any door a lane invents, and any hand a service cannot do | answered with `code`, `message`, `hint` — never a silent 404 and never an approximation |

A page's own auth order is fixed: `window.FLEET_AUTH_PROBE` runs **before** `auth.js`, and boot
happens **only inside** `fleetAuth.ready()`. There is no `if (window.fleetAuth) … else boot()`
escape hatch anywhere in the tree. **[measured]** webhygiene pins

### `fleet-control` :9120 — board and memory hop

| path | auth | expected |
|---|---|---|
| `/api/board` | CLOSED | whole board: hosts with cpu/mem/disk/net/gpus/serves, nulls paths, event tail, meta; `serves[]` carries p50/p95/p99 and a 60-sample history |
| `/api/system`, `/api/peers`, `/api/monitor`, `/api/events` | CLOSED | poll-based page feeds. **No SSE** — poll only |
| `/api/memory/claims`, `/api/memory/trace`, `/api/memory/op` | CLOSED | the memory hop, gated and proxied to :9121; decisions are pure functions in `src/core/memory_proxy.cpp`, and a downstream failure is reported **as a downstream failure** |
| `/api/config` (GET/POST) | CLOSED | four `.env`-style rows (`FLEET_BIND`, `FLEET_PORT`, `FLEET_CONFIG`, `FLEET_TOKEN_FILE`) in `<studio root>/fleet.env` — **paths and addresses only, never token bytes** |
| `/api/service` (GET) / POST | CLOSED | GET answers the truth of a shell-started build; **POST refuses every hand** with `CAPABILITY_UNAVAILABLE`, pinned 403 |
| `/api/webui/expand` | CLOSED | states that pages are served from `web/` on disk |

Door rows and paths are cited by their door **table location**, which is the stable key:
board surface `src/servers/control_server.cpp`; settings `src/servers/configsvc.cpp:231-237`
(**5 rows / 3 paths**). **[read]** `specs/board_spec.md:20-39`; `specs/spec.md:71`

### `memoryd` :9121 — memory and MCP

| path | auth | expected |
|---|---|---|
| `/mcp` | CLOSED | JSON-RPC 2.0 subset over streamable-http; **four MCP tools**; the fleet's only MCP door |
| `/api/claims` | CLOSED | browse-only claim forensics; **includes disabled claims**, which is deliberate |
| `/api/sessions*` | CLOSED | the production session side table — the forensics surface |
| `/ingest` | CLOSED | session intake with queue drain (`drain_and_rewrite`) |

**One writer:** `memoryd` is never signalled by a lane, and `~/memory` is never re-initialised or
deleted. **[read]** house law; `test_memd_drain.cpp`

### project studio — `projectsvc` + git wire

| group | auth | expected |
|---|---|---|
| `/api/project/*` | CLOSED | browsing, file-pinned issues, pull approvals, build control, settings |
| `/git/<slug>/*` | CLOSED | smart-HTTP git transport over `src/gitcore` — clone/fetch/push witnessed against the **operator's git as oracle**, never against this tree's own client |
| build runner | CLOSED | captures arbitrary operator command output to a log and reads the child's exit code; it does **not** parse suite JSON |

Census **[read]** `specs/spec.md:67-68`: **55 rows / 49 paths (22 GET / 33 POST)** at
`src/servers/projectsvc.cpp:9817-9929`. Scope law: a local GitLab-class forge for one person —
conformance is measured against the spec's key functionality, **not** against a door count.

### image studio — `imagesvc`

Door table **[read]** `src/servers/imagesvc.cpp:852-884`: **29 rows — 16 `/api/image/*` doors plus
13 page-name aliases.** Verified live this session:

| interaction | observed answer |
|---|---|
| `POST /api/image/model/load` `{"id":"…gguf","quant":null}` | `{"ok":true}` — a real GGUF loads and holds residency |
| `POST /api/image/generate` | `{"job_id":"jN"}` — receipted, then queued to a worker |
| `GET /api/jobs/<id>` with the model resident | `state:"failed"`, `error:"the sampler graph does not stand yet; the engine holds weights but cannot run them"` — refusal string at `src/engine/engine.cpp:479`/`:481` |
| `GET /api/jobs/<id>` with the model **not** resident | `state:"queued"`, `error:""` — **waits forever**; the worker never loads for a job. This is the intended contract, grounded in the honesty law that an unobserved result is never reported |
| `POST /api/image/generate` naming a card that does not exist | `BAD_ARGS` — `no card is named "…"` |
| `POST /api/image/job/cancel` `{"id":"jN"}` | `{"ok":true}` — terminal `cancelled`; note the page-name twin `POST /api/jobs/<id>/cancel` |
| `GET /api/image/gallery` | `[]` — and the outputs directory has been empty since 2026-12-06: **no image has ever been produced by this tree** |

**Container law:** the engine accepts **GGUF only**; safetensors is refused by name at
`src/engine/engine.cpp:216-220`. The on-disk safetensors files are therefore not supported input —
`safetensors2gguf` is the road across, and it exists.

### audio studio — `voicesvc` `/voice/api/*`

Door table `src/servers/voicesvc.cpp:947-957`. Census **[read]** `specs/spec.md:70`:
**11 exact doors + 3 segment prefixes**; a literal grep of the same table this session returns 12
path strings, the difference being how segment-prefix doors are counted — the matrix's number is
the one of record and names its method.

| path | expected |
|---|---|
| `POST /voice/api/speak` | synthesize with installed models; seven settable params with **ranges enforced** (`temperature 5` → `temperature must be within [0, 1] (0 = greedy)`); `ref_code_path` refused in words as "the engine's escape hatch, not a door's" |
| `/voice/api/jobs/` | run following |
| `/voice/api/library`, `/library/delete` | the library of produced audio |
| `/voice/api/listen` | playback hand |
| `/voice/api/models/`, `/voice/api/models/<id>/load` | model cards and residency. **Note the trailing slash** — this router does not redirect, and `GET /voice/api/models` is a wrong request shape, not a missing door |
| `/voice/api/status` | `engine_standing`, the three directories, and counts for `cards`, `library`, `presets`, `resident` |
| `/voice/api/voices`, `/voices/save`, `/voices/rename`, `/voices/delete`, `/voices/<name>` | saved voice references (ICL material), the `<stem>.wav` + `<stem>.txt` law |

**`presets` are saved voice references, not generation parameters** — the frozen-generation-params
feature is exposed through `speak`, and the write door for a preset is `voices/save`. **[measured]**
live round trip 2026-12-12 (created → listed → deleted).

`save` now **refuses a name that could never resolve**: a plain name without `.wav` is rejected,
because a voice that lists but cannot speak is a door lying. **[measured]** `cc07be8`

The page follows the door: every name the voice scripts post carries the `.wav` ending, formed by
`wavVoiceName` (`web/voice.js:1661-1667`), which keeps `safeVoiceName`'s plain-name law and appends
the ending on top — the keep hand (`web/voice.js:1670`), the take hand (`web/voice.js:1950`), the
create-keep hand (`web/voice.js:2949`) and the rename target (`web/voice.js:1509`) all convert
through it. Pinned at both ends: the save-door pin
(`src/tests/test_webhygiene.cpp:1480`, addendum 19) and the rename-wire pin
(`src/tests/test_webhygiene.cpp:1582`, addendum 20). **[read]**

### session forensics — `sessionweb` :9333

Five `/api/sessions*` doors (`src/tools/sessionweb.cpp`), the same page `fleet-control` serves, over
a corpus root passed as argv. Static serving is membership-gated by allowlist
(`/sessions.html`, `/auth.js`, `/style.css`). The quarantine directory must live **outside** the
read-only corpus root, because `/api/sessions/extract` writes there and the server refuses a
quarantine inside the root.

## ui

**Design law (operator ruling 2026-12-12).** The web surface keeps the **deployed end-of-era
open-local-services page design, layout and style**. The baseline is a **measured artifact on the MSI
box that ran it**, `Yonneh@10.255.0.11:C:\Projects\open-local-services\webui\`, era mtimes 2026-10-31
to 2026-11-20, pinned by size/hash because that tree carries no `.git`:

```
style.css 100,696 B (9DE0B23BB2ED6C80)   app.js 193,906 B      monitor.js 98,476 B
common.js 73,716 B                        network.js 51,029 B   voice.js 114,985 B
index.html 5,378 B                        imagegen.html 21,373 B voice.html 16,393 B
config.js 15,461 B                        key-shim.js 9,564 B   status-cache.js 13,248 B
```

**Not the baseline:** the NUC's `~/recovered/ols-source/` is a recovery artifact — every file dated
the day it was recovered, `app.js` 15,820 B where the deployed file is 193,906 B. Useful for session
source recovery; **no page ever rendered from it**, so no look-and-feel unit measures against it.
Web units read the MSI baseline **read-only**: never write to it, never copy it into the tree, never
commit it. **[read]** `AGENTS.md` §2

**Re-designing is not an available move.** No new layouts, no restyling, no modernising pass, and no
question to the operator about how a page should look. Work is **additive only**:

- the status page carries the inference and memory **graphs and activity monitors** — trackers for
  inference on R9, X1, UM780 and MSI, and memoryd's inference on the NUC — **with no content, details
  or controls there**;
- the header navigation gains entries for the session tooling, the fleet board, and the memory
  controls.

**A unit that changes look or layout without an explicit operator request is a defect even when its
tests pass.** **[read]** `AGENTS.md` §2

**Conformance vocabulary** (what the shared sheet provides, and what pages must therefore use):
`section.panel` with `.panel-title`, `.machine-chips` / `.chip`, `.pill-row` / `.pill`,
`.log-panel`, and `<link rel="stylesheet" href="style.css">`.

**Measured state of our own surface (2026-12-12):**

- `web/style.css` is the single sheet — **101,459 B**, carrying the baseline plus the fleet's additive
  rules, including a global `[hidden] { display: none !important }` (a `.panel { display:flex }` was
  beating the UA `[hidden]` and rendering a hidden section visible on load).
- **Zero inline `<style>` blocks and zero `style=` attributes tree-wide**, across all five pages —
  enforced by the `webhygiene` suite, not by convention.
- `web/sessions.html` 29,117 B (from 38,676 B; its 9,350 B inline block removed);
  `web/studio.html` 146,834 B / 4,091 lines (from 167,549 B / 5,026 lines; 21,016 B inline block
  replaced by one 46 B link), **113 markup ids and 34 door literals unchanged** by the migration.
- Every header link names a page that **exists**. A link to a page that never shipped is a defect —
  which is why the nav carries **no memory-controls entry yet**: the page does not exist. **[read]** `AGENTS.md` §2

**Verification law.** Web surfaces are verified **through the browser MCP against what the live page
renders, read from the DOM** — not against a reading of the markup. No external image set is
evidence: only a capture taken in the verifying session counts, and **no row, plan, or report may
claim validation against a reference it never captured**. A locked page is honest unauthenticated
state — **neither pass nor defect** — and the typed-credential step belongs to the operator, reported
as theirs, never as passed. **[read]** `AGENTS.md` R2

---

## behaviour

These are product requirements, not implementation notes; each is pinned by named cases.

1. **door-say.** Pages render only what doors answered; every absence is a named sentence; state
   words are facts.
2. **Honest refusals.** `message` + `hint`; an unobserved value prints `--`, never zero. A refusal is
   a correct answer and is *recorded as a pass of the door*, not as a failure of the product.
3. **`degraded` is correct.** The board reporting `status:"degraded"` while exactly one host row is
   stale is the specified reading (D-4), pinned at `specs/board_spec.md:43-44` and
   `src/tests/test_collector.cpp:339-350`. **Do not weaken it to hide a down host.**
4. **`transport=none` is legal.** A host row with no serve is a valid configuration; the collector
   may mark such a host ready from its memoryd slot, and `scrape_memory` deliberately never stamps
   serve state.
5. **Staleness is 3 × the scrape interval.** Aging is measured, not assumed.
6. **Queued-forever.** A generate for a real-but-unloaded card receipts a job and waits; the worker
   never loads on a job's behalf. See `## endpoints` above.
7. **A save that could never be used is refused.** Voice references must carry the ending the
   resolver looks for.
8. **Shutdown order.** Everything a request handler can touch — the studio Stores, the collector — is
   declared **before** the HTTP server in `control_server`'s main; `srv.stop()` joins every worker
   before locals unwind, and `~Server` calls `stop()` as the belt. Reordering those declarations, or
   returning between `srv.start()` and the stop sequence, lets handlers reach destroyed Stores.
   **[read]** `specs/spec.md:42-47`; pinned `httpsrv/stop_joins_an_inflight_handler_before_returning`
9. **No model names in the tree.** Model identity is an operator input; selection arrives as argv. A
   hardcoded model name is a defect.
10. **Zero-getenv** under `src/servers/` and `src/core/`.

---

## deploy

| aspect | pinned form |
|---|---|
| **form** | **remote box, proper system services** — `fleet-control`, `memoryd`, `sessionweb` as enabled systemd units on the NUC (`10.255.0.9`), binaries in `/usr/local/bin`, web tree at `/usr/local/share/fleet/web`, configs in `/etc/fleet/` |
| **mechanics** | lead commits on the edit box → lead pushes → **the NUC runs `git pull --ff-only`** → the NUC builds and gates. **The NUC worktree changes only by `git pull`; never by hand. Never push from the NUC.** |
| **no transfers** | **There are no file transfers to the NUC of any kind** (operator standing law). The build directory is not a deployment. |
| **history** | **Forward-only**: no revert, reset, rebase, amend, force-push, or reference delete, ever |
| **restart authority** | `fleet-control` and `sessionweb` may be restarted **only when the lead explicitly authorizes it**; `memoryd` is **never** signalled (one writer). No lane changes what starts at boot except a deployment lane with an explicit brief. |
| **daemon build** | `make -j8 control` builds the daemon — `make all` builds only `fleet-test`. **Staleness is proven by binary mtime against the commits it must contain**, the check that caught a stale daemon twice. |
| **install** | replace via **cp-new-then-mv**; a direct `cp` onto a running image fails `ETXTBSY`, and a restart issued after that failed copy runs the **old** binary |
| **token** | `/etc/fleet/control.token`, `memoryd.token`, mode `0600`; read into headers only; **never echoed into logs, commits, reports, or a browser by a lane** |
| **corpus** | `~/recovered` is **read-only** operator territory; `~/memory` is never re-initialised or deleted |

**Measured deployment state, 2026-12-12 (lead, `systemctl` + `/proc` + `diff -rq`):** three units
active — `fleet-control`, `memoryd`, `sessionweb`; installed binary md5 equals the freshly built one;
`/usr/local/share/fleet/web` byte-exact against HEAD (`diff -rq` exit 0); `NRestarts 0` on all three,
proved by `MainPID` + `ExecMainStartTimestamp` — **`manual systemctl restart` does not increment
`NRestarts`**, so that counter is never the evidence for a restart. Measured downtime of a controlled
restart: **578 ms** one pass, **38.7 ms** cycle / **3.5 ms** spawn gap in an earlier one.

**Rollback assets kept off-tree:** `/var/tmp/fleet-control.pre-probe`, `/var/tmp/sessionweb.pre-restart`,
plus studio and auth page backups. Rollback is a copy plus one restart, proven and pair-unaffected.

## gates

Tiered gate (operator ruling 2026-12-11): iteration must be seconds, the full suite a milestone.
**Never stack unverified edits.**

| tier | when | command |
|---|---|---|
| **0** | every edit, edit box, seconds | `clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc -Ithird_party/llama.cpp/ggml/src -Ithird_party/llama.cpp/ggml/include -Ithird_party/zstd/lib -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM <file.cpp>` |
| **1** | per iteration, gate box, seconds | `make -j8 gate FILTER=<substr>` (or `make -j8 all` then `./build/fleet-test <substr>`). Filter is a **substring** of `suite.name`; **zero matched cases is a failure** |
| **2** | once per unit, at handoff | `make -j8 gate-full`, **exit code captured on the next line**, totals quoted verbatim, **prediction written before the run** |

**The uid law.** Gate output must name the user that ran it (`gate-full: ran-as yonneh (uid 1000)`).
Root carries `CAP_DAC_OVERRIDE`, so a case whose premise is "the OS refuses this write" **cannot bind
under root** — and now reports `"status": "skip"` with a named reason and `ok:false` rather than a
false red. Detached runs therefore wrap the suite in `sudo -u yonneh` **inside**
`sudo systemd-run --collect --unit=<n>`; `nohup … &` does not survive a control-mcp `exec` return.

**A gate not captured is a gate not run**, whatever the shell prints afterwards. `make all` builds
`fleet-test`, not the daemon. Never claim a gate that did not run: **"not run" is a complete sentence.**

**Current gate record:** the authority is the **Gates section of `specs/conformance_matrix.md`** —
every full-suite run lands there with its commit, its method, its uid, and its verbatim totals, and
a count restated here only goes stale again. The register's head as of 2026-12-12 is the run at
`23cbf13`: `{"cases": 1083, "pass": 1083, "fail": 0, "skip": 0}`, `"ok": true`, `GATE_FULL_EXIT=0`;
the section keeps the `7f09ab5` / 1081 record and the earlier runs below it as the audit trail, and
names `b13dd90` as the commit where 1082 was measured. **[read]** `specs/conformance_matrix.md:13-18`

---

## pipeline-mapping

This project predates the continuous-app-builder contract, so the file roles below are **mapped, not
invented** — and where a mapped file does not exist, that is recorded rather than papered over.

| builder file | fleet-cpp reality | status |
|---|---|---|
| `SPEC.md` | **this file** — the top-level spec, consolidating `specs/` | new 2026-12-12 |
| `RULES.md` | **exists** — the operating law: R1–R12, the tiered gate, endpoint classes, commit discipline, the rulings of record. The `AGENTS.md` facts/law split is **landed** (2026-12-12): law lives here, public repo facts live in `AGENTS.md`, and every brief instantiates from this file | **[read]** `RULES.md` |
| `PLAN.md` | **retired by ruling 2026-12-11** in favour of ranked work through `receiving`; there is no tracked PLAN file | **[read]** `specs/spec.md:6-7` |
| `BLOCKED.md` | **does not exist.** Hard blockers are carried in the lane ledger and routed to the operator by the lead | **[open]** |
| `PROGRESS.md` | **retired 2026-12-11**: "chronicles live in commit messages, status lives in the specs, gaps live in the matrix" | **[read]** `specs/spec.md:6-7` |
| `AGENTS.md` | exists — public repo facts **and** law. The builder contract wants law in `RULES.md`; splitting it is the [open] item above | **[read]** |
| `handoff/` | `lanes/QUEUE.md` is the append-only mailbox (one writer per entry, nobody rewrites another's), and `lanes/STATE-*.md` is the durable state map. Both **gitignored by design** | **[read]** `.gitignore:67` |
| `.secrets` / `.env` | token files under `/etc/fleet/` (mode `0600`) and `<studio root>/fleet.env` for paths and addresses only. The `.env`-style rows are **config, never secrets** | **[measured]** |
| `build/` | `build/` | matches |

**The gap register is `specs/conformance_matrix.md`** — one register for every subsystem, and the rule
that matters: **a feature is incomplete if and only if it has a row there or a named X/P status.**
**[read]** `specs/spec.md:106-107`

**Lanes in practice:** `[LEAD]` writes briefs and adjudicates publicly, `[RECEIVING]` ranks and feeds,
`[DEV]` implements, `[BUILDER]` validates on the real deployment and **holds the only veto**,
`[AUDIT]` finds what the checker cannot see. Subagent allotment is **2 slots on `x1`
(`qwen4-35b-a3b`) and 2 on `um780` (`Qwen4-35B-A3B`)**, every spawn pinned explicitly; **over-allotment
kills children silently**, and a silent finish with no closing report is the observed death signature.

---

## done

The verifiable product. Every line maps to a `specs/conformance_matrix.md` row or a named gate
record — this section is the acceptance list, not a wish list.

| # | acceptance | how it is witnessed |
|---|---|---|
| 1 | `fleet-control` :9120 and `memoryd` :9121 run as **system services** from `/usr/local`, with rotated token files at mode `0600` | `systemctl` state + `/proc` cmdline, measured |
| 2 | Gate green at HEAD: `make -j8 gate-full` as the build user, **zero fails, zero skips**, totals quoted | matrix Gates section, newest record |
| 3 | All five web surfaces verified **through the browser MCP against the live DOM**, captures taken in the verifying session; the unlocked half is the operator's typed step and is reported as theirs | browser captures |
| 4 | Every matrix row shipped, ruled, or named-not-owed **with a reason** | `specs/conformance_matrix.md` |
| 5 | Docs match code: every claim in `specs/` carries a `file:line` witness **read in the session that wrote it**, or says plainly that it is not implemented | `citelint` + the spec-honesty passes (`2e45eaa`, `d7f2606`) |
| 6 | Everything committed and pushed to `github.com/Yonneh0/fleet-cpp`; NUC follows by `git pull --ff-only` only | `git status` clean, remote synced |
| 7 | The image surface answers **from a real engine library** with one real generation **or one honest verbatim refusal** | **achieved on the refusal branch**: weights resident, `state:"failed"`, `error:"the sampler graph does not stand yet; the engine holds weights but cannot run them"` |
| 8 | Audio is **qwen3-TTS only**, with all its features | `/voice/api/status` `engine_standing:true`; library holds a 98,774 B produced wav; params enforced live; reference save/delete round trip proven |
| 9 | The web surface stays on the measured MSI baseline design, extended **only** by status-page graphs/activity monitors and header nav entries | `webhygiene` suite + the baseline hash table above |

---

## operator-decisions

Reserved. **Visible, never funded by a lane, never answered by one.**

| decision | state |
|---|---|
| **Engine route** — keep the ggml-direct seam (`engine_api.h:24-26`) and build text encoder + diffusion graph + VAE + image writer from nothing (there is **zero ggml graph code** in `src/` and **no PNG writer**), **or** make the vendored `third_party/stable-diffusion.cpp` the engine — which needs an R4 ruling, amends `engine_api.h:24-26`, and carries a **different ggml pin** (leejet fork `1f843098` vs fleet `ff5a2337`) and is not built by the Makefile today | **[open]** |
| Install `fleet-probe` on UM780 (or set its exec bit) | **[open]** — the only thing between the board and `status:"ok"` |
| Whether to unlock the board for a browser-DOM validation pass, or authorize the lead to use the token | **[open]** |
| Whether `~/recovered` is the corpus he wants indexed (the live `~/memory/sessions` side has **zero** `.zstd` files — the archive was never fed) | **[open]** |
| A memory-controls page (nav entry withheld until one exists); a memoryd-inference graph (**no door exists** to feed it) | **[open]** |
| Token rotation; `ols-keys-v1`; giving `C:\Projects\docs` a remote; retiring dead model rows (`sdxl-turbo`, `lustify`) | **[open]** |
| Windows/runner funding; audio ICL cloning order and the Python environment for the TTS converters (external tooling, outside R12 only because it is not in the tree) | **[open]** |

## gaps

The register of record is `specs/conformance_matrix.md`; this is the cross-check of what is **open at
the top level**, each with the method that found it. Nothing here is invented and nothing here is
funded — funding is the lead's ranking, and several of these are the operator's decisions above.

**Deployment and operations**
- `sessionweb.service` runs enabled on the NUC but **is not tracked in the repo**, while
  `control-server.service` and `memoryd.service` are. One boot unit per shipped daemon belongs in
  `systemd/`. **[measured]**
- `fleet-probe` is absent on UM780: **25 of 25 ring events read `"REMOTE_ERROR exit 127"`** verbatim,
  which proves it without shelling in. `~/.fleet/` on the NUC also lacks it, so the install step never
  seeded the fleet. **[measured]**
- **The served tree drifts file-by-file and nothing witnesses it.** `/usr/local/share/fleet/web` is an
  installed copy, not the worktree; `voice.js` was serving pre-fix bytes until a lane noticed and
  re-installed it (`69ea3b2` era), the same shape recorded earlier for `sessions.html`. A
  **served-vs-repo md5 witness** — a gate case or a standing deploy step — would make drift loud
  instead of luck. **[measured]**
- The live session side (`~/memory/sessions`) holds **zero** `.zstd` files; the forensics index is
  built entirely from the recovered corpus (492 rows: 485 `.zstd` + 7 `.jsonl`), and those 7
  `msi-extract` artifacts pollute the index. **[measured]**
- **The session-push wire is plain HTTP, and the pusher carries no encrypted road.** Its built-in
  endpoint is `http://10.255.0.9:9121/api/ingest` (`src/servers/session_push.cpp:74`), replaceable
  only by the `--endpoint` argument (`src/servers/session_push.cpp:84`), and the transport is a
  raw-socket HTTP/1.1 POST that parses `http://` and nothing else
  (`src/servers/session_push_svc.cpp:484-499`): an `https://` endpoint parses to a non-numeric host
  and answers transport-down rather than connecting securely (`src/servers/session_push_svc.cpp:500-533`),
  and the bearer token rides the same plaintext wire in its `Authorization` header
  (`src/servers/session_push_svc.cpp:551-555`). The register carries this as D-6 — "plain HTTP
  today; law = encrypted before bulk production use" — closed 2026-12-12 as named-not-owed for the
  home-LAN deployment, no attacker model present, the encryption law kept standing for any future
  bulk production use (`specs/conformance_matrix.md:388`). Nothing in the pusher witnesses or
  enforces that law today. **[read]** `src/servers/session_push.cpp:74-84`;
  `src/servers/session_push_svc.cpp:484-555`; `specs/conformance_matrix.md:388`

**Image studio product**
- **No image has ever been produced.** The sampler graph behind `iea_generate` does not stand; the
  refusal string is at `src/engine/engine.cpp:479`/`:481`. **[measured]**
- **Gallery pictures have no road.** Cards build `/files/outputs/<file>`, and no `/files/` door exists;
  outputs are served only through the gated `/api/image/file?kind=outputs&name=`, and an `<img>` tag
  cannot carry a bearer token — the tree has **no cookie-credential mechanism at all** (no `Set-Cookie`
  under `src/` or `web/`). Options A–D are on the record; none is landed. **[measured]**
- **Card-tap asymmetry**: tapping a model card writes prefs, while `/api/image/model/select` stands, is
  pinned, is live, and is **called by no script**. **[measured]**

**Web surface**
- Five class-scoped `[hidden]` patches are now **subsumed** by the global rule and should be retired.
- Header nav has **no memory-controls entry** because no such page exists — a link to a page that never
  shipped is a defect, so this stays until the page does.
- **No SSE anywhere**: every page is poll-based, and that is a matrix gap, not an oversight to hide.

**Checker blind spots (the class a green run cannot see)**
- `citelint` resolves every `FILE:LINE` and, since `441f3d2`, checks a content anchor — **but the anchor
  binds 31 of 537 citation pairs** in the spec files, because it matches appositional shapes only. Most
  spec cites are table cells and prose it does not police, so an **in-range-but-wrong cite passes green
  forever**. The only real check is reading the sentence and locating the construct by content.
  **[measured]**
- A known stale family remains: `specs/audio_studio_spec.md:40-45` and its `:746-790` door-table refs
  point at shifted code (honest under the section's "measured 2026-12-10" stamp, but silently stale);
  `sessionweb_policy.hpp:12-15` still describes a bare `404 Not Found\n` body where the server answers a
  JSON envelope. **[measured]**
- `test_http_server.cpp` cannot Tier 0 on the edit box at any revision (`arpa/inet.h` absent; no mingw).
  A **pre-existing platform gap**; the NUC's GCC is its compile gate.
- The page-link ledger keys on `file:line` rather than stable tokens, so unrelated edits churn it.

**Audio**
- Two owed ranks remain after the frozen-params work: **the live ICL witness** (a real reference
  speaking through the engine on a box that holds one) and the **embedding extract/cache rank**, whose
  doors no page flow asks for yet. **[read]** `specs/audio_studio_spec.md:182-183`

**Housekeeping**
- `lanes/QUEUE.md` carries **pre-existing invalid UTF-8** (a lone `0x97` near byte 388,856), so a strict
  reader fails on the whole file. Left as found: repairing it rewrites other lanes' history.

---

## not-doing

Named so no lane rediscovers them as "obvious work":

- **OCR recovery** — out of scope for the finished product. No loader exists for the stashed OCR GGUF
  weights and no unit is packaged for it. **[read]** `AGENTS.md` §2
- **A second TTS engine, any STT spine, or the old multi-engine audio surface** — qwen3-TTS only.
- **Host control from the board** — host control belongs to the operator's control-mcp server.
- **Re-designing the web surface** — not an available move, and not a question to ask.
- **Inventing an endpoint to make a page work** — a page may only ask doors that stand.
- **Weakening a pin to clear a red**, padding a file to keep a cite in range, or re-pointing a cite by
  arithmetic instead of by content.

---

## docs-map

| document | role |
|---|---|
| **`SPEC.md`** | this file — top-level spec, consolidated, developable alone |
| **`RULES.md`** | **the sole operating law** — R1–R12, the rulings of record, the tiered gate, endpoint classes, commit discipline; `AGENTS.md` carries public repo facts only and defers to it |
| `AGENTS.md` | public repo facts **and** operating law (R1–R12) |
| `specs/spec.md` | the core anchor: binaries, house law, state of record, docs map |
| `specs/memory_spec.md` | claim store, claim ladder and provenance, MCP, dream cycle, RSI loop, verification ladder (`ck-` certs) |
| `specs/board_spec.md` | board surface, collector and probe |
| `specs/project_studio_spec.md` | the forge: project doors, git wire, scope law |
| `specs/image_studio_spec.md` | image doors and the engine seam — **corrected to the shipped tree** at `2e45eaa` / `d7f2606`; predecessor material is quarantined in marked blocks, not deleted |
| `specs/audio_studio_spec.md` | voice doors and the qwen3-TTS seam (reconstructed; see its provenance note) |
| `specs/sessions_spec.md` | session forensics: `sessioncat`, `sessionweb`, the pusher, memoryd's session doors |
| `specs/conformance_matrix.md` | **the one gap register** — every incomplete feature of every subsystem, ranked, plus the gate records |
| `specs/SPECS-PROVENANCE.md`, `specs/EXTRACTION-PROVENANCE.md` | where the studio specs came from and what may be trusted in them |
| `specs/lane_contract.md` | a retired dev-process draft, kept for record |
| `lanes/STATE-*.md`, `lanes/QUEUE.md` | gitignored: the durable state map and the append-only lane mailbox |

**Provenance discipline.** This project has a documented history of planted documentation, which is
why **R1 sits first**: every symbol, line number, door, and census figure must be read in the session
that writes it. Where a spec section was written against the **predecessor** rather than this tree, the
claim is either given a `file:line` witness or marked plainly as not-standing — **never softened into
"planned", and never left in present tense**. **[read]** `AGENTS.md` §3

---

## how-to-read

For a cold reader: **this file → `specs/conformance_matrix.md` (what is unfinished) → the subsystem spec
for whatever row you picked up.** For a lane: `AGENTS.md` (law) → your brief → the code at the cited
lines. Do not develop from memory of a prior read, and read a file back after editing it — tool results
are claims, the file is truth.

*This document is consolidating. It does not replace `specs/`, does not become a second progress ledger,
and every figure in it names its method and its date. Where it disagrees with a subsystem spec, the
subsystem spec plus the matrix win, and this file gets corrected.*




