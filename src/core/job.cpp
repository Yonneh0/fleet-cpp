// Job-input frame parser — see job.hpp for the ruled contract.
//
// Refusal text NEVER echoes header values: a "job" name is caller-supplied text
// and, like any fuel, may carry transcript-shaped marker bytes (G16). Reasons
// therefore name FIELDS and COUNTS only.

#include "core/job.hpp"

#include "core/json.hpp"

namespace fleet {
namespace job {
namespace {

constexpr std::size_t kLineBreakLen = 1;  // one LF

bool isHexDigit(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

Parsed refuse(ExitClass c, const std::string& why) {
    Parsed p;
    p.ok = false;
    p.exit_class = c;
    p.reason = std::string(className(c)) + ": " + why;
    return p;
}

bool isNonSpace(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return true;
    }
    return false;
}

} // namespace

const char* className(ExitClass c) {
    switch (c) {
        case ExitClass::kAcceptedAll: return "accepted-all";
        case ExitClass::kInternalError: return "internal-error";
        case ExitClass::kInputInvalid: return "input-invalid";
        case ExitClass::kTransportDown: return "transport-down";
    }
    return "internal-error";
}

ExitClass exitClassFor(Code c) {
    switch (c) {
        case Code::Ok:
            return ExitClass::kAcceptedAll;
        // Our own bad input, or the store rejecting what we sent: retrying the
        // same bytes cannot help.
        case Code::BadArgs:
        case Code::StoreRejected:
        case Code::LintFail:
            return ExitClass::kInputInvalid;
        // The other side was unreachable, busy, or slow: same bytes may succeed
        // in a later window.
        case Code::HostUnreachable:
        case Code::TransportSeveredRisk:
        case Code::Timeout:
        case Code::QueueFull:
            return ExitClass::kTransportDown;
        // Everything else is a defect or an unavailable capability on our side.
        case Code::AuthFailed:
        case Code::CapabilityUnavailable:
        case Code::SessionGone:
        case Code::RemoteError:
        case Code::Internal:
            return ExitClass::kInternalError;
    }
    return ExitClass::kInternalError;
}

Parsed parseStream(std::string_view stream) {
    const std::size_t brk = stream.find('\n');
    if (brk == std::string_view::npos) {
        return refuse(ExitClass::kInputInvalid,
                      "stream has no header line terminator");
    }
    const std::string_view line = stream.substr(0, brk);
    if (line.size() > kMaxHeaderBytes) {
        return refuse(ExitClass::kInputInvalid,
                      "header line exceeds the framing bound");
    }

    Json::ParseErr err;
    bool dup = false;
    const std::optional<Json> parsed = Json::parse(line, &err, &dup);
    if (!parsed.has_value()) {
        return refuse(ExitClass::kInputInvalid, "header is not well-formed JSON");
    }
    if (dup) {
        return refuse(ExitClass::kInputInvalid, "header has duplicate JSON keys");
    }
    const Json& h = *parsed;
    if (!h.is_object()) {
        return refuse(ExitClass::kInputInvalid, "header is not a JSON object");
    }

    Parsed out;
    const Json* jjob = h.find("job");
    if (jjob == nullptr || !jjob->is_string() || jjob->as_string().empty()) {
        return refuse(ExitClass::kInputInvalid, "header needs non-empty string \"job\"");
    }
    out.header.job = jjob->as_string();

    const Json* jtotal = h.find("chunk_total");
    if (jtotal == nullptr || !jtotal->is_int64() || jtotal->as_int64() < 1) {
        return refuse(ExitClass::kInputInvalid,
                      "header needs integer \"chunk_total\" >= 1");
    }
    out.header.chunk_total = static_cast<uint64_t>(jtotal->as_int64());

    const Json* jindex = h.find("chunk_index");
    if (jindex == nullptr || !jindex->is_int64() || jindex->as_int64() < 0) {
        return refuse(ExitClass::kInputInvalid,
                      "header needs integer \"chunk_index\" >= 0");
    }
    out.header.chunk_index = static_cast<uint64_t>(jindex->as_int64());
    if (out.header.chunk_index >= out.header.chunk_total) {
        return refuse(ExitClass::kInputInvalid,
                      "chunk_index must be below chunk_total");
    }

    const Json* jsha = h.find("env_sha");
    if (jsha == nullptr || !jsha->is_string()) {
        return refuse(ExitClass::kInputInvalid, "header needs string \"env_sha\"");
    }
    const std::string& sha = jsha->as_string();
    if (sha.size() != kEnvShaHex) {
        return refuse(ExitClass::kInputInvalid, "env_sha must be 12 hex digits");
    }
    for (char c : sha) {
        if (!isHexDigit(static_cast<unsigned char>(c))) {
            return refuse(ExitClass::kInputInvalid, "env_sha must be lowercase hex");
        }
    }
    out.header.env_sha = sha;

    out.fuel = stream.substr(brk + kLineBreakLen);
    if (out.fuel.empty() || !isNonSpace(out.fuel)) {
        return refuse(ExitClass::kInputInvalid,
                      "stream carries no fuel bytes after the header");
    }

    out.ok = true;
    out.exit_class = ExitClass::kAcceptedAll;
    return out;
}

} // namespace job
} // namespace fleet
