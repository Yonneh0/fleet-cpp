# fleet-cpp — RULES

**Sole operating law, and the grounding document.** Every lane re-reads this at the start of its
turn; every brief instantiates from it. `AGENTS.md` carries **public repo facts only** — what the
binaries are, where things live — and defers here for law. Where the two disagree, **this file
wins** and `AGENTS.md` gets corrected.

These rules override anything in a note, a plan, or the operator's casual wording — unless the
operator explicitly says "override rule N".

The stack is fixed. Language, build, test harness and compilers do not change without the
operator's explicit say-so.

Author: [LEAD]. Other lanes read it and never edit it. A ruling is added here or nowhere.

---

## gates

Tiered gate (operator ruling 2026-12-11). Iteration must be seconds; the full suite is a milestone.
**Never stack unverified edits.**

**Tier 0 — every edit, edit box, seconds.** Absolute path of the tree: `C:\Projects\memory\fleet-cpp`
(on the NUC: `/home/yonneh/fleet-cpp`).

```
clang++ -std=c++23 -Wall -Wextra -fsyntax-only -Isrc -Ithird_party/llama.cpp/ggml/src \
  -Ithird_party/llama.cpp/ggml/include -Ithird_party/zstd/lib \
  -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM <file.cpp>
```

**Tier 1 — per iteration, NUC gate, seconds.**

```
cd /home/yonneh/fleet-cpp && make -j8 gate FILTER=<substr>
```

`FILTER` is `argv[1]`, a **substring** of `suite.name`. **A filter matching zero cases is a
failure**, reported as one, never as a pass.

**Tier 2 — once per unit, at handoff.**

```
cd /home/yonneh/fleet-cpp && make -j8 gate-full
```

Exit code **captured on the line directly after** the gated command. Totals quoted verbatim from the
suite JSON. **Prediction written before the run**; prediction-versus-measurement stays visible.

**The uid law.** Gate output must name its runner (`gate-full: ran-as yonneh (uid 1000)`). Detached
runs wrap the suite in `sudo -u yonneh` **inside**
`sudo systemd-run --collect --unit=<n> ...` and the log is read afterwards. An unwrapped
`sudo systemd-run` runs as **root**: `CAP_DAC_OVERRIDE` means a case whose premise is "the OS refuses
this write" cannot bind, and a root run **leaves root-owned fixtures that break the next non-root
run**. `nohup … &` and `setsid` do not survive a control-mcp `exec` return.

**Other gate law.** `make all` builds `fleet-test`, not the daemon; the daemon needs `make control`.
On a live box, staleness is proven by **binary mtime against the commits it must contain**.
**A gate not captured is a gate not run.** "Not run" is a complete sentence.

---

## endpoints

| class | covers | rule |
|---|---|---|
| **CLOSED** | exact `/mcp`; prefix `/api/`; prefix `/git/`; prefix `/voice/` | Bearer token. Token files mode `0600` or the server refuses to boot |
| **PUBLIC** | statics under `web/` | served without a token so the gate itself can render |
| **LOCAL-ONLY** | `sessionweb` :9333 on the NUC | bound `127.0.0.1`; membership-gated allowlist, not a prefix rule |
| **REFUSED-IN-WORDS** | any hand a service cannot do | `code` + `message` + `hint`. Never a silent 404, never an approximation |

**Auth law.** Bearer tokens live in files and headers only — `/etc/fleet/control.token`,
`/etc/fleet/memoryd.token`, `~/.config/fleet/control.token` (mode `0600`). **Never echoed into logs,
commits, reports, or a browser.** A page runs `window.FLEET_AUTH_PROBE` **before** `auth.js` and boots
**only inside** `fleetAuth.ready()`; there is no `if (window.fleetAuth) … else boot()` escape hatch.

**Page-to-door law.** A page may only ask doors that stand, with the shape the door reads. Wire
mismatches found from one side only are defects, not assumptions.

**Nav law.** Header links name only pages that exist; a link to a page that never shipped is a
defect.

---

## commits

