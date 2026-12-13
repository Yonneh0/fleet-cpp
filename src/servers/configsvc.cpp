// configsvc.cpp — the settings doors: GET/POST /api/config over the .env file,
// GET/POST /api/service, GET /api/webui/expand. Every refusal is in words;
// nothing pretends a success it did not see.
#include "servers/configsvc.hpp"

#include "core/http.hpp"
#include "core/http_server.hpp"
#include "core/ops.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet::configsvc {

namespace {

// The rows this server keeps, in the order the panel shows them: addresses and
// paths only — never the token's bytes. Each row's boot fallback is the matching
// Defaults member, so one table drives the document and the validation alike.
struct Row {
  const char* name;
  std::string Store::Defaults::* member;
};

constexpr Row kRows[] = {
    {"FLEET_BIND", &Store::Defaults::bind},
    {"FLEET_PORT", &Store::Defaults::port},
    {"FLEET_CONFIG", &Store::Defaults::config},
    {"FLEET_TOKEN_FILE", &Store::Defaults::token_file},
};

// The row cap: the panel's input stops at 4096 characters and a character is at
// most 4 UTF-8 bytes, so the door stops at 16 KiB — every value the panel can
// carry fits, and the cap still binds a direct API client. A limit only the
// browser states is a decorative one; a cap in the wrong unit is a trap.
constexpr std::size_t kMaxRowValueBytes = 16384;

// The env file cap: the file this server writes holds a handful of short rows,
// so a file over this is not this server's shape. The read stops at the cap
// instead of slurping whole — a swapped or grown file earns a refusal in words,
// never a memory amplifier, and a later set never truncates a tail it read.
constexpr std::size_t kMaxEnvFileBytes = 64 * 1024;

using EnvRows = std::vector<std::pair<std::string, std::string>>;

bool read_env(const std::filesystem::path& p, EnvRows& out, std::string& why) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return true; // no file yet: an empty document over the boot's own facts
  std::string text;
  char chunk[4096];
  while (text.size() <= kMaxEnvFileBytes) {
    in.read(chunk, sizeof(chunk));
    const std::streamsize got = in.gcount();
    if (got > 0)
      text.append(chunk, static_cast<std::size_t>(got));
    if (got < static_cast<std::streamsize>(sizeof(chunk)))
      break; // EOF (or a read error): nothing more to take
  }
  if (text.size() > kMaxEnvFileBytes) {
    why = p.string() + " is over the " + std::to_string(kMaxEnvFileBytes) + "-byte cap";
    return false;
  }
  std::string line;
  auto flush = [&out, &line] {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) {
      line.clear();
      return;
    }
    std::string key = line.substr(0, eq);
    std::string value = line.substr(eq + 1);
    // A repeated key takes the file's own law — the last value wins — at the
    // first position, so one key never answers twice and a later set collapses
    // the duplicates instead of leaving a stale row behind.
    for (auto& row : out) {
      if (row.first == key) {
        row.second = std::move(value);
        line.clear();
        return;
      }
    }
    out.emplace_back(std::move(key), std::move(value));
    line.clear();
  };
  for (const char c : text) {
    if (c == '\n')
      flush();
    else
      line.push_back(c);
  }
  flush(); // a final line the file left unterminated
  return true;
}

// The row names joined the way the refusal hint words them: "A, B, C and D".
std::string row_names_joined() {
  std::string names;
  for (std::size_t i = 0; i < std::size(kRows); ++i) {
    if (i)
      names += (i + 1 == std::size(kRows)) ? " and " : ", ";
    names += kRows[i].name;
  }
  return names;
}

// Writes through a sibling temp file and renames it over the target, so a failed
// or interrupted write leaves the previous file intact instead of half-truncated.
bool write_env(const std::filesystem::path& p, const EnvRows& rows) {
  const std::filesystem::path tmp = p.parent_path() / (p.filename().string() + ".tmp");
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    for (const auto& [k, v] : rows)
      out << k << "=" << v << "\n";
    out.flush();
    if (!out)
      return false;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, p, ec);
  if (ec) {
    std::filesystem::remove(tmp);
    return false;
  }
  return true;
}

