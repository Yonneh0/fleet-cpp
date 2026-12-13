// test_memory_proxy.cpp — fleet-cpp suite "memproxy" (P14-3 control proxy).
// The pure half of memory_proxy is pinned with NO socket (builders, the action
// gate, the honest map, the status map); the transport's honest classes are
// pinned with the two patterns this suite already ships — a one-shot raw
// BSD-socket fake (test_http_client.cpp:31-127, copied trimmed: the fake answers
// scripted bytes verbatim) for the upstream-answered legs, and an UNBOUND port
// (test_http_client.cpp:219 pins get to port 1) for the memoryd-down leg.
// Scoped enums (fleet::Code) are never streamed: compared with == inside FLEET_CHECK
// (test.hpp:49-58 + test_config.cpp:5-6 precedent).
#include "core/compat/win_posix.hpp"
#include "core/honesty.hpp"     // fleet::{Result,Code,to_string} vocabulary words
#include "core/http.hpp"        // fleet::http::Request (the route shape in)
#include "core/http_client.hpp" // fleet::httpclient::ClientResponse
#include "core/memory_proxy.hpp"
#include "core/ops.hpp"  // fleet::ops::status_for — pinned UNCHANGED (§6-8)
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ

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
#include <utility>

#include <cstdint>

// G17 (the ts family: full ISO-8601 UTC at the data edge). The rules exercised by
// the cases appended below live in the CONTROL TU, which fleet-test never links —
// Makefile:14-15 names control_server.cpp as a fleet-CONTROL input only, because it
// owns main(). It is included here with that one name renamed, so these cases run
// the REAL emitter rules and not a transcription of them: everything else the control
// TU defines is inside its own unnamed namespace, i.e. internal to this TU, so no
// Makefile line and no new file is needed. The harness's main() (core/test.cpp) is
// untouched by the rename.
#define main control_main_never_called
#include "../servers/control_server.cpp"
#undef main

namespace {

// ---------------------------------------------------------------------------
// One-shot raw HTTP peer — the fake-upstream pattern of test_http_client.cpp
// (copied trimmed, same bounded discipline: SO_RCVTIMEO/SO_SNDTIMEO on the
// accepted socket, joinable-thread join in the destructor, ephemeral port via
// bind(port 0) + getsockname). It answers the scripted bytes VERBATIM.
// ---------------------------------------------------------------------------
class RawFake {
public:
  explicit RawFake(std::string payload) : payload_(std::move(payload)) {
    listen_fd_ = fleet::net::socket(AF_INET, SOCK_STREAM, 0);
    FLEET_CHECK(listen_fd_ >= 0);
    const int one = 1;
    FLEET_CHECK(fleet::net::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ==
                0);
    struct timeval atv{}; // spelled with the tag for clarity; struct timeval is the elaborated type
                          // specifier and always names the type -- the bare tag also works in C++
                          // once declared, so this is style, not a fix.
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
      th_.join();
    if (listen_fd_ >= 0) {
      fleet::net::close(listen_fd_);
      listen_fd_ = -1;
    }
  }

  RawFake(const RawFake&) = delete;
  RawFake& operator=(const RawFake&) = delete;

  int port() const { return port_; }

