// test_http_client.cpp — fleet-cpp suite "httpclient".
// Real-socket tests: fleet::httpsrv::Server instances (route handlers) as the
// honest server, plus one self-contained raw BSD-socket fake for
// close-delimited bodies and protocol garbage. Every Server is stopped by its
// destructor (RAII, src/core/http_server.hpp:39); every fake thread is JOINED
// and its listen socket CLOSED before the test ends. Ports are ephemeral:
// start(0) + chosen_port() (server), bind(port 0) + getsockname (fake).
//
// Scoped enums are never streamed: fleet::Code is compared with == inside
// FLEET_CHECK, never through FLEET_CHECK_EQ (core/test.hpp).
#include "core/compat/win_posix.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (core/test.hpp)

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
#if !defined(_WIN32)
#include <sys/time.h>
#endif
#include <sys/types.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <mutex>
#include <string>
#include <thread>
#include <utility> // std::move (RawFake payload)

namespace {

// ---------------------------------------------------------------------------
// One-shot raw HTTP peer for the protocol-edge tests. Binds an ephemeral port,
// a thread accept()s exactly one connection, drains the request head, sends the
// scripted bytes verbatim, and closes. Bounded everywhere (SO_RCVTIMEO on the
// listen fd + on the accepted socket, SO_SNDTIMEO on the accepted socket), so
// the destructor's join can never hang even if the test failed before calling
// get() or the client bailed out early.
// ---------------------------------------------------------------------------
class RawFake {
public:
  explicit RawFake(std::string payload) : payload_(std::move(payload)) {
    listen_fd_ = fleet::net::socket(AF_INET, SOCK_STREAM, 0);
    FLEET_CHECK(listen_fd_ >= 0);
    const int one = 1;
    FLEET_CHECK(fleet::net::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ==
                0);
    struct timeval atv{}; // accept() wakes every second so the bounded loop below can exit
    atv.tv_sec = 1;
    FLEET_CHECK(fleet::net::setsockopt(listen_fd_, SOL_SOCKET, SO_RCVTIMEO, &atv, sizeof atv) == 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = 0; // ephemeral
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    FLEET_CHECK(::bind(listen_fd_, reinterpret_cast<const sockaddr*>(&a), sizeof a) == 0);
    FLEET_CHECK(::listen(listen_fd_, 4) == 0);
    sockaddr_in b{};
    socklen_t blen = sizeof b;
    FLEET_CHECK(::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&b), &blen) == 0);
    port_ = ntohs(b.sin_port);
    FLEET_CHECK(port_ > 0);
    th_ = std::thread([this] { run(); });
  }

  ~RawFake() {
    if (th_.joinable())
      th_.join(); // thread is deadline-bounded: this returns
    if (listen_fd_ >= 0) {
      fleet::net::close(listen_fd_);
      listen_fd_ = -1;
    }
  }

  RawFake(const RawFake&) = delete;
  RawFake& operator=(const RawFake&) = delete;

  int port() const { return port_; }

  // Bytes the fake read from the request (mutex-guarded: safe to read while
  // the thread is still alive).
  std::string request_snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    return request_;
  }

private:
  void run() {
    int fd = -1;
    for (int i = 0; i < 12 && fd < 0; ++i) { // ≤ ~12 s worst case, then give up
      fd = fleet::net::accept(listen_fd_, nullptr, nullptr);
      if (fd < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        continue;
      if (fd < 0)
        break;
    }
    if (fd < 0)
      return; // the test never connected: bounded exit, nothing to serve

    struct timeval tv{}; // spelled with the tag for clarity; struct timeval is the elaborated type
                         // specifier and always names the type -- the bare tag also works in C++
                         // once declared, so this is style, not a fix.
    tv.tv_sec = 5;
    fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    fleet::net::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    char b[4096];
    for (;;) {
      const ssize_t n = fleet::net::recv(fd, b, sizeof b, 0);
      if (n <= 0)
        break; // peer closed / fake deadline: send what was scripted anyway
      std::lock_guard<std::mutex> lk(mu_);
      request_.append(b, static_cast<size_t>(n));
      if (request_.find("\r\n\r\n") != std::string::npos)
        break;
    }

    size_t off = 0;
    while (off < payload_.size()) {
      // MSG_NOSIGNAL here too: our peer may have left (client rejects garbage
      // and hangs up) — SIGPIPE must not kill the test binary.
      const ssize_t n =
          fleet::net::send(fd, payload_.data() + off, payload_.size() - off, MSG_NOSIGNAL);
      if (n > 0) {
        off += static_cast<size_t>(n);
        continue;
      }
      if (n < 0 && errno == EINTR)
        continue;
      break; // EPIPE/ECONNRESET/EAGAIN: client gone; nothing left to do
    }
    fleet::net::close(fd);
  }

  std::string payload_;
  std::string request_;
  mutable std::mutex mu_;
  int listen_fd_ = -1;
  int port_ = 0;
  std::thread th_;
};

