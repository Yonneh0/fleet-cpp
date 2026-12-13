// fleet-cpp HTTP server transport implementation (v1). Linux/POSIX; X1/Windows builds
// route through the win_posix.hpp compat layer (fleet::net) and link -lws2_32.
// Pure libc/Winsock sockets + std::thread; no other new link libraries.
#include "core/http_server.hpp"
#include "core/compat/win_posix.hpp"

// X1/Windows: these POSIX headers do not exist there. win_posix.hpp (above) already
// pulls in winsock2.h/ws2tcpip.h, which supply every symbol they would (socket/bind/
// listen/accept/setsockopt/sockaddr_in/htons/ntohs/inet_pton); fleet::net wraps the
// rest. Linux-neutral: _WIN32 is never defined on Linux, so the includes are used
// exactly as before there. X1 round-trip verified 2026-12-05 (bind+accept+parse+route+
// respond PASS with only this guard applied).
#ifndef _WIN32
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring> // std::strerror
#include <exception>
#include <fstream>
#include <memory> // std::make_shared (worker completion flags)
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace fleet::httpsrv {
namespace {

// Mirrors fleet::http::parse_request defaults (core/http.hpp).
constexpr size_t kMaxHeaderBytes = 16 * 1024;
constexpr size_t kMaxBodyBytes = 1024 * 1024;
// The git doors' rung (SPEC.md#project-studio, request-bodies-stream-to-disk):
// a /git/ request body may run to 512 MiB while every other door keeps the
// kMaxBodyBytes rung above — the git doors bypass the JSON body cap
// additively, so no other door's limit moves. The twin the git doors stand
// themselves is gitcore's kGitDoorBodyCapBytes (src/gitcore/serve.cpp); the
// two must agree or the wire and the door refuse at different widths.
constexpr size_t kGitMaxBodyBytes = 512ull * 1024ull * 1024ull;
// The receive buffer's ceiling is dynamic: the widest rung the request stands
// on, picked by body_rung() below and handed to parse_request per iteration.
constexpr int kListenBacklog = 64;
constexpr auto kConnBudget = std::chrono::seconds(5);

// Sets SO_RCVTIMEO to d (floored at 1 ms). Returns false on setsockopt error —
// callers must NOT proceed to a blocking recv without the timeout, or stop()
// could hang forever.
bool set_recv_timeout(int fd, std::chrono::steady_clock::duration d) {
  auto us = std::chrono::duration_cast<std::chrono::microseconds>(d);
  if (us.count() < 1000)
    us = std::chrono::microseconds(1000);
  struct timeval tv{}; // spelled with the tag for clarity; struct timeval is the elaborated type
                       // specifier and always names the type -- the bare tag also works in C++ once
                       // declared, so this is style, not a fix.
  tv.tv_sec = static_cast<time_t>(us.count() / 1000000);
  tv.tv_usec = static_cast<suseconds_t>(us.count() % 1000000);
  return fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0;
}

// Send everything or fail. MSG_NOSIGNAL on every send: without it a client
// disconnect raises SIGPIPE and kills the whole process.
bool send_all(int fd, std::string_view data) {
  size_t off = 0;
  while (off < data.size()) {
    const ssize_t n = fleet::net::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
    if (n > 0) {
      off += static_cast<size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR)
      continue;
    return false; // EPIPE/ECONNRESET etc: client is gone; v1 closes quietly.
  }
  return true;
}

// Minimal static error response. err.message is deliberately never echoed to
// the client — it can contain arbitrary bytes from the wire.
// 408 has no entry in the repo reason table (lead ruling): set the phrase
// explicitly here; http.cpp must not be touched.
fleet::http::Response make_error_response(int status) {
  fleet::http::Response r;
  r.status = status;
  if (status == 408) {
    r.reason = "Request Timeout";
    r.body = "408 Request Timeout\n";
  } else {
    const char* phrase = fleet::http::reason_phrase(status); // core/http.hpp
    r.body = std::to_string(status) + " " + (phrase ? phrase : "Error") + "\n";
  }
  r.set_header("Content-Type", "text/plain; charset=utf-8"); // core/http.hpp
  return r;
}

// Extension after the last '.' in the final path segment (empty if none).
std::string_view extension_of(std::string_view name) {
  const auto slash = name.find_last_of('/');
  const std::string_view base = slash == std::string_view::npos ? name : name.substr(slash + 1);
  const auto dot = base.find_last_of('.');
  if (dot == std::string_view::npos || dot + 1 >= base.size())
    return {};
  return base.substr(dot + 1);
}

// The body rung a request stands on: the git doors carry the git rung
// (SPEC.md#project-studio — request bodies under /git/ stream at the wider
// cap), every other door the general rung. Decided from the request line once
// the head stands in the buffer; before the head is complete no body byte has
// been asked for, and the general rung governs (the head cap bounds what is
// read meanwhile).
size_t body_rung(std::string_view buf) {
  const size_t head_end = buf.find("\r\n\r\n");
  if (head_end == std::string_view::npos)
    return kMaxBodyBytes;
  const size_t line_end = buf.find("\r\n");
  if (line_end == std::string_view::npos || line_end > head_end)
    return kMaxBodyBytes;
  const size_t sp1 = buf.find(' '); // the end of the method
  if (sp1 == std::string_view::npos || sp1 >= line_end)
    return kMaxBodyBytes;
  const size_t sp2 = buf.find(' ', sp1 + 1); // the end of the target
  const size_t target_end = (sp2 != std::string_view::npos && sp2 < line_end) ? sp2 : line_end;
  const std::string_view target = buf.substr(sp1 + 1, target_end - (sp1 + 1));
  if (target.rfind("/git/", 0) == 0)
    return kGitMaxBodyBytes;
  return kMaxBodyBytes;
}

// The git doors' over-cap answer: the house quartet (code/message/detail/hint)
// at 413, in the same words the git doors themselves refuse with
// (fleet::Code::PayloadTooLarge, src/gitcore/serve.cpp) — a body over the rung
// hears one voice whether the transport or the door answers it. The words are
// fixed (no wire byte enters them), so they stand here as literals.
fleet::http::Response git_body_too_large_response() {
  fleet::http::Response r;
  r.status = 413;
  r.set_header("Content-Type", "application/json");
  r.body = "{\"code\":\"PAYLOAD_TOO_LARGE\","
           "\"message\":\"the body of this ask is over the git doors' cap: 512 MiB\","
           "\"detail\":\"\","
           "\"hint\":\"send a push whose body stands under the cap, or split the history\"}";
  return r;
}

// Hard stop for the drain after a refusal: however large the declaration, one
// refusal may cost no more than this many discarded bytes.
constexpr size_t kRefusalDrainBytes = 64ull * 1024ull * 1024ull;

// After a 413, let the peer hear it. An over-cap ask leaves its body in flight
// while this side answers and closes; a close with the body still coming
// resets the peer's write, and the composed refusal dies unread — measured on
// the Linux gate (gwire, a_non_git_door_still_refuses_over_its_own_cap) and
// re-measured here with a trickle client: the first 64 KiB lands, then the
// write aborts (WSAECONNABORTED) and not one byte of the 413 arrives. So
// answer first, then drain the peer's declared remainder before the close.
// The drain is discard-only — every byte read dies in the chunk below,
// nothing is stored — and bounded three ways: by the declared Content-Length
// itself, by kRefusalDrainBytes against a lying declaration, and by the
// connection's remaining budget. A peer that stops feeding simply meets the
// deadline.
void drain_after_refusal(int fd, const std::string& buf,
                         std::chrono::steady_clock::time_point deadline) {
  const size_t head_end = buf.find("\r\n\r\n");
  if (head_end == std::string_view::npos)
    return;                // no complete head: nothing declared to drain
  long long declared = -1; // Content-Length, case-insensitive, head lines only
  size_t pos = 0;
  while (pos < head_end) {
    size_t line_end = buf.find('\n', pos);
    if (line_end == std::string_view::npos || line_end > head_end)
      line_end = head_end;
    std::string_view line(buf.data() + pos, line_end - pos);
    while (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    const size_t colon = line.find(':');
    if (colon != std::string_view::npos) {
      const std::string_view name = line.substr(0, colon);
      static const char want[] = "content-length";
      bool is_cl = name.size() == sizeof(want) - 1;
      for (size_t i = 0; is_cl && i < name.size(); ++i) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
        is_cl = (c == want[i]);
      }
      if (is_cl) {
        std::string_view val = line.substr(colon + 1);
        while (!val.empty() && val.front() == ' ')
          val.remove_prefix(1);
        long long v = 0;
        bool ok = !val.empty();
        for (const char c : val) {
          if (c < '0' || c > '9') {
            ok = false;
            break;
          }
          v = v * 10 + (c - '0');
          if (v > 1LL << 40) { // absurd width: treat as undeclared
            ok = false;
            break;
          }
        }
        if (ok)
          declared = v;
      }
    }
    pos = line_end + 1;
  }
  if (declared <= 0)
    return; // nothing declared: nothing to drain
  const size_t buffered = buf.size() > head_end + 4 ? buf.size() - (head_end + 4) : 0;
  if (static_cast<long long>(buffered) >= declared)
    return; // the whole body already stands in the buffer
  size_t left = static_cast<size_t>(declared) - buffered;
  if (left > kRefusalDrainBytes)
    left = kRefusalDrainBytes;
  char chunk[16384];
  for (;;) {
    const auto now = std::chrono::steady_clock::now();
    if (left == 0 || now >= deadline)
      break;
    if (!set_recv_timeout(fd, deadline - now))
      break; // cannot guarantee the bound
    const ssize_t n = fleet::net::recv(fd, chunk, sizeof chunk, 0);
    if (n > 0) {
      const size_t take = static_cast<size_t>(n) < left ? static_cast<size_t>(n) : left;
      left -= take; // the bytes are discarded, never stored
      continue;
    }
    if (n == 0)
      break; // the peer finished first
    const int e = errno;
    if (e == EINTR)
      continue;
    break; // EAGAIN (budget fired), reset, anything else: stop draining
  }
}

} // namespace

Server::Server() = default;

Server::~Server() { stop(); }

void Server::route(std::string path_exact, Handler h) {
  std::lock_guard<std::mutex> lk(config_mu_);
  routes_.emplace_back(std::move(path_exact), std::move(h));
}

void Server::route_prefix(std::string prefix, Handler h) {
  // Registration law (hpp): non-empty, leading '/' — anything else is refused,
  // not stored. An empty prefix would match every request path (a catch-all
  // foot-gun); a relative prefix can never match an origin-form path. Both
  // are programming errors, pinned by test_http_server.cpp.
  if (prefix.empty() || prefix.front() != '/')
    return;
  std::lock_guard<std::mutex> lk(config_mu_);
  route_prefixes_.emplace_back(std::move(prefix), std::move(h));
}

void Server::set_static_dir(std::string dir) {
  while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\'))
    dir.pop_back();
  std::lock_guard<std::mutex> lk(config_mu_);
  static_dir_ = std::move(dir);
}

void Server::set_static_allowlist(std::set<std::string> paths) {
  std::lock_guard<std::mutex> lk(config_mu_);
  static_allowlist_ = std::move(paths);
}

void Server::set_pre_hook(PreHook hook) {
  std::lock_guard<std::mutex> lk(config_mu_);
  pre_hook_ = std::move(hook);
}

fleet::Result Server::start(int port, const std::string& bind_addr) {
  std::lock_guard<std::mutex> lk(mu_);
  if (started_) { // core/honesty.hpp Result; :36 fail(code, msg, hint)
    return fleet::Result::fail(fleet::Code::BadArgs, "server already started",
                               "call stop() before restarting");
  }
  if (port < 0 || port > 65535) {
    return fleet::Result::fail(fleet::Code::BadArgs, "port out of range: " + std::to_string(port));
  }
  const int fd = fleet::net::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return fleet::Result::fail(fleet::Code::Internal,
                               std::string("socket: ") + std::strerror(errno));
  }
  const int one = 1;
#if defined(_WIN32)
  // Windows SO_REUSEADDR does NOT mean what it means on POSIX. There it only relaxes
  // TIME_WAIT rebind; on Windows it lets another socket bind the same port WHILE WE ARE
  // LISTENING - port stealing. For a token-authenticated daemon on a shared LAN box that
  // is a live credential-hijack path: an unprivileged process could take 9120/9121 before
  // or alongside us and harvest Authorization headers. SO_EXCLUSIVEADDRUSE is the option
  // with the POSIX intent AND the exclusion we actually want; it requires admin rights to
  // bind privileged ports only, which 9120/9121 are not.
  constexpr int kListenReuseOpt = SO_EXCLUSIVEADDRUSE;
  constexpr const char* kListenReuseName = "SO_EXCLUSIVEADDRUSE";
#else
  constexpr int kListenReuseOpt = SO_REUSEADDR;
  constexpr const char* kListenReuseName = "SO_REUSEADDR";
#endif
  if (fleet::net::setsockopt(fd, SOL_SOCKET, kListenReuseOpt, &one, sizeof one) != 0) {
    const int e = errno;
    fleet::net::close(fd);
    return fleet::Result::fail(fleet::Code::Internal, std::string("setsockopt(") +
                                                          kListenReuseName +
                                                          "): " + std::strerror(e));
  }
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  if (::inet_pton(AF_INET, bind_addr.c_str(), &addr.sin_addr) != 1) {
    fleet::net::close(fd);
    return fleet::Result::fail(fleet::Code::BadArgs, "invalid bind address: " + bind_addr,
                               "use a dotted-quad IPv4 address, e.g. 127.0.0.1");
  }
  if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0) {
    const int e = errno;
    fleet::net::close(fd);
    return fleet::Result::fail(fleet::Code::Internal, std::string("bind ") + bind_addr + ":" +
                                                          std::to_string(port) + ": " +
                                                          std::strerror(e));
  }
  if (::listen(fd, kListenBacklog) != 0) {
    const int e = errno;
    fleet::net::close(fd);
    return fleet::Result::fail(fleet::Code::Internal, std::string("listen: ") + std::strerror(e));
  }
  sockaddr_in bound{};
  socklen_t blen = sizeof bound;
  if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &blen) != 0) {
    const int e = errno;
    fleet::net::close(fd);
    return fleet::Result::fail(fleet::Code::Internal,
                               std::string("getsockname: ") + std::strerror(e));
  }
  listen_fd_ = fd;
  chosen_port_.store(ntohs(bound.sin_port));
  closing_.store(false);
  started_ = true;
  accept_thread_ = std::thread([this] { accept_loop(); });
  return fleet::Result::success(); // core/honesty.hpp
}

