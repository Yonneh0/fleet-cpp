#pragma once
// src/gitcore/fetch_http_fleet.hpp — the one concrete HttpFetch of this port.
//
// The seam itself is the recovered, abstract ols::http::HttpFetch
// (gitcore/httpfetch.h): one request in, one answer out, no socket of its own,
// so every caller above it — lsRemote and fetchRepo — reads through the seam
// alone and a test hands it canned answers with no network in sight.
//
// This is the class that stands the seam on fleet-cpp's own transport,
// src/core/http_client.hpp, whose real surface at this base was measured
// before writing it:
//
//   fleet::Result fleet::httpclient::get(host, port, path, ClientResponse&,
//                                        timeout_ms, max_body, headers)
//
// with ClientResponse{status, reason, headers (names lowercased), body}, and
// the header's own contract: get() returns Ok for ANY completed exchange
// (a 404 is an honest success of the transport — the caller reads status),
// plain TCP only, no TLS, Connection: close, Content-Length or read-to-close,
// and Transfer-Encoding refused outright.
//
// POST was the gap here at the base, and it is CLOSED: core/http_client.hpp now
// carries post() with the same road get() rides — resolve, connect, one deadline,
// the same Result mapping — and the frame a git upload-pack ask needs (the body,
// Content-Type, Content-Length in bytes) is the frame post() writes. This adapter
// moves the ask's own Content-Type header into that frame rather than sending the
// header twice, and refuses an ask that names no media type at all.
//
// What genuinely remains (PORT-GAP, one entry per line):
//   * chunked — a git server commonly answers with Transfer-Encoding: chunked,
//     which this transport refuses outright. The recovered parseReply in
//     gitcore/httpfetch.h reads chunked, so the reader is waiting; only the
//     transport under it is not. A chunked answer is REFUSED, never misread.
//   * the raw-socket road of httpfetch.h — SocketHttpFetch over Platform.h is
//     not ported (that file's own PORT-DEV note); the seam is stood on
//     core/http_client.hpp instead, which is why the seam stays abstract.
//   * TLS, on either verb: splitUrl refuses https in words that name TLS.
// None of these reaches a gitcore unit as a crash: they answer false with the
// words, the way the whole namespace refuses.

#include <cstdint>
#include <string>

#include "gitcore/httpfetch.h"

namespace ols
{
    namespace http
    {

        // The adapter. One request, one exchange, one thread — the same shape the
        // upstream socket road kept.
        class FleetHttpFetch : public HttpFetch
        {
        public:
            // The whole budget for connect, send, and every read of one answer, in
            // the single-deadline shape core/http_client.hpp keeps.
            explicit FleetHttpFetch(int timeoutMs = 10000);

            bool request(const std::string &method, const std::string &url,
                         const Headers &headers, const std::string &body,
                         std::uint64_t maxReplyBytes, Reply &replyOut,
                         std::string &error) override;

        private:
            int timeoutMs_;
        };

    } // namespace http
} // namespace ols
