// fleet-cpp HTTP GET client implementation (v1). POSIX carries it natively;
// Windows rides the win_posix.hpp socket surface plus ws2tcpip's resolver.
// Pure libc sockets; no new link libraries (same conventions as
// src/core/http_server.cpp: non-blocking connect + poll, SO_RCVTIMEO re-armed
// with the remaining budget floored at 1 ms, MSG_NOSIGNAL on every send).
//
// There is no response parser in fleet::http (core/http.hpp parses
// requests only), so the response head parser below is hand-rolled and mirrors
// the request parser's strictness (src/core/http.cpp:62-65 strict CRLF,
// :108 obs-fold, :110-114 header line/token rules, :123 CL duplicates,
// :126-127 Transfer-Encoding).
#include "core/http_client.hpp"
#include "core/compat/win_posix.hpp"

#include <errno.h>
#if defined(_WIN32)
// Windows: the socket surface arrives through core/compat/win_posix.hpp (already
// included above); the resolver is ws2tcpip's, and MSG_NOSIGNAL has no Windows
// twin — send never raises SIGPIPE there — so it stands as zero.
#include <ws2tcpip.h> // getaddrinfo, freeaddrinfo, gai_strerror
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#else
#include <fcntl.h> // F_GETFL / F_SETFL / O_NONBLOCK
#include <netdb.h> // getaddrinfo, freeaddrinfo, gai_strerror
#include <poll.h>  // poll, pollfd, POLLOUT
#include <sys/socket.h>
#include <sys/time.h> // timeval (SO_RCVTIMEO / SO_SNDTIMEO)
#include <sys/types.h>
#include <unistd.h> // close
#endif

#include <chrono>
#include <cstdlib> // std::strtoull
#include <cstring> // std::strerror, std::strchr
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/http.hpp" // fleet::http::reason_phrase (core/http.hpp)

namespace fleet::httpclient {
namespace {

// Response head cap: mirrors the server's 16 KiB head limit, which mirrors
// parse_request's max_header_bytes default (core/http.hpp).
constexpr size_t kMaxHeadBytes = 16 * 1024;
constexpr size_t kRecvChunkBytes = 8192;

// Hints (honesty contract: every refusal ships message + hint,
// core/honesty.hpp).
const char kSlowHint[] = "host unreachable or slow";
const char kProtoHint[] = "the port may serve TLS or a non-HTTP service";

// Result with a machine-readable detail. Result::fail has no detail slot
// (core/honesty.hpp), so build the aggregate by fields (:28-33).
fleet::Result make_result(fleet::Code c, std::string message, std::string detail,
                          std::string hint) {
  fleet::Result r;
  r.code = c;
  r.message = std::move(message);
  r.detail = std::move(detail);
  r.hint = std::move(hint);
  return r;
}

// Protocol garbage from the peer. The detail names the violation; the
// offending wire bytes are deliberately never echoed (log-injection guard,
// same policy as httpsrv's error responses).
fleet::Result remote_error(std::string detail, std::string hint = kProtoHint) {
  return make_result(fleet::Code::RemoteError, "malformed HTTP response", std::move(detail),
                     std::move(hint));
}

// --- helpers mirroring the request parser (src/core/http.cpp:11-34) --------

bool is_token_char(char c) {
  // RFC 7230 tchar minus separators
  static const char extra[] = "!#$%&'*+-.^_`|~";
  if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
    return true;
  return std::strchr(extra, c) != nullptr;
}

void lower_inplace(std::string& s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
}

std::string_view trim_ows(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
    s.remove_suffix(1);
  return s;
}

bool is_digits(std::string_view s) {
  if (s.empty())
    return false;
  for (const char c : s) {
    if (c < '0' || c > '9')
      return false;
  }
  return true;
}

// SO_RCVTIMEO / SO_SNDTIMEO setter, floored at 1 ms — the httpsrv clamp
// pattern (src/core/http_server.cpp:53-66). Returns false on setsockopt error;
// callers must NOT proceed to a blocking call without the timeout.
bool set_socket_timeout(int fd, int optname, std::chrono::steady_clock::duration d) {
  auto us = std::chrono::duration_cast<std::chrono::microseconds>(d);
  if (us.count() < 1000)
    us = std::chrono::microseconds(1000);
  struct timeval tv{}; // spelled with the tag for clarity; struct timeval is the elaborated type
                       // specifier and always names the type -- the bare tag also works in C++ once
                       // declared, so this is style, not a fix.
  tv.tv_sec = static_cast<time_t>(us.count() / 1000000);
  tv.tv_usec = static_cast<suseconds_t>(us.count() % 1000000);
  return fleet::net::setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof tv) == 0;
}

// Send everything or fail with errno set. MSG_NOSIGNAL on every send: without
// it a peer that vanished raises SIGPIPE and kills the collector process.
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
    return false; // EPIPE/ECONNRESET/EAGAIN(SNDTIMEO): caller maps to a Result
  }
  return true;
}

