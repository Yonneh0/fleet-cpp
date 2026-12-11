#include "core/jsonrpc.hpp"
#include "core/test.hpp"

#include <vector>

namespace {

fleet::Json must_req(std::string_view text, fleet::rpc::Request* out, fleet::Json* err_resp) {
  auto v = fleet::Json::parse(text);
  if (!v.has_value())
    throw fleet::AssertionFail("bad fixture json: " + std::string(text));
  auto r = fleet::rpc::parse_request(*v, err_resp);
  if (r.has_value() && out)
    *out = *r;
  return *v;
}

} // namespace

FLEET_CASE(rpc, parses_full_request) {
  fleet::rpc::Request r;
  fleet::Json err_resp;
  must_req("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"exec\",\"params\":{\"host\":\"r9\"}}", &r,
           &err_resp);
  FLEET_CHECK(r.has_id);
  FLEET_CHECK_EQ(r.id.as_int64(), int64_t{7});
  FLEET_CHECK_EQ(r.method, std::string("exec"));
  FLEET_CHECK(r.params.is_object());
  FLEET_CHECK_EQ(r.params.find("host")->as_string(), std::string("r9"));
}

FLEET_CASE(rpc, notification_without_id) {
  fleet::rpc::Request r;
  const fleet::Json v = must_req("{\"jsonrpc\":\"2.0\",\"method\":\"ping\"}", &r, nullptr);
  FLEET_CHECK(v.find("id") == nullptr); // the fixture wire carries no id key at all
  FLEET_CHECK(
      !r.has_id); // parse_request: :32 find fails, :45 branch skipped, so has_id stays false
  FLEET_CHECK(r.params.is_null());

  // What the old pair could never observe: is_notification() is defined as exactly
  // !has_id (jsonrpc.hpp:15), so re-checking it after !r.has_id restated one
  // statement twice. The real distinction is against the ADJACENT wire that
  // differs only in carrying an explicit "id":null. jsonrpc.hpp:11 "explicit
  // null still answers with id null", jsonrpc.cpp:33 admits is_null through the
  // id-type gate and :45-47 sets has_id. This wire must land on the opposite
  // side of has_id; a parser that conflates "no id key" with "id":null flips
  // this check while both original checks still passed. (The same wire is also
  // pinned standalone by explicit_null_id_still_answers below.)
  fleet::rpc::Request answered;
  const fleet::Json v_null =
      must_req("{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}", &answered, nullptr);
  FLEET_CHECK(v_null.find("id") != nullptr && v_null.find("id")->is_null());
  FLEET_CHECK(answered.has_id);
  FLEET_CHECK(answered.id.is_null());
}

FLEET_CASE(rpc, explicit_null_id_still_answers) {
  fleet::rpc::Request r;
  must_req("{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"x\"}", &r, nullptr);
  FLEET_CHECK(r.has_id);
  FLEET_CHECK(r.id.is_null());
}

FLEET_CASE(rpc, string_id_ok) {
  fleet::rpc::Request r;
  must_req("{\"jsonrpc\":\"2.0\",\"id\":\"abc\",\"method\":\"x\"}", &r, nullptr);
  FLEET_CHECK_EQ(r.id.as_string(), std::string("abc"));
}

FLEET_CASE(rpc, bool_id_rejected) {
  fleet::Json err_resp;
  auto r = fleet::rpc::parse_request(
      must_req("{\"jsonrpc\":\"2.0\",\"id\":true,\"method\":\"x\"}", nullptr, &err_resp),
      &err_resp);
  FLEET_CHECK(!r.has_value());
  const auto* e = err_resp.find("error");
  FLEET_CHECK(e && e->is_object());
  FLEET_CHECK_EQ(e->find("code")->as_int64(), int64_t{-32600});
  FLEET_CHECK(err_resp.find("id")->is_null());
}

FLEET_CASE(rpc, missing_method_rejected) {
  fleet::Json err_resp;
  auto v = fleet::Json::parse("{\"jsonrpc\":\"2.0\",\"id\":1}");
  FLEET_CHECK(v.has_value());
  FLEET_CHECK(!fleet::rpc::parse_request(*v, &err_resp).has_value());
  FLEET_CHECK_EQ(err_resp.find("error")->find("code")->as_int64(), int64_t{-32600});
}

