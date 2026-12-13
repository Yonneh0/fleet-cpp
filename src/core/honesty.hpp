#pragma once
#include <string>
#include <utility>

namespace fleet {

enum class Code {
  Ok,
  AuthFailed,
  HostUnreachable,
  CapabilityUnavailable,
  TransportSeveredRisk,
  Timeout,
  SessionGone,
  BadArgs,
  RemoteError,
  Internal,
  StoreRejected,
  LintFail,
  QueueFull,
  PayloadTooLarge, // 413: the ask's body stands over the cap its door states
};

const char* to_string(Code c);
bool code_from_string(const std::string& s, Code& out);

// Honesty contract (PLAN §7): every refusal ships message + hint (next step);
// no unobserved result is ever reported. detail is optional, for machine consumers.
struct Result {
  Code code = Code::Ok;
  std::string message;
  std::string detail;
  std::string hint;

  bool ok() const { return code == Code::Ok; }
  static Result success() { return {}; }
  static Result fail(Code c, std::string message, std::string hint = {}) {
    return {c, std::move(message), {}, std::move(hint)};
  }
};

} // namespace fleet