int Server::chosen_port() const { return chosen_port_.load(); }

std::size_t Server::worker_thread_count() const {
  std::lock_guard<std::mutex> lk(workers_mu_);
  return workers_.size();
}

void Server::stop() {
  std::lock_guard<std::mutex> lk(mu_);
  if (!started_)
    return; // idempotent: never started, or already stopped
  started_ = false;
  closing_.store(true);
  // The header promises "0 before / after stop". start() was the only writer, so the
  // promise was false after a stop() — repair it here (audit T6). After this point a
  // concurrent chosen_port() reader honestly reports "not listening".
  chosen_port_.store(0);
  const int fd = listen_fd_;
  listen_fd_ = -1;
  if (fd >= 0) {
    fleet::net::shutdown(fd, SHUT_RDWR); // unblock accept() on Linux; belt to close()'s braces
    fleet::net::close(fd);
  }
  // Join the accept thread FIRST: it is the only producer of worker entries,
  // so after it exits the workers_ drain below cannot race with push_back.
  if (accept_thread_.joinable()) {
    if (accept_thread_.get_id() == std::this_thread::get_id())
      accept_thread_.detach(); // stop() from the accept thread itself (not expected)
    else
      accept_thread_.join();
  }
  // Join every worker thread and drop the entry: after stop() the registry is empty, so
  // worker_thread_count() is 0 and nothing joinable outlives the server. Each worker is
  // bounded by its own 5 s receive budget, so total wall time is ~5 s (they time out in
  // parallel).
  for (;;) {
    Worker w;
    {
      std::lock_guard<std::mutex> wl(workers_mu_);
      if (workers_.empty())
        break;
      w = std::move(workers_.back());
      workers_.pop_back();
    }
    if (!w.t.joinable())
      continue; // reaped by accept_loop already
    if (w.t.get_id() == std::this_thread::get_id())
      w.t.detach(); // stop() called from a worker: keep it joinable-forbidden
    else
      w.t.join();
  }
}

