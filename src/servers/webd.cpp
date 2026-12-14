// webd — the daemon that hosts the project studio's doors and the web/ pages those
// doors were written for. Linux/POSIX first, Windows carried by the console handler. One process,
// one port (the memoryd shape, memoryd.cpp:36: "THIS TU is wiring only: argv, config, token,
// signals, routes. main() lives here").
//
// WHY THIS TU EXISTS, STATED AS THE CORRECTION IT IS. Until this file the project
// doors had been compiled, gated and pinned 808 times and had NEVER been hosted by a
// process: `control_server.cpp` registers seven routes and none of them are
// `/api/project/*`, so "implemented, awaiting a host" was an over-claim — the surface
// was unreachable by a browser, which is the only audience a page has. This TU does
// not add a door, change a door, or fix a page: it makes what is already pinned
// REACHABLE. Live is the word; done is not. What becomes witnessable, and what still
// has no pins, is written into the run report, not into this comment.
//
// THE GITCORE LINK STEP IS TAKEN HERE, ON PURPOSE. Makefile:72-74 says it in front
// of everyone: "NO DAEMON LINKED ANY GITCORE OBJECT — that sentence stood until fleet-webd".
// projectsvc.cpp calls `gc::` throughout (the alias at projectsvc.cpp:165), so the
// first daemon to host those doors takes that step whether it means to or not. The
// choice was to take it in the open or to let P16-D land it as a side effect of a
// door table; the lead ruled the former (2026-12-04), so: this is
// that move, it is the same dependency P16-D would have paid, and it arrives where
// the result is visible. It carries the zstd set with it — $(ZSTD_DEPS)/$(ZSTD_DEFS)/
// $(ZSTD_INC) and $(LIBS) whole — because the fleet-test link line (Makefile:83-88)
// is the measured proof of the input set that gitcore needs.
//
// WHAT IS DELIBERATELY NOT HERE: `imagesvc::register_doors` is NOT called, so
// `/api/image*` has no route in this process. Not an oversight and not a stub —
// hosting those doors means constructing imagesvc's Store AND its Engine, which drags
// the ggml/models surface into a daemon whose whole job is to make something
// witnessable (the lead's staging ruling, 2026-12-04). The reason this is HONEST
// rather than merely incomplete is the studio's own law, stated in the service header
// it came from (projectsvc.hpp:121-123, "NAME THE MISSING DOOR OUT LOUD, in the page
// and in the door list. An empty space reads as a broken machine; a sentence reads as
// a known state"): an unregistered door answers the server's unrouted 404, and the
// sentence owed for that is `the machine has not been given a door to answer here yet`
// — a studio page would render it; none ships yet. So a project-only
// webd states the sentence itself, and the image half joins when its
// engine wiring is real. The sentence is printed to stderr at startup below, so
// the operator does not have to open a browser to learn the scope of this daemon.
//
// SECURITY STATE, PLAINLY (the fleet law: "All servers bind LAN-only, Bearer-token
// auth from 0600 config. Logging to stderr only."). `token_file` in the config turns
// auth ON. The file is stat'd and read BEFORE anything binds and any refusal is
// fatal (exit 1, nothing unwound) — the fail-closed policy lives in `fleet::auth` and
// is REUSED, never forked (auth.hpp:27-33: "A core module REFUSES; the process that
// owns the endpoints DECIDES to die"). With no `token_file` the unauthenticated mode
// is ANNOUNCED, never assumed (memoryd.cpp:438-441 precedent).
//
// ZERO POLICY BYTES IN THIS TU. Every project door path already begins
// `/api/project/`, so the gate's own PREFIX clause covers all fourteen of them
// (core/auth.cpp:187-191, `path.rfind("/api/", 0) == 0`). This is the case memoryd
// does NOT have — memoryd's endpoints are `/status` and `/ingest`, so it installs a
// PATH MAP into its hook (memoryd.cpp:514-526). webd installs the bare
// `auth::pre_hook(token)` and needs no map at all. Static pages stay open by the same
// predicate, which is the shipped control-board shape: the HTML has to load before the
// browser can ask for a credential, and the page HTML carries no secrets.
//
// BIND, WITH NO NEW IDIOM. Compiled default `127.0.0.1` (memoryd.cpp:80, OQ-01
// RULED); `--bind <ip>` is the escape hatch and a wider bind is LOUD on stderr
// (memoryd.cpp:551-555). There is no `FLEET_WEBD_*` env var and none will be invented:
// memoryd's ratified mode is "argv --config only, zero getenv" (memoryd.cpp:408-411),
// so an env knob would be a fourth idiom in a fleet whose recurring defect is exactly
// that. Port default **9122**, ratified by the lead 2026-12-04 as
// the third of the series: fleet-control 9120 (control_server.cpp:105), memoryd 9121
// (memoryd.cpp:95), webd 9122.
//
// CONFIG: `config/webd.toml` (RULED 2026-12-04, following memoryd's config
// pattern), reached by argv ONLY. Strict mode (a) absolute fail-closed — one unknown
// key refuses startup (memoryd_svc.cpp:181-204 precedent — the strict-config law).
//
// main() LAW: this TU is NEVER a fleet-test input (the control precedent
// Makefile:14-15, restated for memoryd at :16-19). `src/servers/` sits outside both
// wildcards (:7-8), so the daemon names its inputs explicitly — as a var, in the
// prereqs AND in the link line, because missing any one of the three is the
// silent-absence trap the Makefile itself names at :10-12. The Makefile landed it:
// `WEBD_SRC` is defined at :152 and named in the prereqs (:154), link (:158) and .PHONY (:162).
//
// Build (the single-line style every fleet link uses; the input set below is what the
// Makefile rule encodes — gitcore + zstd are the two sets a project-door host adds):
//   g++ -std=c++23 -O2 -Wall -Wextra -pthread -Isrc src/servers/webd.cpp
//       src/servers/projectsvc.cpp src/core/[every .cpp except test.cpp]
//       src/gitcore/[every .cpp] third_party/zstd/[the decompressor subset]
//       -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM -Ithird_party/zstd/lib
//       -lssh2 -lssl -lcrypto -o build/fleet-webd

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <atomic>
#include <chrono>
#include <thread>
#include <windows.h> // the console ctrl handler: Windows' road for the stop signals
#else
#include <pthread.h> // pthread_sigmask — included explicitly, not inherited transitively
#endif