  std::string request_snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    return request_;
  }

private:
  void run() {
    int fd = -1;
    for (int i = 0; i < 12 && fd < 0; ++i) {
      fd = fleet::net::accept(listen_fd_, nullptr, nullptr);
      if (fd < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        continue;
      if (fd < 0)
        break;
    }
    if (fd < 0)
      return;

    struct timeval tv{}; // spelled with the tag for clarity; struct timeval is the elaborated type
                         // specifier and always names the type -- the bare tag also works in C++
                         // once declared, so this is style, not a fix.
    tv.tv_sec = 5;
    fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    fleet::net::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    char buf[4096];
    for (;;) {
      const ssize_t n = fleet::net::recv(fd, buf, sizeof buf, 0);
      if (n <= 0)
        break;
      std::lock_guard<std::mutex> lk(mu_);
      request_.append(buf, static_cast<size_t>(n));
      if (request_.find("\r\n\r\n") != std::string::npos)
        break;
    }

    size_t off = 0;
    while (off < payload_.size()) {
      const ssize_t n =
          fleet::net::send(fd, payload_.data() + off, payload_.size() - off, MSG_NOSIGNAL);
      if (n > 0) {
        off += static_cast<size_t>(n);
        continue;
      }
      if (n < 0 && errno == EINTR)
        continue;
      break;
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

fleet::memproxy::Endpoint make_endpoint(int port) {
  fleet::memproxy::Endpoint ep;
  ep.host = "127.0.0.1";
  ep.port = port;
  return ep;
}

} // namespace

// ---- §6-1: the claims builder passes the query through VERBATIM --------------
FLEET_CASE(memproxy, mp_claims_query_verbatim) {
  fleet::http::Request req;
  req.method = "GET";
  req.path = "/api/memory/claims";
  req.raw_query = "tier=T1&state=disabled&q=a%20b%2Bc&page=2&size=25";
  const fleet::memproxy::Forward f = fleet::memproxy::claims_query(req);
  FLEET_CHECK_EQ(f.method, std::string("GET"));
  FLEET_CHECK_EQ(f.path,
                 std::string("/api/claims?tier=T1&state=disabled&q=a%20b%2Bc&page=2&size=25"));
  FLEET_CHECK(f.body.empty());
  FLEET_CHECK(f.action.empty());

  // No query at all: the bare origin-form target — no synthesized "?".
  fleet::http::Request bare;
  bare.path = "/api/memory/claims";
  const fleet::memproxy::Forward fb = fleet::memproxy::claims_query(bare);
  FLEET_CHECK_EQ(fb.path, std::string("/api/claims"));
  // A browser-side cursor the proxy must NOT interpret, only carry.
  fleet::http::Request odd;
  odd.path = "/api/memory/claims";
  odd.raw_query = "nope=&x=%2";
  const fleet::memproxy::Forward fo = fleet::memproxy::claims_query(odd);
  FLEET_CHECK_EQ(fo.path, std::string("/api/claims?nope=&x=%2"));
}

// ---- §6-2: the trace builder --------------------------------------------------
FLEET_CASE(memproxy, mp_trace_builder) {
  fleet::http::Request req;
  req.method = "GET";
  req.path = "/api/memory/trace";
  req.raw_query = "claim_id=c-0d1e2f3a4b";
  const fleet::memproxy::Forward f = fleet::memproxy::trace_query(req);
  FLEET_CHECK_EQ(f.method, std::string("GET"));
  FLEET_CHECK_EQ(f.path, std::string("/api/trace?claim_id=c-0d1e2f3a4b"));
  FLEET_CHECK(f.body.empty());
  // The two targets never alias each other (the routes are distinct forwards).
  fleet::http::Request c;
  c.path = "/api/memory/claims";
  c.raw_query = "claim_id=c-0d1e2f3a4b";
  const fleet::memproxy::Forward g = fleet::memproxy::claims_query(c);
  FLEET_CHECK(g.path != f.path);
}

// ---- §6-3: the op builder + ring-row verb mem-<action> -----------------------
FLEET_CASE(memproxy, mp_op_builder_and_ring_verb) {
  const std::string body =
      R"JSON({"claim_id":"c-0d1e2f3a4b","action":"disable","reason":"parked for review"})JSON";
  fleet::memproxy::OpBuild ok = fleet::memproxy::op_request(body, 1024u * 1024u);
  FLEET_CHECK(ok.outcome.ok());
  FLEET_CHECK_EQ(ok.req.method, std::string("POST"));
  FLEET_CHECK_EQ(ok.req.path, std::string("/api/lifecycle"));
  FLEET_CHECK_EQ(ok.req.body, body); // verbatim — the proxy rewrites nothing
  FLEET_CHECK_EQ(ok.verb, std::string("mem-disable"));

  // The five-set's words map to the five verbs, one word each (the ring
  // vocabulary alone; the durable op behind mem-drop is memoryd's retire).
  for (const std::string action : {"disable", "enable", "flag", "unflag", "drop"}) {
    FLEET_CHECK_EQ(fleet::memproxy::ring_verb(action), "mem-" + action);
  }

  // Anything outside the five cannot name a row and cannot be forwarded.
  fleet::memproxy::OpBuild no = fleet::memproxy::op_request(
      R"JSON({"claim_id":"c-0d1e2f3a4b","action":"retire"})JSON", 1024u * 1024u);
  FLEET_CHECK(!no.outcome.ok());
  FLEET_CHECK(no.outcome.code == fleet::Code::BadArgs);
  FLEET_CHECK(no.verb.empty()); // no class word = no ring row at all
  FLEET_CHECK(no.req.method.empty());
  fleet::memproxy::OpBuild no2 = fleet::memproxy::op_request(
      R"JSON({"claim_id":"c-0d1e2f3a4b","action":"drop","reason":"x","extra":1})JSON",
      1024u * 1024u);
  FLEET_CHECK(no2.outcome.ok()); // unknown EXTRA keys are memoryd's strict gate, not forked here
  FLEET_CHECK_EQ(no2.verb, std::string("mem-drop"));
  fleet::memproxy::OpBuild no3 =
      fleet::memproxy::op_request(R"JSON({"action":"disable"})JSON", 1024u * 1024u);
  FLEET_CHECK(!no3.outcome.ok());         // claim_id is required at the control edge
  FLEET_CHECK(!no3.outcome.hint.empty()); // honesty: every refusal ships a next step
}

// ---- §6-4: memoryd 401 maps to honest passthrough (no softer code) -----------
FLEET_CASE(memproxy, mp_upstream_401_passthrough) {
  // The fake-upstream pattern (test_http_client.cpp:31-127): a one-shot peer
  // answering the fixed 401 bytes — memoryd's own gate said no.
  const std::string denied = "{\"error\":\"denied\"}";
  RawFake fake("HTTP/1.1 401 Unauthorized\r\n"
               "Content-Length: " +
               std::to_string(denied.size()) + "\r\n\r\n" + denied);
  fleet::memproxy::Endpoint ep = make_endpoint(fake.port());
  ep.timeout_ms = kTimeoutMs;
  fleet::memproxy::Forward f;
  f.method = "POST";
  f.path = "/api/lifecycle";
  f.body = R"JSON({"claim_id":"c-0d1e2f3a4b","action":"disable","reason":"x"})JSON";
  f.action = "disable";
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::memproxy::post(ep, f, resp, fleet::memproxy::bearer_header("any-token-bytes"));
  FLEET_CHECK(r.ok()); // a completed exchange IS Ok — the STATUS is the caller's to read
  FLEET_CHECK_EQ(resp.status, 401);

  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, resp);
  FLEET_CHECK(d.answered);
  FLEET_CHECK_EQ(d.http_status, 401); // verbatim — 401 stays 401, no softer code
  FLEET_CHECK_EQ(d.passthrough_body, denied);
  FLEET_CHECK_EQ(d.row_status, std::string("fail"));
  FLEET_CHECK_EQ(d.row_code, std::string(fleet::to_string(fleet::Code::AuthFailed)));
}

// ---- §6-5: memoryd down/timeout -> honest quartet, no fake success -----------
FLEET_CASE(memproxy, mp_memoryd_down_honest) {
  // Pure leg: the map itself — every transport class keeps its own word and the
  // LANDED status_for heights (502/502/504), never softened, never Ok.
  const fleet::Result down = fleet::Result::fail(fleet::Code::HostUnreachable,
                                                 "memoryd refused the connect at '127.0.0.1:9121'",
                                                 "start it or fix the endpoint");
  const fleet::Result slow =
      fleet::Result::fail(fleet::Code::Timeout, "deadline exceeded", "host unreachable or slow");
  const fleet::Result proto =
      fleet::Result::fail(fleet::Code::RemoteError, "protocol garbage", "the port may serve TLS");
  for (const fleet::Result& t : {down, slow, proto}) {
    const fleet::memproxy::Decision d =
        fleet::memproxy::decide(t, fleet::httpclient::ClientResponse{});
    FLEET_CHECK(!d.answered);
    FLEET_CHECK(d.http_status >= 500 &&
                d.http_status <= 599); // an upstream-failure class, never 200
    FLEET_CHECK_EQ(d.row_status, std::string("fail"));
    FLEET_CHECK_EQ(d.row_code, std::string(fleet::to_string(t.code))); // the class WORD travels
    FLEET_CHECK(d.transport.code == t.code); // the quartet travels intact, unchanged
  }
  FLEET_CHECK_EQ(fleet::memproxy::decide(down, {}).http_status, 502); // down = 502-shaped
  FLEET_CHECK_EQ(fleet::memproxy::decide(slow, {}).http_status, 504); // slow = 504, distinct
  FLEET_CHECK_EQ(fleet::memproxy::decide(proto, {}).http_status, 502);

  // Live leg (the unbound-port pattern of test_http_client.cpp:219): NOTHING is
  // listening at port 1 — the connect is REFUSED, which this module answers as
  // HostUnreachable (the sshx.cpp:207/224 peer-reach word), i.e. 502-shaped.
  fleet::memproxy::Endpoint ep = make_endpoint(1);
  ep.timeout_ms = kTimeoutMs;
  fleet::memproxy::Forward f;
  f.method = "POST";
  f.path = "/api/lifecycle";
  f.body = "{}";
  f.action = "disable";
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::memproxy::post(ep, f, resp, {});
  FLEET_CHECK(!r.ok()); // never a fake success
  FLEET_CHECK(r.code == fleet::Code::HostUnreachable);
  FLEET_CHECK(!r.hint.empty()); // honesty: the refusal ships a next step
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, resp);
  FLEET_CHECK_EQ(d.http_status, 502);
  FLEET_CHECK_EQ(d.row_status, std::string("fail"));
  FLEET_CHECK_EQ(d.row_code, std::string(fleet::to_string(fleet::Code::HostUnreachable)));
}

// ---- §6-6: token injection into the forwarded header, NEVER echoed back ------
FLEET_CASE(memproxy, mp_bearer_injected_never_echoed) {
  // The bytes stand in for the real secret (glyph law: nothing here is ever a
  // real token); what is pinned is WHERE they go and where they never go.
  const std::string token = "s3cret-token-bytes";
  const auto hdrs = fleet::memproxy::bearer_header(token);
  FLEET_CHECK_EQ(hdrs.size(), 1u);
  FLEET_CHECK_EQ(hdrs[0].first, std::string("Authorization"));
  FLEET_CHECK_EQ(hdrs[0].second, "Bearer " + token);
  FLEET_CHECK(fleet::memproxy::bearer_header("").empty()); // no token = NO header at all

  // Injection: the fake peer's request snapshot MUST carry the header line.
  const std::string ok_body = "{\"ok\":true}";
  RawFake fake("HTTP/1.1 200 OK\r\n"
               "Content-Length: " +
               std::to_string(ok_body.size()) + "\r\n\r\n" + ok_body);
  fleet::memproxy::Endpoint ep = make_endpoint(fake.port());
  ep.timeout_ms = kTimeoutMs;
  fleet::memproxy::Forward f;
  f.method = "POST";
  f.path = "/api/lifecycle";
  f.body = R"JSON({"claim_id":"c-0d1e2f3a4b","action":"enable"})JSON";
  f.action = "enable";
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::memproxy::post(ep, f, resp, hdrs);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body, ok_body);
  const std::string wire = fake.request_snapshot();
  FLEET_CHECK(wire.find("Authorization: Bearer " + token) != std::string::npos);