// Closes the socket on every exit path (get() has many early returns).
class FdGuard {
public:
  explicit FdGuard(int fd) : fd_(fd) {}
  ~FdGuard() {
    if (fd_ >= 0)
      fleet::net::close(fd_);
  }
  FdGuard(const FdGuard&) = delete;
  FdGuard& operator=(const FdGuard&) = delete;

private:
  int fd_ = -1;
};

// Parsed response head (kept separate from ClientResponse so out stays empty
// until the whole exchange is known good).
struct HeadInfo {
  int status = 0;
  std::string reason;
  std::vector<std::pair<std::string, std::string>> headers;
  bool has_cl = false;
  unsigned long long cl = 0; // valid when has_cl; saturates on overflow
};

// head = the bytes through the final CRLFCRLF (inclusive).
fleet::Result parse_head(std::string_view head, HeadInfo& info) {
  // Strict CRLF: every '\n' must be preceded by '\r' — the same rule the
  // request parser applies (src/core/http.cpp:82-91).
  for (size_t i = head.find('\n'); i != std::string_view::npos; i = head.find('\n', i + 1)) {
    if (i == 0 || head[i - 1] != '\r')
      return remote_error("bare LF in response head");
  }

  const size_t sep = head.size() - 4; // index of the final CRLFCRLF
  const size_t first_eol = head.find("\r\n");

  // Status line: "HTTP/1.x SP <3 digits> SP <reason>". An empty reason (no
  // trailing SP at all, or SP with nothing after it) is legal on the wire and
  // gets the reason_phrase lookup; every other deviation is garbage.
  const std::string_view line = head.substr(0, first_eol);
  if (line.size() < 12 || line.compare(0, 7, "HTTP/1.") != 0 || line[7] < '0' || line[7] > '9' ||
      line[8] != ' ' || !is_digits(line.substr(9, 3))) {
    return remote_error("bad status line");
  }
  if (line.size() > 12) {
    if (line[12] != ' ')
      return remote_error("bad status line");
    info.reason = std::string(trim_ows(line.substr(13)));
  }
  info.status = (line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0');

  // Headers: obs-fold rejected, colon required at >0, token names lowercased,
  // values OWS-trimmed (mirror of src/core/http.cpp:99-130).
  std::string cl_seen;
  size_t pos = first_eol + 2;
  while (pos < sep) {
    size_t eol = head.find("\r\n", pos);
    if (eol == std::string_view::npos)
      eol = sep;
    const std::string_view hline = head.substr(pos, eol - pos);
    pos = eol + 2;
    if (hline.empty())
      continue; // terminator handled by loop end
    if (hline.front() == ' ' || hline.front() == '\t')
      return remote_error("obs-fold continuation rejected");
    const size_t colon = hline.find(':');
    if (colon == std::string_view::npos || colon == 0)
      return remote_error("header line without colon");
    std::string name(hline.substr(0, colon));
    for (const char c : name) {
      if (!is_token_char(c))
        return remote_error("bad header name token");
    }
    lower_inplace(name);
    std::string value(trim_ows(hline.substr(colon + 1)));
    if (name == "transfer-encoding")
      return remote_error("Transfer-Encoding unsupported");
    if (name == "content-length") {
      // Digits only (no sign), like the request parser
      // (src/core/http.cpp:117-122). Identical duplicates are fine, any
      // conflict is smuggling — refuse the whole exchange.
      if (!is_digits(value))
        return remote_error("non-digit Content-Length");
      if (info.has_cl && value != cl_seen)
        return remote_error("conflicting duplicate Content-Length");
      if (!info.has_cl) {
        cl_seen = value;
        info.has_cl = true;
        errno = 0;
        unsigned long long parsed = std::strtoull(value.c_str(), nullptr, 10);
        if (errno == ERANGE)
          parsed = ~0ull; // absurd size: the cap check refuses it
        info.cl = parsed;
      }
    }
    info.headers.emplace_back(std::move(name), std::move(value));
  }
  return fleet::Result::success(); // core/honesty.hpp
}

fleet::Result head_too_large() {
  return make_result(fleet::Code::RemoteError, "response head too large",
                     "head exceeds " + std::to_string(kMaxHeadBytes) + " bytes",
                     "server sent an over-sized response head");
}

fleet::Result body_too_large(size_t max_body) {
  return make_result(fleet::Code::RemoteError, "response body too large",
                     "body exceeds cap " + std::to_string(max_body),
                     "raise max_body or scrape a smaller endpoint");
}

} // namespace

