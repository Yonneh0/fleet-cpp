# fleet-cpp — Agent Guide

Public repository facts only — never local rules, never machine detail. The
product's full declaration is [SPEC.md](SPEC.md): its binaries, doors, file
inventory, surface and deployment law. The operating law — gates, instruments,
commit discipline, reserved operator decisions, rulings — is
[RULES.md](RULES.md). Shipped status is [PROGRESS.md](PROGRESS.md): one row per
feature, status symbol last.

fleet-cpp is a C++23 monorepo: memoryd (git-backed store and the fleet's MCP
memory surface), fleet-control (board web, collector, and the single host of
every studio door), the project, image and audio studio surfaces, the weather
dashboard, session forensics, and the toolchain (probe, session pusher, engine
runner, sessioncat, sessionweb, zstdcat, memoryctl). One product; every surface
answers the same door law (SPEC `## endpoints`).

## Where things live

| want | file |
|---|---|
| what the product is | [SPEC.md](SPEC.md) — product, stack, entry-points, files, surface, endpoints, deploy, done |
| how work proceeds | [RULES.md](RULES.md) — gates, instruments, patterns, endpoints, commit discipline, rulings |
| what is shipped | [PROGRESS.md](PROGRESS.md) |
| the build doors | `build-rel.bat` (Windows/X1) · `build-rel.sh` + `Makefile` (Linux/NUC) — the release doors |
| the weather page | `hasWeather/` — the dashboard source tree; the release doors build it into the generated `web/weather.html` (SPEC#weather-page) |
| the test suite | `src/tests/*.cpp` — one binary (`fleet-test`), JSON on stdout, argv[1] is a substring filter; zero matched cases is a failure |
| vendored code | `third_party/VENDORED.md` — revisions, fetch recipes, licences |
| service shapes | `systemd/*.service.example` — tracked unit shapes; installed copies are machine state, never tracked |
| MCP bundle | `mcp-bundles/memory/` — the DSH client patch for the memory tools |
| config shapes | `config/*.example.toml` — the strict loader refuses unknown keys; live TOMLs carry real addresses and are untracked |

## Working state is not in this tree

PLAN.md (the queue — an item that genuinely cannot proceed carries its
`blocked-by:` line in place), `handoff/` (lane streams), `.secrets` and `.env`
are working state: gitignored, standing only where the work runs. A clone
carries SPEC, RULES, AGENTS, PROGRESS — and the product. Status is read from
PROGRESS.md; the queue lives where the work lives.

## Laws a fresh agent needs before touching anything

Each is declared in the documents above; none is negotiable at the edges:

- **Zero scripts** — nothing but C++ in the build, gate and probe path; the
  two release doors are the exceptions, and the doors drive the weather build
  (`hasWeather/build.js`, Node, build-time only) as part of that exception
  (SPEC `## stack`).
- **Zero-getenv** under `src/servers/` and `src/core/` — every knob arrives
  via argv plus one strict TOML that refuses unknown keys.
- **Secrets** live outside the repo as mode-0600 token files; token bytes never
  appear in logs, commits, or reports (SPEC `## deploy`, RULES `## secrets`).
- **Forward-only history** — no revert, reset, rebase, amend, force-push;
  wrong code is corrected forward (RULES `## commit-discipline`).
- **The suite owns its vocabulary** — `FLEET_CASE`/`FLEET_CHECK` macros, JSON
  on stdout, substring filter; a lane never promotes a unit check into a gate.
- **Refusals are answers** — every door that cannot do a hand says so with
  `code`/`message`/`hint`, never a silent 404 (SPEC `## endpoints`).