  // Never echoed: no Result message from the hop carries the bytes — check the
  // whole quartet of every outcome this leg can produce.
  const fleet::memproxy::Decision d = fleet::memproxy::decide(r, resp);
  for (const fleet::Result& t : {r, d.transport}) {
    FLEET_CHECK(t.message.find(token) == std::string::npos);
    FLEET_CHECK(t.detail.find(token) == std::string::npos);
    FLEET_CHECK(t.hint.find(token) == std::string::npos);
  }

  // A CRLF token file keeps the '\r' (core/auth.cpp:154-157 law: the comment at
  // :154-156, the trim itself at :157) — that value is REFUSED
  // before any socket, naming the header NAME only, never the value.
  std::vector<std::pair<std::string, std::string>> bad{{"Authorization", "Bearer x\ry"}};
  fleet::httpclient::ClientResponse resp2;
  const fleet::Result bad_r = fleet::memproxy::post(ep, f, resp2, bad);
  FLEET_CHECK(!bad_r.ok());
  FLEET_CHECK(bad_r.code == fleet::Code::BadArgs); // raised BEFORE any socket opened
  FLEET_CHECK(bad_r.message.find("Authorization") != std::string::npos);
  FLEET_CHECK(bad_r.message.find("x\ry") == std::string::npos);
}

