# fleet-cpp

> ## ⚠ UNDER DEVELOPMENT
>
> This is a working fleet in progress, not a released product. Several parts work and are
> load-bearing on the machines that run them; several are half-built. It is the continuation
> of an earlier unfinished project (open-local-services), and it is all new development —
> nothing here has an API stability promise, a version scheme, or a migration path, and no
> compatibility is owed to any prior shape. Read the
> [conformance matrix](specs/conformance_matrix.md) before deciding any piece is usable.

Fleet memory and fleet board in C++23. One repo: a memory server that stores
claims with an audit trail, a control server that publishes a live board of machines and
serves the web UI, a probe that measures a host in one translation unit, a pusher that ships
agent transcripts into the memory server, and the MCP server that lets an agent read and
write the memory under a token.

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

**Both studios are on the wire.** The deployed daemon is `build/fleet-control` (`make
control`): it links the project and image doors and the git smart-HTTP transport
(`Makefile:168-171` links `$(PROJECTSVC_SRC) $(IMAGESVC_SRC) $(GITCORE_SRCS)`), mounts them
at `/api/project/*`, `/api/image/*` and `/git/<slug>/*`, and serves the board and studio
pages from `web/` — `web/studio.html` is the project studio page, and it is in the tree.
`build/fleet-webd` (`make webd`, `:9122`) stays the dev-only alternate host. The image
engine is not in the tree by design: the image doors answer an honest "no engine standing"
refusal until an engine is installed. `specs/` holds the design docs — start at
[specs/spec.md](specs/spec.md); state of every piece is in the [matrix](specs/conformance_matrix.md).

## Build

Requirements: a C++23 compiler (`g++` 13+ / clang 17+), `make`, libssh2, OpenSSL
(`libssh2-dev`, `libssl-dev` on Debian-ish systems). The vendored zstd in
`third_party/zstd/` is tracked and compiled in — but **a clean clone is not buildable
as-is**: the suite links `build/libggml.a` (`Makefile:151`), and the ggml subtree is
gitignored and must first be reproduced from its pin per `third_party/VENDORED.md:12-14`
(measured on the NUC 2026-12-11: a fresh clone dies at `src/tools/safetensors2gguf.hpp:19`
with `ggml.h: No such file or directory`). Run the VENDORED.md recipe, then `make`.
Linux is the primary platform; the Makefile is not verified on Windows, where builds have
so far been done out-of-tree.

```sh
make            # fleet-test (all: fleet-test only) — every other binary has its own target below
make test       # the gate: fleet-test exits 0; zero cases is never a pass
make memoryd
make control
```

