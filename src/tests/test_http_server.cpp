// test_http_server.cpp â€” fleet-cpp suite "httpsrv".
// Real BSD-socket tests against fleet::httpsrv::Server on 127.0.0.1 with an
// OS-ephemeral port (start(0) + chosen_port()). No external tools, no env
// gating: localhost binds work on the dev host.
#include "core/test.hpp"
#include "core/compat/win_posix.hpp"
#include "core/http_server.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>  // mkdir
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>  // rmdir

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>   // remove
#include <cstdlib>  // mkdtemp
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
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// Minimal blocking TCP client: connect, send, recv-to-close.
struct Client {
  int fd = -1;
  explicit Client(int port) {
    fd = fleet::net::socket(AF_INET, SOCK_STREAM, 0);
    FLEET_CHECK(fd >= 0);
    struct timeval tv{};  // spelled with the tag for clarity; struct timeval is the elaborated type specifier and always names the type -- the bare tag also works in C++ once declared, so this is style, not a fix;
                          // safety net so a hung server fails the test, not the suite
    tv.tv_sec = 10;
    FLEET_CHECK(fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) == 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    FLEET_CHECK(::inet_pton(AF_INET, "127.0.0.1", &a.sin_addr) == 1);
    FLEET_CHECK(fleet::net::connect(fd, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0);
  }
  ~Client() {
    if (fd >= 0) fleet::net::close(fd);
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
      if (n == 0) return out;  // server closed: full response received
      const int e = errno;
      if (e == EINTR) continue;
      return out;  // EAGAIN (client timeout) or reset: hand back what we got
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
  const std::string head =
      raw.substr(0, head_end == std::string::npos ? raw.size() : head_end);
  const std::string low = to_lower(head);
  const std::string key = "\r\n" + name_lower + ": ";
  const auto p = low.find(key);
  if (p == std::string::npos) return {};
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
  FLEET_CHECK(f.good());  // close() failures surface here
}

// Best-effort scope cleanup for /tmp fixtures (deepest dirs first).
struct Cleanup {
  std::vector<std::string> files;
  std::vector<std::string> dirs;
  ~Cleanup() {
    for (const auto& f : files) ::remove(f.c_str());
    for (const auto& d : dirs) ::rmdir(d.c_str());
  }
};

bool all_digits(const std::string& s) {
  if (s.empty()) return false;
  for (const char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

}  // namespace

FLEET_CASE(httpsrv, minimal_get_static_200) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-static-");
  clean.dirs.push_back(dir);
  const std::string html = "<!doctype html>\n"
                           "<html>\n"
                           "<body>\n"
                           "<p>hello fleet</p>\n"
                           "</body>\n"
                           "</html>\n";  // exactly 6 lines
  write_file(dir + "/index.html", html);
  clean.files.push_back(dir + "/index.html");

  fleet::httpsrv::Server srv;  // destructor stops; no explicit stop needed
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

  const std::string body = R"({"pong":true})";  // 13 bytes
  Client c(srv.chosen_port());
  c.send_all(build_request("GET", "/api/ping"));
  const std::string raw = c.recv_to_close();
  FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 200", 0) == 0);
  const std::string cl = header_value(raw, "content-length");
  FLEET_CHECK(all_digits(cl));
  FLEET_CHECK_EQ(cl, std::to_string(body.size()));  // exact Content-Length on the wire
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
    std::string copied(req.body);  // lifetime rule: copy out of req.body NOW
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
  FLEET_CHECK(body_of(raw) == payload);  // roundtrip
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
  srv.route("/known", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "known\n";
  });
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
  clean.dirs.push_back(web);  // deepest first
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

  const char* probes[] = {"/../secret", "/%2e%2e/secret", "/..%2fsecret",
                          "/web/../secret", "//../secret"};
  for (const char* probe : probes) {
    Client c(port);
    c.send_all(build_request("GET", probe));
    const std::string raw = c.recv_to_close();
    FLEET_CHECK(status_line(raw).rfind("HTTP/1.1 404", 0) == 0);
    FLEET_CHECK(raw.find(secret) == std::string::npos);  // never leaks outside
  }

  Client ok(port);  // sanity: the legit root file still serves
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
                           "</html>\n";  // exactly 6 lines (61 bytes)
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

  const fleet::Result again = a.start(port);  // same instance, already started
  FLEET_CHECK(!again.ok());

  fleet::httpsrv::Server b;  // SO_REUSEADDR still forbids two listeners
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
  a.stop();  // idempotent; destructor's third call is fine too
  // S6 (audit T6): stop() zeroes chosen_port_, which is what http_server.hpp always
  // promised ("0 before / after stop"). ADDED assertion â€” no old assertion changed; no
  // case in this suite read chosen_port() after a stop(), which is how it stayed unseen.
  const int port_after_stop = a.chosen_port();
  FLEET_CHECK_EQ(port_after_stop, 0);

  fleet::httpsrv::Server b;
  const fleet::Result rb = b.start(port);  // same port binds again right away
  FLEET_CHECK(rb.ok());
  FLEET_CHECK_EQ(b.chosen_port(), port);
}

FLEET_CASE(httpsrv, malformed_request_gets_error) {
  fleet::httpsrv::Server srv;
  srv.route("/x", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "x";
  });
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
}  // namespace