// ---- §6-7: body/size cap enforced BEFORE the forward (existing number) -------
FLEET_CASE(memproxy, mp_body_cap_before_forward) {
  // The cap is the EXISTING number: 1 MiB (http.hpp:44 default max_body_bytes,
  // http_client's default). Over it: refusal before parsing, before any socket,
  // with the honest quartet + next step.
  const std::size_t cap = 1024u * 1024u;
  std::string over(cap + 1, 'x');
  fleet::memproxy::OpBuild ob = fleet::memproxy::op_request(over, cap);
  FLEET_CHECK(!ob.outcome.ok());
  FLEET_CHECK(ob.outcome.code == fleet::Code::BadArgs);
  FLEET_CHECK(ob.outcome.message.find("1048577") != std::string::npos); // names the sizes
  FLEET_CHECK(ob.verb.empty()); // an over-body never reaches the ring
  FLEET_CHECK(ob.req.method.empty());

  // At exactly the cap the size gate passes (the JSON gate below is a different
  // refusal — proving the cap gate did not eat this body).
  std::string at(cap, 'x');
  fleet::memproxy::OpBuild at_ob = fleet::memproxy::op_request(at, cap);
  FLEET_CHECK(at_ob.outcome.message.find("over the 1048576 byte forward cap") == std::string::npos);

  // A tiny explicit cap behaves the same (the gate is the number, not a magic
  // constant baked into the code path).
  fleet::memproxy::OpBuild tiny = fleet::memproxy::op_request("{\"claim_id\":", 8u);
  FLEET_CHECK(!tiny.outcome.ok());
  FLEET_CHECK(tiny.outcome.message.find("over the 8 byte") != std::string::npos);

  // post() caps the forwarded body too, before any socket.
  fleet::memproxy::Endpoint ep = make_endpoint(1);
  ep.max_body = 16u;
  fleet::memproxy::Forward f;
  f.method = "POST";
  f.path = "/api/lifecycle";
  f.body = std::string(17u, 'y');
  f.action = "disable";
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::memproxy::post(ep, f, resp, {});
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::BadArgs); // an argument refusal, not a network outcome
}

