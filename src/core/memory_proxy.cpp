// memory_proxy implementation (P14-3). The pure half (builders, the action gate,
// the honest map) is deliberately separate from the ONE I/O function (post) so
// test_memory_proxy.cpp can pin the transforms with no socket at all, and pin
// the transport's honest classes with the fake-peer / unbound-port pattern this
// suite already ships (test_http_client.cpp:31-127 RawFake, :219 unbound port).
// post() mirrors src/core/http_client.cpp's mechanics — non-blocking connect +
// poll + recv under ONE deadline, strict CRLF head parse mirroring
// src/core/http.cpp's request-side rules, MSG_NOSIGNAL sends, Connection: close
// framing only — because the v1 client is GET-only (http_client.cpp:429).

#include "core/memory_proxy.hpp"
#include "core/compat/win_posix.hpp"

#include "core/http.hpp" // fleet::http::reason_phrase (same lookup as http_client.cpp:30)
#include "core/json.hpp" // strict body shape for op_request
#include "core/ops.hpp"  // fleet::ops::status_for — the LANDED map (no fork here)

#include <errno.h>
#if defined(_WIN32)
// Windows: win_posix.hpp carries the socket surface; the resolver is ws2tcpip's.
#include <ws2tcpip.h> // getaddrinfo, freeaddrinfo, gai_strerror
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#else
#include <netdb.h> // getaddrinfo, freeaddrinfo, gai_strerror
#include <poll.h>  // poll, pollfd, POLLOUT
#include <sys/socket.h>
#include <sys/time.h> // timeval (SO_RCVTIMEO / SO_SNDTIMEO)
#include <sys/types.h>
#include <unistd.h> // close
#endif

#include <chrono>
#include <cstddef>
#include <cstdlib> // std::strtoull (Content-Length, same discipline as http_client)
#include <cstring> // std::strerror
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet::memproxy {
namespace {

// The five lifecycle actions — the RING VOCABULARY gate only (ring_verb). The
// durable event op behind "mem-drop" is memoryd's (retire); this table never
// invents an op, it names the click.
const char* const kActions[] = {"disable", "enable", "flag", "unflag", "drop"};

constexpr size_t kMaxHeadBytes = 16 * 1024; // mirrors http_client.cpp:36-37
constexpr size_t kRecvChunkBytes = 8192;    // ditto :38
constexpr size_t kMaxReasonBytes = 2048;    // svc schema.max_ref_bytes (store.hpp:87) —
                                            // the EXISTING bound, restated, not re-invented

const char kSlowHint[] = "host unreachable or slow"; // http_client.cpp:42 wording
const char kProtoHint[] = "the port may serve TLS or a non-HTTP service";

// Result with a machine-readable detail — same shape as http_client.cpp:45-55.
fleet::Result make_result(fleet::Code c, std::string message, std::string detail,
                          std::string hint) {
  fleet::Result r;
  r.code = c;
  r.message = std::move(message);
  r.detail = std::move(detail);
  r.hint = std::move(hint);
  return r;
}

// The plain refusal shape (message + hint; no detail) — Result::fail's 3-arg form
// (honesty.hpp:36-38), wrapped so the call sites below read as one honest unit.
fleet::Result refuse(fleet::Code c, std::string message, std::string hint) {
  return fleet::Result::fail(c, std::move(message), std::move(hint));
}

std::string u64(unsigned long long v) { return std::to_string(v); }

// Lowercase an ASCII string (header names on the way in — same normalization
// http_client.cpp performs, so header("content-type") always works).
std::string lower_ascii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// OWS-trim both ends (http_client.cpp's value rule).
void trim_ows(std::string& s) {
  std::size_t b = 0;
  while (b < s.size() && (s[b] == ' ' || s[b] == '\t'))
    ++b;
  std::size_t e = s.size();
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t'))
    --e;
  s = s.substr(b, e - b);
}

bool host_shape_ok(const std::string& host) {
  if (host.empty())
    return false;
  for (const char c : host) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '-';
    if (!ok)
      return false;
  }
  return true;
}

bool path_shape_ok(const std::string& path) {
  if (path.empty() || path[0] != '/')
    return false;
  for (const char c : path) {
    if (c == ' ' || c == '\t' || c < ' ' || c == '\x7f')
      return false;
  }
  return true;
}

bool header_name_ok(const std::string& name) {
  if (name.empty())
    return false;
  static constexpr std::string_view kTChar = "!#$%&'*+-.^_`|~"; // http_client.cpp:326
  for (const char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    kTChar.find(c) != std::string_view::npos;
    if (!ok)
      return false;
  }
  return true;
}

} // namespace

