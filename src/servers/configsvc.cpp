// configsvc.cpp — the settings doors the restored chrome asks (web/config.js):
// the .env-style settings panel, the machine's own manager question, and the
// page-source question. The service door answers the truth of a build that is
// started from a shell: nothing is installed, and every hand under the rows is
// a refusal in words, never a pretend success. The settings door keeps four
// rows and no secrets: paths and addresses, never the token's bytes.
#include "servers/configsvc.hpp"

#include "core/http.hpp"
#include "core/http_server.hpp"
#include "core/ops.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace fleet::configsvc {

namespace {

struct Row {
  const char* name;
  std::string* source; // where the boot's own fact lives
  bool live;           // applies without a restart?
};

struct ParsedEnv {
  std::vector<std::pair<std::string, std::string>> rows;
};

ParsedEnv read_env(const std::filesystem::path& p) {
  ParsedEnv out;
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return out;
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::string line;
  for (char c : text) {
    if (c == '\n') {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      const std::size_t eq = line.find('=');
      if (eq != std::string::npos) {
        out.rows.emplace_back(line.substr(0, eq), line.substr(eq + 1));
      }
      line.clear();
    } else {
      line.push_back(c);
    }
  }
  return out;
}

void write_env(const std::filesystem::path& p,
               const std::vector<std::pair<std::string, std::string>>& rows) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  for (const auto& [k, v] : rows)
    out << k << "=" << v << "\n";
}

std::string kept(const ParsedEnv& env, const std::string& name, const std::string& fallback) {
  for (const auto& [k, v] : env.rows) {
    if (k == name)
      return v;
  }
  return fallback;
}

Json row_json(const std::string& name, const std::string& value, bool live) {
  std::vector<Json::Pair> m;
  m.push_back({"name", Json::make_string(name)});
  m.push_back({"value", Json::make_string(value)});
  m.push_back({"live", Json::make_bool(live)});
  return Json::make_object(std::move(m));
}

void answer_json(fleet::http::Response& res, const Json& body) {
  res.set_header("Content-Type", "application/json");
  res.set_header("Cache-Control", "no-store");
  res.body = body.dump();
}

void answer_refusal(fleet::http::Response& res, const fleet::Result& r) {
  res.set_status(fleet::ops::status_for(r.code));
  std::vector<Json::Pair> m;
  m.push_back({"code", Json::make_string(fleet::to_string(r.code))});
  m.push_back({"message", Json::make_string(r.message)});
  m.push_back({"detail", Json::make_string(r.detail)});
  m.push_back({"hint", Json::make_string(r.hint)});
  answer_json(res, Json::make_object(std::move(m)));
}

void method_not_allowed(fleet::http::Response& res, const std::string& allow) {
  res.set_status(405);
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body =
      Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string("method not allowed")}})
          .dump();
}

bool read_body_json(const fleet::http::Request& req, Json& out, std::string& why) {
  std::string text(req.body);
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    why = "the body is not JSON: offset " + std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  out = *parsed;
  return true;
}

// The verb gate same as the other servers': the table's allow-list, comma-joined.
bool allows(const std::string& allow, const std::string& method) {
  std::size_t at = 0;
  while (at <= allow.size()) {
    const std::size_t comma = allow.find(',', at);
    std::string one = allow.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
    const std::size_t b = one.find_first_not_of(" \t");
    const std::size_t e = one.find_last_not_of(" \t");
    one = b == std::string::npos ? std::string() : one.substr(b, e - b + 1);
    if (one == method)
      return true;
    if (comma == std::string::npos)
      break;
    at = comma + 1;
  }
  return false;
}

} // namespace

Store::Store(Defaults d) : d_(std::move(d)) {}

Json Store::config_doc() {
  std::lock_guard<std::mutex> lk(mu_);
  const ParsedEnv env = read_env(d_.env_file);
  std::vector<Json> rows;
  rows.push_back(row_json("FLEET_BIND", kept(env, "FLEET_BIND", d_.bind), false));
  rows.push_back(row_json("FLEET_PORT", kept(env, "FLEET_PORT", d_.port), false));
  rows.push_back(row_json("FLEET_CONFIG", kept(env, "FLEET_CONFIG", d_.config), false));
  rows.push_back(row_json("FLEET_TOKEN_FILE", kept(env, "FLEET_TOKEN_FILE", d_.token_file), false));
  std::vector<Json::Pair> top;
  top.push_back({"options", Json::make_array(std::move(rows))});
  top.push_back({"env_file", Json::make_string(d_.env_file.string())});
  top.push_back(
      {"note",
       Json::make_string("the four rows are addresses and paths: this server binds and listens "
                         "from its boot arguments, and a row changed here applies at the next "
                         "start; the token's bytes live in the token file and are never rows")});
  return Json::make_object(std::move(top));
}