**Pass state is recorded, not asserted here.** The gate history and the honest statement of
what was last run where (including any debt) live in the
[matrix's gate block](specs/conformance_matrix.md). Run `make test` and read the output —
that is the authority regardless of what any file claims.

Optional targets (both opt-in, neither in `all`):

```sh
make ggml          # builds build/libggml.a from the vendored ggml subtree (see below)
make ggml-vulkan   # builds build/libggml-vulkan.a where a Vulkan SDK with glslc is installed (measured on the NUC with glslc 2026.3-1)
```

## Configure

Config is argv plus one TOML file. **Nothing under `src/servers/` or `src/core/` calls
getenv** — that is a law, not an accident, so `Environment=` lines in a unit would be
decoration. The two getenv readers in the tree are both test dials: `src/tests/test_sshx.cpp`
gates its live-host test on `FLEET_SSH_LIVE`, and `src/tests/test_tts.cpp` takes
`FLEET_TTS_DIR` as an optional model directory — with none standing, the honest refusal is the
case. Those are test dials, not configuration paths.

```sh
cp config/board.example.toml   config/board.toml      # the board's host table + token paths
cp config/memoryd.example.toml config/memoryd.toml    # store root, queue, token, budgets
```

The strict loader refuses any key it does not know, so a typo stops boot instead of
half-loading a table. Read the comment block at the top of each example first: three
parser behaviours in it are measured against `src/core/toml.cpp`.

The live `config/board.toml` and `config/memoryd.toml` are not tracked (`.gitignore:8-9`) —
they carry real addresses, usernames, and the location of a secret. `config/nuc-board.toml` is
different by design: published deployment state — tracked, every claim in it dated and listed.

## Tokens

One shared predicate, `needs_token` (`src/core/auth.cpp:201-210`), gates the exact `/mcp`
path plus the `/api/`, `/git/` and `/voice/` prefixes. memoryd serves `/mcp` and its
`/api/*` doors — claims, trace, lifecycle, sessions (`src/servers/memoryd.cpp:307-312`)
— through the same predicate; fleet-control adds the `/git/` and `/voice/` surfaces.
Everything else — the static pages — is exempt.
Token files must be **mode 0600**: a group or world bit makes the server refuse to start,
which is a feature.

```sh
install -m 600 /dev/null /srv/fleet/.secrets/memoryd.token
openssl rand -hex 32 | tr -d '\n' > /srv/fleet/.secrets/memoryd.token
```

Point `token_file` at it in both TOMLs. The board page authenticates with the control
token; agent tooling exports `FLEET_MEMORY_TOKEN` for memoryd's MCP. The bundle configs in
`mcp-bundles/` ship **no default token**: unset means an empty bearer and a 401, which is
visible, instead of a plausible-looking literal that gets copied into other machines.

## Serve the board

```sh
./build/fleet-control --config config/board.toml
# then http://127.0.0.1:9120/
```

Run it **from the repo root**: the static page is served from the CWD-relative directory
`web` and the binary never `chdir`s, so starting it elsewhere gives a process that works and
a `/` that 404s. `systemd/*.service.example` has the working shape, including the
`WorkingDirectory` line that carries this.

## Agent hookup

`mcp-bundles/memory/` is a DSH MCP client patch — one
`@deepseek-ai/dsh-mcp-client` entry, `serverName` giving the tools their names
(`mcp__memory__*`). Install per your harness's plugin flow, set the environment variable
above, and reload the bundle. A `mcp-bundles/control/` patch once shipped beside it; that
door (fleet-control's `/mcp`) was removed from the tree (2026-12-11) and the bundle
retired with it — host control belongs to the control-mcp server outside this repo.

## Vendored code

`third_party/VENDORED.md` records what is vendored, the exact revisions, the licences, the
reproduce commands, and — importantly — what is deliberately **not** a dependency here.
`third_party/zstd/` is tracked because the build compiles it. The ggml subtree is reproduced
from its pin; it is a tensor/GGUF library reached through ggml's Vulkan backend, with no
CUDA path and no stable-diffusion dependency.

## House rules that are enforced in code, not in comments

- **No script files.** Nothing in this repo — deliverable, gate, launcher, or drill — is a
  `.sh`, `.ps1`, `.py`, `.cmd`, `.bat`, or `.vbs`. Anything that runs is compiled C++ from
  here. Build logic lives in the `Makefile` and nowhere else.
- **Honest refusals.** A refusal returns a message *and* a hint at the next step. An
  unobserved result is never reported as observed: a value that did not answer prints as
  `--`, not as zero.
- **Forward-only git.** No `reset`, `rebase`, `amend`, `revert`, `--force`, or `clean` in
  this tree. Damage is reported, not hidden.
- **Times are ISO-8601 UTC seconds** on the wire and labelled in the UI.

## Not done, and known to not be done

The register is [specs/conformance_matrix.md](specs/conformance_matrix.md) — every incomplete
feature of every subsystem, one row each. The short version: the project studio's fetch/pull/push
object and send roads, the ssh keys family, SSE, search, gc and the R-16 editor are the open
forge items; the image engine library stands in-tree but partial (`src/engine/engine.cpp`:
handshake, container refusal, device enumeration, quant table and load stand; `iea_generate`
does not yet and refuses honestly) — it is an opt-in build (`make engine`), absent from the
default one, so the image doors answer the honest "no engine standing" refusal until it
stands; the audio studio ships on the wire (`/voice/api/*`, gate-covered) and its qwen3-TTS
engine was witnessed standing and speaking on the fleet's NUC 2026-12-10 — a historical
record: the NUC checkout it stood at was deleted 2026-12-11; the OCR studio is a planned
recovery item with no code; transcript encryption and the fleet CA are registered absent,
and host control is not fleet-cpp's to register — it belongs to the control-mcp server
(operator ruling 2026-12-11). Real-git interop on the smart-HTTP wire is witnessed by the
suite (`src/tests/test_gitcore_interop.cpp`).
