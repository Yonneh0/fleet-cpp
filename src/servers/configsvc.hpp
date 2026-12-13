// configsvc.hpp — the settings doors the config panel (web/config.js) asks:
// GET/POST /api/config over the .env file, GET/POST /api/service (a build
// started from a shell answers the machine-manager question honestly), and
// GET /api/webui/expand, which says where the served pages come from.
#ifndef FLEET_CONFIGSVC_HPP
#define FLEET_CONFIGSVC_HPP

#include "core/honesty.hpp"
#include "core/json.hpp"

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace fleet::httpsrv {
class Server;
}

namespace fleet::configsvc {

struct Store {
  struct Defaults {
    std::filesystem::path env_file; // where kept values live
    std::string bind;               // what this boot was asked to bind
    std::string port;               // what this boot was asked to listen on
    std::string config;             // the config file this boot reads
    std::string token_file;         // where the gate reads the bearer from
    std::string webui_dir;          // the directory the pages are served from
  };

  explicit Store(Defaults d);

  // The whole document GET answers and POST returns: kept values over the
  // boot's own facts. Every row carries name/value/live; a row changed here
  // rewrites the record — never the running server. An env file over the read
  // cap is refused in words (`out` stays untouched), never answered as a
  // document.
  fleet::Result config_doc(Json& out);
  // Apply the body's rows to the env file; the document after the write is
  // what GET (and the POST answer) carry.
  fleet::Result config_set(const Json& body);
  // The machine's own-doing document: installed=false is the truth of a build
  // started from a shell; every POST is the same honest refusal.
  Json service_doc();
  fleet::Result service_act(const Json& body);
  // Where the pages served come from: outside=true, because this build serves
  // web/ from disk, never from inside itself.
  Json webui_doc();

  const std::filesystem::path& env_file() const { return d_.env_file; }

private:
  Defaults d_;
  // mu_ serializes asks inside THIS process only. The env file assumes a single
  // writer: two daemons on one studio root would race on it. One daemon per root
  // is the deployment shape; if shared roots ever become real, the file needs a
  // lock, not a bigger mutex.
  std::mutex mu_;
};

struct DoorSpec {
  const char* path;
  const char* method;
};
const std::vector<DoorSpec>& doors();

void register_doors(fleet::httpsrv::Server& srv, Store& store);

} // namespace fleet::configsvc

#endif // FLEET_CONFIGSVC_HPP