FLEET_CASE(httpsrv, auth_hook_runs_before_route) {
  Cleanup clean;
  const std::string dir = make_tmp_dir("httpsrv-hook-");
  clean.dirs.push_back(dir);
  write_file(dir + "/index.html", "hook-static\n");
  clean.files.push_back(dir + "/index.html");

  std::mutex mu;
  std::vector<std::string> log;  // observation order, append-only
  std::string seen_query;
  fleet::httpsrv::Server srv;
  srv.set_static_dir(dir);
  srv.route("/api/hook", [&](const fleet::http::Request&, fleet::http::Response& res) {
    std::lock_guard<std::mutex> lk(mu);
    log.push_back("route");
    res.body = "routed\n";
  });
  srv.set_pre_hook([&](const fleet::http::Request& rq)
                       -> std::optional<fleet::http::Response> {
    std::lock_guard<std::mutex> lk(mu);
    log.push_back("hook " + rq.method + " " + rq.path);
    seen_query = rq.raw_query;  // the hook must be able to see a query-param credential
    return std::nullopt;        // allow everything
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
  FLEET_CHECK(body == "routed\n");  // allowed through: the ROUTE answered
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(log.size(), 2u);
    const std::string first = log.empty() ? std::string() : log[0];
    FLEET_CHECK_EQ(first, std::string("hook GET /api/hook"));  // hook FIRST
    const std::string second = log.size() > 1 ? log[1] : std::string();
    FLEET_CHECK_EQ(second, std::string("route"));              // route SECOND
    const std::string q = seen_query;
    FLEET_CHECK_EQ(q, std::string("token=abc"));
  }

  // An allowing hook leaves static semantics alone â€” and it ran for the static request too,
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
    FLEET_CHECK_EQ(log.size(), 3u);  // hook, route (request 1) + hook (request 2, static)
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
  srv.set_pre_hook([&](const fleet::http::Request& rq)
                       -> std::optional<fleet::http::Response> {
    hook_calls.fetch_add(1);
    if (rq.path == "/api/secret") return reject_401();
    return std::nullopt;
  });
  const fleet::Result r = srv.start(0);
  FLEET_CHECK(r.ok());

  const std::string want = "{\"error\":\"unauthorized\"}";  // 24 bytes
  Client c(srv.chosen_port());
  c.send_all(build_request("POST", "/api/secret", "{\"jsonrpc\":\"2.0\"}"));
  const std::string raw = c.recv_to_close();
  const std::string status = status_line(raw);
  FLEET_CHECK(status.rfind("HTTP/1.1 401", 0) == 0);
  const std::string body = body_of(raw);
  FLEET_CHECK(body == want);  // the hook's Response, verbatim, not wrapped
  const std::string ctype = header_value(raw, "content-type");
  FLEET_CHECK_EQ(ctype, std::string("application/json"));  // its header survived too
  const std::string cl = header_value(raw, "content-length");
  FLEET_CHECK_EQ(cl, std::to_string(want.size()));  // dump() sized the hook body
  FLEET_CHECK(raw.find("SECRET-PAYLOAD") == std::string::npos);
  FLEET_CHECK(!route_ran.load());  // THE proof: dispatch never reached the route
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
  srv.set_pre_hook([&](const fleet::http::Request& rq)
                       -> std::optional<fleet::http::Response> {
    std::lock_guard<std::mutex> lk(mu);
    ++hook_calls;
    seen_path = rq.path;
    return reject_401();  // reject everything, including the page itself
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
  FLEET_CHECK(raw.find("STATIC-PAGE-CONTENT") == std::string::npos);  // file never served
  {
    std::lock_guard<std::mutex> lk(mu);
    FLEET_CHECK_EQ(hook_calls, 1);
    const std::string path = seen_path;
    FLEET_CHECK_EQ(path, std::string("/"));  // the hook saw the static target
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
  srv.route("/api/ping", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body = "pong\n";
  });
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
  // until stop() â€” a server polled every 2-5 s accumulates tens of thousands of them.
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
  FLEET_CHECK_EQ(before, 0u);  // nothing registered until the first connection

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
  FLEET_CHECK_EQ(served.load(), kConns);  // all 24 really were served
  FLEET_CHECK(resident > 0);              // the last worker is still registered ...
  FLEET_CHECK(resident <= 4);             // ... and NOT one per request (was 24 pre-fix)

  srv.stop();
  const std::size_t after_stop = srv.worker_thread_count();
  FLEET_CHECK_EQ(after_stop, 0u);  // stop() still drains the whole registry
}
