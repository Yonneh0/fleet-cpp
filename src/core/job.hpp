#ifndef FLEET_CORE_JOB_HPP
#define FLEET_CORE_JOB_HPP

// Runner job-input contract (lead ruling 2026-12-02, OQ-37).
//
// The runner is a CLI spawned by memoryd in a bounded window. Its input leg is
// STDIN, framed as:
//
//   one JSON object on the first line — {"job":..., "chunk_total":...,
//   "chunk_index":..., "env_sha":...}
//   then the raw fuel bytes, to end of stream.
//
// Exit codes are the CLI's whole honest surface (the honesty quartet binds
// servers; a CLI mirrors it through this contract):
//   0 accepted-all · 1 internal-error · 2 input-invalid · 3 transport-down
// stderr carries the class name plus one line, and NEVER fuel text (G16: fuel
// is transcript-shaped and must not be sprayed into logs).
//
// This file parses that frame as a pure function over bytes, so the contract is
// testable without a spawn, a pipe, or a model.
//
// env_sha format is not spelled out by the ruling, so it inherits the landed
// law rather than inventing one: 12 lowercase hex, the same shape memoryd
// requires of session_delta payload.sha (memoryd_svc.cpp:1834 at af54604).

#include <cstdint>
#include <string>
#include <string_view>

#include "core/honesty.hpp"

namespace fleet {
namespace job {

// The header line is a small JSON object; anything larger is a mis-framed
// stream, not a job.
constexpr std::size_t kMaxHeaderBytes = 4096;
constexpr std::size_t kEnvShaHex = 12;

// Ruled exit classes, named exactly as the ruling names them.
enum class ExitClass {
    kAcceptedAll = 0,
    kInternalError = 1,
    kInputInvalid = 2,
    kTransportDown = 3,
};

// Class name for stderr — the ruling's words, one per code.
const char* className(ExitClass c);

// Map an honesty Code onto the CLI's exit class, so a caller that hit a
// specific failure still exits with the ruled number. Retryable vs terminal is
// the whole point of class 3, so anything the caller could succeed on later
// lands there.
ExitClass exitClassFor(Code c);

struct Header {
    std::string job;
    uint64_t chunk_total = 0;
    uint64_t chunk_index = 0;
    std::string env_sha;
};

struct Parsed {
    bool ok = false;
    ExitClass exit_class = ExitClass::kInternalError;
    // Reason for refusal: class name + one line, safe to print (no fuel bytes).
    std::string reason;
    Header header;
    std::string_view fuel;  // everything after the header line, unmodified
};

// Parse the framed stream. Pure: no I/O, no allocation of the fuel (returned as
// a view), never throws.
Parsed parseStream(std::string_view stream);

} // namespace job
} // namespace fleet

#endif // FLEET_CORE_JOB_HPP
