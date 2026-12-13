// MODULE — fleet honesty surface. See ops.hpp for the law; this file answers it.
// No I/O.
#include "core/ops.hpp"

namespace fleet::ops {

int status_for(Code c) {
  switch (c) {
  case Code::Ok:
    return 200;
  case Code::AuthFailed:
    return 401;
  case Code::BadArgs:
    return 400;
  case Code::CapabilityUnavailable:
    return 403;
  case Code::HostUnreachable:
    return 502;
  case Code::RemoteError:
    return 502;
  case Code::TransportSeveredRisk:
    return 502;
  case Code::Timeout:
    return 504;
  case Code::QueueFull:
    return 503;
  case Code::SessionGone:
    return 503;
  case Code::Internal:
    return 500;
  case Code::StoreRejected:
    return 500;
  case Code::LintFail:
    return 500;
  case Code::PayloadTooLarge:
    return 413;
  }
  return 500;
}

} // namespace fleet::ops
