// src/gitcore/sendpack_ask.cpp — the send-pack ask on the wire: the framed
// body out, the report-status answer in. The road is fetch's own: fetch.cpp
// posts the upload-pack ask through ols::http::post (fetch.cpp:878); this is
// the receive-pack direction of the same road, same headers stand, different
// service name.
#include "gitcore/sendpack_ask.h"

#include <cstdint>
#include <string>
#include <vector>

#include "gitcore/httpfetch.h"
#include "gitcore/sendpack_wire.h"

namespace ols {
namespace gitcore {

namespace {

// The service address under the remote root, the way the smart-HTTP doors
// stand theirs: fetch.cpp's serviceUrl is the upload-pack twin of this line.
std::string receivePackUrl(const std::string& url) { return url + "/git-receive-pack"; }

// The cap on the answer: a report is lines, not a pack. One MiB stands past
// any report-status a ref count could fill.
constexpr std::uint64_t kMaxReportBytes = 1ull * 1024ull * 1024ull;

} // namespace

bool sendPackAsk(ols::http::HttpFetch& http, const std::string& remote_url,
                 const std::vector<SendPackMove>& moves, const std::string& objects_dir,
                 const std::vector<std::string>& new_tips, const std::vector<std::string>& old_tips,
                 const std::string& api_key, SendPackReport& report, std::string& error) {
  std::vector<std::uint8_t> body;
  if (!sendPackBody(objects_dir, moves, new_tips, old_tips, body, error)) {
    return false;
  }
  ols::http::Headers headers;
  headers.set("Content-Type", "application/x-git-receive-pack-request");
  headers.set("Accept", "application/x-git-receive-pack-result");
  if (!api_key.empty()) {
    headers.set("X-Api-Key", api_key);
  }
  const std::string request(body.begin(), body.end());
  ols::http::Reply answer;
  if (!ols::http::post(http, receivePackUrl(remote_url), headers, request, kMaxReportBytes, answer,
                       error)) {
    return false;
  }
  if (answer.status != 200) {
    error = "the door answered with status " + std::to_string(answer.status);
    return false;
  }
  return readSendPackReport(reinterpret_cast<const std::uint8_t*>(answer.body.data()),
                            answer.body.size(), report, error);
}

} // namespace gitcore
} // namespace ols