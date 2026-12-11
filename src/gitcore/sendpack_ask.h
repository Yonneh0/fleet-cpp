// src/gitcore/sendpack_ask.h — the send-pack ask on the wire: the body the
// wire frames, POSTed to the remote's receive-pack door, and the report-status
// answer read back off it. The fetch direction posts upload-pack the same way
// (fetch.cpp's serviceUrl and its ols::http::post); this is the receive-pack
// twin, and nothing else.
#ifndef OLS_GITCORE_SENDPACK_ASK_H
#define OLS_GITCORE_SENDPACK_ASK_H

#include <string>
#include <vector>

#include "gitcore/httpfetch.h"
#include "gitcore/sendpack_wire.h"

namespace ols {
namespace gitcore {

// One ask: the moves name the ref feet, the tips and their old feet decide the
// delta the pack carries, objects_dir is where the delta is read from. The
// answer is the report receive.cpp's write standing as bytes; a door answering
// any status but 200 is a refusal naming the status, and the report stays
// untouched.
bool sendPackAsk(ols::http::HttpFetch& http, const std::string& remote_url,
                 const std::vector<SendPackMove>& moves, const std::string& objects_dir,
                 const std::vector<std::string>& new_tips, const std::vector<std::string>& old_tips,
                 const std::string& api_key, SendPackReport& report, std::string& error);

} // namespace gitcore
} // namespace ols

#endif // OLS_GITCORE_SENDPACK_ASK_H