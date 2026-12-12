# fleet-cpp — Agent Guide

> **Operating law is [`RULES.md`](RULES.md) — read it before working in this repo.** It is the sole
> operating law and the grounding document: R1–R12, the rulings of record, the tiered gate with its
> exact commands, the endpoint classes, and the commit discipline all resolve there. This file
> carries **public repo facts only** — what the binaries are, where each surface lives, what has
> been measured — and defers to `RULES.md` for every rule. Where the two disagree, `RULES.md` wins.

fleet-cpp is a C++23 monorepo: memoryd (git-backed store and MCP memory surface), fleet-control
(board web, collector, and the single host of both studios' doors), the project and image studio
surfaces, session forensics, and the toolchain (probe, session pusher, engine runner, sessioncat,
sessionweb, zstdcat, memoryctl).

## 1. Stack

| Item | Choice |
| --- | --- |
| Language | C++23 (no compiler extensions beyond what the Makefile passes) |
| Build | Root `Makefile`; per-TU objects at `build/obj/<path>.o` with `-MMD` dependency lists (`Makefile:7-43`), `make all` links `build/fleet-test`, `make control` links the daemon `build/fleet-control`; `make test` runs the suite |
| Test TUs | `TEST_SRCS := $(wildcard src/tests/*.cpp)` — a new test file links automatically, no Makefile edit |
| Compilers | GCC on the NUC gate (Linux x86_64); clang-format 20.1.8 from `C:\Program Files\LLVM\bin` on the edit box (on PATH) |
| Tests | Own harness `src/core/test.hpp`: `FLEET_CASE(suite, name)`, `FLEET_CHECK`, `FLEET_CHECK_EQ`; JSON on stdout; argv[1] is a substring filter; zero matched cases are reported as a failure |
| Daemon | `./build/fleet-control --config config/nuc-board.toml --bind 10.255.0.9`; serves `web/` from disk, `/api/*`, `/git/*` |
| Auth | Bearer token from `~/.config/fleet/control.token` |
| Transport | SSH to the NUC (`yonneh@10.255.0.9`, key `~/.ssh/id_ai`); long scripts travel as base64 here-strings |
| Git origin | `github.com/Yonneh0/fleet-cpp.git`; the NUC checkout at `~/fleet-cpp` follows with `git pull --ff-only` |

Code layout: `src/core`, `src/gitcore`, `src/servers`, `src/tests`, `web/`, `specs/`. The
documentation set starts at `specs/spec.md`; the gap register is
`specs/conformance_matrix.md`. `PLAN.md` is the private running note and gitignored.

## 2. Surfaces — what the product is, and where each one lives

- **Board** — `web/index.html` (scripts: `key-shim.js`, `status-cache.js`, `common.js`,
  `config.js`, `monitor.js`, `network.js`) on fleet-control :9120: machine panel, memory
  hop, open-models cards, network panel, log. `web/app.js` belongs to the image studio,
  not the board. The board is a viewer (`RULES.md` R-11, operator ruling 2026-12-11): host
  control belongs to the control-mcp server (`C:\Projects\local_mcp\control-mcp`), and the
  fleet's MCP door is memoryd's.
- **Web UI design baseline (measured)** — the fleet-cpp web surface keeps the end-of-era
  open-local-services page design, layout and style. The baseline is a measured artifact, not a
  taste, and it lives **on MSI**, the box that ran it: `Yonneh@10.255.0.11:C:\Projects\open-local-services\webui\` — the
  **deployed** end-of-era webui, era mtimes 2026-10-31 to 2026-11-20, measured 2026-12-12 over control-mcp SSH
  read-only: `style.css` 100,696 B (`9DE0B23BB2ED6C80`), `app.js` 193,906 B, `monitor.js` 98,476 B, `common.js`
  73,716 B, `network.js` 51,029 B, `voice.js` 114,985 B, `index.html` 5,378 B, `imagegen.html` 21,373 B,
  `voice.html` 16,393 B, `config.js` 15,461 B, `key-shim.js` 9,564 B, `status-cache.js` 13,248 B. That tree has
  **no `.git`**, so it is pinned by this size/mtime/hash table, not by a commit. **Not the baseline:** the NUC's
  `yonneh@10.255.0.9:~/recovered/ols-source/` is a **recovery artifact** — a flat tree whose every file is dated
  2026-12-11, the day it was recovered, with `*.report.json` siblings beside each, and whose `app.js` is 15,820 B
  where the deployed file is 193,906 B. The design law — what may be added on this baseline and what counts as a
  defect — is `RULES.md` R-4; the baseline is operator territory (R10) and read-only (machine table).
- **Project studio** — `web/studio.html` against the `/api/project/*` doors
  (`src/servers/projectsvc.cpp`) and the smart-HTTP git doors `/git/<slug>/*`
  (`src/gitcore/serve.cpp`, `src/gitcore/serve_receive.cpp`): code and docs browsing,
  file-pinned issues, pull approvals, build control, settings, clone/push over the wire.
  Scope: a local GitLab-class forge for one person; conformance is measured against the
  key functionality of the spec, not against a door count. Spec:
  `specs/project_studio_spec.md` — specs live in this tree, maintained and committed here.
- **Image studio** — the `/api/image/*` doors in `src/servers/imagesvc.cpp` plus the engine
  seam `src/engine/engine_api.h`: a dlopen'd ggml-Vulkan GGUF engine, not linked into the
  server, absent by default so every image door answers the honest "no engine standing"
  refusal (`RULES.md` R-13). The engine implementation stands in-tree and partial —
  `src/engine/engine.cpp` since the root commit carries handshake, container refusal, device
  enumeration, quant table and load, while `iea_generate` is not implemented yet and refuses
  honestly (engine.cpp:10, :461-483); engine wiring is its own pack. Spec:
  `specs/image_studio_spec.md`.
- **Session forensics** — memoryd's `/api/sessions*` doors are the production surface;
  `web/sessions.html` browsed by `src/tools/sessionweb.cpp` over a corpus root given as an
  argument: every session, chat previews, user-message and tool-call tables, file table and
  tree. `src/tools/sessioncat.cpp` is the pure scan/stitch surface underneath both.
- **Memory** — memoryd on :9121 (store + MCP "memory") with `src/servers/memoryctl.cpp` for
  store init and control; the sessions side table lives under the store root.
- **Toolchain** — `src/servers/session_push.cpp` (the session pusher), `src/probe/` (board
  probes), `src/runner/` (the llama-aware engine runner: ingest, judge, chat duties),
  `src/tools/zstdcat.cpp`.
- **Audio studio (shipped, engine fleet-side)** — the `/voice/api/*` doors in
  `src/servers/voicesvc.cpp`, mounted on fleet-control and gate-covered like `/api/`: speak with
  installed TTS models, keep a library, save voices. The qwen3-TTS engine rides a dlopen seam
  (`src/tts/seam.hpp`) and stood live on the fleet's NUC 2026-12-10. Scope: **qwen3-TTS only** —
  no second engine, no STT spine, nothing resembling the old multi-engine surface (`RULES.md`
  R-12, owed order included). Spec: `specs/audio_studio_spec.md` (RECONSTRUCTED — see its
  provenance note).
- **Planned recovery surfaces** — the OCR studio and the remaining open-local-services surfaces
  are planned work items: ports of the predecessor's services, each coming up behind the same
  door law (`RULES.md`, endpoints). OCR recovery is out of scope for the finished product: no
  loader for the stashed GGUF weights (DeepSeek-OCR, chandra-ocr-2 — sizes in PLAN.md) exists in
  the tree — `git grep -in "\bocr\b" -- src` returns no matches — and no unit is packaged for OCR
  recovery.
- **Libraries and vendoring** — `src/gitcore` (ground-up git: wire, objects, packfile,
  receive, serve), `src/core` (http, json, store, auth, test harness), the ggml subtree and
  vendored zstd under `third_party/`. `src/servers/webd.cpp` is the dev-only alternate host;
  fleet-control :9120 is the deployed one.