#include "core/auth.hpp"          // fleet::auth — THE one token policy (OQ-17 RULED: REUSE)
#include "core/honesty.hpp"       // fleet::Result, fleet::Code
#include "core/http.hpp"          // fleet::http::{Request, Response}
#include "core/http_server.hpp"   // fleet::httpsrv::Server
#include "core/toml.hpp"          // fleet::Toml — the strict config subset (toml.hpp:12-18)
#include "core/version.hpp"       // fleet::version — the version law (src/core/version.hpp)
#include "servers/projectsvc.hpp" // fleet::projsvc::{Store, register_doors, doors}

namespace {

using fleet::Code;
using fleet::Result;
using fleet::Toml;
using fleet::TomlErr;
using fleet::TomlValue;

constexpr const char* kDefaultConfig = "config/webd.toml";
constexpr int kDefaultPort = 9122; // OQ-C1 RULED 2026-12-04: 9120 control, 9121 memoryd, 9122 webd
constexpr const char* kDefaultBind = "127.0.0.1"; // NOT "0.0.0.0" — see the header block
constexpr const char* kDefaultStaticDir = "web";  // http_server.hpp:67-69 default, same literal

// ---- argv -----------------------------------------------------------------
// Four flags and nothing else (--config / --port / --bind / --log). An unknown flag
// is a refusal: a typo must not silently run with defaults (memoryd.cpp:105-107,
// same law as control). No environment variable is read anywhere in this TU.
struct Options {
  std::string config = kDefaultConfig;
  int port = kDefaultPort;
  std::string bind = kDefaultBind;
  std::string log; // optional: append every diagnostic here (see main step 0)
  bool help = false;
  std::string err; // non-empty = refusal; main prints it to stderr and exits 1
};

bool parse_port(const std::string& text, int& out) {
  if (text.empty() || text.size() > 5)
    return false;
  int v = 0;
  for (const char c : text) {
    if (c < '0' || c > '9')
      return false;
    v = v * 10 + (c - '0');
  }
  if (v < 1 || v > 65535)
    return false;
  out = v;
  return true;
}

// --config <path> | --config=<path>, same for --port/--bind/--log.
Options parse_args(int argc, char** argv) {
  Options o;
  auto need_value = [&o, argc, argv](const char* flag, const char* inline_val, int& i,
                                     std::string& dst) {
    if (inline_val != nullptr) {
      dst = inline_val;
      return true;
    }
    if (i + 1 >= argc) {
      o.err = std::string(flag) + " needs a value";
      return false;
    }
    dst = argv[++i];
    return true;
  };

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const char* inline_val = nullptr;
    const std::size_t eq = a.find('=');
    std::string name = a;
    if (eq != std::string::npos) {
      name = a.substr(0, eq);
      inline_val = a.c_str() + eq + 1;
    }
    if (name == "--help" || name == "-h") {
      o.help = true;
      continue;
    }
    if (name == "--config") {
      if (!need_value("--config", inline_val, i, o.config))
        return o;
      continue;
    }
    if (name == "--log") {
      if (!need_value("--log", inline_val, i, o.log))
        return o;
      continue;
    }
    if (name == "--bind") {
      if (!need_value("--bind", inline_val, i, o.bind))
        return o;
      continue;
    }
    if (name == "--port") {
      std::string v;
      if (!need_value("--port", inline_val, i, v))
        return o;
      if (!parse_port(v, o.port)) {
        o.err = "--port \"" + v + "\" is not a TCP port in 1..65535";
        return o;
      }
      continue;
    }
    o.err = "unknown argument \"" + a + "\"";
    return o;
  }
  return o;
}