// ---- §6-8: the status_for map is UNCHANGED for the proxy's codes -------------
// ops.cpp is NOT in this pack's file set; this case pins that the proxy rides
// the LANDED map (ops.cpp:7-37) — no new Codes, no new mappings.
FLEET_CASE(memproxy, mp_status_for_unchanged) {
  using fleet::ops::status_for;
  FLEET_CHECK_EQ(status_for(fleet::Code::Ok), 200);
  FLEET_CHECK_EQ(status_for(fleet::Code::BadArgs), 400);
  FLEET_CHECK_EQ(status_for(fleet::Code::AuthFailed), 401);
  FLEET_CHECK_EQ(status_for(fleet::Code::CapabilityUnavailable), 403);
  FLEET_CHECK_EQ(status_for(fleet::Code::HostUnreachable), 502);
  FLEET_CHECK_EQ(status_for(fleet::Code::RemoteError), 502);
  FLEET_CHECK_EQ(status_for(fleet::Code::Timeout), 504);
  FLEET_CHECK_EQ(status_for(fleet::Code::QueueFull), 503);
  FLEET_CHECK_EQ(status_for(fleet::Code::Internal), 500);
  // The proxy's own decisions ride THAT map (down stays 502, slow stays 504):
  const fleet::Result down = fleet::Result::fail(fleet::Code::HostUnreachable, "d", "h");
  FLEET_CHECK_EQ(fleet::memproxy::decide(down, {}).http_status, status_for(down.code));
}

// ===========================================================================
// G17 — the ts family at the data edge. /api/board, /api/events and the board_get
// tool emit the store form: ISO-8601 UTC, second precision. The rules under test
// are control's (the TU included at the top of this file), NOT a copy: this suite
// is the only place those rules are reachable, since fleet-test cannot link a TU
// that owns main(). Nothing here touches the collector's own "HH:MM:SS" rule —
// what is pinned is that the WIDENED field agrees with it, so the page's shortening
// is lossless against the clock the board was built on.
// ===========================================================================

// A checker for the shape the ticket names, written as a predicate over the OUTPUT.
// Not the emitting rule: the cases feed control's own function and test what it returns.
bool g17_is_full_iso(std::string_view s) {
  if (s.size() != 20u || s[10] != 'T' || s[19] != 'Z' || s[4] != '-' || s[7] != '-' ||
      s[13] != ':' || s[16] != ':') {
    return false;
  }
  const int digits[] = {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18};
  for (const int i : digits) {
    const char c = s[static_cast<std::size_t>(i)];
    if (c < '0' || c > '9')
      return false;
  }
  return true;
}

