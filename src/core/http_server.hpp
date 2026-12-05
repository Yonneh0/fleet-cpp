#pragma once
// fleet-cpp HTTP server transport (v1). Linux/POSIX only — BSD sockets, std::thread.
// No new link libs: pthread is already on the fleet-test link line.
//
// Summary of contract (full rationale in notes.md):
//   * One request per accepted connection ("Connection: close" always sent).
//     No keep-alive, no chunked encoding, no pipelining in v1.
//   * Handler lifetime rule: req.body is a std::string_view into a
//     per-connection receive buffer owned by the worker thread and freed the
//     moment the connection closes. Handlers MUST copy anything they need out
//     of req.body (and out of any std::string in req) before returning.
//   * Configure (route/set_static_dir/set_pre_hook), then start(). A mutex makes late
//     configuration race-free, but configure-then-start is the intended use.

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Repo convention (verified by lead across sshx/config commits): global -Isrc,
// core headers included as core/... .
#include "core/honesty.hpp"  // fleet::Result, fleet::Code
#include "core/http.hpp"     // fleet::http::Request / Response / parse_request / ...

namespace fleet::httpsrv {

// Called exactly once per parsed request, on a worker thread.
// MUST copy out of req.body before returning (lifetime rule above).
// Exceptions escaping the handler are caught by the server and answered 500.
using Handler = std::function<void(const fleet::http::Request& req,
                                   fleet::http::Response& res)>;

// Pre-dispatch hook: invoked on EVERY parsed request, before the route table AND before
// the static-file fallback (and therefore before any handler sees the request — a hook
// rejection means no route ran, no static file was opened, and no handler parsed req.body).
// Generic on purpose: auth today, rate-limiting or logging tomorrow; the server attaches
// no meaning to the request beyond handing it over.
//   return nullopt  -> proceed with normal dispatch
//   return Response -> the server sends that Response verbatim and skips dispatch
// Called on the worker thread with req borrowed (same lifetime rule as Handler); it is
// copied out of the config and invoked WITHOUT config_mu_ held, so the hook may call
// route()/set_static_dir() without deadlocking. Exceptions escaping it are answered 500,
// like a throwing handler.
using PreHook = std::function<std::optional<fleet::http::Response>(
    const fleet::http::Request& req)>;

class Server {
 public:
  Server();
  ~Server();  // calls stop()

  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;
  Server(Server&&) = delete;
  Server& operator=(Server&&) = delete;

  // Exact-path dispatch (case-sensitive, path without query), checked before
  // the static-file fallback. First registration wins on duplicates.
  void route(std::string path_exact, Handler h);

  // Web root for the GET fallback. Default "web" (relative to process cwd).
  // Trailing '/' characters are trimmed.
  void set_static_dir(std::string dir);

  // Install the pre-dispatch hook (see PreHook). Last call wins; nullptr = no hook, i.e.
  // exactly the pre-hook behavior. Configure before start(); late installation is
  // race-free (config_mu_) but then which requests the hook sees is timing-dependent.
  void set_pre_hook(PreHook hook);

  // socket + SO_REUSEADDR + bind + listen, then spawn the accept thread.
  // port == 0 lets the OS pick; read it back via chosen_port().
  // Every failure (bind, listen, invalid bind_addr, already started) returns
  // Result::fail(...) with strerror detail — never a fake "ready".
  fleet::Result start(int port, const std::string& bind_addr = "127.0.0.1");

  // Actual listening port after a successful start (0 before / after stop).
  int chosen_port() const;

  // Workers still held in the registry: ones running, plus finished ones not yet reaped
  // (reaping happens on the next accepted connection, and in stop()). Observability /
  // test hook for the T5 reclamation contract: this stays O(1)-small while a server runs,
  // it does not grow with the number of requests served. 0 before start and after stop.
  // NOT callable from a route handler or from the pre-dispatch hook: the accept path joins
  // finished workers while holding the lock this takes, so a worker asking for its own
  // registry could block the join that is waiting for it.
  std::size_t worker_thread_count() const;

  // Idempotent; safe to call from any thread. Sets the closing flag, zeroes chosen_port_
  // (that is what makes the "0 after stop" above true), shutdown(SHUT_RDWR)+close of the
  // listen fd, joins the accept thread, then joins every worker thread and empties the
  // registry. Documented worst-case latency: ~5 s (the
  // per-connection SO_RCVTIMEO total budget; see notes.md).
  void stop();

 private:
  void accept_loop();
  void handle_connection(int fd);
  void dispatch(const fleet::http::Request& req, fleet::http::Response& res);
  void serve_static(std::string_view url_path, fleet::http::Response& res);

  // Lifecycle state (guarded by mu_).
  std::mutex mu_;
  int listen_fd_ = -1;
  bool started_ = false;
  std::thread accept_thread_;
  std::atomic<int> chosen_port_{0};
  std::atomic<bool> closing_{false};

  // Configuration (guarded by config_mu_).
  std::mutex config_mu_;
  std::vector<std::pair<std::string, Handler>> routes_;
  std::string static_dir_ = "web";
  PreHook pre_hook_;

  // One registry entry per accepted connection. `done` is set by the worker itself when
  // handle_connection returns (also on unwind), which is what lets the accept path join
  // finished threads instead of keeping them joinable forever (audit T5).
  struct Worker {
    std::thread t;
    std::shared_ptr<std::atomic<bool>> done;
  };

  // Worker threads (guarded by workers_mu_); reaped by accept_loop while it registers a
  // new worker, and drained — every entry, joined — by stop().
  // mutable: worker_thread_count() is a const observer that has to take this lock.
  mutable std::mutex workers_mu_;
  std::vector<Worker> workers_;
};

}  // namespace fleet::httpsrv