constexpr int kTimeoutMs = 3000;

} // namespace

// --- against the real server ------------------------------------------------

FLEET_CASE(httpclient, get_ok_body_roundtrip) {
  fleet::httpsrv::Server srv; // destructor calls stop() (RAII)
  srv.route("/ok", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.set_header("Content-Type", "text/plain; charset=utf-8");
    res.body = "hello";
  });
  const fleet::Result sr = srv.start(0); // ephemeral port
  FLEET_CHECK(sr.ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/ok", resp, kTimeoutMs);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body, std::string("hello"));
  const std::string* ct = resp.header("content-type");
  FLEET_CHECK(ct != nullptr);
  FLEET_CHECK_EQ(resp.reason, std::string("OK"));
}

FLEET_CASE(httpclient, get_404_is_ok_exchange) {
  // The transport honesty rule: a completed exchange with an unrouted path is
  // Ok, NOT an error — the caller inspects .status.
  fleet::httpsrv::Server srv;
  srv.route("/known",
            [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "known\n"; });
  const fleet::Result sr = srv.start(0);
  FLEET_CHECK(sr.ok());

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", srv.chosen_port(),
                                                 "/nope-not-here-404", resp, kTimeoutMs);
  FLEET_CHECK(r.ok()); // the exchange happened
  FLEET_CHECK_EQ(resp.status, 404);
  FLEET_CHECK(!resp.body.empty()); // server's 404 body arrived
}

FLEET_CASE(httpclient, headers_lowercased) {
  fleet::httpsrv::Server srv;
  srv.route("/h", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.set_header("X-Foo", "Bar"); // mixed case on the wire
    res.set_header("Content-Type", "application/json");
    res.body = "{}";
  });
  const fleet::Result sr = srv.start(0);
  FLEET_CHECK(sr.ok());

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::httpclient::get("127.0.0.1", srv.chosen_port(), "/h", resp, kTimeoutMs);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const std::string* v = resp.header("x-foo"); // lookup must be lowercase
  FLEET_CHECK(v != nullptr);
  FLEET_CHECK(v != nullptr && *v == "Bar");     // value kept, OWS trimmed
  FLEET_CHECK(resp.header("X-Foo") == nullptr); // non-lowercase needle: miss by contract
  FLEET_CHECK(resp.header("x-missing") == nullptr);
}

FLEET_CASE(httpclient, max_body_refused) {
  fleet::httpsrv::Server srv;
  srv.route("/big", [](const fleet::http::Request&, fleet::http::Response& res) {
    res.body.assign(2 * 1024 * 1024, 'x'); // 2 MiB, Content-Length: 2097152
  });
  const fleet::Result sr = srv.start(0);
  FLEET_CHECK(sr.ok());

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::httpclient::get("127.0.0.1", srv.chosen_port(), "/big", resp, kTimeoutMs, 64 * 1024);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError); // never stream a scoped enum
  FLEET_CHECK(r.detail.find("exceeds cap") != std::string::npos);
  // Failure ⇒ out stays cleared (documented partial-state rule).
  FLEET_CHECK_EQ(resp.status, 0);
  FLEET_CHECK(resp.body.empty());
  FLEET_CHECK(resp.headers.empty());
}

FLEET_CASE(httpclient, connrefused_timeout) {
  // Nothing listens on 127.0.0.1:1 (connecting needs no privilege; only
  // binding would). Spec policy: connect failure ⇒ Code::Timeout.
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", 1, "/x", resp, 1000);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::Timeout); // compared, not streamed
  FLEET_CHECK_EQ(r.hint, std::string("host unreachable or slow"));
  FLEET_CHECK(resp.body.empty());
}

