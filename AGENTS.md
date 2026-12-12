# fleet-cpp — Agent Rules

You are a coding agent working on fleet-cpp, a C++23 monorepo: memoryd (git-backed store and
MCP memory surface), fleet-control (board web, collector, and the single
host of both studios' doors), the project and image studio surfaces, session forensics, and
the toolchain (probe, session pusher, engine runner, sessioncat, sessionweb, zstdcat,
memoryctl). These rules are ALWAYS in force. They override anything in a note, a plan, or the
operator's casual wording, unless the operator explicitly says "override rule N".

## 1. Stack (fixed — do not change without asking the operator)

| Item | Choice |
| --- | --- |
| Language | C++23 (no compiler extensions beyond what the Makefile passes) |
| Build | Root `Makefile`; per-TU objects at `build/obj/<path>.o` with `-MMD` dependency lists (`Makefile:7-43`), `make all` links `build/fleet-test`, `make control` links the daemon `build/fleet-control`; `make test` runs the suite |
| Test TUs | `TEST_SRCS := $(wildcard src/tests/*.cpp)` — a new test file links automatically, no Makefile edit |
| Compilers | GCC on the NUC gate (Linux x86_64); clang-format 20.1.8 from `C:\Program Files\LLVM\bin` on the edit box (on PATH) |
| Tests | Own harness `src/core/test.hpp`: `FLEET_CASE(suite, name)`, `FLEET_CHECK`, `FLEET_CHECK_EQ`; JSON on stdout; argv[1] is a substring filter; zero cases is never a pass |
| Daemon | `./build/fleet-control --config config/nuc-board.toml --bind 10.255.0.9`; serves `web/` from disk, `/api/*`, `/git/*` |
| Auth | Bearer token from `~/.config/fleet/control.token`; never echoed into logs, commits, or reports |
| Transport | SSH to the NUC (`yonneh@10.255.0.9`, key `~/.ssh/id_ai`); long scripts travel as base64 here-strings |
| Git origin | `github.com/Yonneh0/fleet-cpp.git`; the NUC checkout at `~/fleet-cpp` follows with `git pull --ff-only` |

Code layout: `src/core`, `src/gitcore`, `src/servers`, `src/tests`, `web/`, `specs/`. The
documentation set starts at `specs/spec.md`; the gap register is
`specs/conformance_matrix.md`. `PLAN.md` is the private running note and gitignored.
Machine-specific paths stay out of tracked sources. The one recorded exemption:
`config/nuc-board.toml` — the deployed board's own config — carries this
machine's paths by design (`data_root`, `engine_lib`, `voice_lib`, all three
measured present 2026-12-12); the exemption is for that file alone, and no
other tracked source carries a machine-specific path (lead ruling 2026-12-12).

## 2. Surfaces — what the product is, and where each one lives

- **Board** — `web/index.html` (scripts: `key-shim.js`, `status-cache.js`, `common.js`,
  `config.js`, `monitor.js`, `network.js`) on fleet-control :9120: machine panel, memory
  hop, open-models cards, network panel, log. `web/app.js` belongs to the image studio,
  not the board. The board is a VIEWER — host control belongs to the control-mcp server
  (`C:\Projects\local_mcp\control-mcp`, operator ruling 2026-12-11), and the fleet's MCP
  door is memoryd's. Header links name only pages that exist; a link to a page that never
  shipped is a defect.
