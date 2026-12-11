// statussvc.hpp — the three status doors the board page reads: what the binary
// and the page files date from, the peer table this box keeps, and the queue
// ledger the header clock and totals line are drawn from. These are fleet-cpp's
// own doors: the pages in web/ are fleet-cpp's pages, and the JSON shape here is
// the shape those pages read (web/monitor.js, web/common.js).
//
// Honesty law for every field: a number this box cannot state is left out of the
// document entirely, because the page names omissions itself ("Not stated by
// this machine: …") and a zero it never measured would overwrite that sentence
// with a lie. The peer table is empty because this box keeps no peers, and says
// so with an empty array; the page then leaves its header alone (common.js).
#pragma once

#include <cstddef>
#include <string>

namespace fleet::statussvc {

// What the job ledger says at the moment of the read. `retained` is what the
// store still keeps, `active` what is in motion now; the two `last_*_s` are the
// seconds the last finished job of each kind took, 0 when none ever finished —
// the page prints "0s" only where a job truly took no stated time, and omits
// the clause when it is zero (monitor.js drawTotals).
struct counts {
  std::size_t retained = 0;
  std::size_t active = 0;
  double last_image_s = 0;
  double last_voice_s = 0;
};

// The system snapshot read by common.js: compiled_at/webui_at as epoch seconds
// with the strings behind them (compiled, webui_file), plus the machine's own
// name and shape for the tab title. `webdir` is scanned for its newest regular
// file so webui_at means what the tooltip promises.
std::string system_json(const std::string& webdir);

// The peer table: {"peers":[], "self":{"name":…}}.
std::string peers_json();

// The monitor snapshot: the queue the corner clock reads, the summary the
// totals line reads, and empty job/model lists — this box states no job rows
// and no model rows through this door yet, and an empty array is the truth of
// that, not a placeholder for one.
std::string monitor_json(const counts& c);

} // namespace fleet::statussvc