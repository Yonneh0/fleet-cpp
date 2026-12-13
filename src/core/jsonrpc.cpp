#include "core/jsonrpc.hpp"

#include <utility>
#include <vector>

namespace fleet::rpc {

namespace {

Json invalid_request(const char* why) {
  std::vector<Json::Pair> err;
  err.push_back({"code", Json::make_int(-32600)});
  err.push_back({"message", Json::make_string(why)});
  std::vector<Json::Pair> m;
  m.push_back({"jsonrpc", Json::make_string("2.0")});
  m.push_back({"id", Json()});
  m.push_back({"error", Json::make_object(std::move(err))});
  return Json::make_object(std::move(m));
}

} // namespace

std::optional<Request> parse_request(const Json& v, Json* error_response) {
  auto reject = [&](const char* why) -> std::optional<Request> {
    if (error_response)
      *error_response = invalid_request(why);
    return std::nullopt;
  };
  if (v.is_array())
    return reject("batch requests are not supported");
  if (!v.is_object())
    return reject("request must be an object");
  const Json* ver = v.find("jsonrpc");
  if (!ver || !ver->is_string() || ver->as_string() != "2.0")
    return reject("jsonrpc must be \"2.0\"");
  const Json* id = v.find("id");
  if (id && !id->is_null() && !id->is_string() && !id->is_number()) {
    return reject("id must be string, number, or null");
  }
  const Json* method = v.find("method");
  if (!method || !method->is_string() || method->as_string().empty()) {
    return reject("method must be a non-empty string");
  }
  const Json* params = v.find("params");
  if (params && !params->is_object() && !params->is_array()) {
    return reject("params must be an object or array");
  }
  Request r;
  if (id) {
    r.has_id = true;
    r.id = *id;
  }
  r.method = method->as_string();
  if (params)
    r.params = *params;
  return r;
}

int rpc_code(Code code) {
  switch (code) {
  case Code::AuthFailed:
    return -32001;
  case Code::HostUnreachable:
    return -32002;
  case Code::CapabilityUnavailable:
    return -32003;
  case Code::TransportSeveredRisk:
    return -32004;
  case Code::Timeout:
    return -32005;
  case Code::SessionGone:
    return -32006;
  case Code::BadArgs:
    return -32007;
  case Code::RemoteError:
    return -32008;
  case Code::StoreRejected:
    return -32011;
  case Code::LintFail:
    return -32012;
  case Code::QueueFull:
    return -32013;
  default:
    return -32603; // INTERNAL and Code::Ok (caller bug) both land internal
  }
}

Json result(const Json& id, Json value) {
  std::vector<Json::Pair> m;
  m.push_back({"jsonrpc", Json::make_string("2.0")});
  m.push_back({"id", id});
  m.push_back({"result", std::move(value)});
  return Json::make_object(std::move(m));
}

Json error(const Json& id, int numeric_code, std::string message) {
  std::vector<Json::Pair> err;
  err.push_back({"code", Json::make_int(numeric_code)});
  err.push_back({"message", Json::make_string(std::move(message))});
  std::vector<Json::Pair> m;
  m.push_back({"jsonrpc", Json::make_string("2.0")});
  m.push_back({"id", id});
  m.push_back({"error", Json::make_object(std::move(err))});
  return Json::make_object(std::move(m));
}

Json error(const Json& id, Code code, const std::string& message, const std::string& detail,
           const std::string& hint) {
  std::vector<Json::Pair> data;
  data.push_back({"code_name", Json::make_string(to_string(code))});
  if (!hint.empty())
    data.push_back({"hint", Json::make_string(hint)});
  if (!detail.empty())
    data.push_back({"detail", Json::make_string(detail)});
  std::vector<Json::Pair> err;
  err.push_back({"code", Json::make_int(rpc_code(code))});
  err.push_back({"message", Json::make_string(message)});
  err.push_back({"data", Json::make_object(std::move(data))});
  std::vector<Json::Pair> m;
  m.push_back({"jsonrpc", Json::make_string("2.0")});
  m.push_back({"id", id});
  m.push_back({"error", Json::make_object(std::move(err))});
  return Json::make_object(std::move(m));
}

} // namespace fleet::rpc
