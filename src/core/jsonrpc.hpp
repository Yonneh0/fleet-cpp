#pragma once
#include "core/honesty.hpp"
#include "core/json.hpp"
#include <optional>
#include <string>

namespace fleet::rpc {

// JSON-RPC 2.0, stateless single-response (PLAN §7): batch is not supported by design.
struct Request {
  bool has_id = false;  // id key present (explicit null still answers with id null)
  Json id;              // string | number | Null when present
  std::string method;
  Json params;  // Null when absent
  bool is_notification() const { return !has_id; }
};

// One envelope. nullopt on any Request-object violation; *error_response (if requested and set)
// carries a ready-to-send -32600/-32700-class response with id null. Batch arrays are refused.
std::optional<Request> parse_request(const Json& v, Json* error_response);

// fleet::Code → reserved server-range code (-32001..). Code::Ok is a bug at call site → -32603.
int rpc_code(Code code);

Json result(const Json& id, Json value);
Json error(const Json& id, int numeric_code, std::string message);
Json error(const Json& id, Code code, const std::string& message, const std::string& detail,
           const std::string& hint);

}  // namespace fleet::rpc