const std::string* ClientResponse::header(std::string_view name_lower) const {
  // Same first-match lookup as fleet::http::Request::header
  // (core/http.hpp, impl src/core/http.cpp:38-43).
  for (const auto& [k, v] : headers) {
    if (k == name_lower)
      return &v;
  }
  return nullptr;
}

// The ONE socket road: resolve, connect, send one request, read the answer.
// The public surface is get()/post() below, which forward into this body, so the
// two verbs share one resolve/connect/deadline/framing implementation — a second
// copy of this road would be exactly the fork the drift law refuses. `method` is
// the verb, `body` the payload that rides after the head (empty for GET), `content_type`
// the media type a POST names. NOT declared in http_client.hpp: the two verbs are the
// contract, and nothing outside this TU can call the road directly.
fleet::Result exchange(std::string_view method, std::string_view host, int port,
                       std::string_view path, ClientResponse& out, int timeout_ms, size_t max_body,
                       const std::vector<std::pair<std::string, std::string>>& headers,
                       std::string_view body, std::string_view content_type) {
  // Failure ⇒ out is empty: it carries data ONLY when the result is Ok.
  out = ClientResponse{};

  // ---- arguments (no network touched before these pass) ------------------
  if (path.empty() || path.front() != '/') {
    return fleet::Result::fail(fleet::Code::BadArgs, "path must be origin-form (start with '/')",
                               "e.g. /metrics"); // core/honesty.hpp
  }
  for (const char c : path) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) { // same target charset rule as the server
      return fleet::Result::fail(fleet::Code::BadArgs, "path contains control characters or spaces",
                                 "percent-encode the target before calling get()");
    }
  }
  const std::string hostz(host);
  if (hostz.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "host is empty",
                               "pass an IPv4 address or a resolvable name");
  }
  for (const char c : hostz) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) {
      return fleet::Result::fail(fleet::Code::BadArgs, "host contains control characters or spaces",
                                 "the host goes into the Host header verbatim; no injection");
    }
  }
  if (port < 1 || port > 65535) {
    return fleet::Result::fail(fleet::Code::BadArgs, "port out of range: " + std::to_string(port),
                               "use 1..65535");
  }
  if (timeout_ms < 1) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "timeout_ms must be at least 1: " + std::to_string(timeout_ms),
                               "one deadline bounds connect, send and every recv");
  }
  // POST owns its payload and its two framing headers. Both are refused before any
  // socket opens — same class of refusal as a malformed header, and the reason is a
  // caller bug, never a network outcome. A media type that is not one line would have
  // formed a second header line; an empty one names nothing.
  const bool is_post = (method == "POST");
  if (is_post) {
    if (content_type.empty()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "POST content_type is empty",
                                 "name the media type, e.g. application/x-git-upload-pack-request");
    }
    for (const char c : content_type) {
      if (c == '\r' || c == '\n') {
        return fleet::Result::fail(fleet::Code::BadArgs, "content_type contains CR or LF",
                                   "one line per header; the offending value is not echoed back");
      }
    }
  }
  // Extra headers are validated BEFORE any socket is opened: a malformed header is a
  // caller bug, not a network outcome. The refusal names the header NAME and never the
  // value — a value that contains a newline is precisely the thing that must not be
  // echoed back into a log line.
  static constexpr std::string_view kTChar = "!#$%&'*+-.^_`|~"; // RFC 7230 token extras
  for (const auto& hd : headers) {
    if (hd.first.empty()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "header name is empty",
                                 "send \"Name: value\" pairs; the name cannot be blank");
    }
    for (const char c : hd.first) {
      const bool name_ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || kTChar.find(c) != std::string_view::npos;
      if (!name_ok) {
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   "header name has a forbidden character: " + hd.first,
                                   "token characters only (letters, digits, !#$%&'*+-.^_`|~)");
      }
    }
    for (const char c : hd.second) {
      if (c == '\r' || c == '\n') {
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   "header value for \"" + hd.first + "\" contains CR or LF",
                                   "one line per header; the offending value is not echoed back");
      }
    }
    if (is_post) {
      std::string lowered = hd.first;
      lower_inplace(lowered);
      if (lowered == "content-type" || lowered == "content-length") {
        return fleet::Result::fail(
            fleet::Code::BadArgs, "header \"" + hd.first + "\" duplicates a frame post() owns",
            "post() writes Content-Type and Content-Length itself; pass the rest in headers");
      }
    }
  }

  const std::string portz = std::to_string(port);
  const std::string target = hostz + ":" + portz;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

  // ---- resolve (IPv4, TCP) ----------------------------------------------
  addrinfo hints{};
  hints.ai_family = AF_INET; // IPv4 only, mirrors httpsrv (no v6 in v1)
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* ai = nullptr;
  const int gai = ::getaddrinfo(hostz.c_str(), portz.c_str(), &hints, &ai);
  if (gai != 0) {
    // Spec: resolve/connect failures are Timeout, single retry signal for the
    // collector (Code::HostUnreachable exists at core/honesty.hpp but the
    // v1 policy collapses it into Timeout).
    return fleet::Result::fail(fleet::Code::Timeout,
                               "cannot resolve '" + hostz + "': " + ::gai_strerror(gai), kSlowHint);
  }
  if (ai == nullptr) {
    return fleet::Result::fail(fleet::Code::Timeout,
                               "cannot resolve '" + hostz + "': no addresses returned", kSlowHint);
  }

  // ---- non-blocking connect + poll(timeout) + getsockopt(SO_ERROR) -------
  int fd = -1;
  int why = ETIMEDOUT; // last connect failure, for the Timeout message
  for (const addrinfo* p = ai; p != nullptr && fd < 0; p = p->ai_next) {
    const int cand = fleet::net::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if (cand < 0) {
      why = errno;
      continue;
    }
    const int fl = fleet::net::fcntl(cand, F_GETFL, 0);
    if (fl < 0 || fleet::net::fcntl(cand, F_SETFL, fl | O_NONBLOCK) < 0) {
      why = errno;
      fleet::net::close(cand);
      continue;
    }
    bool up = false;
    if (fleet::net::connect(cand, p->ai_addr, p->ai_addrlen) == 0) {
      up = true; // loopback often completes immediately
    } else if (errno == EINPROGRESS) {
      for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
          why = ETIMEDOUT;
          break;
        }
        const auto rem =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        pollfd pf{};
        pf.fd = cand;
        pf.events = POLLOUT;
        const int pr = fleet::net::poll(&pf, 1, rem < 1 ? 1 : static_cast<int>(rem));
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
          why = soerr; // ECONNREFUSED etc: the real outcome
          break;
        }
        up = true;
        break;
      }
    } else {
      why = errno; // loopback refusals surface here without EINPROGRESS
    }
    if (!up) {
      fleet::net::close(cand);
      continue;
    }
    // Restore blocking mode before the send/recv phases.
    const int fl2 = fleet::net::fcntl(cand, F_GETFL, 0);
    if (fl2 < 0 || fleet::net::fcntl(cand, F_SETFL, fl2 & ~O_NONBLOCK) < 0) {
      why = errno;
      fleet::net::close(cand);
      continue;
    }
    fd = cand;
  }
  ::freeaddrinfo(ai);

  if (fd < 0) {
    return fleet::Result::fail(fleet::Code::Timeout,
                               "connect " + target + ": " + std::strerror(why), kSlowHint);
  }
  const FdGuard closer(fd); // closes on every return below

  if (!set_socket_timeout(fd, SO_RCVTIMEO, deadline - std::chrono::steady_clock::now())) {
    const int e = errno;
    return make_result(fleet::Code::Internal,
                       std::string("setsockopt(SO_RCVTIMEO): ") + std::strerror(e), {},
                       "cannot guarantee the read deadline; refusing an unbounded read");
  }
  if (!set_socket_timeout(fd, SO_SNDTIMEO, deadline - std::chrono::steady_clock::now())) {
    // Hardening beyond httpsrv (which never sends first): a peer that accepts
    // and never reads must not wedge the collector in send().
    const int e = errno;
    return make_result(fleet::Code::Internal,
                       std::string("setsockopt(SO_SNDTIMEO): ") + std::strerror(e), {},
                       "cannot guarantee the send deadline; refusing an unbounded send");
  }

  // ---- request ----------------------------------------------------------
  std::string req;
  req.reserve(256 + body.size());
  req += method;
  req += ' ';
  req += path;
  req += " HTTP/1.1\r\nHost: ";
  req += hostz;
  req += ':';
  req += portz;
  req += "\r\nUser-Agent: fleet-collector/1\r\nAccept: */*\r\nConnection: close";
  for (const auto& hd : headers) { // caller-supplied, verbatim (validated above)
    req += "\r\n";
    req += hd.first;
    req += ": ";
    req += hd.second;
  }
  if (is_post) {
    // The frame the payload needs: Content-Type says what the bytes ARE, Content-Length
    // states their width in BYTES (body.size(), never a caller's guess), and the bytes
    // follow the blank line verbatim — no encoding, no folding, no truncation. A pack
    // body with NUL bytes and CRLF pairs inside it survives this write byte for byte;
    // the reader on the far side is the unchanged response reader below.
    req += "\r\nContent-Type: ";
    req += content_type;
    req += "\r\nContent-Length: ";
    req += std::to_string(body.size());
    req += "\r\n\r\n";
    req += body;
  } else {
    req += "\r\n\r\n";
  }
  if (!send_all(fd, req)) {
    const int e = errno;
    if (e == EAGAIN || e == EWOULDBLOCK) {
      return fleet::Result::fail(fleet::Code::Timeout,
                                 "send to " + target + " timed out after " +
                                     std::to_string(timeout_ms) + " ms",
                                 kSlowHint);
    }
    return make_result(fleet::Code::RemoteError, "send to " + target + " failed", std::strerror(e),
                       "peer closed the connection during the request");
  }

  // ---- response: head then body ----------------------------------------
  std::string buf;
  buf.reserve(2 * kRecvChunkBytes);
  HeadInfo hi;
  size_t head_len = 0; // bytes through the final CRLFCRLF once complete
  bool eof = false;    // clean peer close observed

  // One recv (8 KiB chunk) with the REMAINING budget re-armed, floor 1 ms.
  auto recv_more = [&]() -> fleet::Result {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      return make_result(fleet::Code::Timeout,
                         "read from " + target + " timed out after " + std::to_string(timeout_ms) +
                             " ms",
                         "deadline expired before the response completed", kSlowHint);
    }
    if (!set_socket_timeout(fd, SO_RCVTIMEO, deadline - now)) {
      const int e = errno;
      return make_result(fleet::Code::Internal,
                         std::string("setsockopt(SO_RCVTIMEO): ") + std::strerror(e), {},
                         "cannot guarantee the read deadline; refusing an unbounded read");
    }
    char chunk[kRecvChunkBytes];
    const ssize_t n = fleet::net::recv(fd, chunk, sizeof chunk, 0);
    if (n > 0) {
      buf.append(chunk, static_cast<size_t>(n));
      return fleet::Result::success();
    }
    if (n == 0) {
      eof = true; // clean EOF: a close-delimited body ends here
      return fleet::Result::success();
    }
    const int e = errno;
    if (e == EINTR)
      return fleet::Result::success();     // outer loop re-arms and rechecks
    if (e == EAGAIN || e == EWOULDBLOCK) { // SO_RCVTIMEO fired
      return make_result(fleet::Code::Timeout,
                         "read from " + target + " timed out after " + std::to_string(timeout_ms) +
                             " ms",
                         "SO_RCVTIMEO expired mid-response", kSlowHint);
    }
    return make_result(fleet::Code::RemoteError, "read from " + target + " failed",
                       std::strerror(e), "connection severed during the response");
  };

  for (;;) {
    if (head_len == 0) {
      const size_t sep = buf.find("\r\n\r\n");
      if (sep != std::string::npos) {
        head_len = sep + 4;
        if (head_len > kMaxHeadBytes)
          return head_too_large();
        const fleet::Result hr = parse_head(std::string_view(buf).substr(0, head_len), hi);
        if (!hr.ok())
          return hr;
        if (hi.has_cl && hi.cl > max_body)
          return body_too_large(max_body);
      } else if (buf.size() > kMaxHeadBytes) {
        return head_too_large();
      }
    }

    bool done = false;
    if (head_len != 0) {
      const size_t got = buf.size() - head_len;
      if (hi.has_cl) {
        if (got >= static_cast<size_t>(hi.cl)) {
          done = true; // Content-Length is the framing authority
        } else if (eof) {
          return remote_error("peer closed after " + std::to_string(got) + " of " +
                                  std::to_string(hi.cl) + " body bytes",
                              "server truncated its own response");
        }
      } else {
        if (got > max_body)
          return body_too_large(max_body); // close-delimited cap
        if (eof)
          done = true;
      }
    } else if (eof) {
      return remote_error("peer closed before the response head was complete");
    }
    if (done)
      break;

    const fleet::Result rr = recv_more();
    if (!rr.ok())
      return rr;
  }

  // ---- Ok: only now does anything land in out ---------------------------
  out.status = hi.status;
  if (hi.reason.empty()) {
    out.reason = fleet::http::reason_phrase(hi.status); // core/http.hpp
  } else {
    out.reason = std::move(hi.reason);
  }
  out.headers = std::move(hi.headers);
  const size_t body_len = hi.has_cl ? static_cast<size_t>(hi.cl) : buf.size() - head_len;
  out.body = buf.substr(head_len, body_len); // bytes past CL are ignored (v1)
  return fleet::Result::success();
}