FLEET_CASE(httpclient, bad_args_rejected) {
  // Validation must reject before any socket is opened.
  fleet::httpclient::ClientResponse resp;
  const fleet::Result no_slash = fleet::httpclient::get("127.0.0.1", 80, "metrics", resp, 1000);
  FLEET_CHECK(no_slash.code == fleet::Code::BadArgs);
  const fleet::Result space = fleet::httpclient::get("127.0.0.1", 80, "/a b", resp, 1000);
  FLEET_CHECK(space.code == fleet::Code::BadArgs);
  const fleet::Result ctl = fleet::httpclient::get("127.0.0.1", 80, "/a\r\nX: y", resp, 1000);
  FLEET_CHECK(ctl.code == fleet::Code::BadArgs);
  const fleet::Result empty_path = fleet::httpclient::get("127.0.0.1", 80, "", resp, 1000);
  FLEET_CHECK(empty_path.code == fleet::Code::BadArgs);
  const fleet::Result bad_port = fleet::httpclient::get("127.0.0.1", 0, "/", resp, 1000);
  FLEET_CHECK(bad_port.code == fleet::Code::BadArgs);
  const fleet::Result bad_timeout = fleet::httpclient::get("127.0.0.1", 80, "/", resp, 0);
  FLEET_CHECK(bad_timeout.code == fleet::Code::BadArgs);
  FLEET_CHECK(resp.body.empty()); // out cleared on every failure
}

// --- against the raw fake ---------------------------------------------------

FLEET_CASE(httpclient, close_delimited_body) {
  // No Content-Length at all: the body ends at the fake's close().
  const std::string payload = "HTTP/1.1 200 OK\r\n"
                              "Connection: close\r\n"
                              "X-Marker: nodata\r\n"
                              "\r\n"
                              "close-delimited-body-bytes\n";
  RawFake fake(payload);

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::httpclient::get("127.0.0.1", fake.port(), "/anything", resp, kTimeoutMs);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body, std::string("close-delimited-body-bytes\n"));
  const std::string* marker = resp.header("x-marker");
  FLEET_CHECK(marker != nullptr);

  // What the client actually put on the wire (fake saw the whole head before
  // it could reply).
  const std::string seen = fake.request_snapshot();
  FLEET_CHECK(seen.rfind("GET /anything HTTP/1.1\r\n", 0) == 0);
  FLEET_CHECK(seen.find("\r\nHost: 127.0.0.1:" + std::to_string(fake.port()) + "\r\n") !=
              std::string::npos);
  FLEET_CHECK(seen.find("\r\nUser-Agent: fleet-collector/1\r\n") != std::string::npos);
  FLEET_CHECK(seen.find("\r\nAccept: */*\r\n") != std::string::npos);
  FLEET_CHECK(seen.find("\r\nConnection: close\r\n\r\n") != std::string::npos);
}

FLEET_CASE(httpclient, bad_status_line_garbage) {
  RawFake fake("HELLO\r\n\r\n"); // not a status line at all
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", fake.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError);
  FLEET_CHECK(r.detail.find("status line") != std::string::npos);
  FLEET_CHECK(resp.body.empty());
}

FLEET_CASE(httpclient, transfer_encoding_rejected) {
  RawFake fake("HTTP/1.1 200 OK\r\n"
               "Transfer-Encoding: chunked\r\n"
               "\r\n"
               "5\r\nhello\r\n0\r\n\r\n");
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", fake.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError);
  FLEET_CHECK(r.detail.find("Transfer-Encoding") != std::string::npos);
  FLEET_CHECK(resp.body.empty());
}

// --- protocol edges the audit read but never exercised (H1, H2, H4, H6) -----

FLEET_CASE(httpclient, bare_lf_status_line_rejected) {
  // H1 (http_client.cpp:151-153): strict CRLF — parse_head scans every '\n'
  // and refuses when the preceding byte is not '\r'. The head still has to
  // COMPLETE for parse_head to run at all (the framing scan looks for a real
  // CRLFCRLF at :466), so only the status line's terminator is bare LF here.
  // That gate runs BEFORE the status-line shape gate at :162-165, so the
  // detail names the LF, not "bad status line".
  RawFake fake("HTTP/1.1 200 OK\n"
               "Content-Length: 0\r\n"
               "\r\n");
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", fake.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError);
  FLEET_CHECK(r.detail.find("bare LF") != std::string::npos);
  // Refusal ⇒ out stays cleared (documented partial-state rule).
  FLEET_CHECK_EQ(resp.status, 0);
  FLEET_CHECK(resp.body.empty());
  FLEET_CHECK(resp.headers.empty());
}

