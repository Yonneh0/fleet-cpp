# fleet-control — board spec

Status: shipped; the single host of every studio's doors. **The NUC board is down**: the box
rebooted 2026-12-11 21:06Z, the `fleet-control` and `memoryd` pair that had been serving from a
deleted checkout is gone, `pgrep` finds neither daemon, and nothing listens on :9120/:9121
(measured, lead, 22:10Z). The NUC carries a fresh clean clone at `~/fleet-cpp`, so recovery is a
matter of starting the daemons from it — and that start is the operator's call, never a lane's.
Live verification meanwhile runs against a throwaway pair on non-production ports.
Implemented in `src/servers/control_server.cpp`, `src/servers/collector.*`, `src/core/ops.cpp`,
`src/core/memory_proxy.cpp`, `src/servers/statussvc.cpp`, `src/servers/configsvc.cpp`.
Gap register: [conformance_matrix.md §C](conformance_matrix.md).

## What it is
The fleet board: it collects host state over ssh (and one self-contained probe TU), serves the
web pages from `web/`, answers the board JSON, and gates and proxies the memory hop. It is a
VIEWER — host control belongs to the control-mcp server (operator ruling 2026-12-11), and it
registers no MCP server (memoryd owns the fleet's MCP door). It boots the studio door tables
(project, image, voice) and the settings doors on every start.

## Surface (measured 2026-12-11, routes in control_server.cpp)
- `/api/board` (:692) — whole board: hosts with cpu/mem/disk/net/gpus/serves, nulls paths,
  event tail, meta. `serves[]` carries perf percentiles (p50/p95/p99, `collector.cpp:536-552`)
  and a 60-sample history (`kHistoryCap`, `collector.hpp:84`).
- `/api/system` (:725), `/api/peers` (:731), `/api/monitor` (:737), `/api/events` (:743) —
  poll-based pages; no SSE today (matrix gap).
- Memory hop, gated and proxied: `/api/memory/claims` (:754), `/api/memory/trace` (:757),
  `/api/memory/op` (:760). Decisions are pure functions in `src/core/memory_proxy.cpp`; a
  downstream failure is reported as a downstream failure.
- No MCP server: fleet-control registers none (removed in N1, 2026-12-11 — the door list
  above is the whole surface). The fleet's MCP door is memoryd's `/mcp` on :9121; see
  `memory_spec.md`.
- Settings doors (`configsvc.cpp`, registered on every boot, `control_server.cpp:792`):
  GET/POST `/api/config` over four `.env`-style rows (`FLEET_BIND`, `FLEET_PORT`,
  `FLEET_CONFIG`, `FLEET_TOKEN_FILE`) kept in `<studio root>/fleet.env` — paths and addresses
  only, never token bytes; GET `/api/service` answers the truth of a shell-started build, POST
  refuses every hand in words (`CAPABILITY_UNAVAILABLE`, pinned 403); GET `/api/webui/expand`
  states the pages are served from `web/` on disk.
- Studio mounts: voicesvc doors (:769), plus the project and image tables and the
  `/git/<slug>/` smart-HTTP transport.

## The collector and the probe
Host rows come from ssh probes plus (optionally) the copied probe TU (`src/probe/`): one
translation unit, no fleet headers, linkable alone. `transport=none` is a legal host config —
the board's overall `degraded` while any row is down is the correct reading, not a fault (D-4).
Boot with `--config`; the live published record is `config/nuc-board.toml`.

## Checks (from a clone)
`make control && ./build/fleet-control --config config/board.toml` from the repo root (the
static pages serve from CWD-relative `web/`), open :9120. Suite covers auth, proxy decisions,
the config refusal law, configsvc (2 cases) (measured 2026-12-11 via line-start FLEET_CASE census), collector feeding.

## Status and gaps
Done: board JSON, collector parity rows (percentiles, history), token card
(`web/auth.js`, probe-gated; live-witnessed on NUC with the bearer), settings doors.
Landed 2026-12-12 (dev-x1-board-1): the serving box is no longer called down by its own
board. A `transport=none` host with no serve that IS the memoryd endpoint is stamped
ready + fresh from its memoryd slot being ok (`memoryd_slot_observed_up`), because that
probe is its one observation channel and by ruling never calls set_state itself. Measured
before the fix: `GET /api/board` answered `hosts[nuc] state=down stale=true age_s=null`
while the same host's `memory.ok=true code=OK`. Pinned red-first by
`collector.serveless_transport_none_host_fresh_from_its_memoryd_slot`. The D-4 reading
above is unchanged for every other row: a genuinely unreachable transport=none host with
no serve and no ok memory slot still reads down with a null age.
The lifecycle UI card is no longer claimed: its only host was `web/board.js`, an
orphan no page ever loaded (deleted 2026-12-11, batch B1); the lifecycle doors
remain server-side (memoryd `/api/lifecycle`, pinned).
Partial: the memory hop awaits the NUC re-clone and a live re-gate. The destructive visual class
is retired: `style.css` never defined `.opbtn.destructive` or its sibling tokens
(measured 2026-12-11 — the old `style.css:644` cite named a text-stroke rule), and
its emitter went with the orphan.
Not started: nightly + backup + restore, SSE. Control full parity is SUPERSEDED — host
control belongs to the control-mcp server (operator ruling 2026-12-11); see matrix §C.