void print_usage(std::FILE* to) {
  std::fprintf(
      to,
      "usage: fleet-webd [--config <toml>] [--port <int>] [--bind <ip>] [--log <path>]\n"
      "  --config  webd config TOML   (default %s)\n"
      "  --port    listen port        (default %d)\n"
      "  --bind    listen address     (default %s; wider ONLY with a token in place)\n"
      "  --log     append stderr here (unbuffered; a startup refusal is captured too)\n"
      "  runs the PROJECT doors only — /api/image* has no door here (see webd.cpp header)\n",
      kDefaultConfig, kDefaultPort, kDefaultBind);
}

// ---- file read (memoryd.cpp:175-188 precedent; internal linkage, byte-identical,
// ODR-safe — the duplication is the ratified shape, not an accident) ----------
std::string read_file(const std::string& path, std::string& err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    err = "cannot open \"" + path + "\": " + std::strerror(errno);
    return {};
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) {
    err = "cannot read \"" + path + "\"";
    return {};
  }
  return std::move(ss).str();
}

// ---- config ---------------------------------------------------------------
// Three keys, strict mode (a): ANY other key refuses startup, before bind.
struct WebdConfig {
  std::string registry;   // required — the project table (projectsvc.hpp:170-172 Store::Paths)
  std::string static_dir; // optional — the web root; default "web"
  std::string token_file; // optional — empty = announced unauthenticated mode
};