// ---- g17-1: the exact form, from a pinned epoch, for both helpers -------------
FLEET_CASE(memproxy, g17_ts_iso_exact_epoch) {
  const int64_t e = 1796225028; // 2026-12-02T15:23:48Z, the ticket's own example
  const std::string iso = iso_utc(e);
  FLEET_CHECK_EQ(iso, "2026-12-02T15:23:48Z");
  FLEET_CHECK(g17_is_full_iso(iso));
  // The same field through the ANCHORING rule (a board stamp carries its own epoch):
  FLEET_CHECK_EQ(iso_ts("15:23:48", e), "2026-12-02T15:23:48Z");
  // epoch 0 is the epoch's own moment, stated as such — never a blank and never a
  // guessed day:
  FLEET_CHECK_EQ(iso_utc(0), "1970-01-01T00:00:00Z");
}

// ---- g17-2: the widened field AGREES with the landed clock law ---------------
// collector::format_hms is the display rule the page already renders from; the
// ISO's time-of-day must equal it for the same moment, or the shortening below
// (and the page's) would be a silent lie. Dates cross month, year and leap
// boundaries; the epoch is the only clock both rules read.
FLEET_CASE(memproxy, g17_ts_iso_agrees_with_landed_clock) {
  const int64_t moments[] = {1796225028,  // 2026-12-02T15:23:48Z
                             1796255999,  // 2026-12-02T23:59:59Z (last second of a day)
                             1796256000,  // 2026-12-03T00:00:00Z (the first of the next)
                             1798761601,  // 2027-01-01T00:00:01Z (the year rolls)
                             1709208000,  // 2024-02-29T12:00:00Z (leap day exists)
                             1772323199}; // 2026-02-28T23:59:59Z (a non-leap year ends Feb)
  for (const int64_t e : moments) {
    const std::string iso = iso_utc(e);
    FLEET_CHECK(g17_is_full_iso(iso));
    FLEET_CHECK_EQ(iso.substr(11, 8),
                   fleet::collector::format_hms(static_cast<uint64_t>(e) * 1000ull));
  }
}

// ---- g17-3: a row's DATE is anchored, never taken from the snapshot's day -----
FLEET_CASE(memproxy, g17_ts_row_anchored_never_future) {
  const int64_t just_after = 1796256001; // 2026-12-03T00:00:01Z, a snapshot seconds later
  // A row stamped 23:59:59 belongs to the PREVIOUS day: the anchor's own day would
  // have put it two seconds in the future.
  const std::string prev = iso_ts("23:59:59", just_after);
  FLEET_CHECK_EQ(prev, "2026-12-02T23:59:59Z");
  FLEET_CHECK(g17_is_full_iso(prev));
  // Same rule one second inside the anchor's own day: no day-shift is invented.
  FLEET_CHECK_EQ(iso_ts("00:00:01", just_after), "2026-12-03T00:00:01Z");
  // Ordering law: the field is never in the future of the snapshot it travelled with.
  // (Lexicographic == chronological for THIS form — store.hpp:45 — and only here as
  // an assertion; seq stays the key the data orders by.)
  FLEET_CHECK(prev < iso_utc(just_after));
  // The whole ring against ONE anchor stays monotone in the row order it came in:
  const int64_t anchor = 1796255999;
  std::string last;
  for (const std::string sod : {"00:00:01", "06:30:00", "12:00:00", "15:23:48", "23:59:59"}) {
    const std::string got = iso_ts(sod, anchor);
    FLEET_CHECK(g17_is_full_iso(got));
    FLEET_CHECK(last.empty() || last < got);
    FLEET_CHECK(got <= iso_utc(anchor));
    last = got;
  }
}