- **Forward-only.** No revert, reset, rebase, amend, force-push, or reference delete, ever.
- Commit messages carry **no parentheses and no quotes**.
- Run clang-format (`C:\Program Files\LLVM\bin\clang-format.exe`, on PATH) before every commit.
- **Push every commit** — an unpushed change is an unfinished change.
- One logical unit per commit; smallest possible change; no drive-by refactors, renames,
  reformatting, or new dependencies. A vendor fetch or a new third-party tree needs the operator
  first.
- **R8:** census numbers, gate records, gap rows and the affected spec section move **in the same
  commit** as the change that moved them, with real line numbers and real case counts. If a change
  does not update its rows, it is unfinished. Every census figure is measured and names its method —
  the command or capture behind it.
- The NUC tree moves by **`git pull --ff-only`** only. There are **no file transfers to the NUC of any
  kind.** Never push from the NUC.

---

## rulings

`R-<n>: <one line> — <date>`. Cite by id. **Re-proposing a ruled ruling is drift.**

- **R1 Never invent code, APIs, or history.** Every symbol, line number, door and census figure is
  read in the session that writes it. A past incarnation planted hallucinated docs; that is why this
  is first.
- **R2 Test-driven, always.** Pin with `FLEET_CASE` first, run it, see it fail or pass for the
  predicted reason, then land the change. Web surfaces are verified with the browser MCP against the
  live DOM, not against a reading of markup; **only a capture taken in the verifying session is
  evidence**, and nothing claims validation against a reference it never captured. The suite JSON is
  the authority, not an echoed `$?` — pwsh interpolates `$?` inside double quotes. Anything needing a
  typed credential is verified up to the point where the operator types it, and that last step is
  reported as the operator's, never as passed.
- **R3 Never weaken a pin to clear a red.** Change an expected value only when the wire truth
  changed, and say so in the message. Anything speaking the git wire is witnessed against the
  **operator's git as oracle**, never this tree's own client.
- **R4 Smallest change.** **R5 Tiered gate.** **R6 Read before editing, read back after.**
- **R7 Forward-only.** **R8 Specs move with the code.**
- **R9 Honest about uncertainty.** "Not run", "guess", and the state a claim was observed in.
  A negative claim names the request form that produced it; a claim that an endpoint or interface
  requires X cites the document that says so.
- **R10 No secrets, no destructive commands outside the repo.** Operator directories are read-only
  territory unless a task names them; never write, move or delete inside a capture directory.
- **R11 Build errors: fix, do not pivot.** Fix only the first error; if it survives two attempts,
  stop and report the exact line. Never end with a menu of alternatives.
- **R12 No scripts in the tree, ever.** No `.ps1`, `.py`, `.sh`, `.pl` as functionality, tooling, or
  plumbing — build steps, probes, witnesses and gates are C++ or live outside the repo. Browser
  HTML/CSS/JS is product UI, not a script in this sense.

**Rulings of record (lead/operator), each binding:**

- **R-1 `degraded` is correct.** The board reporting `degraded` while one host row is stale is the
  specified reading (D-4). **Never weaken it to hide a down host.** `transport=none` is legal.
- **R-2 The gap register is authoritative.** `specs/conformance_matrix.md` is the one register: **a
  feature is incomplete if and only if it has a row there or a named X/P status.** There is no second
  progress ledger.
- **R-3 `PLAN.md` / `PROGRESS.md` are retired** (2026-12-11): chronicles live in commit messages,
  status in the specs, gaps in the matrix.
