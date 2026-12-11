#pragma once
// MODULE — fleet honesty surface: the Code→HTTP status map.
//
// HISTORY: this module WAS the named-ops law (P12/A1: [[ops]] allowlist, template
// substitution, classify, descriptor bodies, outcome shaping). That law retired
// 2026-12-11 (N3): host control belongs to control-mcp and fleet-cpp stays a
// VIEWER. What remains is what the studios and proxy paths still consume:
// status_for (memory_proxy, gitcore serve, configsvc, imagesvc, projectsvc,
// voicesvc). Pure logic: no I/O, no threads, no sockets — test_ops.cpp pins it.
//
// Codes: only the frozen fleet::Code set (core/honesty.hpp:7-21). No new Codes,
// ever, without a ruling.

#include "core/honesty.hpp" // fleet::Code

namespace fleet::ops {

// The one Code→HTTP mapping: honesty codes out, wire statuses back.
int status_for(Code c);

} // namespace fleet::ops
