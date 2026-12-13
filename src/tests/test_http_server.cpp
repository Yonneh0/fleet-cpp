// test_http_server.cpp — fleet-cpp suite "httpsrv".
// Real BSD-socket tests against fleet::httpsrv::Server on 127.0.0.1 with an
// OS-ephemeral port (start(0) + chosen_port()). No external tools, no env
// gating: localhost binds work on the dev host.
#include "core/compat/win_posix.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp"
#include "tools/sessionweb_policy.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <errno.h>
#if !defined(_WIN32)
#include <netinet/in.h>
#endif
#if !defined(_WIN32)
#include <sys/socket.h>
#endif
#include <sys/stat.h> // mkdir
#if !defined(_WIN32)
#include <sys/time.h>
#endif
#include <sys/types.h>
#if !defined(_WIN32)
#include <unistd.h> // rmdir
#endif

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>  // remove
#include <cstdlib> // mkdtemp
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::string to_lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// Minimal blocking TCP client: connect, send, recv-to-close.
struct Client {
  int fd = -1;
  explicit Client(int port) {
    fd = fleet::net::socket(AF_INET, SOCK_STREAM, 0);
    FLEET_CHECK(fd >= 0);
    struct timeval
        tv{}; // spelled with the tag for clarity; struct timeval is the elaborated type specifier
              // and always names the type -- the bare tag also works in C++ once declared, so this
              // is style, not a fix; safety net so a hung server fails the test, not the suite
    tv.tv_sec = 10;
    FLEET_CHECK(fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    FLEET_CHECK(::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr) == 1);
    FLEET_CHECK(fleet::net::connect(fd, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0);
  }
  ~Client() {
    if (fd >= 0)
      fleet::net::close(fd);
  }
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  void send_all(std::string_view s) const {
    size_t off = 0;
    while (off < s.size()) {
      const ssize_t n = fleet::net::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
      if (n > 0) {
        off += static_cast<size_t>(n);
        continue;
      }
      FLEET_CHECK(n < 0 && errno == EINTR);
    }
  }

  std::string recv_to_close() const {
    std::string out;
    for (;;) {
      char b[4096];
      const ssize_t n = fleet::net::recv(fd, b, sizeof b, 0);
      if (n > 0) {
        out.append(b, static_cast<size_t>(n));
        continue;
      }
      if (n == 0)
        return out; // server closed: full response received
      const int e = errno;
      if (e == EINTR)
        continue;
      return out; // EAGAIN (client timeout) or reset: hand back what we got
    }
  }
};

std::string build_request(std::string_view method, std::string_view path,
                          const std::string& body = {}) {
  std::string r(method);
  r += ' ';
  r += path;
  r += " HTTP/1.1\r\nHost: 127.0.0.1\r\n";
  if (!body.empty()) {
    r += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }
  r += "\r\n";
  r += body;
  return r;
}

std::string status_line(const std::string& raw) {
  const auto e = raw.find("\r\n");
  return e == std::string::npos ? raw : raw.substr(0, e);
}

// Case-insensitive header lookup; returns "" when absent.
std::string header_value(const std::string& raw, const std::string& name_lower) {
  const auto head_end = raw.find("\r\n\r\n");
  const std::string head = raw.substr(0, head_end == std::string::npos ? raw.size() : head_end);
  const std::string low = to_lower(head);
  const std::string key = "\r\n" + name_lower + ": ";
  const auto p = low.find(key);
  if (p == std::string::npos)
    return {};
  const auto vs = p + key.size();
  const auto ve = head.find("\r\n", vs);
  return head.substr(vs, (ve == std::string::npos ? head.size() : ve) - vs);
}

std::string body_of(const std::string& raw) {
  const auto p = raw.find("\r\n\r\n");
  return p == std::string::npos ? std::string{} : raw.substr(p + 4);
}

std::string make_tmp_dir(const char* prefix) {
  const std::string tmpl = fleet::tmp_dir() + "/" + prefix + "XXXXXX";
  std::vector<char> buf(tmpl.begin(), tmpl.end());
  buf.push_back('\0');
  char* d = ::mkdtemp(buf.data());
  FLEET_CHECK(d != nullptr);
  return std::string(d);
}

void write_file(const std::string& path, const std::string& data) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  FLEET_CHECK(f.is_open());
  f.write(data.data(), static_cast<std::streamsize>(data.size()));
  FLEET_CHECK(f.good());
  f.close();
  FLEET_CHECK(f.good()); // close() failures surface here
}