// Fills a candidate and commits on success only (memoryd_svc.cpp:205's strong-
// guarantee shape). Every refusal names the key it is refusing.
Result load_config(std::string_view toml_text, WebdConfig& out, std::string& human_err) {
  human_err.clear();
  TomlErr terr;
  const auto doc = Toml::parse(toml_text, &terr);
  if (!doc.has_value()) {
    human_err = "config: TOML parse error at line " + std::to_string(terr.line) + ", col " +
                std::to_string(terr.col) + ": " + terr.message;
    return Result::fail(Code::BadArgs, human_err,
                        "fix the config file; fleet-webd refuses to start on a parse error");
  }
  static constexpr std::string_view kKeys[] = {"registry", "static_dir", "token_file"};
  const TomlValue& root = doc->root();
  for (const auto& kv : root.entries()) {
    bool known = false;
    for (std::string_view k : kKeys) {
      if (kv.first == k) {
        known = true;
        break;
      }
    }
    if (!known) {
      human_err = "config: unknown key \"" + kv.first + "\"";
      return Result::fail(Code::BadArgs, human_err, "known keys: registry, static_dir, token_file");
    }
  }
  WebdConfig cand;
  cand.static_dir = kDefaultStaticDir;
  auto get_str = [&human_err, &root](std::string_view key, bool required,
                                     std::string& dst) -> bool {
    const TomlValue* v = root.find(key);
    if (v == nullptr) {
      if (required) {
        human_err = "config: required key \"" + std::string(key) + "\" is missing";
        return false;
      }
      return true;
    }
    if (!v->is_string()) {
      human_err = "config: key \"" + std::string(key) + "\" must be a string";
      return false;
    }
    if (v->str.empty()) {
      // An empty static_dir would make the GET fallback relative to nothing; an
      // empty registry is the same trap one level up. Absent = default, empty = a
      // typo, and a typo is refused (mode (a) law).
      human_err = "config: key \"" + std::string(key) + "\" is empty";
      return false;
    }
    dst = v->str;
    return true;
  };
  if (!get_str("registry", /*required=*/true, cand.registry)) {
    return Result::fail(Code::BadArgs, human_err,
                        "registry = the path of the project table, e.g. "
                        "\"/home/yonneh/.fleet/projects.json\" (state lives outside the repo "
                        "on purpose: a registry in the tree would dirty git status per add)");
  }
  if (!get_str("static_dir", /*required=*/false, cand.static_dir) ||
      !get_str("token_file", /*required=*/false, cand.token_file)) {
    return Result::fail(Code::BadArgs, human_err,
                        "static_dir defaults to \"web\"; token_file is optional and its "
                        "absence is announced, never assumed");
  }
  out = std::move(cand);
  return Result::success();
}

// One print site for a refusal, so a message, its detail and its hint cannot be
// half-emitted (memoryd.cpp:462-467 precedent).
void print_refusal(const Result& r) {
  std::fprintf(stderr, "webd: %s", r.message.c_str());
  if (!r.detail.empty())
    std::fprintf(stderr, ": %s", r.detail.c_str());
  if (!r.hint.empty())
    std::fprintf(stderr, " — hint: %s", r.hint.c_str());
  std::fprintf(stderr, "\n");
}

} // namespace

#ifdef _WIN32
namespace {
// Windows has no sigwait: the console handler flips this and main sleeps until it
// turns. The graceful-stop road is the same road; only the currency differs.
std::atomic<bool> g_stop{false};
BOOL WINAPI console_ctrl_handler(DWORD type) {
  switch (type) {
  case CTRL_C_EVENT:
  case CTRL_BREAK_EVENT:
  case CTRL_CLOSE_EVENT:
  case CTRL_LOGOFF_EVENT:
  case CTRL_SHUTDOWN_EVENT:
    g_stop.store(true);
    return TRUE;
  default:
    return FALSE;
  }
}
} // namespace
#endif

