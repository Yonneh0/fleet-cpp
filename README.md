# fleet-cpp

> ## ⚠ UNDER DEVELOPMENT
>
> This is a working fleet in progress, not a released product. Several parts work and are
> load-bearing on the machines that run them. Several parts are half-built, and some of what
> is here is a port of an earlier unfinished incarnation of this same project — carried
> across because the good code and the good UI thinking should not be thrown away, and
> re-shaped because the old shape was wrong in several places. Nothing here has an API
> stability promise, a version scheme, or a migration path. Read the
> [progress table](PROGRESS.md) before deciding any piece is usable.

Fleet memory, fleet board, and fleet ops in C++23. One repo: a memory server that stores
claims with an audit trail, a control server that publishes a live board of machines and
serves the web UI, a probe that measures a host in one translation unit, a pusher that ships
agent transcripts into the memory server, and the MCP servers that let an agent read and
write all of it under a token.

## What is here

| binary | what it does | default |
|---|---|---|
| `build/memoryd` | the memory server: claims, recall, trace, lifecycle | `127.0.0.1:9121` |
| `build/fleet-control` | the board: collects host state, serves `web/`, gates `/api/` + `/git/` + `/mcp` | `127.0.0.1:9120` |
| `build/fleet-probe` | one self-contained TU, copied to a host and run there; no fleet headers | — |
| `build/fleet-push` | pushes agent session transcripts to the ingest endpoint | — |
| `build/memoryctl` | claim read/write/lint/fold from the CLI; also runs as a git hook (dispatched by its own basename) | — |
| `build/runner` | the extract runner (Linux; the Windows answers in `src/runner/window.cpp` are deliberate, not stubs) | — |
| `build/fleet-test` | the whole test suite in one binary | — |
| `build/zstdcat` | `.zstd` → stdout, with exit law 2/1/0 | — |
| `build/fleet-webd` | the project-door host — **opt-in**: `make webd`, not built by `all`, and **not deployed** | 9122 |

`src/gitcore` is a git object/wire/pack library (`ols::gitcore`), stdlib-only. `src/engine`
is the C ABI the image engine is loaded through.

**Neither studio is reachable on the wire today, and the two reasons are now different.**
`src/servers/imagesvc.cpp` is implemented and exercised by the suite, but it has **no
production caller at all**: `grep -rn register_doors src/` finds the definition
and the imagesvc test sites (under `src/tests/`), plus `webd.cpp`'s real call to the OTHER service's
`register_doors` — nothing calls the imagesvc one, so no `/api/image*` path answers anywhere.
`src/servers/projectsvc.cpp` implements the project studio's fourteen doors and **does now
have a host in the build** — `make webd` produces `build/fleet-webd`, which calls
`register_doors` and listens on `:9122`. But `webd` is **opt-in** (`all` is still
`fleet-test`), the binary is **not deployed**, and the daemon answering `:9120` links
neither `projectsvc` nor `gitcore` (`Makefile:104-106`). So `grep -n PROJECTSVC_SRC Makefile`
names the test binary **and the `fleet-webd` rule**, and no base daemon — and `curl` to any
`/api/project/*` path on a running box still gets nothing. A host that exists in the build
is not a host that is running; the deploy is an explicit act, and tonight it has not happened.
(Read `PROGRESS.md` for its state.)

## Build

Requirements: a C++23 compiler (`g++` 13+ / clang 17+), `make`, libssh2, OpenSSL
(`libssh2-dev`, `libssl-dev` on Debian-ish systems). The vendored zstd in
`third_party/zstd/` is compiled in — a clean clone needs nothing else fetched to build.
Linux is the primary platform; the Makefile is not verified on Windows, where builds have so
far been done out-of-tree.

```sh
make            # fleet-test (all: fleet-test only) — every other binary has its own target below
make test       # the gate: fleet-test exits 0; zero cases is never a pass
make memoryd
make control
```

**Current pass state is not asserted here.** The gate was last run by the fleet on its own
machines before this repository was published; the tree since then has new code that has not
been compiled, and an unverified claim about test counts is worse than no claim. Run
`make test` and read the output.

Optional targets (both opt-in, neither in `all`):

```sh
make ggml          # builds build/libggml.a from the vendored ggml subtree (see below)
make ggml-vulkan   # builds build/libggml-vulkan.a where a Vulkan SDK with glslc is installed (measured on the NUC with glslc 2026.3-1)
```

## Configure

Config is argv plus one TOML file. **Nothing in this codebase reads the environment** — that
is a law, not an accident, so `Environment=` lines in a unit would be decoration.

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

Exact `/mcp`, every `/api/` path and every `/git/` path require a bearer token (the gate is
`needs_token`, `src/core/auth.cpp:187-191`); everything else — the static pages — is exempt.
Token files must be **mode 0600**: a group or world bit makes the server refuse to start,
which is a feature.

```sh
install -m 600 /dev/null /srv/fleet/.secrets/memoryd.token
openssl rand -hex 32 | tr -d '\n' > /srv/fleet/.secrets/memoryd.token
```

Point `token_file` at it in both TOMLs, and export the same value for whatever calls the
endpoints — `FLEET_MEMORY_TOKEN` and `FLEET_CONTROL_TOKEN`. The MCP bundle configs in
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

`mcp-bundles/memory/` and `mcp-bundles/control/` are DSH MCP client patches — one
`@deepseek-ai/dsh-mcp-client` entry each, `serverName` giving the tools their names
(`mcp__memory__*`, `mcp__control__*`). Install per your harness's plugin flow, set the two
environment variables above, and reload the bundle.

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

See [PROGRESS.md](PROGRESS.md). The short version: the image studio's server is implemented
and suite-exercised but hosts nothing on the wire — `imagesvc::register_doors` has no
production caller; the project studio's doors are built and suite-exercised, and `make webd`
links a daemon for them, but that binary is opt-in and **not deployed**, and the studio pages
(`web/project.html`, `web/imagegen.html`) are not in the tree at all; the git library's
transport speaks POST now, but an end-to-end `fetch` is not yet proven witnessed; the Vulkan
target exists but has yet to carry a consumer; and the fleet CA work has not started.
