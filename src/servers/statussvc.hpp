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
  // Jobs in state "queued" — the ones a stated per-kind cost can weigh.
  // Running and cancelling work is never weighed: its elapsed seconds are
  // known and its total is not, so it counts as unmeasured and the clock
  // says so (matrix row 422, adjudicated 2026-12-11).
  std::size_t queued = 0;
  double last_image_s = 0;
  double last_voice_s = 0;
  // The engine seam's own absence words (Engine::why_not()) when no engine
  // stands; empty when one does. The monitor door carries them so a board
  // reader can tell "no engine stands" from "an engine stands with nothing
  // open" — the empty models array alone cannot tell those apart (matrix §C
  // open-models row, adopted shape: extend counts, never monitor_json's
  // signature).
  std::string engine_absence;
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
// that, not a placeholder for one. `counts::engine_absence` rides the document
// as "engine_absence" exactly when there are absence words to carry, and is
// left out entirely otherwise: an invented sentence would overwrite the page's
// own honest absence line (the header's honesty law).
std::string monitor_json(const counts& c);

} // namespace fleet::statussvc