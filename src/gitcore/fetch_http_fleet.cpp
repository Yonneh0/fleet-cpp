// src/gitcore/fetch_http_fleet.cpp — the ground fetch_http_fleet.hpp stands on.
//
// PORT-IMPL: this whole file is new to the port — upstream had no fleet-cpp
// transport to stand on (its concrete road was SocketHttpFetch over Platform.h,
// which this port does not carry). The mapping stays thin by design: the seam's
// own splitUrl does the address, the headers travel as given, and the answer is
// moved field for field.
//
// What is STILL not carried (one PORT-GAP entry per line — the list that remains
// after POST was given a transport):
//   * the raw-socket road of httpfetch.h — SocketHttpFetch over Platform.h with
//     the non-blocking connect/select/SO_ERROR patience. fleet-cpp owns that
//     transport in core/http_client.hpp, so the seam is stood on it instead.
//   * Transfer-Encoding: chunked ANSWERS. The recovered parseReply in
//     gitcore/httpfetch.h reads chunked, and a git server commonly answers that
//     way, but the transport below refuses Transfer-Encoding outright
//     (core/http_client.hpp's framing law) — a chunked answer is REFUSED, with
//     the violation named in the detail, never misread as a shorter body.
//   * TLS, on either verb: splitUrl refuses https in words that name TLS, and
//     the transport is plain TCP.
// POST is NOT in this list: the upload-pack ask goes out through
// fleet::httpclient::post, and the body + Content-Type + Content-Length frame a
// git ask needs is exactly the frame post() writes (see core/http_client.hpp).

#include "gitcore/fetch_http_fleet.hpp"

#include <utility>
#include <vector>

#include "core/http_client.hpp"

namespace ols
{
    namespace http
    {

        FleetHttpFetch::FleetHttpFetch(int timeoutMs) : timeoutMs_(timeoutMs)
        {
        }

        bool FleetHttpFetch::request(const std::string &method, const std::string &url,
                                     const Headers &headers, const std::string &body,
                                     std::uint64_t maxReplyBytes, Reply &replyOut,
                                     std::string &error)
        {
            std::string host;
            std::uint16_t port = 80u;
            std::string target;
            if (!splitUrl(url, host, port, target, error))
            {
                return false; // the words name the refusal, TLS among them
            }

            const bool isGet = (method == "GET");
            const bool isPost = (method == "POST");
            if (!isGet && !isPost)
            {
                // Any verb beyond these two has no road here. The git pair — the GET
                // advertisement and the POST upload-pack ask — is covered, and nothing
                // else in this tree asks.
                error = "this fleet transport answers GET and POST, so the " + method +
                        " ask cannot go out";
                return false;
            }
            if (isGet && !body.empty())
            {
                // A GET with a body would have its bytes silently dropped by this
                // transport. Refusing is the honest answer; the caller asked for an
                // exchange this seam cannot make.
                error = "a GET ask of this transport carries " + std::to_string(body.size()) +
                        " bytes of body, which it has no way to send";
                return false;
            }

            // git states the media type of its ask as a header; post() owns the
            // Content-Type frame, so that pair is taken out here instead of being sent
            // twice — the transport refuses a doubled frame before it opens a socket,
            // and the words it answers with name only the header NAME.
            std::vector<std::pair<std::string, std::string> > extra;
            std::string contentType;
            for (std::vector<std::pair<std::string, std::string> >::const_iterator it =
                     headers.lines.begin();
                 it != headers.lines.end(); ++it)
            {
                if (isPost && equalsInsensitive(it->first, "content-type"))
                {
                    contentType = it->second;
                    continue;
                }
                extra.push_back(*it);
            }
            if (isPost && contentType.empty())
            {
                // Not a gap in the transport: the caller framed an ask that names no
                // media type, and this transport states the type of the bytes it sends.
                // git's own request builder sets that header (fetch.cpp:75), so the
                // refusal reaches a caller that skipped the framing, not the road.
                error = "the POST ask names no Content-Type, and this transport states "
                        "the media type of the bytes it sends";
                return false;
            }

            fleet::httpclient::ClientResponse response;
            const fleet::Result outcome =
                isGet ? fleet::httpclient::get(host, static_cast<int>(port), target, response, timeoutMs_,
                                               static_cast<std::size_t>(maxReplyBytes), extra)
                      : fleet::httpclient::post(host, static_cast<int>(port), target, response, timeoutMs_,
                                                body, contentType,
                                                static_cast<std::size_t>(maxReplyBytes), extra);
            if (!outcome.ok())
            {
                error = "the transport did not answer: " + outcome.message;
                if (!outcome.detail.empty())
                {
                    error += " (" + outcome.detail + ")";
                }
                return false;
            }

            // An exchange happened: the status is the caller's to read, and a 400 or a
            // 404 travels up the same way the upstream socket road sent it.
            replyOut = Reply();
            replyOut.status = response.status;
            for (std::vector<std::pair<std::string, std::string> >::const_iterator it =
                     response.headers.begin();
                 it != response.headers.end(); ++it)
            {
                replyOut.headers.set(it->first, it->second);
            }
            replyOut.body = response.body;
            return true;
        }

    } // namespace http
} // namespace ols