void Server::accept_loop() {
  // listen_fd_ is written by start() under mu_ before this thread is spawned
  // (std::thread construction is the synchronizes-with edge); stop() closes it
  // from another thread. We only need the initial value here, so no lock.
  const int lfd = listen_fd_;
  for (;;) {
    if (closing_.load())
      break;
    sockaddr_in peer{};
    socklen_t plen = sizeof peer;
    const int cfd = fleet::net::accept(lfd, reinterpret_cast<sockaddr*>(&peer), &plen);
    if (cfd < 0) {
      const int e = errno;
      if (closing_.load())
        break; // stop() raced us: expected exit, not an error
      if (e == EINTR || e == ECONNABORTED)
        continue;
      // After stop() closed lfd these are the expected clean-exit codes:
      if (e == EBADF || e == ENOTSOCK || e == EINVAL)
        break;
      // EMFILE/ENFILE/ENOBUFS/...: transient pressure — brief pause, retry.
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    // Per-connection completion flag: the worker raises it when handle_connection returns
    // (the guard raises it on unwind too, so a flag can never stay false and strand an
    // entry in the registry).
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread w([this, cfd, done] {
      struct Raise {
        std::shared_ptr<std::atomic<bool>> flag;
        ~Raise() { flag->store(true); }
      } raise{done};
      handle_connection(cfd);
    });
    {
      std::lock_guard<std::mutex> lk(workers_mu_);
      // Reap finished workers BEFORE registering this one (audit T5). Without it the
      // registry grows by one joinable std::thread per request for the life of the process
      // — fleet-control runs for weeks with the board polling every 2-5 s. Only this thread
      // reaps, and it is never one of the workers, so a self-join is impossible here; the
      // id test is a belt and this path never detaches. A thread whose flag is already true
      // terminates within a few instructions, so the join under the lock is bounded.
      for (auto it = workers_.begin(); it != workers_.end();) {
        if (it->done && it->done->load() && it->t.joinable() &&
            it->t.get_id() != std::this_thread::get_id()) {
          it->t.join();
          it = workers_.erase(it);
        } else {
          ++it;
        }
      }
      workers_.push_back(Worker{std::move(w), done});
    }
  }
}

void Server::handle_connection(int fd) {
  // Total receive budget for the whole request head+body: 5 s. Each recv gets
  // the remaining budget, so a trickling client cannot outlive the deadline.
  const auto deadline = std::chrono::steady_clock::now() + kConnBudget;
  std::string buf;
  buf.reserve(8192);
  fleet::http::Request req;
  fleet::http::ParseErr perr;
  bool request_ok = false;

  for (;;) {
    const size_t rung = body_rung(buf); // the git doors carry the git rung
    const fleet::http::ParseResult pr =
        fleet::http::parse_request(buf, req, perr, kMaxHeaderBytes, rung); // core/http.hpp
    if (pr == fleet::http::ParseResult::Ok) {                              // core/http.hpp
      request_ok = true;
      break;
    }
    if (pr == fleet::http::ParseResult::Error) {
      // A body over the git rung is answered in the git doors' own quartet;
      // every other over-cap answer keeps the transport's own shape.
      fleet::http::Response er = (rung == kGitMaxBodyBytes && perr.response_status == 413)
                                     ? git_body_too_large_response()
                                     : make_error_response(perr.response_status); // core/http.hpp
      er.set_header("Connection", "close");
      send_all(fd, er.dump()); // core/http.hpp
      if (perr.response_status == 413)
        drain_after_refusal(fd, buf, deadline); // let the peer hear the refusal
      break;
    }
    // NeedMore: keep reading until the deadline or the buffer cap.
    if (buf.size() >= kMaxHeaderBytes + rung) { // defensive; parse_request should Error first
      fleet::http::Response er =
          (rung == kGitMaxBodyBytes) ? git_body_too_large_response() : make_error_response(413);
      er.set_header("Connection", "close");
      send_all(fd, er.dump());
      break;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      fleet::http::Response er = make_error_response(408);
      er.set_header("Connection", "close");
      send_all(fd, er.dump());
      break;
    }
    if (!set_recv_timeout(fd, deadline - now))
      break; // cannot guarantee the bound
    char chunk[8192];
    const ssize_t n = fleet::net::recv(fd, chunk, sizeof chunk, 0);
    if (n > 0) {
      buf.append(chunk, static_cast<size_t>(n));
      continue;
    }
    if (n == 0)
      break; // peer closed before a complete request: close silently
    const int e = errno;
    if (e == EINTR)
      continue;
    if (e == EAGAIN || e == EWOULDBLOCK) { // SO_RCVTIMEO fired
      fleet::http::Response er = make_error_response(408);
      er.set_header("Connection", "close");
      send_all(fd, er.dump());
    }
    break; // ECONNRESET etc: just close
  }

  if (request_ok) {
    // req.body is a view into buf (core/http.hpp); buf is stable for
    // the whole dispatch — we never touch it again on this path. Handlers must
    // copy (contract in http_server.hpp).
    fleet::http::Response res;
    try {
      dispatch(req, res);
    } catch (const std::exception&) {
      res = make_error_response(500);
    } catch (...) {
      res = make_error_response(500);
    }
    res.set_header("Connection", "close"); // overrides any handler attempt (v1)
    send_all(fd, res.dump());              // core/http.hpp adds Content-Length unless 204/304
  }
  fleet::net::close(fd);
}

void Server::dispatch(const fleet::http::Request& req, fleet::http::Response& res) {
  // Pre-dispatch hook: runs on EVERY parsed request, before the route table and before the
  // static fallback. Copied out under the lock and called outside it (so the hook may
  // reconfigure the server without deadlocking). A returned Response is used verbatim and
  // dispatch stops here — no route lookup, no static open, and no handler that could parse
  // req.body. The only thing the transport adds afterwards is "Connection: close", exactly
  // as it does for every other response (handle_connection).
  PreHook hook;
  {
    std::lock_guard<std::mutex> lk(config_mu_);
    hook = pre_hook_;
  }
  if (hook) {
    if (std::optional<fleet::http::Response> reject = hook(req)) {
      res = std::move(*reject);
      return;
    }
  }

  Handler handler;
  {
    std::lock_guard<std::mutex> lk(config_mu_);
    for (const auto& entry : routes_) {
      if (entry.first == req.path) { // exact path match, query already split off
        handler = entry.second;
        break;
      }
    }
    if (!handler) {
      // Prefix dispatch (SF-2 wave), registration order. The match law:
      // req.path starts with the prefix AND (it equals the prefix OR the
      // prefix ends in '/' OR the character after the prefix is '/'). The
      // middle disjunct carries trailing-slash prefixes ("/api/sess/"
      // namespaces everything under it); the segment-boundary law ("/api/sess"
      // never catches "/api/sessions") lives in the last one. The handler
      // receives the full raw path and parses the remainder itself.
      for (const auto& entry : route_prefixes_) {
        const std::string& p = entry.first;
        if (req.path.size() >= p.size() && req.path.compare(0, p.size(), p) == 0 &&
            (req.path.size() == p.size() || p.back() == '/' || req.path[p.size()] == '/')) {
          handler = entry.second;
          break;
        }
      }
    }
  }
  if (handler) {
    handler(req, res); // req.body is a borrowed view — copy-out rule on handlers
    return;
  }

  if (req.method == "GET") {
    serve_static(req.path, res);
    return;
  }

  if (req.method == "HEAD") { // v1: HEAD unsupported, 405 is acceptable
    res.status = 405;
    res.set_header("Allow", "GET, POST");
    res.set_header("Content-Type", "application/json");
    res.body = "{\"code\":\"METHOD_NOT_ALLOWED\",\"message\":\"this path does not answer that "
               "method\",\"detail\":\"\",\"hint\":\"the Allow header names the methods it does "
               "answer\"}";
    return;
  }

  // Unknown path for POST (and every other method): 404.
  res.status = 404;
  res.set_header("Content-Type", "application/json");
  res.body = "{\"code\":\"NOT_FOUND\",\"message\":\"no door stands at this path\","
             "\"detail\":\"\",\"hint\":\"the page's own door table names the paths that "
             "answer\"}";
}

void Server::serve_static(std::string_view url_path, fleet::http::Response& res) {
  const auto not_found = [&res] {
    res.status = 404;
    res.set_header("Content-Type", "application/json");
    res.body = "{\"code\":\"NOT_FOUND\",\"message\":\"no door stands at this path\","
               "\"detail\":\"\",\"hint\":\"the page's own door table names the paths that "
               "answer\"}";
  };
  // Conservative v1 rule: absolute path only, and ANY occurrence of ".." is
  // refused — even in otherwise-legal names like "a..b". No realpath(): the
  // refusal of dot-dot segments is the whole escape defense by design.
  if (url_path.empty() || url_path.front() != '/' ||
      url_path.find("..") != std::string_view::npos) {
    not_found();
    return;
  }
  std::string decoded = fleet::http::percent_decode(url_path); // core/http.hpp
  if (decoded.empty() || decoded.front() != '/' || decoded.find("..") != std::string_view::npos ||
      decoded.find('\0') != std::string_view::npos ||
      decoded.find('\\') != std::string_view::npos) {
    not_found();
    return;
  }
  if (decoded == "/")
    decoded = "/index.html";

  std::string full;
  {
    std::lock_guard<std::mutex> lk(config_mu_);
    // Optional allowlist gate (sessionweb F0): a non-empty set refuses every path
    // not in it with the same four-key 404, before the file is opened. The traversal
    // refusals above stay the first gate; routes were consulted before the static
    // fallback, so a registered door can never be reached from here. Empty (the
    // default) changes nothing for any host.
    if (!static_allowlist_.empty() && static_allowlist_.find(decoded) == static_allowlist_.end()) {
      not_found();
      return;
    }
    full = static_dir_ + decoded;
  }

  std::ifstream in(full, std::ios::binary | std::ios::ate);
  if (!in.is_open()) {
    not_found();
    return;
  }
  const std::streamoff sz = in.tellg();
  if (sz < 0) {
    not_found();
    return;
  }
  if (sz > 0) {
    res.body.resize(static_cast<size_t>(sz));
    in.seekg(0, std::ios::beg);
    in.read(res.body.data(), sz);
    if (!in) {
      res.body.clear();
      not_found();
      return;
    }
  }
  res.status = 200;
  std::string ctype = "application/octet-stream"; // v1: html/css/js, else octet-stream
  const std::string_view ext = extension_of(decoded);
  if (ext == "html")
    ctype = "text/html";
  else if (ext == "css")
    ctype = "text/css";
  else if (ext == "js")
    ctype = "text/javascript";
  else if (ext == "ico")
    ctype = "image/x-icon";
  else if (ext == "svg")
    ctype = "image/svg+xml";
  else if (ext == "png")
    ctype = "image/png";
  res.set_header("Content-Type", std::move(ctype));
}

} // namespace fleet::httpsrv
