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
#include <fstream>
#include <iterator>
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

// The regression pins below stand for the defects the 2026-12-13 audit fixed:
// the unterminated last line, the injected newline, the unobserved write
// failure, the half-locked read-modify-write, and the row cap.

FLEET_CASE(configsvc, an_unterminated_last_line_survives_a_later_set) {
  Scratch s;
  {
    std::ofstream o(s.env, std::ios::binary);
    o << "FLEET_PORT=9200"; // no trailing newline: the hand-edited shape
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  const fleet::Result r =
      store.config_set(Json::make_object({{"FLEET_BIND", Json::make_string("127.0.0.1")}}));
  FLEET_CHECK(r.ok());

  std::ifstream in(s.env, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  FLEET_CHECK(text.find("FLEET_PORT=9200") != std::string::npos);
  FLEET_CHECK(text.find("FLEET_BIND=127.0.0.1") != std::string::npos);

  bool kept = false;
  Json doc;
  FLEET_CHECK(store.config_doc(doc).ok());
  for (const Json& row : doc.find("options")->as_array()) {
    const Json* name = row.find("name");
    const Json* value = row.find("value");
    if (name && value && name->as_string() == "FLEET_PORT" && value->as_string() == "9200")
      kept = true;
  }
  FLEET_CHECK(kept);
}

FLEET_CASE(configsvc, a_value_carrying_a_newline_is_refused_and_the_file_untouched) {
  Scratch s;
  {
    std::ofstream o(s.env, std::ios::binary);
    o << "FLEET_PORT=80\n";
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  const fleet::Result lf = store.config_set(
      Json::make_object({{"FLEET_PORT", Json::make_string("81\nFLEET_BIND=evil")}}));
  FLEET_CHECK(!lf.ok());
  FLEET_CHECK(lf.message.find("single line") != std::string::npos);
  const fleet::Result cr =
      store.config_set(Json::make_object({{"FLEET_PORT", Json::make_string("81\r82")}}));
  FLEET_CHECK(!cr.ok());

  std::ifstream in(s.env, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  FLEET_CHECK(text == "FLEET_PORT=80\n");
}

FLEET_CASE(configsvc, an_unwritable_target_is_reported_never_a_fake_success) {
  // The env file's parent is a plain file: no directory can be made there.
  Scratch s;
  {
    std::ofstream o(s.root / "blocker");
    o << "x";
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.root / "blocker" / "fleet.env";
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));
  const fleet::Result r =
      store.config_set(Json::make_object({{"FLEET_PORT", Json::make_string("9")}}));
  FLEET_CHECK(!r.ok());

  // The env file path is itself a directory: the write cannot land.
  Scratch s2;
  std::error_code ec;
  std::filesystem::create_directories(s2.env, ec);
  FLEET_CHECK(!ec);
  fleet::configsvc::Store::Defaults d2;
  d2.env_file = s2.env;
  d2.bind = "10.255.0.9";
  d2.port = "80";
  d2.config = "config/nuc-board.toml";
  d2.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store2(std::move(d2));
  const fleet::Result r2 =
      store2.config_set(Json::make_object({{"FLEET_PORT", Json::make_string("9")}}));
  FLEET_CHECK(!r2.ok());
}

FLEET_CASE(configsvc, an_empty_body_is_a_no_op_that_leaves_the_file_alone) {
  Scratch s;
  {
    std::ofstream o(s.env, std::ios::binary);
    o << "FLEET_PORT=80\n";
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  FLEET_CHECK(store.config_set(Json::make_object({})).ok());
  std::ifstream in(s.env, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  FLEET_CHECK(text == "FLEET_PORT=80\n");
}

FLEET_CASE(configsvc, a_value_over_the_row_cap_is_refused_and_the_cap_stands) {
  Scratch s;
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  // The cap is 16 KiB: the panel's 4096 characters at the widest UTF-8
  // character, so no value the panel can carry is ever refused by the door.
  const fleet::Result over = store.config_set(
      Json::make_object({{"FLEET_PORT", Json::make_string(std::string(16385, 'x'))}}));
  FLEET_CHECK(!over.ok());
  FLEET_CHECK(over.message.find("longer than 16384") != std::string::npos);
  const fleet::Result at = store.config_set(
      Json::make_object({{"FLEET_PORT", Json::make_string(std::string(16384, 'x'))}}));
  FLEET_CHECK(at.ok());
}

// The env file cap: a file over 64 KiB is not this server's shape, and both
// doors refuse it in words — the read never slurps whole, and a set never
// truncates a tail it did not read.
FLEET_CASE(configsvc, an_env_file_over_the_cap_is_refused_and_left_alone) {
  Scratch s;
  {
    std::ofstream o(s.env, std::ios::binary);
    o << std::string(70 * 1024, 'x');
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  Json doc;
  const fleet::Result r = store.config_doc(doc);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.message.find("65536") != std::string::npos);

  const fleet::Result w =
      store.config_set(Json::make_object({{"FLEET_PORT", Json::make_string("9")}}));
  FLEET_CHECK(!w.ok());

  std::ifstream in(s.env, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(text.size(), size_t{70 * 1024});
}

// Two more pins from the 2026-12-13 re-audit: a repeated key answers once, with
// the file's own law (the last value) at the first position, and a later set
// collapses the duplicate instead of leaving a stale row behind; and a UTF-8 BOM
// is a marker the door strips before the strict parse — the request-encoding
// boundary in core/json.hpp, the same law memoryd's doors keep.

FLEET_CASE(configsvc, a_repeated_key_answers_once_with_the_last_value) {
  Scratch s;
  {
    std::ofstream o(s.env, std::ios::binary);
    o << "FLEET_PORT=80\nFLEET_PORT=90\n";
  }
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "80";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));

  bool seen = false;
  Json doc;
  FLEET_CHECK(store.config_doc(doc).ok());
  for (const Json& row : doc.find("options")->as_array()) {
    const Json* name = row.find("name");
    const Json* value = row.find("value");
    if (name && value && name->as_string() == "FLEET_PORT") {
      FLEET_CHECK_EQ(value->as_string(), std::string("90"));
      seen = true;
    }
  }
  FLEET_CHECK(seen);

  FLEET_CHECK(
      store.config_set(Json::make_object({{"FLEET_PORT", Json::make_string("91")}})).ok());

  std::ifstream in(s.env, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::size_t rows = 0;
  for (std::size_t at = text.find("FLEET_PORT="); at != std::string::npos;
       at = text.find("FLEET_PORT=", at + 1))
    ++rows;
  FLEET_CHECK_EQ(rows, size_t{1});
  FLEET_CHECK(text.find("FLEET_PORT=91") != std::string::npos);
}

FLEET_CASE(configsvc, a_utf8_bom_prefixed_body_is_accepted) {
  Scratch s;
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "9120";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));
  fleet::httpsrv::Server srv;
  fleet::configsvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  const std::string body = std::string("\xEF\xBB\xBF") + "{\"FLEET_PORT\": \"9600\"}";
  const fleet::Result r = fleet::httpclient::post("127.0.0.1", port, "/api/config", resp, 3000,
                                                  body, "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json after = parse_body(resp.body);
  bool kept = false;
  for (const Json& row : after.find("options")->as_array()) {
    const Json* name = row.find("name");
    const Json* value = row.find("value");
    if (name && value && name->as_string() == "FLEET_PORT") {
      FLEET_CHECK_EQ(value->as_string(), std::string("9600"));
      kept = true;
    }
  }
  FLEET_CHECK(kept);
  srv.stop();
}

// The door-table pin: every (path, method) the table names is a door the server
// actually answers — never a 404 from the static fallback (an unrouted path) and
// never the "unwired door" 500 (a routed path whose handler disagrees with the
// table). A row added to doors() without a matching handler fails here by name,
// which is exactly the drift test_control_routes' census and test_webhygiene's
// literals cannot see on their own.
FLEET_CASE(configsvc, every_door_in_the_table_is_answered_not_fallen_through) {
  Scratch s;
  fleet::configsvc::Store::Defaults d;
  d.env_file = s.env;
  d.bind = "10.255.0.9";
  d.port = "9120";
  d.config = "config/nuc-board.toml";
  d.token_file = "/home/you/.config/fleet/control.token";
  fleet::configsvc::Store store(std::move(d));
  fleet::httpsrv::Server srv;
  fleet::configsvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  const std::vector<fleet::configsvc::DoorSpec>& table = fleet::configsvc::doors();
  FLEET_CHECK(!table.empty());
  for (const fleet::configsvc::DoorSpec& door : table) {
    fleet::httpclient::ClientResponse resp;
    const fleet::Result r =
        std::string(door.method) == "GET"
            ? fleet::httpclient::get("127.0.0.1", port, door.path, resp, 3000)
            : fleet::httpclient::post("127.0.0.1", port, door.path, resp, 3000, "{}",
                                      "application/json");
    FLEET_CHECK(r.ok());
    FLEET_CHECK(resp.status != 404); // the static fallback never ate a registered door
    FLEET_CHECK(resp.status != 500); // never the "unwired door" refusal
    if (std::string(door.method) == "GET")
      FLEET_CHECK_EQ(resp.status, 200); // a read door answers its document
  }
  srv.stop();
}