std::string kept(const EnvRows& rows, const std::string& name, const std::string& fallback) {
  for (const auto& [k, v] : rows) {
    if (k == name)
      return v;
  }
  return fallback;
}

Json row_json(const std::string& name, const std::string& value) {
  std::vector<Json::Pair> m;
  m.push_back({"name", Json::make_string(name)});
  m.push_back({"value", Json::make_string(value)});
  // live stays false: a row is a record, not a live knob — editing it never
  // steers the running server.
  m.push_back({"live", Json::make_bool(false)});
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

// A verb the path does not answer: 405 carrying the verbs it DOES take (Allow),
// so the page learns the right one instead of guessing.
void method_not_allowed(fleet::http::Response& res, const std::string& allow) {
  res.set_status(405);
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body =
      Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string("method not allowed")}})
          .dump();
}

bool read_body_json(const fleet::http::Request& req, Json& out, std::string& why) {
  // The request-encoding boundary (core/json.hpp): a UTF-8 BOM is a byte-order
  // mark, not content, so it is dropped before the strict parse — the same law
  // memoryd's doors keep. A UTF-16 mark is not transcoded here; the refusal
  // names the charset the wire expects. Parsing off the body view is safe: the
  // parsed Json owns its strings, and nothing borrows req.body past the handler.
  std::string_view text = req.body;
  switch (requestEncoding(text)) {
  case RequestEncoding::kStripUtf8Bom:
    text = text.substr(kUtf8BomBytes);
    break;
  case RequestEncoding::kUtf16Mark:
    why = "the body opens with a UTF-16 byte-order mark; the wire expects UTF-8 JSON";
    return false;
  case RequestEncoding::kNone:
    break;
  }
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    why = "the body is not JSON: offset " + std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  out = std::move(*parsed);
  return true;
}

// The verb gate: comma-joined Allow list, trimmed per entry.
bool allows(std::string_view allow, std::string_view method) {
  std::size_t at = 0;
  while (at <= allow.size()) {
    const std::size_t comma = allow.find(',', at);
    const std::size_t end = comma == std::string_view::npos ? allow.size() : comma;
    std::string_view one(allow.data() + at, end - at);
    while (!one.empty() && (one.front() == ' ' || one.front() == '\t'))
      one.remove_prefix(1);
    while (!one.empty() && (one.back() == ' ' || one.back() == '\t'))
      one.remove_suffix(1);
    if (one == method)
      return true;
    if (comma == std::string_view::npos)
      break;
    at = comma + 1;
  }
  return false;
}

} // namespace

Store::Store(Defaults d) : d_(std::move(d)) {}

fleet::Result Store::config_doc(Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  EnvRows env;
  std::string why;
  if (!read_env(d_.env_file, env, why))
    return fleet::Result::fail(
        fleet::Code::Internal, why,
        "the file this server writes holds a handful of short rows; take it back "
        "to that shape or move it aside, and the document answers again");
  std::vector<Json> rows;
  rows.reserve(std::size(kRows));
  for (const Row& row : kRows)
    rows.push_back(row_json(row.name, kept(env, row.name, d_.*(row.member))));
  std::vector<Json::Pair> top;
  top.push_back({"options", Json::make_array(std::move(rows))});
  top.push_back({"env_file", Json::make_string(d_.env_file.string())});
  top.push_back({"note",
                 Json::make_string("the rows are addresses and paths, never the token's bytes: "
                                   "this server binds and listens from the arguments and config "
                                   "file it was started with, so a row edited here rewrites the "
                                   "record, not the running server")});
  out = Json::make_object(std::move(top));
  return fleet::Result::success();
}