FLEET_CASE(httpclient, duplicate_content_length_conflicting) {
  // H2 (:194-200): the first Content-Length text is kept in cl_seen; a second
  // CL whose TEXT differs is "smuggling" and refuses the whole exchange (the
  // compare is textual, so even "5" vs "05" conflicts).
  RawFake conflict("HTTP/1.1 200 OK\r\n"
                   "Content-Length: 5\r\n"
                   "Content-Length: 6\r\n"
                   "\r\n"
                   "12345");
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r_conflict =
      fleet::httpclient::get("127.0.0.1", conflict.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r_conflict.ok());
  FLEET_CHECK(r_conflict.code == fleet::Code::RemoteError);
  FLEET_CHECK(r_conflict.detail.find("conflicting duplicate Content-Length") != std::string::npos);
  FLEET_CHECK_EQ(resp.status, 0);
  FLEET_CHECK(resp.body.empty());
  FLEET_CHECK(resp.headers.empty());

  // The tolerated half of the same rule (:199's `value != cl_seen` is false for
  // text-equal duplicates): one effective CL, the exchange completes and the
  // body frames exactly by that CL.
  RawFake agrees("HTTP/1.1 200 OK\r\n"
                 "Content-Length: 5\r\n"
                 "Content-Length: 5\r\n"
                 "\r\n"
                 "12345");
  fleet::httpclient::ClientResponse resp_same;
  const fleet::Result r_agree =
      fleet::httpclient::get("127.0.0.1", agrees.port(), "/x", resp_same, kTimeoutMs);
  FLEET_CHECK(r_agree.ok());
  FLEET_CHECK_EQ(resp_same.status, 200);
  FLEET_CHECK_EQ(resp_same.body, std::string("12345"));
}

FLEET_CASE(httpclient, truncated_body_reports_counts) {
  // H4 (:481-488): with CL present the loop sets done only at got >= cl, so a
  // peer that hangs up after 40 of the promised 100 body bytes is refused —
  // never Ok with a short body — and the detail carries both counts.
  const std::string payload = "HTTP/1.1 200 OK\r\n"
                              "Content-Length: 100\r\n"
                              "\r\n"
                              "0123456789012345678901234567890123456789"; // exactly 40 body bytes
  RawFake fake(payload);
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", fake.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError);
  FLEET_CHECK(r.detail.find("40 of 100") != std::string::npos);
  FLEET_CHECK_EQ(resp.status, 0);
  FLEET_CHECK(resp.body.empty());
}

FLEET_CASE(httpclient, obs_fold_header_rejected) {
  // H6 (:182-183): a header line whose first byte is SP/HT is an obs-fold
  // continuation. Nothing in this parser folds, so the line is caught ahead of
  // the colon/token rules and the exchange is refused — it is never appended to
  // the previous header's value.
  RawFake fake("HTTP/1.1 200 OK\r\n"
               "X-Foo: Bar\r\n"
               " continued-value\r\n"
               "Content-Length: 0\r\n"
               "\r\n");
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", fake.port(), "/x", resp, kTimeoutMs);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::RemoteError);
  FLEET_CHECK(r.detail.find("obs-fold") != std::string::npos);
  FLEET_CHECK(resp.headers.empty()); // no folded pair landed, and out stays cleared
  FLEET_CHECK_EQ(resp.status, 0);
  FLEET_CHECK(resp.body.empty());
}

// --- POST: the payload half of the transport ------------------------------