// ---- builders (pure) ---------------------------------------------------------

Forward claims_query(const fleet::http::Request& req) {
  Forward f;
  f.method = "GET";
  f.path = "/api/claims";
  if (!req.raw_query.empty()) {
    f.path += "?";
    f.path += req.raw_query; // byte-verbatim: the browser's cursor is memoryd's to read
  }
  return f;
}

Forward trace_query(const fleet::http::Request& req) {
  Forward f;
  f.method = "GET";
  f.path = "/api/trace";
  if (!req.raw_query.empty()) {
    f.path += "?";
    f.path += req.raw_query;
  }
  return f;
}

std::string ring_verb(const std::string& action) {
  for (const char* a : kActions) {
    if (action == a)
      return "mem-" + action;
  }
  return {};
}

OpBuild op_request(const std::string& body, std::size_t cap_bytes) {
  OpBuild ob;
  // Cap FIRST: an over-size body is refused before it is parsed, before any
  // socket — the forward never carries more than the cap (same number as
  // http.hpp:44's default max_body_bytes).
  if (body.size() > cap_bytes) {
    ob.outcome = fleet::Result::fail(
        fleet::Code::BadArgs,
        "request body is " + u64(body.size()) + " bytes — over the " + u64(cap_bytes) +
            " byte forward cap",
        "keep the lifecycle body under the cap; memoryd enforces the store's own limits");
    return ob;
  }
  fleet::Json::ParseErr perr;
  const auto doc = fleet::Json::parse(body, &perr);
  if (!doc.has_value()) {
    ob.outcome =
        fleet::Result::fail(fleet::Code::BadArgs, "body is not valid JSON: " + perr.message,
                            "send a strict JSON object: claim_id, action, reason");
    return ob;
  }
  if (!doc->is_object()) {
    ob.outcome = fleet::Result::fail(fleet::Code::BadArgs, "body must be a JSON object",
                                     "send {\"claim_id\":...,\"action\":...,\"reason\":...}");
    return ob;
  }
  const fleet::Json* act = doc->find("action");
  if (act == nullptr || !act->is_string()) {
    ob.outcome = fleet::Result::fail(
        fleet::Code::BadArgs, "action missing or not a string",
        "the lifecycle action is required: disable, enable, flag, unflag or drop");
    return ob;
  }
  const std::string action = act->as_string();
  const std::string verb = ring_verb(action);
  if (verb.empty()) {
    ob.outcome = fleet::Result::fail(
        fleet::Code::BadArgs, "action \"" + action + "\" is not a lifecycle action",
        "the five named actions are disable, enable, flag, unflag, drop");
    return ob;
  }
  const fleet::Json* cid = doc->find("claim_id");
  if (cid == nullptr || !cid->is_string() || cid->as_string().empty()) {
    ob.outcome =
        fleet::Result::fail(fleet::Code::BadArgs, "claim_id missing, not a string, or empty",
                            "name the claim (its full c-<10hex> shape is memoryd's gate)");
    return ob;
  }
  if (const fleet::Json* why = doc->find("reason"); why != nullptr && !why->is_string()) {
    ob.outcome = fleet::Result::fail(fleet::Code::BadArgs, "reason must be a string when present",
                                     "drop the key or give it a short string");
    return ob;
  } else if (why != nullptr && why->as_string().size() > kMaxReasonBytes) {
    // EXISTING bound restated (store.hpp:87); memoryd re-checks — this is only
    // so the click cannot smuggle a 4 KiB reason through the ring.
    ob.outcome = fleet::Result::fail(fleet::Code::BadArgs,
                                     "reason is over " + u64(kMaxReasonBytes) + " bytes",
                                     "shorten the reason to at most 2048 bytes");
    return ob;
  }
  ob.req.method = "POST";
  ob.req.path = "/api/lifecycle";
  ob.req.body = body; // verbatim — the proxy rewrites nothing, memoryd validates again
  ob.req.action = action;
  ob.verb = verb;
  return ob;
}

