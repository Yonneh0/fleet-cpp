#pragma once
// fleet-cpp HTTP GET client (v1). Linux/POSIX only — BSD sockets, blocking.
// Fills the gap left by fleet::http, which parses REQUESTS only
// (refapi/http.hpp:32-36): the repo has no response parser, and the fleet
// board collector needs one to scrape "GET /metrics" JSON from LAN serve
// ports (e.g. `strata serve`). Plain TCP only: no TLS, no redirects,
// no keep-alive (Connection: close is the only supported mode).
//
// Contract summary (full rationale in notes.md):
//   * get() returns Ok for ANY completed HTTP exchange — including 404/500.
//     The exchange happened; reporting it as a failure would misreport an
//     observed result (refapi/honesty.hpp:26-27). The caller inspects
//     ClientResponse::status.
//   * `out` is cleared on entry, so it carries data ONLY when Ok returns —
//     callers can trust out on Ok and must ignore it otherwise.
//   * Framing: Content-Length when present; otherwise read-to-close (the
//     server hangs up). Transfer-Encoding is refused outright.
//   * One deadline (timeout_ms) bounds connect + send + every recv: each
//     recv re-arms SO_RCVTIMEO with the REMAINING budget, floored at 1 ms —
//     the httpsrv clamp pattern (src/core/http_server.cpp:35-42).
//   * Header names are lowercased and values OWS-trimmed on the way in, so
//     header("content-type") always works; the Request convention reused
//     (refapi/http.hpp:25-26, :29).
//
// Repo convention (same as core/http_server.hpp): global -Isrc, include as
// "core/http_client.hpp". No new link libraries.

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/honesty.hpp"  // fleet::Result, fleet::Code (refapi/honesty.hpp)

namespace fleet::httpclient {

// A parsed HTTP response. Header names lowercased, wire order preserved;
// values leading/trailing OWS trimmed.
struct ClientResponse {
  int status = 0;
  std::string reason;  // as sent; empty on the wire -> reason_phrase lookup
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;

  // Pointer into headers (nullptr when absent). name_lower MUST be lowercase.
  const std::string* header(std::string_view name_lower) const;
};

// Blocking GET over plain TCP. Request on the wire:
//   GET <path> HTTP/1.1
//   Host: <host>:<port>
//   User-Agent: fleet-collector/1
//   Accept: */*
//   Connection: close
//   <each supplied extra header, verbatim — see `headers`>
//
// Arguments:
//   host        IPv4 dotted-quad or resolvable name; no control chars/space
//   port        1..65535
//   path        origin-form: starts with '/', no control chars/space
//               (percent-encode before calling)
//   out         cleared on entry; fully filled only when the result is Ok
//   timeout_ms  single deadline for resolve+connect+send+all recvs, >= 1
//   max_body    inclusive body cap (default 1 MiB)
//   headers     optional extra request headers, appended after the fixed five, each written
//               verbatim as "Name: value". The client stays credential-AGNOSTIC: it never
//               opens a file and no Result message ever contains a header VALUE (the
//               refusals name the header NAME only). Validation rejects rather than fixes:
//               an empty name, a name outside RFC 7230 token characters, or a value
//               containing CR/LF is Code::BadArgs, raised BEFORE any socket opens — a value
//               with a newline in it is header injection, and the line it would have formed
//               is never sent. The one fleet caller today presents
//               "Authorization: Bearer <token>", the credential core/auth.hpp governs
//               ([LEAD-RULED 2026-12-02 — P4-boardpoll-OQ-02]: the header is the ruling and
//               this defaulted param is approved; ?token= in the path was REJECTED — a
//               server-to-server call has no reason to put secrets in URLs or request logs,
//               even though the browser era did).
//
// Result mapping:
//   Ok             completed exchange — ANY status (out valid; caller checks
//                  out.status; a 404 is an honest success of the transport)
//   Code::Timeout  cannot resolve, cannot connect, or SO_RCVTIMEO expiry —
//                  hint "host unreachable or slow"
//   Code::RemoteError  protocol garbage; detail names the violation: bad
//                  status line, Transfer-Encoding present, duplicate
//                  conflicting Content-Length, non-digit Content-Length,
//                  bare LF in head, truncated body, or "body exceeds cap <n>"
//   Code::BadArgs  invalid host / port / path / timeout_ms / headers argument (a header
//                  name or value refused, with the NAME only in the message)
fleet::Result get(std::string_view host, int port, std::string_view path,
                  ClientResponse& out, int timeout_ms, size_t max_body = 1024 * 1024,
                  const std::vector<std::pair<std::string, std::string>>& headers = {});

// Blocking POST over plain TCP — THE SAME road get() rides: same resolve, same
// non-blocking connect, one deadline bounding connect + send + every recv, the same
// Result mapping, and the response read is byte-for-byte unchanged (the framing of a
// RESPONSE is still Content-Length or read-to-close; see the PORT-GAP notes in
// src/gitcore/fetch_http_fleet.hpp about chunked answers). The request on the wire:
//   POST <path> HTTP/1.1
//   Host: <host>:<port>
//   User-Agent: fleet-collector/1
//   Accept: */*
//   Connection: close
//   <each supplied extra header, verbatim — see `headers`>
//   Content-Type: <content_type>
//   Content-Length: <body.size()>
//   <blank line>
//   <body bytes, verbatim>
//
// Arguments beyond get()'s:
//   body          the payload; never encoded, never truncated. Content-Length is
//                 always body.size() BYTES, so a body holding any byte value at all
//                 (a pack, NULs included) is fine — the caller does not state a width.
//   content_type  the media type named on the request (non-empty, no CR/LF; refused
//                 before any socket opens otherwise). The git ask needs
//                 "application/x-git-upload-pack-request".
//   headers       must NOT carry Content-Type or Content-Length: the two framing
//                 headers belong to post(), and a caller-supplied copy is a Code::BadArgs
//                 refusal that names the header NAME only — a doubled frame is a head this
//                 reader could not trust, and the value is never echoed (log-injection rule).
// Argument order keeps get()'s leading shape (host, port, path, out, timeout_ms); the
// payload args follow it, and the two defaulted args stay in get()'s own order.
fleet::Result post(std::string_view host, int port, std::string_view path,
                   ClientResponse& out, int timeout_ms, std::string_view body,
                   std::string_view content_type, size_t max_body = 1024 * 1024,
                   const std::vector<std::pair<std::string, std::string>>& headers = {});

}  // namespace fleet::httpclient