FLEET_CASE(rpc, wrong_version_rejected) {
  fleet::Json err_resp;
  auto v = fleet::Json::parse("{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"x\"}");
  FLEET_CHECK(v.has_value());
  FLEET_CHECK(!fleet::rpc::parse_request(*v, &err_resp).has_value());
}

FLEET_CASE(rpc, params_must_be_structured) {
  fleet::Json err_resp;
  auto v = fleet::Json::parse("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\",\"params\":5}");
  FLEET_CHECK(v.has_value());
  FLEET_CHECK(!fleet::rpc::parse_request(*v, &err_resp).has_value());
}

FLEET_CASE(rpc, batch_rejected_by_design) {
  fleet::Json err_resp;
  auto v = fleet::Json::parse("[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\"}]");
  FLEET_CHECK(v.has_value());
  FLEET_CHECK(!fleet::rpc::parse_request(*v, &err_resp).has_value());
  FLEET_CHECK_EQ(err_resp.find("error")->find("code")->as_int64(), int64_t{-32600});
}

FLEET_CASE(rpc, params_array_ok) {
  fleet::rpc::Request r;
  must_req("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"x\",\"params\":[1,\"a\"]}", &r, nullptr);
  FLEET_CHECK(r.params.is_array());
  FLEET_CHECK_EQ(r.params.size(), size_t{2});
}

FLEET_CASE(rpc, result_shape_xor_error) {
  auto resp = fleet::rpc::result(fleet::Json::make_int(7), fleet::Json::make_string("ok"));
  FLEET_CHECK(resp.find("result") != nullptr);
  FLEET_CHECK(resp.find("error") == nullptr);
  FLEET_CHECK_EQ(resp.find("id")->as_int64(), int64_t{7});
  FLEET_CHECK_EQ(resp.find("jsonrpc")->as_string(), std::string("2.0"));
}

FLEET_CASE(rpc, domain_codes_exact_map) {
  struct Row {
    fleet::Code code;
    int expect;
    const char* name;
  } rows[] = {
      {fleet::Code::AuthFailed, -32001, "AUTH_FAILED"},
      {fleet::Code::HostUnreachable, -32002, "HOST_UNREACHABLE"},
      {fleet::Code::CapabilityUnavailable, -32003, "CAPABILITY_UNAVAILABLE"},
      {fleet::Code::TransportSeveredRisk, -32004, "TRANSPORT_SEVERED_RISK"},
      {fleet::Code::Timeout, -32005, "TIMEOUT"},
      {fleet::Code::SessionGone, -32006, "SESSION_GONE"},
      {fleet::Code::BadArgs, -32007, "BAD_ARGS"},
      {fleet::Code::RemoteError, -32008, "REMOTE_ERROR"},
      {fleet::Code::StoreRejected, -32011, "STORE_REJECTED"},
      {fleet::Code::LintFail, -32012, "LINT_FAIL"},
      {fleet::Code::QueueFull, -32013, "QUEUE_FULL"},
  };
  for (const auto& row : rows) {
    auto resp = fleet::rpc::error(fleet::Json(), row.code, "msg", "det", "next-step");
    const auto* err = resp.find("error");
    FLEET_CHECK(err != nullptr);
    FLEET_CHECK_EQ(err->find("code")->as_int64(), int64_t{row.expect});
    FLEET_CHECK_EQ(err->find("data")->find("code_name")->as_string(), std::string(row.name));
    FLEET_CHECK_EQ(err->find("data")->find("hint")->as_string(), std::string("next-step"));
    FLEET_CHECK_EQ(err->find("data")->find("detail")->as_string(), std::string("det"));
  }
}

FLEET_CASE(rpc, empty_hint_and_detail_omitted) {
  auto resp = fleet::rpc::error(fleet::Json::make_int(1), fleet::Code::Timeout, "t", "", "");
  const auto* data = resp.find("error")->find("data");
  FLEET_CHECK(data->find("hint") == nullptr);
  FLEET_CHECK(data->find("detail") == nullptr);
  FLEET_CHECK(data->find("code_name") != nullptr);
}

FLEET_CASE(rpc, ok_code_falls_back_internal) {
  FLEET_CHECK_EQ(fleet::rpc::rpc_code(fleet::Code::Ok), -32603);
}