std::vector<std::pair<std::string, std::string>> bearer_header(const std::string& token) {
  std::vector<std::pair<std::string, std::string>> h;
  if (!token.empty())
    h.push_back({"Authorization", "Bearer " + token});
  return h;
}

// ---- the honest map (pure) ---------------------------------------------------

Decision decide(const fleet::Result& transport, const fleet::httpclient::ClientResponse& answered) {
  Decision d;
  if (!transport.ok()) {
    // A refusal is a refusal everywhere: status comes from the LANDED map
    // (ops.cpp:7-37 — HostUnreachable/RemoteError -> 502, Timeout -> 504),
    // the row carries the class word, and the caller renders the quartet.
    // No Code is softened, no fake success is invented (honesty.hpp:26-27).
    d.transport = transport;
    d.http_status = fleet::ops::status_for(transport.code);
    d.row_status = "fail";
    d.row_code = fleet::to_string(transport.code);
    return d;
  }
  d.answered = true;
  d.http_status = answered.status;    // verbatim — 401 stays 401 (§6-4)
  d.passthrough_body = answered.body; // verbatim
  if (answered.status == 200) {
    d.row_status = "ok";
  } else {
    d.row_status = "fail";
    d.row_code = answered.status == 401 ? fleet::to_string(fleet::Code::AuthFailed)
                                        : fleet::to_string(fleet::Code::RemoteError);
  }
  return d;
}

// ---- the one transport (mirrors http_client.cpp's mechanics) ------------------