// ---- g17-4: shapes control does not own travel VERBATIM ----------------------
FLEET_CASE(memproxy, g17_ts_non_form_never_invented) {
  const int64_t anchor = 1796225028;
  // The landed clock helper's own failure value: no date is invented for it.
  FLEET_CHECK_EQ(iso_ts("--:--:--", anchor), "--:--:--");
  // Out-of-range time-of-days are not the shape either: verbatim.
  FLEET_CHECK_EQ(iso_ts("24:00:00", anchor), "24:00:00");
  FLEET_CHECK_EQ(iso_ts("99:99:99", anchor), "99:99:99");
  // A malformed or already-widened value passes through untouched (idempotence: a
  // second pass cannot double-widen a field).
  FLEET_CHECK_EQ(iso_ts("2026-12-02T15:23:48Z", anchor), "2026-12-02T15:23:48Z");
  FLEET_CHECK_EQ(iso_ts("bad_json", anchor), "bad_json");
  FLEET_CHECK_EQ(iso_ts("12:34:5", anchor), "12:34:5");
  FLEET_CHECK(!g17_is_full_iso(iso_ts("--:--:--", anchor)));
  // No snapshot published (epoch 0) still gets a date — from the collector's own
  // clock, never from a guess — and it is the SAME clock the stamps came from.
  const std::string from_clock = iso_ts("15:23:48", 0);
  FLEET_CHECK(g17_is_full_iso(from_clock));
  FLEET_CHECK_EQ(from_clock.substr(11, 8), std::string("15:23:48"));
}

// ---- g17-5: widening is the ONLY field a row loses nothing else from ---------
FLEET_CASE(memproxy, g17_ts_row_other_fields_unchanged) {
  fleet::collector::EventRow a;
  a.seq = 1796225031ull; // a seq from the boot-seconds seed (contract A)
  a.ts = "15:23:48";
  a.status = "fail";
  a.host = "x1";
  a.verb = "mem-disable";
  a.dur_ms = -1;
  a.code = "AUTH_FAILED";
  fleet::collector::EventRow b = a;
  b.ts = iso_ts(b.ts, 1796225031);
  FLEET_CHECK_EQ(a.seq, b.seq);
  FLEET_CHECK_EQ(a.status, b.status);
  FLEET_CHECK_EQ(a.host, b.host);
  FLEET_CHECK_EQ(a.verb, b.verb);
  FLEET_CHECK_EQ(a.dur_ms, b.dur_ms);
  FLEET_CHECK_EQ(a.code, b.code);
  FLEET_CHECK(g17_is_full_iso(b.ts));
  FLEET_CHECK(a.ts != b.ts); // only the display-only field moved
  // The snapshot's own stamp: the epoch seconds it travels with are NOT re-derived.
  fleet::collector::BoardState s;
  s.ts = "15:23:48";
  s.ts_epoch = 1796225028;
  s.status = "degraded";
  s.interval_s = 2;
  const int64_t kept = s.ts_epoch;
  s.ts = iso_ts(s.ts, s.ts_epoch);
  FLEET_CHECK_EQ(kept, s.ts_epoch);
  FLEET_CHECK_EQ(s.status, std::string("degraded"));
  FLEET_CHECK_EQ(s.interval_s, 2);
  FLEET_CHECK(g17_is_full_iso(s.ts));
}

// ---- g17-6: seq stays the comparison key (the cursor contract is unchanged) --
FLEET_CASE(memproxy, g17_ts_seq_cursor_semantics_unchanged) {
  uint64_t out = 0;
  FLEET_CHECK(fleet::collector::parse_seq("1796225031", out)); // a seq cursor still parses
  FLEET_CHECK(!fleet::collector::parse_seq("2026-12-02T15:23:48Z", out));
  FLEET_CHECK(!fleet::collector::parse_seq("15:23:48", out)); // the short form never did
  FLEET_CHECK(!fleet::collector::parse_seq("", out));
  // The route's policy over it is untouched: a present-but-not-a-seq cursor is
  // REFUSED (the 400 in route_events), never guessed as 0.
  const fleet::collector::CursorDecision d =
      fleet::collector::events_cursor("after=2026-12-02T15:23:48Z");
  FLEET_CHECK(d.present);
  FLEET_CHECK(d.refused);
  FLEET_CHECK_EQ(d.cursor, 0u);
  const fleet::collector::CursorDecision whole = fleet::collector::events_cursor("after=");
  FLEET_CHECK(whole.present);
  FLEET_CHECK(!whole.refused);
  FLEET_CHECK_EQ(whole.cursor, 0u);
  const fleet::collector::CursorDecision byseq =
      fleet::collector::events_cursor("after=1796225031");
  FLEET_CHECK(byseq.present);
  FLEET_CHECK(!byseq.refused);
  FLEET_CHECK_EQ(byseq.cursor, 1796225031ull);
}
