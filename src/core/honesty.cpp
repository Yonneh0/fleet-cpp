#include "core/honesty.hpp"

namespace fleet {

const char* to_string(Code c) {
  switch (c) {
  case Code::Ok:
    return "OK";
  case Code::AuthFailed:
    return "AUTH_FAILED";
  case Code::HostUnreachable:
    return "HOST_UNREACHABLE";
  case Code::CapabilityUnavailable:
    return "CAPABILITY_UNAVAILABLE";
  case Code::TransportSeveredRisk:
    return "TRANSPORT_SEVERED_RISK";
  case Code::Timeout:
    return "TIMEOUT";
  case Code::SessionGone:
    return "SESSION_GONE";
  case Code::BadArgs:
    return "BAD_ARGS";
  case Code::RemoteError:
    return "REMOTE_ERROR";
  case Code::Internal:
    return "INTERNAL";
  case Code::StoreRejected:
    return "STORE_REJECTED";
  case Code::LintFail:
    return "LINT_FAIL";
  case Code::QueueFull:
    return "QUEUE_FULL";
  case Code::PayloadTooLarge:
    return "PAYLOAD_TOO_LARGE";
  }
  return "INTERNAL";
}

bool code_from_string(const std::string& s, Code& out) {
  static const struct {
    const char* name;
    Code code;
  } kMap[] = {
      {"OK", Code::Ok},
      {"AUTH_FAILED", Code::AuthFailed},
      {"HOST_UNREACHABLE", Code::HostUnreachable},
      {"CAPABILITY_UNAVAILABLE", Code::CapabilityUnavailable},
      {"TRANSPORT_SEVERED_RISK", Code::TransportSeveredRisk},
      {"TIMEOUT", Code::Timeout},
      {"SESSION_GONE", Code::SessionGone},
      {"BAD_ARGS", Code::BadArgs},
      {"REMOTE_ERROR", Code::RemoteError},
      {"INTERNAL", Code::Internal},
      {"STORE_REJECTED", Code::StoreRejected},
      {"LINT_FAIL", Code::LintFail},
      {"QUEUE_FULL", Code::QueueFull},
      {"PAYLOAD_TOO_LARGE", Code::PayloadTooLarge},
  };
  for (const auto& e : kMap) {
    if (s == e.name) {
      out = e.code;
      return true;
    }
  }
  return false;
}

} // namespace fleet