// The public GET — the v1 contract, byte-for-byte the request the old body wrote:
// exchange() with no verb beyond GET and no payload.
fleet::Result get(std::string_view host, int port, std::string_view path, ClientResponse& out,
                  int timeout_ms, size_t max_body,
                  const std::vector<std::pair<std::string, std::string>>& headers) {
  return exchange("GET", host, port, path, out, timeout_ms, max_body, headers, {}, {});
}

// The public POST: the same road, the same Result mapping (a completed exchange is
// Ok at ANY status and the caller reads out.status), with a payload and the media
// type it carries. This is the half of a git fetch that could not go out before —
// see the note removed from src/gitcore/fetch_http_fleet.cpp.
fleet::Result post(std::string_view host, int port, std::string_view path, ClientResponse& out,
                   int timeout_ms, std::string_view body, std::string_view content_type,
                   size_t max_body,
                   const std::vector<std::pair<std::string, std::string>>& headers) {
  return exchange("POST", host, port, path, out, timeout_ms, max_body, headers, body, content_type);
}

// ---- deadline law: name resolution is unbounded (B6b, 2026-12-11) ------------
// exchange() computes a deadline from timeout_ms and then calls getaddrinfo() to
// resolve the host BEFORE that deadline can bound anything. POSIX getaddrinfo has
// no portable timeout, so this resolve step can block for the resolver's own
// duration; the deadline governs the connect and the read/write phases that FOLLOW
// it, not the resolution. There is no resolver timeout here to invent and none is
// claimed. The honest contract: a slow or unreachable DNS name can outlast
// timeout_ms, and the budget starts to bite only after resolution returns. A caller
// that needs a hard wall-clock bound on the WHOLE exchange must wrap it itself.
// (The same law guards Session::connect() in src/core/sshx.cpp.)

} // namespace fleet::httpclient