FLEET_CASE(httpclient, post_body_and_both_framing_headers_arrive) {
  // The listener is the SAME in-suite server the GET cases above use, and the httpsrv
  // suite already proves it parses a request body (test_http_server.cpp:218-247,
  // "post_body_echo") — so nothing here is a peer invented for the occasion. What this
  // case pins is the frame post() owns: the payload must reach the handler intact, the
  // verb must be POST on the wire, and BOTH framing headers — the caller's media type
  // as Content-Type, and Content-Length in BYTES — must have arrived, because a handler
  // whose request had no body or no length never saw a framed ask at all.
  fleet::httpsrv::Server srv; // destructor calls stop() (RAII)
  std::mutex seen_mu;
  std::string seen_method;
  std::string seen_type;
  std::string seen_len;
  std::string seen_key;
  srv.route("/echo", [&](const fleet::http::Request& req, fleet::http::Response& res) {
    std::string copied(req.body); // lifetime rule: copy out of req.body NOW
    {
      std::lock_guard<std::mutex> lk(seen_mu);
      seen_method = req.method;
      const std::string* ct = req.header("content-type"); // lookup is lowercase
      if (ct != nullptr)
        seen_type = *ct;
      const std::string* cl = req.header("content-length");
      if (cl != nullptr)
        seen_len = *cl;
      const std::string* k = req.header("x-api-key");
      if (k != nullptr)
        seen_key = *k;
    }
    res.body = std::move(copied);
  });
  const fleet::Result sr = srv.start(0); // ephemeral port
  FLEET_CHECK(sr.ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  // A payload of the shape a git ask really carries: a want line, a NUL, and CRLF
  // pairs inside the body. Content-Length counts BYTES, so this must survive whole —
  // a text framing or a length taken from anything but body.size() would break it.
  std::string payload = "want 0000000000000000000000000000000000000000 refs/heads/x\n";
  payload += std::string(1, '\0');
  payload += "pack\r\n\r\nend";

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::post("127.0.0.1", port, "/echo", resp, kTimeoutMs,
                                                  payload, "application/x-git-upload-pack-request");
  FLEET_CHECK(r.ok()); // a completed exchange is Ok at any status (transport law)
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body, payload); // the listener echoed exactly those bytes
  {
    std::lock_guard<std::mutex> lk(seen_mu);
    FLEET_CHECK(seen_method == "POST");
    FLEET_CHECK_EQ(seen_type, std::string("application/x-git-upload-pack-request"));
    FLEET_CHECK_EQ(seen_len, std::to_string(payload.size()));
    FLEET_CHECK(seen_key.empty()); // nothing extra was invented into the frame
  }

  // The caller's OWN headers still travel alongside the two framing lines — this is
  // the shape the git seam uses for every ask (its askHeaders carries X-Api-Key).
  const std::vector<std::pair<std::string, std::string>> extra{{"X-Api-Key", "sekret"}};
  fleet::httpclient::ClientResponse resp_keyed;
  const fleet::Result r2 =
      fleet::httpclient::post("127.0.0.1", port, "/echo", resp_keyed, kTimeoutMs, payload,
                              "application/x-git-upload-pack-request", 1024u * 1024u, extra);
  FLEET_CHECK(r2.ok());
  FLEET_CHECK_EQ(resp_keyed.status, 200);
  FLEET_CHECK_EQ(resp_keyed.body, payload);
  {
    std::lock_guard<std::mutex> lk(seen_mu);
    FLEET_CHECK_EQ(seen_key, std::string("sekret"));
  }
}

FLEET_CASE(httpclient, post_refuses_a_frame_it_does_not_own) {
  // Nothing here opens a socket: the payload frame is weighed with the arguments,
  // before resolve, exactly as get()'s BadArgs cases above are.
  fleet::httpclient::ClientResponse resp;
  const std::string body = "want ...\n";
  const fleet::Result no_type =
      fleet::httpclient::post("127.0.0.1", 80, "/x", resp, 1000, body, "");
  FLEET_CHECK(no_type.code == fleet::Code::BadArgs);
  FLEET_CHECK(no_type.message.find("content_type is empty") != std::string::npos);
  const fleet::Result two_lines = fleet::httpclient::post("127.0.0.1", 80, "/x", resp, 1000, body,
                                                          "text/plain\r\nX-Injected: y");
  FLEET_CHECK(two_lines.code == fleet::Code::BadArgs);
  FLEET_CHECK(two_lines.message.find("content_type contains CR or LF") != std::string::npos);
  const std::vector<std::pair<std::string, std::string>> doubled{{"Content-Length", "5"}};
  const fleet::Result doubled_frame = fleet::httpclient::post(
      "127.0.0.1", 80, "/x", resp, 1000, body, "application/octet-stream", 1024u * 1024u, doubled);
  FLEET_CHECK(doubled_frame.code == fleet::Code::BadArgs);
  FLEET_CHECK(doubled_frame.message.find("duplicates a frame") != std::string::npos);
  FLEET_CHECK_EQ(resp.status, 0); // out stays cleared on every refusal
  FLEET_CHECK(resp.body.empty());
}