fleet::Result post(const Endpoint& ep, const Forward& req, fleet::httpclient::ClientResponse& out,
                   const std::vector<std::pair<std::string, std::string>>& headers) {
  out = fleet::httpclient::ClientResponse{}; // cleared on entry (http_client.hpp:13)
  const std::string hostz = ep.host;
  const std::string portz = std::to_string(ep.port);
  const std::string target = hostz + ":" + portz;

  // Arguments are validated BEFORE any socket opens (http_client.cpp:281-307 law):
  // a caller bug is a BadArgs refusal, never a network outcome; a refused header
  // names the NAME only — a value with a newline in it is exactly what must not
  // be echoed into a log.
  if (req.method != "POST") {
    return refuse(fleet::Code::BadArgs, "proxy post expects method POST",
                  "this module owns only the POST leg; GETs use fleet::httpclient::get");
  }
  if (!host_shape_ok(hostz)) {
    return refuse(fleet::Code::BadArgs, "memory host \"" + hostz + "\" is not resolvable text",
                  "set [memory] host to an IPv4 dotted-quad (default 127.0.0.1)");
  }
  if (ep.port < 1 || ep.port > 65535) {
    return refuse(fleet::Code::BadArgs, "memory port " + portz + " is outside 1..65535",
                  "use the port memoryd actually listens on (design default 9121)");
  }
  if (!path_shape_ok(req.path)) {
    return refuse(fleet::Code::BadArgs, "memory path \"" + req.path + "\" is not origin-form",
                  "the path must start with '/'; percent-encode before calling");
  }
  if (ep.timeout_ms < 1) {
    return refuse(fleet::Code::BadArgs,
                  "memory timeout_ms " + std::to_string(ep.timeout_ms) + " must be >= 1",
                  "keep a positive bound on the hop (default 1500 ms)");
  }
  if (req.body.size() > ep.max_body) {
    return refuse(fleet::Code::BadArgs,
                  "request body is " + u64(req.body.size()) + " bytes — over the cap",
                  "the forward cap is the existing body limit; refuse before sending");
  }
  for (const auto& hd : headers) {
    if (!header_name_ok(hd.first)) {
      return refuse(fleet::Code::BadArgs, "header name \"" + hd.first + "\" is not a token",
                    "token characters only (letters, digits, !#$%&'*+-.^_`|~)");
    }
    for (const char c : hd.second) {
      if (c == '\r' || c == '\n') {
        return refuse(fleet::Code::BadArgs,
                      "header value for \"" + hd.first + "\" contains CR or LF",
                      "one line per header; the offending value is not echoed back");
      }
    }
  }

  // ---- resolve: a name nothing can resolve is a DOWN peer (sshx.cpp:207/224
  // precedent — control's landed peer-reach answer), not "slow".
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* ai = nullptr;
  const int gai = ::getaddrinfo(hostz.c_str(), portz.c_str(), &hints, &ai);
  if (gai != 0 || ai == nullptr) {
    return make_result(fleet::Code::HostUnreachable,
                       "cannot resolve memory host '" + hostz + "': " + ::gai_strerror(gai),
                       "memoryd is not reachable at the configured endpoint", kSlowHint);
  }

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ep.timeout_ms);
  auto remaining_ms = [&deadline]() {
    const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                         deadline - std::chrono::steady_clock::now())
                         .count();
    return rem < 1 ? static_cast<int>(0) : static_cast<int>(rem);
  };

  // ---- non-blocking connect + poll + getsockopt (http_client.cpp:333-399) ----
  int fd = -1;
  bool refused = false; // connect REFUSED: observed down (ECONNREFUSED) -> HostUnreachable
  int why = ETIMEDOUT;
  for (const addrinfo* p = ai; p != nullptr && fd < 0; p = p->ai_next) {
    const int cand = fleet::net::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (cand < 0) {
      why = errno;
      continue;
    }
    if (fleet::net::connect(cand, p->ai_addr, p->ai_addrlen) == 0) {
      fd = cand; // loopback often completes immediately
      break;
    }
    const int e = errno;
    if (e != EINPROGRESS) {
      why = e; // loopback refusals surface here without EINPROGRESS (http_client.cpp:388)
      refused = true;
      fleet::net::close(cand);
      continue;
    }
    for (;;) {
      if (remaining_ms() <= 0) {
        why = ETIMEDOUT;
        break;
      }
      pollfd pf{};
      pf.fd = cand;
      pf.events = POLLOUT;
      const int pr = fleet::net::poll(&pf, 1, remaining_ms());
      if (pr == 0) {
        why = ETIMEDOUT;
        break;
      }
      if (pr < 0) {
        if (errno == EINTR)
          continue;
        why = errno;
        break;
      }
      int soerr = 0;
      socklen_t slen = sizeof soerr;
      if (fleet::net::getsockopt(cand, SOL_SOCKET, SO_ERROR, &soerr, &slen) != 0) {
        why = errno;
        break;
      }
      if (soerr != 0) {
        why = soerr; // ECONNREFUSED etc: the real outcome (http_client.cpp:381)
        refused = true;
        break;
      }
      fd = cand;
      break;
    }
    if (fd < 0)
      fleet::net::close(cand);
  }
  ::freeaddrinfo(ai);
  if (fd < 0) {
    if (why == ETIMEDOUT && !refused) {
      return refuse(fleet::Code::Timeout,
                    "connect to '" + target + "' did not complete within " +
                        std::to_string(ep.timeout_ms) + " ms",
                    kSlowHint);
    }
    return make_result(fleet::Code::HostUnreachable,
                       "memoryd refused the connect at '" + target + "': " + std::strerror(why),
                       "memoryd is not listening here — start it or fix the endpoint", kSlowHint);
  }

  // ---- send (MSG_NOSIGNAL, EINTR retry — http_client.cpp's sends) ------------
  // Fixed head + the extra credential header verbatim (bearer_header built it;
  // this function never opens the token file). Connection: close is the ONLY
  // supported mode, same as the v1 client.
  std::string wire = "POST ";
  wire += req.path;
  wire += " HTTP/1.1\r\nHost: ";
  wire += target;
  wire += "\r\nUser-Agent: fleet-control-memory-proxy/1\r\nAccept: application/json\r\nConnection: "
          "close\r\nContent-Length: ";
  wire += std::to_string(req.body.size());
  wire += "\r\n";
  for (const auto& hd : headers) {
    wire += hd.first;
    wire += ": ";
    wire += hd.second;
    wire += "\r\n";
  }
  wire += "\r\n";
  wire += req.body;

  {
    const char* data = wire.data();
    std::size_t left = wire.size();
    while (left > 0) {
      const ssize_t n = fleet::net::send(fd, data, left, MSG_NOSIGNAL);
      if (n > 0) {
        data += n;
        left -= static_cast<std::size_t>(n);
        continue;
      }
      if (n < 0 && errno == EINTR)
        continue;
      const int e = errno;
      fleet::net::close(fd);
      return make_result(fleet::Code::HostUnreachable,
                         "send to '" + target + "' failed: " + std::strerror(e),
                         "the peer hung up before accepting the request", kSlowHint);
    }
  }

  // ---- recv: one deadline over every read (poll for POLLIN, then recv once) --
  std::string head;
  std::string body;
  bool head_done = false;
  std::size_t content_length = 0;
  bool has_cl = false;
  bool close_delimited = false;
  while (true) {
    if (!head_done) {
      if (head.size() > kMaxHeadBytes) {
        fleet::net::close(fd);
        return make_result(
            fleet::Code::RemoteError, "response head exceeds " + u64(kMaxHeadBytes) + " bytes",
            "the head is never echoed; memoryd's own reply shape is fixed", kProtoHint);
      }
    } else if (has_cl ? body.size() >= content_length : close_delimited) {
      break;
    }
    if (remaining_ms() <= 0) {
      fleet::net::close(fd);
      return make_result(fleet::Code::Timeout,
                         "reading from '" + target + "' exceeded " + std::to_string(ep.timeout_ms) +
                             " ms",
                         "the exchange did not complete in time", kSlowHint);
    }
    pollfd pf{};
    pf.fd = fd;
    pf.events = POLLIN;
    const int pr = fleet::net::poll(&pf, 1, remaining_ms());
    if (pr == 0) {
      fleet::net::close(fd);
      return make_result(fleet::Code::Timeout,
                         "reading from '" + target + "' exceeded " + std::to_string(ep.timeout_ms) +
                             " ms",
                         "the exchange did not complete in time", kSlowHint);
    }
    if (pr < 0 && errno == EINTR)
      continue;
    if (pr < 0) {
      const int e = errno;
      fleet::net::close(fd);
      return make_result(fleet::Code::HostUnreachable,
                         "read from '" + target + "' failed: " + std::strerror(e),
                         "the peer vanished mid-exchange", kSlowHint);
    }
    char buf[kRecvChunkBytes];
    const ssize_t n = fleet::net::recv(fd, buf, sizeof buf, 0);
    if (n == 0) {
      close_delimited = true;
      if (!head_done) {
        fleet::net::close(fd);
        return make_result(fleet::Code::RemoteError, "peer closed before any head byte",
                           "nothing was observed of a response", kProtoHint);
      }
      if (has_cl && body.size() < content_length) {
        fleet::net::close(fd);
        return make_result(fleet::Code::RemoteError,
                           "body truncated: " + u64(body.size()) + " of " + u64(content_length) +
                               " bytes",
                           "the count names the gap; no wire bytes are echoed", kProtoHint);
      }
      break;
    }
    if (n < 0) {
      if (errno == EINTR)
        continue;
      const int e = errno;
      fleet::net::close(fd);
      return make_result(fleet::Code::HostUnreachable,
                         "read from '" + target + "' failed: " + std::strerror(e),
                         "the peer vanished mid-exchange", kSlowHint);
    }
    if (!head_done) {
      head.append(buf, static_cast<std::size_t>(n));
      const std::string::size_type sep = head.find("\r\n\r\n");
      if (sep == std::string::npos)
        continue;
      head_done = true;
      body.assign(head, sep + 4, head.size() - (sep + 4));
      head.erase(sep); // keep only the head text (through the header CRLFs)
      continue;
    }
    if (body.size() + static_cast<std::size_t>(n) > ep.max_body) {
      fleet::net::close(fd);
      return make_result(fleet::Code::RemoteError, "body exceeds cap " + u64(ep.max_body),
                         "the cap is the existing body limit; the reply is not echoed", kProtoHint);
    }
    body.append(buf, static_cast<std::size_t>(n));
  }
  fleet::net::close(fd);

  if (!head_done) { // loop exited via close_delimited before head_done — refused above
    return make_result(fleet::Code::RemoteError, "no complete response head was observed",
                       "nothing parsable arrived", kProtoHint);
  }

  // ---- parse the head (strict CRLF, mirrors http.cpp:62-65 rules) ------------
  // head holds "<status line>\r\n<header lines>\r\n" (sep content removed).
  auto remote = [](std::string detail, std::string hint = kProtoHint) {
    return make_result(fleet::Code::RemoteError, "response protocol: " + detail, "",
                       std::move(hint));
  };
  if (head.compare(0, 9, "HTTP/1.1 ") != 0 && head.compare(0, 9, "HTTP/1.0 ") != 0) {
    return remote("bad status line");
  }
  for (std::size_t i = 1; i < head.size(); ++i) {
    if (head[i] == '\n' && head[i - 1] != '\r')
      return remote("bare LF in head");
  }
  // Split lines.
  std::vector<std::string> lines;
  std::string line;
  for (std::size_t i = 0; i < head.size(); ++i) {
    const char c = head[i];
    if (c == '\r') {
      if (i + 1 < head.size() && head[i + 1] == '\n') {
        lines.push_back(std::move(line));
        line.clear();
        ++i;
        continue;
      }
      return remote("CR without LF");
    }
    line.push_back(c);
  }
  if (!line.empty())
    lines.push_back(std::move(line));
  if (lines.empty())
    return remote("empty status line");
  const std::string& status_line = lines[0];
  const std::size_t sp1 = status_line.find(' ');
  const std::size_t sp2 = status_line.find(' ', sp1 + 1);
  if (sp1 == std::string::npos)
    return remote("status line lacks fields");
  const std::string num = status_line.substr(
      sp1 + 1, (sp2 == std::string::npos ? status_line.size() : sp2) - (sp1 + 1));
  if (num.size() != 3)
    return remote("status must be three digits");
  for (const char c : num) {
    if (c < '0' || c > '9')
      return remote("status must be three digits");
  }
  const int status = std::atoi(num.c_str());
  if (status < 100 || status > 599)
    return remote("status outside 100..599");
  std::string reason;
  if (sp2 != std::string::npos)
    reason = status_line.substr(sp2 + 1);

  long long cl_seen = -1; // strict CL rules like http.cpp:123 (duplicates must agree)
  for (std::size_t i = 1; i < lines.size(); ++i) {
    const std::string& hl = lines[i];
    const std::size_t colon = hl.find(':');
    if (colon == std::string::npos)
      return remote("header line without colon");
    std::string name = lower_ascii(hl.substr(0, colon));
    std::string value = hl.substr(colon + 1);
    trim_ows(value);
    if (name == "transfer-encoding")
      return remote("Transfer-Encoding present");
    if (name == "content-length") {
      std::string digits = value;
      for (char& c : digits) {
        if (c < '0' || c > '9')
          return remote("non-digit Content-Length");
      }
      if (digits.empty())
        return remote("empty Content-Length");
      std::size_t idx = 0;
      while (idx < digits.size() && digits[idx] == '0')
        ++idx;
      const unsigned long long v = std::strtoull(digits.substr(idx).c_str(), nullptr, 10);
      if (v > 0xFFFFFFFFull)
        return remote("Content-Length too large");
      if (cl_seen >= 0 && static_cast<long long>(v) != cl_seen)
        return remote("duplicate conflicting Content-Length");
      cl_seen = static_cast<long long>(v);
    }
  }
  if (cl_seen >= 0) {
    content_length = static_cast<std::size_t>(cl_seen);
    has_cl = true;
    if (body.size() != content_length) {
      // Framing mismatch is a protocol lie, never a body truncation to hide.
      return make_result(fleet::Code::RemoteError,
                         "body frame mismatch: got " + u64(body.size()) + " of " +
                             u64(content_length) + " bytes",
                         "the count names the gap; no wire bytes are echoed", kProtoHint);
    }
  }
  if (reason.empty())
    reason = fleet::http::reason_phrase(status);

  out.status = status;
  out.reason = reason;
  for (std::size_t i = 1; i < lines.size(); ++i) {
    const std::string& hl = lines[i];
    const std::size_t colon = hl.find(':');
    if (colon == std::string::npos)
      continue;
    std::string name = lower_ascii(hl.substr(0, colon));
    std::string value = hl.substr(colon + 1);
    trim_ows(value);
    out.headers.push_back({std::move(name), std::move(value)});
  }
  out.body = std::move(body);
  return fleet::Result::success(); // a COMPLETED exchange — any status is Ok (http_client.hpp:80)
}

} // namespace fleet::memproxy