int main(int argc, char** argv) {
  const Options o = parse_args(argc, argv);
  if (!o.err.empty()) {
    std::fprintf(stderr, "webd: %s\n", o.err.c_str());
    print_usage(stderr);
    return 1;
  }
  if (o.help) {
    print_usage(stderr); // stderr on purpose: the "zero non-JSON stdout" law
    return 0;
  }

  // 0. Optional log, opened BEFORE any diagnostic so a refusal is captured too
  // (memoryd.cpp:386-406 — including the reason: one handle, stderr only, because
  // two FILE* on one file each track their own offset and overwrite each other;
  // measured there as "memormemoryd: listening"). Fail-closed on open failure.
  if (!o.log.empty()) {
    if (std::freopen(o.log.c_str(), "a", stderr) == nullptr) {
      std::fprintf(stderr,
                   "webd: cannot open --log \"%s\"; refusing to start with output "
                   "going nowhere\n",
                   o.log.c_str());
      return 1;
    }
    setvbuf(stderr, nullptr, _IONBF, 0);
  }

  // The version law (src/core/version.hpp): the host states the commit it
  // stands on and the moment of its build, after the log is opened.
  std::fprintf(stderr, "webd: version %s\n", fleet::version::version_string().c_str());

  // 1. Config, read and parsed before anything exists that could need unwinding.
  std::string err;
  const std::string text = read_file(o.config, err);
  if (!err.empty()) {
    std::fprintf(stderr, "webd: %s\n", err.c_str());
    return 1;
  }
  WebdConfig cfg;
  std::string human_err;
  if (const Result r = load_config(text, cfg, human_err); !r.ok()) {
    std::fprintf(stderr, "webd: %s\n", human_err.c_str());
    if (!r.hint.empty())
      std::fprintf(stderr, "webd: hint: %s\n", r.hint.c_str());
    return 1;
  }

  // 1b. The token BEFORE the bind (memoryd.cpp:426-442 precedent; auth.hpp:27-33
  // honesty law: the core refuses, this process decides to die).
  std::string token; // outlives the server: declared before it, and srv.stop() joins
                     // every worker before main's locals unwind
  if (!cfg.token_file.empty()) {
    fleet::auth::LoadResult lr = fleet::auth::load_token(cfg.token_file);
    if (!lr.ok) {
      std::fprintf(stderr, "webd: %s\n", lr.message.c_str());
      return 1;
    }
    token = std::move(lr.token); // not const: this is a move, not a copy dressed as one
  } else {
    std::fprintf(stderr, "webd: NO TOKEN - every /api/project/* door is unauthenticated "
                         "(set token_file in the config)\n");
  }

  // 2. Signals, before any thread exists so every httpsrv worker inherits both
  // decisions (memoryd.cpp:444-456, verbatim policy): SIGPIPE ignored (httpsrv sends
  // MSG_NOSIGNAL; this is the belt), SIGINT/SIGTERM blocked so sigwait() in main is
  // the only place they can land.
#ifdef _WIN32
  // MSVC's signal.h carries no SIGPIPE: Windows sockets surface a closed pipe as
  // WSAEPIPE and httpsrv sends MSG_NOSIGNAL on both roads, so there is nothing to
  // ignore here. The POSIX road keeps the belt.
#else
  std::signal(SIGPIPE, SIG_IGN);
#endif
#ifndef _WIN32
  sigset_t blocked;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGINT);
  sigaddset(&blocked, SIGTERM);
  if (pthread_sigmask(SIG_BLOCK, &blocked, nullptr) != 0) {
    std::fprintf(stderr, "webd: cannot block SIGINT/SIGTERM: %s\n", std::strerror(errno));
    return 1;
  }
#else
  if (!SetConsoleCtrlHandler(console_ctrl_handler, TRUE)) {
    std::fprintf(stderr, "webd: cannot install the console handler: %lu\n", GetLastError());
  }
