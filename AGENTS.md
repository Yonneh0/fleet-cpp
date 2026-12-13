# fleet-cpp — Agent Guide

Public repository facts only — never local rules, never machine detail. The product's full
declaration is [SPEC.md](SPEC.md): its binaries, doors, file inventory and surface. Work state
lives in PROGRESS.md; the work queue in PLAN.md; blockers in BLOCKED.md.

fleet-cpp is a C++23 monorepo: memoryd (git-backed store and the fleet's MCP memory surface),
fleet-control (board web, collector, and the single host of every studio door), the project,
image and audio studio surfaces, session forensics, and the toolchain (probe, session pusher,
engine runner, sessioncat, sessionweb, zstdcat, memoryctl).