fleet::Result Store::config_set(const Json& body) {
  if (!body.is_object()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the body is not an object",
                               "send one row's name and its new value");
  }
  const std::vector<std::string> known = {"FLEET_BIND", "FLEET_PORT", "FLEET_CONFIG",
                                          "FLEET_TOKEN_FILE"};
  for (const auto& member : body.members()) {
    if (std::find(known.begin(), known.end(), member.key) == known.end()) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "\"" + member.key + "\" is not a row this server keeps",
          "the rows are FLEET_BIND, FLEET_PORT, FLEET_CONFIG and FLEET_TOKEN_FILE");
    }
    if (!member.value.is_string()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "\"" + member.key + "\" is not a string",
                                 "send the row's new value as a string");
    }
  }
  ParsedEnv env = read_env(d_.env_file);
  for (const auto& member : body.members()) {
    bool found = false;
    for (auto& row : env.rows) {
      if (row.first == member.key) {
        row.second = member.value.as_string();
        found = true;
        break;
      }
    }
    if (!found)
      env.rows.emplace_back(member.key, member.value.as_string());
  }
  std::error_code ec;
  if (d_.env_file.has_parent_path()) {
    std::filesystem::create_directories(d_.env_file.parent_path(), ec);
  }
  write_env(d_.env_file, env.rows);
  if (!ec)
    return fleet::Result::success();
  return fleet::Result::fail(fleet::Code::Internal,
                             "writing " + d_.env_file.string() + ": " + ec.message(),
                             "the kept values stay as they were until the file can be written");
}

Json Store::service_doc() {
  std::vector<Json::Pair> m;
  m.push_back({"name", Json::make_string("fleet-control")});
  m.push_back({"installed", Json::make_bool(false)});
  m.push_back({"running", Json::make_bool(true)});
  m.push_back({"startup", Json::make_string("unknown")});
  m.push_back({"root", Json::make_string(std::filesystem::current_path().string())});
  m.push_back({"last_words", Json::make_string("nothing has been asked")});
  return Json::make_object(std::move(m));
}

fleet::Result Store::service_act(const Json& body) {
  (void)body;
  return fleet::Result::fail(
      fleet::Code::CapabilityUnavailable,
      "this build is started from a shell and installs nothing into this machine's manager",
      "start it as this boot did: ./build/fleet-control --config <config> --bind <addr>");
}

Json Store::webui_doc() {
  std::vector<Json::Pair> m;
  m.push_back({"outside", Json::make_bool(true)});
  const std::string folder = d_.webui_dir.empty()
                                 ? std::string("web")
                                 : std::filesystem::path(d_.webui_dir).filename().string();
  m.push_back({"folder", Json::make_string(folder)});
  m.push_back({"words", Json::make_string("the pages served are the copies in " + folder +
                                          " beside this server, read from disk per ask")});
  return Json::make_object(std::move(m));
}

const std::vector<DoorSpec>& doors() {
  static const std::vector<DoorSpec> table = {
      {"/api/config", "GET"},   {"/api/config", "POST"},      {"/api/service", "GET"},
      {"/api/service", "POST"}, {"/api/webui/expand", "GET"},
  };
  return table;
}

namespace {

void serve_get(Store& store, const std::string& path, const fleet::http::Request& req,
               fleet::http::Response& res) {
  (void)req;
  if (path == "/api/config") {
    answer_json(res, store.config_doc());
    return;
  }
  if (path == "/api/service") {
    answer_json(res, store.service_doc());
    return;
  }
  if (path == "/api/webui/expand") {
    answer_json(res, store.webui_doc());
    return;
  }
  answer_refusal(res, fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                          "the door table and the wiring disagree"));
}

void serve_post(Store& store, const std::string& path, const fleet::http::Request& req,
                fleet::http::Response& res) {
  Json body;
  std::string why;
  if (!read_body_json(req, body, why)) {
    answer_refusal(res, fleet::Result::fail(fleet::Code::BadArgs, why,
                                            "post JSON: an object with the fields the door names"));
    return;
  }
  if (path == "/api/config") {
    const fleet::Result r = store.config_set(body);
    if (!r.ok()) {
      answer_refusal(res, r);
      return;
    }
    answer_json(res, store.config_doc());
    return;
  }
  if (path == "/api/service") {
    answer_refusal(res, store.service_act(body));
    return;
  }
  answer_refusal(res, fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                          "the door table and the wiring disagree"));
}

} // namespace

void register_doors(fleet::httpsrv::Server& srv, Store& store) {
  std::vector<std::string> seen;
  for (const DoorSpec& d : doors()) {
    if (std::find(seen.begin(), seen.end(), d.path) != seen.end())
      continue;
    seen.push_back(d.path);
    const std::string path = d.path;
    std::string allow;
    for (const DoorSpec& e : doors()) {
      if (e.path != path)
        continue;
      if (!allow.empty())
        allow += ", ";
      allow += e.method;
    }
    srv.route(path,
              [&store, path, allow](const fleet::http::Request& req, fleet::http::Response& res) {
                if (!allows(allow, req.method)) {
                  method_not_allowed(res, allow);
                  return;
                }
                if (req.method == "GET")
                  serve_get(store, path, req, res);
                else
                  serve_post(store, path, req, res);
              });
  }
}

} // namespace fleet::configsvc