fleet::Result Store::config_set(const Json& body) {
  if (!body.is_object()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the body is not an object",
                               "send one row's name and its new value");
  }
  // The whole read-modify-write is one critical section: two asks at once must
  // not interleave into a lost update, and a reader must never see half a file.
  std::lock_guard<std::mutex> lk(mu_);
  if (body.members().empty())
    return fleet::Result::success();
  for (const auto& member : body.members()) {
    bool known = false;
    for (const Row& row : kRows) {
      if (member.key == row.name) {
        known = true;
        break;
      }
    }
    if (!known) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "\"" + member.key + "\" is not a row this server keeps",
          "the rows are " + row_names_joined());
    }
    if (!member.value.is_string()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "\"" + member.key + "\" is not a string",
                                 "send the row's new value as a string");
    }
    const std::string& value = member.value.as_string();
    if (value.find('\n') != std::string::npos || value.find('\r') != std::string::npos ||
        value.find('\0') != std::string::npos) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "\"" + member.key + "\" must be a single line",
          "a newline or NUL in a value would corrupt the env file");
    }
    if (value.size() > kMaxRowValueBytes) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "\"" + member.key + "\" is longer than " + std::to_string(kMaxRowValueBytes) + " bytes",
          "the row cap keeps a value a config row can carry");
    }
  }
  EnvRows env;
  std::string why;
  if (!read_env(d_.env_file, env, why))
    return fleet::Result::fail(
        fleet::Code::Internal, why,
        "the kept values stay as they were until the file is back within the cap");
  for (const auto& member : body.members()) {
    bool found = false;
    for (auto& row : env) {
      if (row.first == member.key) {
        row.second = member.value.as_string();
        found = true;
        break;
      }
    }
    if (!found)
      env.emplace_back(member.key, member.value.as_string());
  }
  std::error_code ec;
  if (d_.env_file.has_parent_path()) {
    std::filesystem::create_directories(d_.env_file.parent_path(), ec);
    if (ec) {
      return fleet::Result::fail(
          fleet::Code::Internal,
          "creating " + d_.env_file.parent_path().string() + ": " + ec.message(),
          "the kept values stay as they were until the directory exists");
    }
  }
  if (!write_env(d_.env_file, env)) {
    return fleet::Result::fail(
        fleet::Code::Internal, "writing " + d_.env_file.string() + " failed",
        "the kept values stay as they were until the file can be written");
  }
  return fleet::Result::success();
}

Json Store::service_doc() {
  std::vector<Json::Pair> m;
  m.push_back({"name", Json::make_string("fleet-control")});
  m.push_back({"installed", Json::make_bool(false)});
  m.push_back({"running", Json::make_bool(true)});
  m.push_back({"startup", Json::make_string("unknown")});
  // current_path() throws when the working directory is gone; the error_code
  // overload answers empty instead, and the panel already words an empty root.
  std::error_code ec;
  const std::filesystem::path cwd = std::filesystem::current_path(ec);
  m.push_back({"root", Json::make_string(ec ? std::string() : cwd.string())});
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

void serve_get(Store& store, const std::string& path, fleet::http::Response& res) {
  if (path == "/api/config") {
    Json doc;
    const fleet::Result r = store.config_doc(doc);
    if (!r.ok()) {
      answer_refusal(res, r);
      return;
    }
    answer_json(res, doc);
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
    Json doc;
    const fleet::Result d = store.config_doc(doc);
    if (!d.ok()) {
      answer_refusal(res, d);
      return;
    }
    answer_json(res, doc);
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
  // One pass over the table: each path registers once, carrying every verb the
  // table lists for it — the same list the 405 answer shows in its Allow header.
  std::vector<std::pair<std::string, std::string>> registered; // path -> allow list
  for (const DoorSpec& d : doors()) {
    bool listed = false;
    for (auto& entry : registered) {
      if (entry.first == d.path) {
        entry.second += ", ";
        entry.second += d.method;
        listed = true;
        break;
      }
    }
    if (!listed)
      registered.emplace_back(d.path, d.method);
  }
  for (const auto& [path, allow] : registered) {
    srv.route(path,
              [&store, path, allow](const fleet::http::Request& req, fleet::http::Response& res) {
                if (!allows(allow, req.method)) {
                  method_not_allowed(res, allow);
                  return;
                }
                if (req.method == "GET")
                  serve_get(store, path, res);
                else if (req.method == "POST")
                  serve_post(store, path, req, res);
                else
                  // Unreachable behind the Allow list while the table lists only
                  // GET/POST; a future verb must never fall into serve_post.
                  method_not_allowed(res, allow);
              });
  }
}

} // namespace fleet::configsvc