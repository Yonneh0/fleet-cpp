#pragma once
// MODULE 1 — board/collector host table (fleet-cpp, C++23).
// Pure data + strict loader on top of the fleet TOML subset (toml.hpp). No I/O here:
// callers read the file text and hand it to load_board(), so this is offline-testable.
#include <string>
#include <vector>

#include "core/honesty.hpp"

namespace fleet::config {

// Serve endpoint of a host. Empty url = "unobserved by the loader": the caller derives it
// (loader NEVER synthesizes an url, so an empty string is honest, not a default guess).
struct ServeSpec {
  int port = 8080;
  std::string url;
};

struct HostCfg {
  std::string id, name, role, os; // os: "linux" | "windows" (loader fills "linux" by default)
  std::string host, user, key;    // ssh coords; empty allowed only when transport == "none"
  std::string transport = "ssh";  // "ssh" | "none"
  bool has_serve = false;
  ServeSpec serve;
  bool gpu = false;
};

struct Meta {
  int interval_s = 2;
  // Optional [meta] token_file: path to the Bearer-token file the control server gates
  // /api/* and /mcp with (wave-4a). Empty = no token configured. The loader NEVER stats,
  // opens or validates it — path policy belongs to the caller (control_server).
  std::string token_file;
};

// Optional [memory] table (P14-3): control's OWN bounded localhost hop to memoryd —
// the ONE intentional widening of the "control owns no network" law (the LOUD flag
// lives in control_server.cpp + core/memory_proxy.hpp; the reason it exists: file-
// disjointness from p13bc's live collector + an interactive click never queuing
// behind the 2 s scrape tick). Like meta.token_file, this holds a PATH and an
// ENDPOINT only: the loader does no I/O and never stats, opens or validates either
// (config.cpp:316-318 law); the token's BYTES never live here or in the config text.
struct Memory {
  std::string host = "127.0.0.1"; // LAN-only: memoryd answers on the same box
  int port = 9121;                // memoryd's listen port (design §2d default)
  std::string token_file;         // Bearer-token FILE PATH for the hop (memoryd's
                                  // own 0600 file, e.g. config/memoryd.toml's token_file);
                                  // empty = the hop carries NO credential (announced)
  // NOT a key: the loader sets it true ONLY inside the [memory] block (config.cpp:318-360),
  // so it records whether the table was written at all — the accepted grammar is unchanged.
  // The board's memoryd PROBE needs this distinction: an absent table must keep the ruled
  // compiled endpoint (collector.hpp kMemorydHost/kMemorydPort, OQ-01) untouched, while a
  // written table is an explicit choice and relocates the probe (a dev session pointing it
  // at its own loopback memoryd). Absent = "no opinion"; present = "this endpoint".
  bool configured = false;
};

// Optional [studio] table (studio plan phase C — the mount pack; PLAN §6 ruling): where
// the two studios' stores live, and whether an engine library stands beside this daemon.
// Option A keys: EVERY studio path derives from data_root (projects/, images/weights,
// images/outputs, images/refs, images/prefs.json), engine_lib is optional, zero getenv
// anywhere. Like meta.token_file and [memory] token_file, this holds PATHS only — the
// loader does no I/O and never stats, opens or validates any of them (the config.cpp
// no-I/O law); the daemon constructs the stores from these strings.
struct Studio {
  std::string data_root;  // required when the table is written: a table without it names nothing
  std::string engine_lib; // optional; empty = no engine stands — a state the doors REPORT
  std::string voice_lib;  // optional; empty = the repo-relative default the seam suite uses
  // NOT a key: the loader sets it true ONLY inside the [studio] block, exactly like
  // Memory::configured — absent = studio doors stay unregistered (announced at boot,
  // G15 honest absence); written = mount them.
  bool configured = false;
};

struct BoardConfig {
  std::vector<HostCfg> hosts;
  // [[ops]] retired 2026-12-11 (N3): the named-ops law is gone — host control belongs to
  // control-mcp. A config that still declares [[ops]] is refused at boot by the loader's
  // unknown-key law (test_ops: config_ops_section_refused pins it).
  Meta meta;
  Memory memory; // optional [memory]: absent = the defaults above (no hop configured
                 // beyond the LAN default, no upstream credential)
  Studio studio; // optional [studio]: absent = the studio doors stay unregistered (said
                 // out loud at boot); present = both studios mount on this daemon
};

// Parse `toml_text` (a whole config file body) into `out`.
// Strict: unknown keys, wrong types, duplicate host ids, out-of-range ports and a
// non-array-of-tables `hosts` are all refusals — never silently ignored.
// On failure: `out` is left exactly as it was (strong guarantee; parse happens locally),
// `human_err` names the offending host key + the problem, and the Result is Code::BadArgs
// with an actionable hint (honesty contract, honesty.hpp:26-27).
Result load_board(const std::string& toml_text, BoardConfig& out, std::string& human_err);

} // namespace fleet::config