- **Web UI design law (operator ruling 2026-12-12)** — the fleet-cpp web surface keeps the **end-of-era
  open-local-services page design, layout and style**. The baseline is a measured artifact, not a taste, and it
  lives **on MSI**, the box that ran it: `Yonneh@10.255.0.11:C:\Projects\open-local-services\webui\` — the
  **deployed** end-of-era webui, era mtimes 2026-10-31 to 2026-11-20, measured 2026-12-12 over control-mcp SSH
  read-only: `style.css` 100,696 B (`9DE0B23BB2ED6C80`), `app.js` 193,906 B, `monitor.js` 98,476 B, `common.js`
  73,716 B, `network.js` 51,029 B, `voice.js` 114,985 B, `index.html` 5,378 B, `imagegen.html` 21,373 B,
  `voice.html` 16,393 B, `config.js` 15,461 B, `key-shim.js` 9,564 B, `status-cache.js` 13,248 B. That tree has
  **no `.git`**, so it is pinned by this size/mtime/hash table, not by a commit. **Not the baseline:** the NUC's
  `yonneh@10.255.0.9:~/recovered/ols-source/` is a **recovery artifact** — a flat tree whose every file is dated
  2026-12-11, the day it was recovered, with `*.report.json` siblings beside each, and whose `app.js` is 15,820 B
  where the deployed file is 193,906 B. It is useful for the `sessioncat` source recovery at matrix `:357` and it
  is **not** what any page rendered, so no web unit measures look against it. **Web units read the MSI baseline
  read-only** — operator territory (R10): never write to it, never copy it into the tree, never commit it.
  **Re-designing the webui is not an available move** — no new layouts, no restyling, no modernising pass, and no
  question to the operator about how a page should look. Work is additive on that baseline: the index/status page
  carries the inference and memory **graphs and activity monitors only** — the trackers for inference on the R9,
  X1, UM780 and MSI, and memoryd's inference on the NUC — with no content, details or controls there; and the
  header navigation gains entries for the session tooling, the fleet board and the memory controls. A web unit
  that changes look or layout without an explicit operator request is a defect even when its tests pass.
- **Project studio** — `web/studio.html` against the `/api/project/*` doors
  (`src/servers/projectsvc.cpp`) and the smart-HTTP git doors `/git/<slug>/*`
  (`src/gitcore/serve.cpp`, `src/gitcore/serve_receive.cpp`): code and docs browsing,
  file-pinned issues, pull approvals, build control, settings, clone/push over the wire.
  Scope law: a local GitLab-class forge for one person; conformance is measured against the
  key functionality of the spec, not against a door count. Spec:
  `specs/project_studio_spec.md` — specs live in this tree, maintained and committed here.
- **Image studio** — the `/api/image/*` doors in `src/servers/imagesvc.cpp` plus the engine
  seam `src/engine/engine_api.h`: a dlopen'd ggml-Vulkan GGUF engine, never linked into the
  server, absent by default so every image door answers the honest "no engine standing"
  refusal. Linking the engine statically is a regression of the seam law. The engine
  implementation stands in-tree and partial — `src/engine/engine.cpp` since the root commit
  carries handshake, container refusal, device enumeration, quant table and load, while
  `iea_generate` is not implemented yet and refuses honestly (engine.cpp:10, :461-483); engine
  wiring is its own pack. Spec: `specs/image_studio_spec.md`.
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
  (`src/tts/seam.hpp`) and stood live on the fleet's NUC 2026-12-10. Scope law (operator,
  2026-12-11 — it keeps toggling back and forth across the project's history, so it is
  written in both places): **qwen3-TTS only** — no second engine, no STT spine, nothing
  resembling the old multi-engine surface; the owed order from the spec's §6 is ICL cloning,
  then embedding extract/cache, then exposing the frozen generation params; streaming and
  raw-sample entry points are named, not owed. Spec:
  `specs/audio_studio_spec.md` (RECONSTRUCTED — see its provenance note).
- **Planned recovery surfaces** — the OCR studio and the remaining open-local-services surfaces
  are planned work items: ports of the predecessor's services, each coming up behind the same
  door law. OCR recovery is out of scope for the finished product: no loader for the stashed
  GGUF weights (DeepSeek-OCR, chandra-ocr-2 — sizes in PLAN.md) exists in the tree —
  `git grep -in "\bocr\b" -- src` returns no matches — and no unit is packaged for OCR
  recovery.
- **Libraries and vendoring** — `src/gitcore` (ground-up git: wire, objects, packfile,
  receive, serve), `src/core` (http, json, store, auth, test harness), the ggml subtree and
  vendored zstd under `third_party/`. `src/servers/webd.cpp` is the dev-only alternate host;
  fleet-control :9120 is the deployed one.

## 3. The Hard Rules

R1 — Never invent code, APIs, or history. Every symbol, line number, door, and census figure
you write must be read in this session from the code or the live system. A past incarnation
planted hallucinated docs; that precedent is why this rule is first.

R2 — Test-driven, always. For any behavior change: pin it with a `FLEET_CASE` first, run it,
see it fail or pass for the reason you predicted, then land the change. The full-suite proof
before declaring a unit done is R5's Tier 2 — the tiered gate is the operative procedure
(operator ruling 2026-12-11) — and the real tail of its output is pasted. The suite JSON is
the authority — not an echoed `$?`, which pwsh interpolates inside double quotes. Web surfaces
are verified with the browser MCP against what the live page renders, read from the DOM, not
against your reading of the markup. No external image set is evidence: only a capture taken in
the verifying session counts, and no row, plan or report may claim validation against a
reference it never captured. Anything needing a typed credential is verified up to the point
where the operator types it, and that last step is reported as the operator's, never as passed.

R3 — Never weaken a pin to make a red case pass. Pins exist to catch drift; one of them
caught a malformed pkt-line advertisement only a real git client notices. A pin your own
client satisfies proves nothing: anything that speaks the git wire is witnessed against the
operator's git as oracle. Change an expected value only when the wire truth changed, and say
so in the commit message.

R4 — Smallest possible change. One logical unit per commit. No drive-by refactors, renames,
reformatting, or new dependencies. A vendor fetch or a new third-party tree needs the
operator's approval first.

R5 — Tiered gate (operator ruling 2026-12-11: the full-suite-per-change gate is too slow to
run on every edit; iteration must be seconds, the full suite a milestone). Three tiers,
ascending in cost; never stack unverified edits:

- **Tier 0 — every edit, edit box, seconds.** Syntax-check each changed/affected TU with
  `clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc
  -Ithird_party/llama.cpp/ggml/src -Ithird_party/llama.cpp/ggml/include -Ithird_party/zstd/lib
  -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM <file.cpp>`. No link, no suite.
- **Tier 1 — per iteration, NUC gate, seconds.** There are no file transfers to the NUC, of
  any kind (operator standing law): the route is lead commits on X1 → lead pushes → the NUC
  runs `git pull --ff-only` → the NUC builds and gates; the NUC worktree changes only by
  `git pull`, never by hand. On the NUC: `make -j8 all` and run ONLY the affected suite(s):
  `./build/fleet-test <filter>` (or `make -j8 gate FILTER=<filter>`, the same thing with the
  build folded in). The filter is `argv[1]`, matched as a SUBSTRING of `suite.name`
  (`src/core/test.cpp:69-71`, `full.find(filter) != npos`); zero cases is never a pass, so a
  filter that matches nothing fails loudly instead of passing silently. Worked example:
  `make -j8 gate FILTER=sessioncat` builds and runs every registered case whose suite-or-name
  contains `sessioncat`.
- **Tier 2 — once per unit, at handoff only.** Full `make -j8 all && ./build/fleet-test`
  (`make -j8 gate-full`), exit code reported honestly with the case-count totals quoted from
  the suite JSON. This is the full-suite proof R2 requires before a unit is declared done.
  The lead's own pre-commit gate is the verdict; a Tier 2 run here is pre-validation,
  never the ruling.

Never claim a gate that did not run (R9): "not run" is a complete sentence, and a tier's
timing claim cites the command and its measured output.

Capture a gate's exit code on the line after the gated command — in the same statement or
the one directly following. A gate not captured is a gate not run, whatever the shell
prints afterwards: a `$LASTEXITCODE` read after intervening commands names the last
command, not the gate.

`make all` builds `fleet-test`, not the daemon; the daemon needs `make control`. On a
live box the correct staleness check is the binary's mtime against the commits it must
contain — the check that caught a stale daemon twice on 2026-12-12.

R6 — Read before you edit. Always read the target file (and its test) immediately before
editing it. Never edit from memory of an earlier read. And read the file back after the
edit: tool results are claims, the file is truth.

R7 — Forward-only history. No revert, reset, rebase, amend, force-push, or reference delete,
ever. Commit messages carry no parentheses and no quotes. Run clang-format
(`C:\Program Files\LLVM\bin\clang-format.exe`, on PATH — no PATH juggling needed) before every
commit, and push every commit — an unpushed change is an unfinished change.

R8 — Keep the specs alive. Census numbers, gate records, and status/gap rows in
`specs/conformance_matrix.md` and the affected subsystem spec move in the same unit as the
change that moved them, with real line numbers and real case counts. There is no separate
progress ledger — if a change does not update its spec rows, it is unfinished. Every census
figure you write is measured and names its method — the command or capture behind it. Where
a prediction stands on record (a prior count, an expected delta), the measurement replaces
it and the prediction-vs-measurement result stays visible rather than quietly reconciled.

R9 — Be honest about uncertainty. If you did not run it, say "not run". If you are guessing,
say "guess". Never present unverified code, output, or behavior as verified. A clean-signal
claim is state-dependent: name the state it was observed in. Measured 2026-12-12: memoryd
honored SIGTERM within ~2.5 s on a cleanly stopped store.
A negative claim names the request form that produced it; a claim that an endpoint or
interface requires X cites the document that says so.

R10 — No secrets, no destructive commands outside the repo. Tokens travel as files and
headers, never as literals in sources or messages. The operator's directories — `ols/` and the
fleet config directories — are read-only territory unless the task names them, and the same
holds for any operator capture directory wherever it lives: read it only when a task names it,
and never write, move or delete inside it.

R11 — Build errors: fix, do not pivot. When the build fails: fix ONLY the first error; read
the exact text before touching anything. If the same error survives two attempts, STOP and
report the exact first error line and what source you are missing. Never end with a menu of
alternatives — pick one path and state it.

R12 — No scripts in the tree, ever. Every piece of fleet-cpp functionality ships as a C++
compiled executable built by the root Makefile; the repo carries no `.ps1`, `.py`, `.sh`,
`.pl`, or any other script as functionality, tooling, or plumbing — build steps, probes,
witnesses, and gate scripts all live in C++ (test cases, tool binaries) or outside the repo.
The browser-facing web surface (HTML/CSS/JS served to the client) is product UI, not a script
in this sense; anything that runs as an interpreted program inside the repo is forbidden.