// configsvc.hpp — the settings doors the restored chrome (web/config.js) asks:
// GET/POST /api/config over a small env file, GET/POST /api/service which this
// build ANSWERS HONESTLY (it is started from a shell and installs nothing into
// the machine's manager), and GET /api/webui/expand which states where the pages
// served come from. Same law as every other server here: a table of names, one
// wiring pass, and a refusal in words wherever the machine cannot do the thing.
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
  // boot's own facts. `options` rows carry name/value/secret/live.
  Json config_doc();
  // Apply one row's new value to the env file; the document after the write is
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
  mutable std::mutex mu_;
};

struct DoorSpec {
  const char* path;
  const char* method;
};
const std::vector<DoorSpec>& doors();

void register_doors(fleet::httpsrv::Server& srv, Store& store);

} // namespace fleet::configsvc

#endif // FLEET_CONFIGSVC_HPP