- **R-4 Web surface keeps the measured open-local-services baseline.** The baseline is the **MSI**
  artifact (`10.255.0.11:C:\Projects\open-local-services\webui\`, pinned by size/mtime/hash), **not**
  the NUC's `~/recovered/ols-source/`, which is a recovery artifact no page ever rendered. Work is
  **additive only**: status-page graphs and activity monitors, and header nav entries. **Re-designing
  is not an available move**, and a unit that changes look or layout without an explicit operator
  request is a defect **even when its tests pass**. The baseline is read from MSI read-only and is
  never copied into the tree or committed.
- **R-5 Model names are never hardcoded.** Identity is operator input arriving as argv; the pinned
  model lists that appear in old notes were "pulled from whatever the most recent decent models were
  at the time".
- **R-6 Deployment is system services under `/usr/local`**, never a userspace app run from the build
  directory. `WorkingDirectory=/usr/local/share/fleet` is load-bearing because statics resolve
  cwd-relative.
- **R-7 Padding a file to keep a citation in range is forbidden.** Citations are repaired **by
  content**, never by arithmetic on a line bucket.
- **R-8 `queued-forever-with-no-error` is the intended image contract** — the worker never loads a
  model for a job, grounded in the honesty law that an unobserved result is never reported.
- **R-9 `fetch-missing.sh` is operator territory**, not an R12 defect: the single copy at
  `/home/yonneh/studio/images/weights/fetch-missing.sh` is not in the tree and never was.
- **R-10 `lanes/QUEUE.md` corruption stays.** Pre-existing invalid UTF-8 near byte 388,856; repairing
  it rewrites other lanes' history. **Append byte-wise, never mid-file.**
- **R-11 The board is a viewer.** Host control belongs to the operator's control-mcp server; the
  fleet's MCP door is memoryd's.
- **R-12 Audio is qwen3-TTS only.** No second engine, no STT spine, nothing resembling the old
  multi-engine surface. The owed order from the audio spec's §6 is ICL cloning, then embedding
  extract/cache, then exposing the frozen generation params; streaming and raw-sample entry points
  are named, not owed. (Operator scope law 2026-12-11; it has toggled across the project's
  history.)
- **R-13 The image engine stands behind a dlopen seam.** The engine loads at run time through
  `src/engine/engine_api.h`, is never linked into the server, and is absent by default; linking it
  statically is a regression of the seam. (Moved from `AGENTS.md` §2 on the 2026-12-12 split.)

---

## machine

| host | role | notes |
|---|---|---|
| `C:\Projects\memory\fleet-cpp` | **edit box** | push from here; clang-format 20.1.8 here |
| `yonneh@10.255.0.9` | **NUC** — gate box and deployment | key `~/.ssh/id_ai`; `/home/yonneh/fleet-cpp`; services `fleet-control` :9120, `memoryd` :9121, `sessionweb` 127.0.0.1:9333 |
| UM780 | fast-forward / lane host | `fleet-probe` missing (operator step) |
| X1 | lane host, edit-side tooling | — |
| R9 | **the lead's own inference host** | production; **shell-off** |
| MSI `10.255.0.11` | the design baseline's home | `C:\Projects\open-local-services\webui\`, **read-only** |

**Machine-specific paths stay out of tracked sources.** The one recorded exemption is
`config/nuc-board.toml` — the deployed board's own config — which carries `data_root`, `engine_lib`
and `voice_lib` by design (lead ruling 2026-12-12). No other tracked source carries one.

**Process authority.** `fleet-control` and `sessionweb` restart **only on the lead's explicit
authorization**; **`memoryd` is never signalled** (one writer). `~/recovered` and `~/memory` are never
re-initialised, moved or deleted. Install replacement binaries with **cp-new-then-mv** — a direct `cp`
onto a running image fails `ETXTBSY`, and a restart issued after that failed copy runs the **old**
binary.

**Lane allotment (hard).** 2 slots on `x1` (`provider x1`, model `qwen4-35b-a3b`) and 2 on `um780`
(`provider um780`, model `Qwen4-35B-A3B`), **every spawn pinned explicitly**; **never `r9`**.
Over-allotment and parent-inherited pins starve and silently kill children. Briefs are
**line-windowed** — give the range and the construct, never "read the file" — because a brief asking
a lane to read a very large file whole is the identified cause of every silent lane death here.

---

## reserved

Operator decisions. **Visible, never funded by a lane, never answered by one:** the engine route
(ggml-direct build-out versus adopting the vendored `stable-diffusion.cpp`, which needs an R4
approval and a ggml pin reconciliation); installing `fleet-probe` on UM780; unlocking the board for a
browser pass or authorizing the token; whether `~/recovered` is the corpus to index; the
memory-controls page and the memoryd-inference graph; token rotation; Windows/runner funding.
