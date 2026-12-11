// test_configsvc.cpp — the settings doors the restored chrome's config panel asks
// (web/config.js): the four .env-style rows, the machine-manager question answered
// with the truth of a shell-started build, and the page-source question. The env
// file lives in a scratch directory; nothing here touches the operator's tree.
#include "servers/configsvc.hpp"

#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp"

#include <chrono>
#include <filesystem>
#include <string>

namespace {

using fleet::Json;

struct Scratch {
  Scratch() {
    std::error_code ec;
    root = std::filesystem::temp_directory_path(ec);
    if (ec)
      root = ".";
    const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    root /= "fleet-configsvc-" + std::to_string(seed);
    std::filesystem::create_directories(root, ec);
    env = root / "fleet.env";
  }
  ~Scratch() {
    std::error_code rm;
    std::filesystem::remove_all(root, rm);
  }
  std::filesystem::path root, env;
};

Json parse_body(const std::string& body) {
  fleet::Json::ParseErr pe;
  const std::optional<Json> j = Json::parse(body, &pe);
  return j.has_value() ? *j : Json();
}

} // anonymous namespace

FLEET_CASE(configsvc, the_config_rows_answer_and_a_written_row_comes_back) {
  Scratch s;
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "9120";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  d.webui_dir = "web";
  fleet::configsvc::Store store(std::move(d));
  fleet::httpsrv::Server srv;
  fleet::configsvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/api/config", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json doc = parse_body(resp.body);
  FLEET_CHECK(doc.find("options") != nullptr && doc.find("options")->is_array());
  FLEET_CHECK_EQ(doc.find("options")->as_array().size(), size_t{4});

  r = fleet::httpclient::post("127.0.0.1", port, "/api/config", resp, 3000,
                              "{\"FLEET_PORT\": \"9200\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json after = parse_body(resp.body);
  bool seen = false;
  for (const Json& row : after.find("options")->as_array()) {
    const Json* name = row.find("name");
    const Json* value = row.find("value");
    if (name && value && name->as_string() == "FLEET_PORT") {
      FLEET_CHECK_EQ(value->as_string(), std::string("9200"));
      seen = true;
    }
  }
  FLEET_CHECK(seen);

  // The kept value survives a fresh read of the same file.
  r = fleet::httpclient::get("127.0.0.1", port, "/api/config", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  bool kept = false;
  for (const Json& row : parse_body(resp.body).find("options")->as_array()) {
    const Json* name = row.find("name");
    const Json* value = row.find("value");
    if (name && value && name->as_string() == "FLEET_PORT") {
      FLEET_CHECK_EQ(value->as_string(), std::string("9200"));
      kept = true;
    }
  }
  FLEET_CHECK(kept);

  r = fleet::httpclient::post("127.0.0.1", port, "/api/config", resp, 3000, "{\"NOPE\": \"x\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200);
  FLEET_CHECK(resp.status != 404);
  const Json refused = parse_body(resp.body);
  FLEET_CHECK(refused.find("message") != nullptr);
  srv.stop();
}

FLEET_CASE(configsvc, the_service_and_webui_doors_answer_the_truth) {
  Scratch s;
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "9120";
  d.config = "config/nuc-board.toml";
  d.token_file = "";
  d.webui_dir = "web";
  fleet::configsvc::Store store(std::move(d));
  fleet::httpsrv::Server srv;
  fleet::configsvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/api/service", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  const Json svc = parse_body(resp.body);
  FLEET_CHECK_EQ(svc.find("installed")->as_bool(), false);
  FLEET_CHECK_EQ(svc.find("running")->as_bool(), true);

  r = fleet::httpclient::post("127.0.0.1", port, "/api/service", resp, 3000,
                              "{\"action\": \"startup_on\"}", "application/json");
  FLEET_CHECK(r.ok());
  // Tightened 2026-12-11: the door always answered CapabilityUnavailable here;
  // the old pin tolerated 401/405/429. A strengthening, not a wire change.
  FLEET_CHECK_EQ(resp.status, 403); // CapabilityUnavailable (ops.cpp:15-16)
  const Json refusal = parse_body(resp.body);
  FLEET_CHECK(refusal.find("code") != nullptr);
  FLEET_CHECK_EQ(refusal.find("code")->as_string(), "CAPABILITY_UNAVAILABLE");
  FLEET_CHECK(refusal.find("message") != nullptr);

  r = fleet::httpclient::get("127.0.0.1", port, "/api/webui/expand", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  const Json pages = parse_body(resp.body);
  FLEET_CHECK_EQ(pages.find("outside")->as_bool(), true);
  srv.stop();
}