// Best-effort scope cleanup for /tmp fixtures (deepest dirs first).
struct Cleanup {
  std::vector<std::string> files;
  std::vector<std::string> dirs;
  ~Cleanup() {
    for (const auto& f : files)
      ::remove(f.c_str());
    for (const auto& d : dirs)
      ::rmdir(d.c_str());
  }
};

bool all_digits(const std::string& s) {
  if (s.empty())
    return false;
  for (const char c : s) {
    if (c < '0' || c > '9')
      return false;
  }
  return true;
}

} // namespace

FLEET_CASE(httpsrv, minimal_get_static_200) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-static-");
  clean.dirs.push_back(dir);
  const std::string html = "<!doctype html>\n"
                           "<html>\n"
                           "<body>\n"
                           "<p>hello fleet</p>\n"
                           "</body>\n"
                           "</html>\n"; // exactly 6 lines
  write_file(dir + "/index.html", html);
  clean.files.push_back(dir + "/index.html");

  fleet::httpsrv::Server srv; // destructor stops; no explicit stop needed
  srv.set_static_dir(dir);
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  Client c(port);
  c.send_all(build_request("GET", "/"));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("text/html"));
  FLEET_CHECK(body_of(raw) == html);
}

FLEET_CASE(httpsrv, route_dispatch_get) {
  fleet::httpsrv::Server srv;
  srv.route("/api/ping", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.set_header("Content-Type", "application/json");
    res.body = R"({"pong":true})";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  const std::string body = R"({"pong":true})"; // 13 bytes
  Client c(srv.chosen_port());
  c.send_all(build_request("GET", "/api/ping"));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  const std::string cl = header_value(raw, "content-length");
  FLEET_CHECK(all_digits(cl));
  FLEET_CHECK_EQ(cl, std::to_string(body.size())); // exact Content-Length on the wire
  const std::string got = body_of(raw);
  FLEET_CHECK(got == body);
  FLEET_CHECK_EQ(got.size(), static_cast<size_t>(std::stoul(cl)));
}

FLEET_CASE(httpsrv, post_body_echo) {
  fleet::httpsrv::Server srv;
  std::mutex seen_mu;
  std::string seen_method;
  std::string seen_path;
  srv.route("/echo", [&](const fleet::http::Request& req, fleet::http::Response& res) {
    std::string copied(req.body); // lifetime rule: copy out of req.body NOW
    {
      std::lock_guard<std::mutex> lk(seen_mu);
      seen_method = req.method;
      seen_path = req.path;
    }
    res.body = std::move(copied);
    res.set_header("Content-Type", "text/plain; charset=utf-8");
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  const std::string payload = "the-quick-brown-fox-0123456789";
  Client c(srv.chosen_port());
  c.send_all(build_request("POST", "/echo", payload));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK(body_of(raw) == payload); // roundtrip
  {
    std::lock_guard<std::mutex> lk(seen_mu);
    FLEET_CHECK(seen_method == "POST");
    FLEET_CHECK(seen_path == "/echo");
  }
}

FLEET_CASE(httpsrv, unknown_path_404) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-404-");
  clean.dirs.push_back(dir);
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route("/known",
            [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "known\n"; });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  Client g(port);
  g.send_all(build_request("GET", "/nope"));
  FLEET_CHECK(status_line(g.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);

  Client p(port);
  p.send_all(build_request("POST", "/nope"));
  FLEET_CHECK(status_line(p.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);
}

FLEET_CASE(httpsrv, traversal_rejected) {
  Cleanup clean;
  const std::string parent = make_tmp_dir("httpsrv-trav-");
  const std::string web = parent + "/web";
  FLEET_CHECK(::mkdir(web.c_str(), 0755) == 0);
  clean.dirs.push_back(web); // deepest first
  clean.dirs.push_back(parent);
  const std::string secret = "TOP-SECRET-OUTSIDE-ROOT\n";
  write_file(parent + "/secret", secret);
  write_file(web + "/index.html", "web-root\n");
  clean.files.push_back(parent + "/secret");
  clean.files.push_back(web + "/index.html");

  fleet::httpsrv::Server srv;
  srv.set_static_dir(web);
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  const char* probes[] = {"/../secret", "/%2e%2e/secret", "/..%2fsecret", "/web/../secret",
                          "//../secret"};
  for (const char* probe : probes) {
    Client c(port);
    c.send_all(build_request("GET", probe));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK(raw.find(secret) == std::string::npos); // never leaks outside
  }

  Client ok(port); // sanity: the legit root file still serves
  ok.send_all(build_request("GET", "/index.html"));
  FLEET_CHECK(status_line(ok.recv_to_close()).rfind("HTTP/1.1 200", 0) == 0);
}

FLEET_CASE(httpsrv, response_headers_present) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-hdrs-");
  clean.dirs.push_back(dir);
  const std::string page = "<!doctype html>\n"
                           "<html>\n"
                           "<body>\n"
                           "<p>headers</p>\n"
                           "</body>\n"
                           "</html>\n"; // exactly 6 lines (61 bytes)
  write_file(dir + "/index.html", page);
  clean.files.push_back(dir + "/index.html");

  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  Client c(srv.chosen_port());
  c.send_all(build_request("GET", "/"));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  const std::string cl = header_value(raw, "content-length");
  FLEET_CHECK(all_digits(cl));
  FLEET_CHECK_EQ(body_of(raw).size(), static_cast<size_t>(std::stoul(cl)));
  FLEET_CHECK_EQ(header_value(raw, "connection"), std::string("close"));
}

FLEET_CASE(httpsrv, two_concurrent_clients) {
  fleet::httpsrv::Server srv;
  srv.route("/hello", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.set_header("Content-Type", "text/plain; charset=utf-8");
    res.body = "world\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  bool ok1 = false, ok2 = false;
  const auto work = [&](bool* out) {
    Client c(port);
    c.send_all(build_request("GET", "/hello"));
    const std::string raw = c.recv_to_close();
    *out = status_line(raw).rfind("HTTP/1.1 200", 0) == 0 && body_of(raw) == "world\n";
  };
  std::thread t1(work, &ok1), t2(work, &ok2);
  t1.join();
  t2.join();
  FLEET_CHECK(ok1);
  FLEET_CHECK(ok2);
}

FLEET_CASE(httpsrv, start_twice_same_port_fails) {
  fleet::httpsrv::Server a;
  const fleet::Result ra = a.start(0);
  FLEET_CHECK(ra.ok());
  const int port = a.chosen_port();

  const fleet::Result again = a.start(port); // same instance, already started
  FLEET_CHECK(!again.ok());

  fleet::httpsrv::Server b; // SO_REUSEADDR still forbids two listeners
  const fleet::Result rb = b.start(port);
  FLEET_CHECK(!rb.ok());
  // both servers stopped by their destructors
}

FLEET_CASE(httpsrv, stop_idempotent_and_port_freeable) {
  fleet::httpsrv::Server a;
  const fleet::Result ra = a.start(0);
  FLEET_CHECK(ra.ok());
  const int port = a.chosen_port();
  FLEET_CHECK(port > 0);
  a.stop();
  a.stop(); // idempotent; destructor's third call is fine too
  // S6 (audit T6): stop() zeroes chosen_port_, which is what http_server.hpp always
  // promised ("0 before / after stop"). ADDED assertion — no old assertion changed; no
  // case in this suite read chosen_port() after a stop(), which is how it stayed unseen.
  const int port_after_stop = a.chosen_port();
  FLEET_CHECK_EQ(port_after_stop, 0);

  fleet::httpsrv::Server b;
  const fleet::Result rb = b.start(port); // same port binds again right away
  FLEET_CHECK(rb.ok());
  FLEET_CHECK_EQ(b.chosen_port(), port);
}

FLEET_CASE(httpsrv, malformed_request_gets_error) {
  fleet::httpsrv::Server srv;
  srv.route("/x", [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "x"; });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  Client c(srv.chosen_port());
  c.send_all("GARBAGE\r\n\r\n");
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 400", 0) == 0);
}

// ---- wave-4a: pre-dispatch hook (S2) ---------------------------------------
// The hook is generic (std::optional<Response>(const Request&)): nullopt = proceed,
// Response = the server answers that verbatim and skips dispatch. These cases pin the
// three properties the token policy depends on: it runs first, its rejection short-
// circuits, and an absent hook changes nothing.

// One strict-JSON 401 the rejecting cases hand back (internal linkage: this is a helper in
// a TU that gets linked with every other test_*.cpp).
namespace {
fleet::http::Response reject_401() {
  fleet::http::Response rej;
  rej.status = 401;
  rej.set_header("Content-Type", "application/json");
  rej.body = "{\"error\":\"unauthorized\"}";
  return rej;
}
} // namespace

FLEET_CASE(httpsrv, auth_hook_runs_before_route) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-hook-");
  clean.dirs.push_back(dir);
  write_file(dir + "/index.html", "hook-static\n");
  clean.files.push_back(dir + "/index.html");

  std::mutex mu;
  std::vector<std::string> log; // observation order, append-only
  std::string seen_query;
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route("/api/hook", [&](const fleet::http::Request&, fleet::http::Response& res) {
    std::lock_guard<std::mutex> lk(mu);
    log.push_back("route");
    res.body = "routed\n";
  });
  srv.set_pre_hook([&](const fleet::http::Request& rq) -> std::optional<fleet::http::Response> {
    std::lock_guard<std::mutex> lk(mu);
    log.push_back("hook " + rq.method + " " + rq.path);
    seen_query = rq.raw_query; // the hook must be able to see a query-param credential
    return std::nullopt;       // allow everything
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  Client c(port);
  c.send_all(build_request("GET", "/api/hook?token=abc"));
  const std::string raw = c.recv_to_close();
  const std::string status = status_line(raw);
  FLEET_CHECK(status.rfind("HTTP/1.1 200", 0) == 0);
  const std::string body = body_of(raw);
  FLEET_CHECK(body == "routed\n"); // allowed through: the ROUTE answered
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(log.size(), 2u);
    const std::string first = log.empty() ? std::string() : log[0];
    FLEET_CHECK_EQ(first, std::string("hook GET /api/hook")); // hook FIRST
    const std::string second = log.size() > 1 ? log[1] : std::string();
    FLEET_CHECK_EQ(second, std::string("route")); // route SECOND
    const std::string q = seen_query;
    FLEET_CHECK_EQ(q, std::string("token=abc"));
  }

  // An allowing hook leaves static semantics alone — and it ran for the static request too,
  // so it is a dispatch-level hook, not a route-only shim.
  Client s(port);
  s.send_all(build_request("GET", "/index.html"));
  const std::string sraw = s.recv_to_close();
  const std::string sstatus = status_line(sraw);
  FLEET_CHECK(sstatus.rfind("HTTP/1.1 200", 0) == 0);
  const std::string sbody = body_of(sraw);
  FLEET_CHECK(sbody == "hook-static\n");
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(log.size(), 3u); // hook, route (request 1) + hook (request 2, static)
    const std::string third = log.size() > 2 ? log[2] : std::string();
    FLEET_CHECK_EQ(third, std::string("hook GET /index.html"));
  }
}

FLEET_CASE(httpsrv, auth_hook_rejection_shortcircuits) {
  std::atomic<bool> route_ran{false};
  std::atomic<int> hook_calls{0};
  fleet::httpsrv::Server srv;
  srv.route("/api/secret", [&](const fleet::http::Request&, fleet::http::Response& res) {
    route_ran.store(true);
    res.body = "SECRET-PAYLOAD\n";
  });
  srv.set_pre_hook([&](const fleet::http::Request& rq) -> std::optional<fleet::http::Response> {
    hook_calls.fetch_add(1);
    if (rq.path == "/api/secret")
      return reject_401();
    return std::nullopt;
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  const std::string want = "{\"error\":\"unauthorized\"}"; // 24 bytes
  Client c(srv.chosen_port());
  c.send_all(build_request("POST", "/api/secret", "{\"jsonrpc\":\"2.0\"}"));
  const std::string raw = c.recv_to_close();
  const std::string status = status_line(raw);
  FLEET_CHECK(status.rfind("HTTP/1.1 401", 0) == 0);
  const std::string body = body_of(raw);
  FLEET_CHECK(body == want); // the hook's Response, verbatim, not wrapped
  const std::string ctype = header_value(raw, "content-type");
  FLEET_CHECK_EQ(ctype, std::string("application/json")); // its header survived too
  const std::string cl = header_value(raw, "content-length");
  FLEET_CHECK_EQ(cl, std::to_string(want.size())); // dump() sized the hook body
  FLEET_CHECK(raw.find("SECRET-PAYLOAD") == std::string::npos);
  FLEET_CHECK(!route_ran.load()); // THE proof: dispatch never reached the route
  FLEET_CHECK_EQ(hook_calls.load(), 1);
}

FLEET_CASE(httpsrv, auth_hook_blocks_static_before_file_open) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-hookstatic-");
  clean.dirs.push_back(dir);
  const std::string page = "STATIC-PAGE-CONTENT\n";
  write_file(dir + "/index.html", page);
  clean.files.push_back(dir + "/index.html");

  std::mutex mu;
  std::string seen_path;
  int hook_calls = 0;
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.set_pre_hook([&](const fleet::http::Request& rq) -> std::optional<fleet::http::Response> {
    std::lock_guard<std::mutex> lk(mu);
    ++hook_calls;
    seen_path = rq.path;
    return reject_401(); // reject everything, including the page itself
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  Client c(port);
  c.send_all(build_request("GET", "/"));
  const std::string raw = c.recv_to_close();
  const std::string status = status_line(raw);
  FLEET_CHECK(status.rfind("HTTP/1.1 401", 0) == 0);
  const std::string body = body_of(raw);
  FLEET_CHECK(body == "{\"error\":\"unauthorized\"}");
  FLEET_CHECK(raw.find("STATIC-PAGE-CONTENT") == std::string::npos); // file never served
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(hook_calls, 1);
    const std::string path = seen_path;
    FLEET_CHECK_EQ(path, std::string("/")); // the hook saw the static target
  }
}

FLEET_CASE(httpsrv, no_hook_keeps_old_behavior) {
  // set_pre_hook is NEVER called here: routes, static and the 404 tail must behave exactly
  // as before the hook existed (this is the case that protects the other 10).
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-nohook-");
  clean.dirs.push_back(dir);
  write_file(dir + "/index.html", "plain\n");
  clean.files.push_back(dir + "/index.html");

  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route("/api/ping",
            [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "pong\n"; });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  Client a(port);
  a.send_all(build_request("GET", "/api/ping"));
  const std::string araw = a.recv_to_close();
  FLEET_CHECK(status_line(araw).rfind("HTTP/1.1 200", 0) == 0);
  const std::string abody = body_of(araw);
  FLEET_CHECK(abody == "pong\n");

  Client b(port);
  b.send_all(build_request("GET", "/index.html"));
  const std::string braw = b.recv_to_close();
  FLEET_CHECK(status_line(braw).rfind("HTTP/1.1 200", 0) == 0);
  const std::string bbody = body_of(braw);
  FLEET_CHECK(bbody == "plain\n");

  Client n(port);
  n.send_all(build_request("GET", "/missing"));
  FLEET_CHECK(status_line(n.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);
}

// ---- wave-4a: worker reclamation (S5, audit T5) ----------------------------

FLEET_CASE(httpsrv, workers_reaped_under_sequential_connections) {
  // T5: before the fix, every accepted connection left a joinable std::thread in workers_
  // until stop() — a server polled every 2-5 s accumulates tens of thousands of them.
  // Now the accept path joins finished workers before registering the next one, so the
  // registry stays small no matter how many requests a run serves.
  std::atomic<int> served{0};
  fleet::httpsrv::Server srv;
  srv.route("/r", [&](const fleet::http::Request&, fleet::http::Response& res) {
    served.fetch_add(1);
    res.set_header("Content-Type", "text/plain; charset=utf-8");
    res.body = "ok\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();
  const std::size_t before = srv.worker_thread_count();
  FLEET_CHECK_EQ(before, 0u); // nothing registered until the first connection

  constexpr int kConns = 24;
  for (int i = 0; i < kConns; ++i) {
    Client c(port);
    c.send_all(build_request("GET", "/r"));
    const std::string raw = c.recv_to_close();
    const std::string status = status_line(raw);
    FLEET_CHECK(status.rfind("HTTP/1.1 200", 0) == 0);
    const std::string body = body_of(raw);
    FLEET_CHECK(body == "ok\n");
    // The client saw the close, so the worker is finishing right now; give it the moment to
    // raise its flag so the NEXT accept reaps it (reaping happens in the accept path).
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  const std::size_t resident = srv.worker_thread_count();
  FLEET_CHECK_EQ(served.load(), kConns); // all 24 really were served
  FLEET_CHECK(resident > 0);             // the last worker is still registered ...
  FLEET_CHECK(resident <= 4);            // ... and NOT one per request (was 24 pre-fix)

  srv.stop();
  const std::size_t after_stop = srv.worker_thread_count();
  FLEET_CHECK_EQ(after_stop, 0u); // stop() still drains the whole registry
}

// ---- SF-2 wave: prefix routes (route_prefix) --------------------------------
// The <segment>-shaped doors (SF-2: /api/sessions/<id>, /api/sessions/<id>/files;
// the spec's /pulls/<n>) need segment matching the exact table cannot express.
// Laws pinned here: exact-first, segment boundary, registration order,
// handler-sees-full-raw-path, refusal to register nonsense prefixes.

FLEET_CASE(httpsrv, prefix_route_matches_and_sees_full_path) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-pfx-");
  clean.dirs.push_back(dir);
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir); // empty dir: any miss is a plain 404, never a file
  std::mutex mu;
  std::string seen_path, seen_query, seen_method;
  srv.route_prefix("/api/sess/", [&](const fleet::http::Request& req, fleet::http::Response& res) {
    {
      std::lock_guard<std::mutex> lk(mu);
      seen_path = req.path;
      seen_query = req.raw_query;
      seen_method = req.method;
    }
    res.set_header("Content-Type", "text/plain; charset=utf-8");
    res.body = "hit\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  // Segment with percent-escapes intact: the transport does NOT decode before
  // matching, and the handler sees the raw suffix (decoding is the handler's).
  Client c(port);
  c.send_all(build_request("GET", "/api/sess/abc%2Fdef?limit=5"));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK_EQ(body_of(raw), std::string("hit\n"));
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(seen_method, std::string("GET"));
    FLEET_CHECK_EQ(seen_path, std::string("/api/sess/abc%2Fdef"));
    FLEET_CHECK_EQ(seen_query, std::string("limit=5"));
  }

  // The bare prefix itself matches (path == prefix law).
  Client c2(port);
  c2.send_all(build_request("GET", "/api/sess/"));
  FLEET_CHECK(status_line(c2.recv_to_close()).rfind("HTTP/1.1 200", 0) == 0);

  // Prefix routes are method-agnostic (POST rides the same match).
  Client c3(port);
  c3.send_all(build_request("POST", "/api/sess/deep/x", "payload"));
  const std::string praw = c3.recv_to_close();
  FLEET_CHECK(status_line(praw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK_EQ(body_of(praw), std::string("hit\n"));
}

FLEET_CASE(httpsrv, prefix_laws_exact_first_and_segment_boundary) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-pfx2-");
  clean.dirs.push_back(dir);
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  int exact_hits = 0;
  int prefix_hits = 0;
  srv.route("/api/sess/x", [&](const fleet::http::Request&, fleet::http::Response& res) {
    ++exact_hits;
    res.body = "exact\n";
  });
  srv.route_prefix("/api/sess/", [&](const fleet::http::Request&, fleet::http::Response& res) {
    ++prefix_hits;
    res.body = "prefix\n";
  });
  srv.route_prefix("/api/sess", [&](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "should-never-run\n"; // boundary law keeps this off
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  // Exact wins over prefix even though a prefix also covers the path.
  Client a(port);
  a.send_all(build_request("GET", "/api/sess/x"));
  const std::string araw = a.recv_to_close();
  FLEET_CHECK(status_line(araw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK_EQ(body_of(araw), std::string("exact\n"));

  // The trailing-slash prefix catches its segments.
  Client b(port);
  b.send_all(build_request("GET", "/api/sess/y"));
  const std::string braw = b.recv_to_close();
  FLEET_CHECK(status_line(braw).rfind("HTTP/1.1 200", 0) == 0);
  FLEET_CHECK_EQ(body_of(braw), std::string("prefix\n"));

  // Segment boundary: "/api/sess" must NOT catch "/api/sessions" — the next
  // character after the prefix is 's', not '/' — so both misses fall through
  // to the (empty) static dir as 404.
  Client c(port);
  c.send_all(build_request("GET", "/api/sessions"));
  FLEET_CHECK(status_line(c.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);

  FLEET_CHECK_EQ(exact_hits, 1);
  FLEET_CHECK_EQ(prefix_hits, 1); // the boundary prefix never fired
}

FLEET_CASE(httpsrv, prefix_overlap_registration_order_wins) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-pfx3-");
  clean.dirs.push_back(dir);
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route_prefix("/api/a/", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "first\n";
  });
  srv.route_prefix("/api/a/b/", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "second\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  Client c(port);
  c.send_all(build_request("GET", "/api/a/b/x"));
  FLEET_CHECK_EQ(body_of(c.recv_to_close()), std::string("first\n")); // order, not depth
}

FLEET_CASE(httpsrv, prefix_registration_law_bad_prefixes_not_registered) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-pfx4-");
  clean.dirs.push_back(dir);
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route_prefix("", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "catch-all-should-not-exist\n";
  });
  srv.route_prefix("api/reload", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "relative-should-not-exist\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  // Empty prefix refused: even the root falls through to static (404 here).
  Client a(port);
  a.send_all(build_request("GET", "/"));
  FLEET_CHECK(status_line(a.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);

  // Relative prefix refused: it could never match an origin-form path anyway.
  Client b(port);
  b.send_all(build_request("GET", "/api/reload"));
  FLEET_CHECK(status_line(b.recv_to_close()).rfind("HTTP/1.1 404", 0) == 0);
}

// B8e shutdown canary: stop() must JOIN an in-flight worker, not return out from under
// it. The handler announces `entered` and then blocks on the `released` latch; the
// watchdog fires the latch ~250 ms AFTER this thread has passed the entered-wait and
// called stop(), so the stop() window provably contains a running handler and a correct
// stop() cannot return before the latch fires. Two oracles, neither vacuous under load:
//   (1) done_after_stop, captured the instant stop() returns — a non-joining stop()
//       returns in ~0 ms while the handler is still latched, so `done` is still false;
//   (2) elapsed(stop()) — a joining stop() blocks out the handler's wait (>= ~250 ms
//       here); a non-joining one returns immediately. The lower bound is the pin. No
//       upper bound is asserted: a late join still satisfies the law, and the harness
//       has no timeout to bound against.
// The old single-shot worker_thread_count()==1 probe is gone on purpose: the worker
// thread is CONSTRUCTED at http_server.cpp:439 before accept_loop pushes it into the
// registry at :463, so the count can read 0 while the handler is already running — a
// race this pin does not need. The after-stop drain check (count == 0) stays: stop()
// empties the registry before it returns. Every check runs after both helper threads
// are joined, so no red path unwinds past a joinable std::thread (whose destructor
// would terminate). Green from the start by construction: http_server.cpp's only
// detaches are the self-stop paths (the accept thread at :385, a worker stopping
// itself at :405); the ordinary worker join is :407, which this case drives.
// Witnessed red 2026-12-11 (B8 lane): on a throwaway NUC build with the :407 join
// detached instead, this case FAILED naming done_after_stop — the pin bites a
// non-joining stop(); the join was restored, the source md5-verified against the
// edit box, and the case re-run green.
FLEET_CASE(httpsrv, stop_joins_an_inflight_handler_before_returning) {
  fleet::httpsrv::Server srv;
  std::atomic<bool> entered{false};
  std::atomic<bool> released{false};
  std::atomic<bool> done{false};
  srv.route("/slow", [&](const fleet::http::Request&, fleet::http::Response& res) {
    entered.store(true);
    for (int i = 0; i < 2500 && !released.load(); ++i) // 2500 x 2 ms = 5 s cap
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    done.store(true);
    res.set_header("Content-Type", "text/plain; charset=utf-8");
    res.body = "slow-done\n";
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();

  std::thread client([&] {
    Client c(port);
    c.send_all(build_request("GET", "/slow"));
    (void)c.recv_to_close();
  });

  // Bounded wait (2 s) until the handler is provably in flight. No check throws yet:
  // both helper threads must be joinable-clean before the first possible red.
  for (int i = 0; i < 1000 && !entered.load(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));

  // The watchdog fires from here on — after the entered-wait and on the way into
  // stop() — so the stop() call provably overlaps the latched handler.
  std::thread watchdog([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    released.store(true);
  });

  const auto t0 = std::chrono::steady_clock::now();
  srv.stop(); // must block until the in-flight worker exits
  const long long elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count();
  const bool done_after_stop = done.load(); // oracle, read the instant stop() returns

  released.store(true); // belt: the handler is done anyway; never leave it spinning
  client.join();
  watchdog.join();

  FLEET_CHECK(entered.load());
  FLEET_CHECK(done_after_stop); // a stop() that returned un-joined leaves this false
  // The join must have WAITED. The watchdog releases at ~250 ms from its start and
  // stop() began before that, so a joining stop() measures >= ~250 ms here; a
  // non-joining one measures ~0. The 150 ms bound sits under the 250 ms release with
  // margin and far above a broken stop's return-immediately.
  FLEET_CHECK(elapsed_ms >= 150);
  FLEET_CHECK(srv.worker_thread_count() == 0); // stop() drained the registry
}

// F0: the sessionweb static-serving policy, driven through its own header. The test
// server registers the tool's five doors as stubs (the real handlers live in
// sessionweb.cpp's anonymous namespace and are not linkable from here), installs the
// policy with install_sessionweb_static_policy — the same one-line call the tool's
// main makes — and never re-implements the allowlist inside the test: a test that
// rebuilt the policy would be proving its own copy. What the page fetches is measured,
// not assumed: sessions.html links its auth script and the shared stylesheet, both on
// the allowlist, and fetches exactly the five doors below.
FLEET_CASE(httpsrv, restricted_static_serves_only_the_allowlist) {
  const std::vector<std::string> doors = {
      "/api/sessions",         "/api/sessions/detail", "/api/sessions/inventory",
      "/api/sessions/extract", "/api/sessions/stitch",
  };
  fleet::httpsrv::Server srv;
  for (const auto& door : doors)
    srv.route(door, [](const fleet::http::Request&, fleet::http::Response& res) {
      res.set_header("Content-Type", "text/plain; charset=utf-8");
      res.body = "door\n";
    });
  sessionweb_policy::install_sessionweb_static_policy(srv);
  srv.set_static_dir("web"); // the same tree the tool serves; the case reads its one page
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  // The page's own bytes, read here so the 200 is proved against the file, not
  // against a string typed here.
  std::string page;
  {
    std::ifstream in("web/sessions.html", std::ios::binary);
    FLEET_CHECK(in.is_open());
    page.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    FLEET_CHECK(!page.empty());
  }

  // 1. The allowlisted page: 200, text/html, the file's own bytes.
  {
    Client c(port);
    c.send_all(build_request("GET", "/sessions.html"));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
    FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("text/html"));
    FLEET_CHECK(body_of(raw) == page);
  }

  // 1b. The shared stylesheet the page links: the same allowlist law, so 200
  // with the file's own bytes and the sheet's content type — the page's styling
  // rides the tool's port, so the sheet has to stand on the served set.
  {
    std::string sheet;
    {
      std::ifstream in("web/style.css", std::ios::binary);
      FLEET_CHECK(in.is_open());
      sheet.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      FLEET_CHECK(!sheet.empty());
    }
    Client c(port);
    c.send_all(build_request("GET", "/style.css"));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
    FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("text/css"));
    FLEET_CHECK(body_of(raw) == sheet);
  }

  // The four-key 404 shape every refused GET answers with (R-3b, lead ruling
  // 2026-12-11 — it supersedes the bare "404 Not Found\n" body; the wire truth
  // changed by ruling, so the expectation moves with it, R3).
  const std::string not_found_body =
      std::string("{\"code\":\"NOT_FOUND\",\"message\":\"no door stands at this path\","
                  "\"detail\":\"\",\"hint\":\"the page's own door table names the paths that "
                  "answer\"}");

  // 2. Every other page in the tree: the four-key 404, and none of its bytes.
  for (const char* path : {"/studio.html", "/index.html", "/voice.html", "/imagegen.html"}) {
    Client c(port);
    c.send_all(build_request("GET", path));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("application/json"));
    FLEET_CHECK(body_of(raw) == not_found_body);
  }

  // 3. The traversal forms: refused before the static handler, four-key 404, no leak.
  for (const char* path : {"/../web/studio.html", "/sessions.html/../studio.html",
                           "/%2e%2e/web/studio.html", "/..%2fstudio.html"}) {
    Client c(port);
    c.send_all(build_request("GET", path));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK(body_of(raw) == not_found_body); // the body proves no file bytes rode along
  }

  // The F0 ruling, pinned: "/" is not on the allowlist, so it answers the
  // four-key 404 on this host — the tool advertises /sessions.html, and there
  // is no slash rewrite.
  {
    Client c(port);
    c.send_all(build_request("GET", "/"));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK(body_of(raw) == not_found_body);
  }

  // 4. The five doors: something other than 404 — routes are consulted before the
  //    static fallback, so the allowlist can never touch them; the stub's own body
  //    proves the registered route answered, not some other layer.
  for (const auto& door : doors) {
    Client c(port);
    c.send_all(build_request("GET", door));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) != 0);
    FLEET_CHECK(body_of(raw) == "door\n");
  }
}

// ---- R-3 refusal shapes (lead ruling 2026-12-11): the four-key honesty law ----

FLEET_CASE(httpsrv, unrouted_post_and_head_answer_the_four_key_law) {
  // R-3a/R-3b pins: an unrouted POST and an unsupported HEAD carry
  // {code,message,detail,hint} instead of a bare body (the four-key honesty law:
  // SPEC.md#behaviour, and the audio studio's byte-door law at SPEC.md#audio-studio).
  // Before the fix these were "404 Not Found\n"
  // and "405 Method Not Allowed\n", both text/plain.
  fleet::httpsrv::Server srv;
  srv.route("/dummy",
            [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "dummy\n"; });
  const fleet::Result sr = srv.start(0);
  FLEET_CHECK(sr.ok());
  const int port = srv.chosen_port();

  {
    Client c(port);
    c.send_all(build_request("POST", "/nowhere-at-all"));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("application/json"));
    FLEET_CHECK_EQ(body_of(raw),
                   std::string("{\"code\":\"NOT_FOUND\",\"message\":\"no door stands at this "
                               "path\",\"detail\":\"\",\"hint\":\"the page's own door table "
                               "names the paths that answer\"}"));
  }
  {
    Client c(port);
    c.send_all(build_request("HEAD", "/nowhere-at-all"));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 405", 0) == 0);
    FLEET_CHECK(header_value(raw, "allow") != "");
    FLEET_CHECK_EQ(header_value(raw, "content-type"), std::string("application/json"));
    FLEET_CHECK_EQ(
        body_of(raw),
        std::string(
            "{\"code\":\"METHOD_NOT_ALLOWED\",\"message\":\"this path does not answer that "
            "method\",\"detail\":\"\",\"hint\":\"the Allow header names the methods it does "
            "answer\"}"));
  }
}