#endif

  // 3. The store, then the server. Order matters and is the whole lifetime rule:
  // register_doors captures the Store BY REFERENCE (projectsvc.cpp:10666,
  // `[&store, path, verbs]`), so the Store must be constructed before the Server and
  // must outlive it — which is exactly what srv.stop() joining every worker guarantees.
  fleet::projsvc::Store::Paths paths; // the one knob the store is built from
  paths.registry = std::filesystem::path(cfg.registry);
  fleet::projsvc::Store store(paths);

  fleet::httpsrv::Server srv;
  fleet::projsvc::register_doors(srv, store); // 14 routes from doors(); no literals here
  srv.set_static_dir(cfg.static_dir);

  // The gate: REUSE, not a fork (auth.hpp:5-6 drift law). No path map, because every
  // door already carries the gate's own "/api/" prefix (core/auth.cpp:187-191) —
  // unlike memoryd, which needs one for /status and /ingest (memoryd.cpp:514-526).
  // NO token → NO hook installed at all (auth.hpp:92-93).
  if (!token.empty()) {
    srv.set_pre_hook(fleet::auth::pre_hook(token)); // token copied into the closure
  }

  if (const Result r = srv.start(o.port, o.bind); !r.ok()) {
    print_refusal(r);
    return 1;
  }

  // The census is PRINTED FROM THE TABLE, not from a constant, so the line the
  // operator reads cannot drift away from what the daemon actually registered.
  // doors() is the contract — declared in projectsvc.hpp, defined in projectsvc.cpp,
  // 14 entries: 7 GET and 7 POST. No line range is quoted here on purpose: the file
  // is over three thousand lines and shifts under every edit, while the symbol does not.
  std::size_t gets = 0;
  std::size_t posts = 0;
  for (const fleet::projsvc::DoorSpec& d : fleet::projsvc::doors()) {
    if (std::string_view(d.method) == "GET")
      ++gets;
    else
      ++posts;
  }
  std::fprintf(stderr,
               "webd: listening on %s:%d — %zu project doors registered (%zu GET / %zu POST), "
               "static root %s (config=%s registry=%s)\n",
               o.bind.c_str(), srv.chosen_port(), fleet::projsvc::doors().size(), gets, posts,
               cfg.static_dir.c_str(), o.config.c_str(), cfg.registry.c_str());
  if (!token.empty()) {
    // The path, never the secret (memoryd.cpp:540-547 precedent).
    std::fprintf(stderr,
                 "webd: token auth ACTIVE for the /api/ prefix — every project door "
                 "(token_file=%s)\n",
                 cfg.token_file.c_str());
  }
  // The scope, said out loud, in the daemon's own voice — the same law the doors
  // follow in the page (projectsvc.hpp:112-118). A missing door named at boot beats
  // a missing door discovered by a 404.
  std::fprintf(stderr, "webd: IMAGE DOORS NOT REGISTERED — /api/image* answers 404; this "
                       "build ships no image page (the engine wiring lands separately; "
                       "see webd.cpp header)\n");
  const char* const auth_state = token.empty()
                                     ? "NO TOKEN - every /api/project/* door unauthenticated"
                                     : "Bearer token in force for the /api/ prefix";
  if (o.bind != "127.0.0.1" && o.bind != "0.0.0.0") {
    std::fprintf(stderr, "webd: bound to %s — reachable from that segment, %s\n", o.bind.c_str(),
                 auth_state);
  } else if (o.bind == "0.0.0.0") {
    std::fprintf(stderr, "webd: bound to every interface, %s\n", auth_state);
  }

  // 4. Wait for a signal, then stop the server (joins its workers, ≤~5 s documented
  // worst case, http_server.hpp:94-99). A failed wait still shuts down cleanly and
  // exits 0 — nothing here may claim a result it did not observe.
#ifdef _WIN32
  while (!g_stop.load())
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  std::fprintf(stderr, "webd: stop sign received, shutting down\n");
#else
  int sig = 0;
  const int sw = sigwait(&blocked, &sig);
  if (sw != 0) {
    std::fprintf(stderr, "webd: sigwait failed: %s\n", std::strerror(sw));
  } else {
    std::fprintf(stderr, "webd: signal %d received, shutting down\n", sig);
  }
#endif
  srv.stop();
  std::fprintf(stderr, "webd: stopped\n");
  return 0;
}
