// The memoryd PROBE target: one knob, and the knob is an existing config key.
// Suite name: "memprobe" (4 FLEET_CASEs). These cases DO perform I/O — that is the
// point of the brief: "with the target pointed at a memoryd answering /status, the probe
// reports the tier counts; with it pointed at an address where nothing listens, the
// documented unobserved sentinel". The hermetic stand-in for a memoryd is fleet::httpsrv
// on 127.0.0.1 with an ephemeral port (the pattern test_http_client.cpp:137-148 and
// test_http_server.cpp:196-216 already use), so nothing here depends on a live daemon.
//
// What is pinned, and why this file exists at all: collector.hpp:116-141 keep the ruled
// OQ-01 endpoint (kMemorydHost/kMemorydPort = 10.255.0.9:9121) as COMPILED constants, and
// collector.cpp:1279 gates the probe on the host row whose wired address equals it. This
// file proves the two halves of the dev knob added on 2026-12-03:
//   (1) with NO [memory] table in the board file, the effective target is byte-for-byte
//       the ruled constants — the ruling is unchanged by construction, and
//       config::Memory::configured stays false (core/config.cpp:360 is the only place
//       that sets it);
//   (2) with the table written (memory.host / memory.port — the keys the strict loader
//       already parses and range-checks at core/config.cpp:330-347), the probe dials the
//       configured endpoint and the card carries what it read.
// The negative half is the probe-or-stale directive G14: a dial that answers nothing
// leaves every tier leaf and the queue pair UNOBSERVED (std::nullopt, serialized as null
// plus the nulls list), never a zero — a zero on a dead board would be a lie.
//
// Harness: FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (core/test.hpp:35-67). No assertion
// is minted inside a loop (the counted-assertion law): the host lookup below is a plain
// search that answers, and every check follows it.

#include "core/compat/win_posix.hpp"
#include <atomic>     // the stand-in's per-bearer counters (route runs on the server thread)
#include <sys/stat.h> // chmod mode bits, fchmod (the token-file fixture)

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include "core/compat/win_posix.hpp" // the fchmod, unlink, mkstemp shims
#else
#include <unistd.h> // mkstemp, unlink
#endif

#include "core/auth.hpp"        // fleet::auth::load_token — the credential scrape_memory presents
#include "core/config.hpp"      // fleet::config::{BoardConfig,load_board}
#include "core/http.hpp"        // fleet::http::{Request,Response} for the stand-in memoryd
#include "core/http_server.hpp" // fleet::httpsrv::Server — the loopback stand-in
#include "core/test.hpp"
#include "servers/collector.hpp"

namespace {

namespace col = fleet::collector;
namespace config = fleet::config;
using fleet::Json;

// ---- the token-file fixture (the same one test_auth.cpp:34-51 builds) ---------
// THE CREDENTIAL THE HOP PRESENTS IS `[memory].token_file` (core/config.hpp:44-57), selected by
// probe_token_file (collector.hpp) and loaded at collector.cpp:1464 — NOT `[meta].token_file`,
// which is the board's INBOUND gate secret. This comment used to say the opposite
// ("scrape_memory presents meta.token_file"), and that sentence was not decoration: it was the bug
// written down, which is how it survived every green suite until a browser found it. A fixture
// comment that teaches a law is a law statement; correct it with the code or it recruits the next
// author. The stand-in board needs a file the module ACCEPTS: regular, mode 0600, non-empty after
// the trailing-newline trim. The bytes never appear in any message (auth's own law), so no case
// here asserts them — they appear only as the fixture's own invented strings below.
struct TmpTokenFile {
  std::string path;
  TmpTokenFile(const std::string& content, mode_t mode) {
    std::string t = fleet::tmp_dir() + "/fleet_memtarget_tok_XXXXXX";
    std::vector<char> tmpl(t.begin(), t.end());
    tmpl.push_back('\0');
    const int fd = ::mkstemp(tmpl.data());
    FLEET_CHECK(fd != -1);
    path = tmpl.data();
    const ssize_t n = fleet::net::write_fd(fd, content.data(), content.size());
    FLEET_CHECK(n == static_cast<ssize_t>(content.size()));
    FLEET_CHECK(::fchmod(fd, mode) == 0);
    FLEET_CHECK(fleet::net::close(fd) == 0);
  }
  ~TmpTokenFile() {
    if (!path.empty())
      ::unlink(path.c_str());
  }
};

// A path as the TOML loader expects one: std::filesystem hands back native separators on
// Windows, and a basic string would read "\U" as an escape. Forward slashes are the same
// path to every reader here (std::filesystem and the CRT both accept them), so this is a
// spelling change only — the identity of the file is unchanged.
std::string tomlPath(const std::string& p) {
  std::string out = p;
  for (char& c : out) {
    if (c == '\\')
      c = '/';
  }
  return out;
}

// A one-host board whose wired address IS the memoryd endpoint the run dials — the shape
// board.toml has today (the row for the address with an owner; collector.cpp:1369 gates on
// exactly this equality). transport = "none": the memory probe runs outside the transport
// branches on purpose (collector.cpp:1359), so the row that carries it needs no ssh.
// `memoryToken` is the HOP's credential and lands in [memory].token_file — the only file the
// scrape will present. Empty means "reuse `token`", which keeps the three original call sites
// honest now that the hop and the inbound gate are separate secrets: a board that means to
// probe memoryd must name the file it probes WITH, or the slot is {code:"no_token"} by law. `token`
// stays [meta].token_file: the board's inbound gate, and a decoy wherever a case wants
// one.
std::string boardToml(const std::string& id, const std::string& host, const std::string& token,
                      const std::string& memoryHost, int memoryPort,
                      const std::string& memoryToken = std::string()) {
  std::string t = "\n[[hosts]]\nid = \"" + id + "\"\nhost = \"" + host +
                  "\"\nuser = \"\"\nkey = \"\"\ntransport = \"none\"\ngpu = false\n";
  if (!memoryHost.empty()) {
    t += "\n[memory]\nhost = \"" + memoryHost + "\"\nport = " + std::to_string(memoryPort) + "\n";
    const std::string hop = memoryToken.empty() ? token : memoryToken;
    if (!hop.empty()) {
      t += "token_file = \"" + tomlPath(hop) + "\"\n";
    }
  }
  if (!token.empty()) {
    t += "\n[meta]\ntoken_file = \"" + tomlPath(token) + "\"\n";
  }
  return t;
}

// Parse a board file, refusing loudly rather than quietly inventing a default.
config::BoardConfig loadOrThrow(const std::string& toml) {
  config::BoardConfig cfg;
  std::string err;
  const fleet::Result r = config::load_board(toml, cfg, err);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(err.empty());
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
  return cfg;
}

// The stand-in memoryd's /status body. Field-for-field the shape the live memoryd
// answers (measured 2026-12-03 on X1 at 127.0.0.1:9121/status with the bearer token:
// tiers{t0_fuel,t1,t2,t3,t4,disabled,review}, scopes{…}, queue{depth,max},
// last_fold_sha256{…}, fold_check{code,…}, window_manager{…}, measured_at, store_root,
// version) — the leaves memory_slot_from_body reads (collector.cpp:988-996) are the
// tiers/queue/fold_check.code/measured_at ones. The numbers are the fixture's OWN, not
// the live board's, so a case can assert them without depending on a running daemon.
const char* kStatusBody =
    R"JSON({"tiers":{"t0_fuel":0,"t1":12,"t2":0,"t3":15,"t4":1,"disabled":0,"review":0},)JSON"
    R"JSON("scopes":{"fleet":27,"prefs":0},)JSON"
    R"JSON("queue":{"depth":0,"max":1024},)JSON"
    R"JSON("last_fold_sha256":{"views/claims/fleet.md":"0000000000000000000000000000000000000000000000000000000000000000"},)JSON"
    R"JSON("fold_check":{"code":"Ok","message":"","detail":"","hint":""},)JSON"
    R"JSON("measured_at":"2026-12-03T21:20:00Z","store_root":"/srv/memory","version":"0.0.0-test"})JSON";

// The stand-in itself: answers 200 + that body at /status — and, since 2026-12-04, READS THE
// BEARER. Before that it registered the route without touching the request at all, which is the
// single reason the credential conflation was unfindable by suite: a stand-in that never checks
// authentication cannot witness an authentication defect, so http_401 could only ever surface in
// a browser. `want` is the exact Authorization value accepted; anything else is refused 401 AND
// COUNTED, so a case asserts which credential arrived instead of inferring it from `ok:false`.
struct StandInMemoryd {
  fleet::httpsrv::Server srv;
  std::atomic<int> hits_accepted{0};
  std::atomic<int> hits_refused{0};
  void answer(const std::string& want) {
    want_ = want;
    srv.route("/status", [this](const fleet::http::Request& req, fleet::http::Response& res) {
      const std::string* got = req.header("authorization"); // lowercase arg: http.hpp:31-34
      const std::string have = (got == nullptr) ? std::string() : *got;
      if (have != want_) {
        hits_refused.fetch_add(1);
        res.set_status(401);
        res.body = R"({"error":"unauthorized"})";
        return;
      }
      hits_accepted.fetch_add(1);
      res.set_header("Content-Type", "application/json");
      res.body = kStatusBody;
    });
    const fleet::Result r = srv.start(0); // ephemeral port, own thread (RAII stop)
    FLEET_CHECK(r.ok());
  }
  int port() const { return srv.chosen_port(); }

private:
  std::string want_;
};

// One host card by id. Answers; asserts stay outside (the counted-assertion law).
const col::HostEntry* find_card(const col::BoardState& bs, const std::string& id) {
  for (const col::HostEntry& h : bs.hosts) {
    if (h.id == id)
      return &h;
  }
  return nullptr;
}

} // namespace

// ---- 1 — no knob: the ruling is intact --------------------------------------
FLEET_CASE(memprobe, no_knob_the_target_is_the_ruled_constant) {
  const TmpTokenFile tok("probe-token-not-a-secret\n", 0600);
  const std::string toml = boardToml("nuc", col::kMemorydHost, tok.path, "", 0);
  const config::BoardConfig cfg = loadOrThrow(toml);
  // The table was NOT written: nothing may claim a configured endpoint.
  FLEET_CHECK(!cfg.memory.configured);
  FLEET_CHECK_EQ(cfg.memory.host, "127.0.0.1"); // the struct's own default, unused below
  FLEET_CHECK_EQ(cfg.memory.port, 9121);
  col::Collector coll(cfg);
  // The effective target is the compiled constant, byte for byte (OQ-01 unchanged).
  FLEET_CHECK_EQ(coll.memoryd_host(), col::kMemorydHost);
  FLEET_CHECK_EQ(coll.memoryd_port(), col::kMemorydPort);
  // And the gate still reads the same value the dial reads: the row whose address IS the
  // ruled endpoint is the row that would carry the slot, so an unconfigured board behaves
  // exactly as the landed one does. No tick here: this case is about the TARGET, and a
  // dial of the ruled address is the live drill's job, not the suite's.
  const col::BoardState bs = coll.snapshot();
  FLEET_CHECK_EQ(bs.hosts.size(), 1u);
  const col::HostEntry* card = find_card(bs, "nuc");
  FLEET_CHECK(card != nullptr);
  FLEET_CHECK(!card->memory.has_value()); // never probed: no slot, not an empty slot
}

// ---- 2 — knob set to a loopback memoryd: the counts it read ------------------
FLEET_CASE(memprobe, knob_to_loopback_reports_the_counts_it_read) {
  const TmpTokenFile tok("probe-token-not-a-secret\n", 0600);
  StandInMemoryd memd;
  // The stand-in accepts exactly one bearer now: the trimmed bytes of `tok`, which the board
  // below wires as `[memory].token_file` (auth trims the trailing newline; header = "Bearer <t>").
  memd.answer("Bearer probe-token-not-a-secret");
  const int port = memd.port();
  const std::string toml = boardToml("x1mem", "127.0.0.1", tok.path, "127.0.0.1", port);
  const config::BoardConfig cfg = loadOrThrow(toml);
  // The keys the loader already accepts produced exactly this value — the parsed facts,
  // not the fixture's: the SAME strings the case dialed with.
  FLEET_CHECK(cfg.memory.configured);
  FLEET_CHECK_EQ(cfg.memory.host, "127.0.0.1");
  FLEET_CHECK_EQ(cfg.memory.port, port);
  col::Collector coll(cfg);
  FLEET_CHECK_EQ(coll.memoryd_host(), "127.0.0.1");
  FLEET_CHECK_EQ(coll.memoryd_port(), port);
  coll.tick(); // one pass: the memory GET with the bearer from [memory].token_file
  const col::BoardState bs = coll.snapshot();
  const col::HostEntry* card = find_card(bs, "x1mem");
  FLEET_CHECK(card != nullptr);
  FLEET_CHECK(card->memory.has_value()); // the row IS the memoryd's: the slot publishes
  const col::MemorySlot& slot = *card->memory;
  FLEET_CHECK(slot.ok);
  FLEET_CHECK_EQ(slot.code, "OK");
  FLEET_CHECK(slot.message.empty());
  // Every leaf the fixture published arrived — including t0_fuel 0, which is a READ zero,
  // distinguishable from an unobserved zero only because the optional is engaged.
  FLEET_CHECK(slot.t0.has_value());
  FLEET_CHECK_EQ(*slot.t0, 0);
  FLEET_CHECK_EQ(*slot.t1, 12);
  FLEET_CHECK_EQ(*slot.t2, 0); // published 0 → engaged with 0, not null (the fixture wrote it)
  FLEET_CHECK_EQ(*slot.t3, 15);
  FLEET_CHECK_EQ(*slot.t4, 1);
  FLEET_CHECK_EQ(*slot.queue_depth, 0);
  FLEET_CHECK_EQ(*slot.queue_max, 1024);
  FLEET_CHECK_EQ(*slot.fold, "Ok");
  FLEET_CHECK_EQ(*slot.measured_at, "2026-12-03T21:20:00Z");
  // The leaves the fixture never published are absent, and absent is NOT zero: the
  // contract's leaf set is exactly the ones asserted above, so nothing else was invented.
  // And the far end agrees about what happened on the wire: one accepted request, no refusal —
  // ok:true here is corroborated by the server, not just by the collector's own claim.
  FLEET_CHECK_EQ(memd.hits_accepted.load(), 1);
  FLEET_CHECK_EQ(memd.hits_refused.load(), 0);
}

// ---- 3 — knob set to an address where nothing listens: unobserved ----------
FLEET_CASE(memprobe, knob_to_a_dead_address_is_the_unobserved_sentinel) {
  const TmpTokenFile tok("probe-token-not-a-secret\n", 0600);
  // 127.0.0.1:1 — the same address test_http_client.cpp:217-220 dials: no listener lives
  // there, so the connect is refused with no wait; the ruled LAN address (10.255.0.9)
  // would answer the same way when the NUC is off the wire ("fail nuc memory 799 ms"),
  // and this case must not spend a tick on a network that is not there.
  const std::string toml = boardToml("deadmem", "127.0.0.1", tok.path, "127.0.0.1", 1);
  const config::BoardConfig cfg = loadOrThrow(toml);
  FLEET_CHECK(cfg.memory.configured);
  col::Collector coll(cfg);
  FLEET_CHECK_EQ(coll.memoryd_port(), 1); // the configured value, not the ruled default
  coll.tick();
  const col::BoardState bs = coll.snapshot();
  const col::HostEntry* card = find_card(bs, "deadmem");
  FLEET_CHECK(card != nullptr);
  // The slot PUBLISHES (a DEGRADED card, not a null) — the OQ-04 ruling: this row IS the
  // memoryd's, so "no memoryd here" would be false; the truth is the refusal.
  FLEET_CHECK(card->memory.has_value());
  const col::MemorySlot& slot = *card->memory;
  FLEET_CHECK(!slot.ok);
  FLEET_CHECK(slot.code != "OK");
  FLEET_CHECK(!slot.code.empty()); // the event code names the failure class
  FLEET_CHECK(!slot.message.empty());
  // The name of the endpoint that was dialed is in the refusal (httpclient's own message
  // law), so a reader can tell WHICH target went dark — and it is not the ruled one,
  // silently re-dialed instead.
  FLEET_CHECK(slot.message.find("127.0.0.1") != std::string::npos);
  // Never a fabricated zero: every figure stays unobserved.
  FLEET_CHECK(!slot.t0.has_value());
  FLEET_CHECK(!slot.t1.has_value());
  FLEET_CHECK(!slot.t2.has_value());
  FLEET_CHECK(!slot.t3.has_value());
  FLEET_CHECK(!slot.t4.has_value());
  FLEET_CHECK(!slot.queue_depth.has_value());
  FLEET_CHECK(!slot.queue_max.has_value());
  FLEET_CHECK(!slot.fold.has_value());
  FLEET_CHECK(!slot.measured_at.has_value());
}

// ---- 4 — WHICH credential the hop presents, asserted at the far end -----------
// The 2026-12-04 fix made `scrape_memory` present `[memory].token_file` rather than
// `meta.token_file` (probe_token_file, collector.hpp; collector.cpp:1456/:1464). The live
// symptom was a board row frozen at {code:"http_401", message:"memoryd answered 401"} under
// fresh-tokens-per-daemon: the collector was knocking on memoryd's door with the fleet's own
// inbound secret. Two offline cases already pin the SELECTOR
// (test_collector.cpp: …memory_probe_selects_the_memoryd_token_file and
// …has_no_fallback_to_the_meta_token). Those prove the function; THIS proves the WIRE, and it
// is the case whose absence let the defect ship: every earlier suite had a stand-in that never
// looked at the Authorization header, so no arrangement of the wrong credential could fail.
//
// Both directions are asserted as OBSERVED facts, not as `!ok`:
//   (1) right hop credential, decoy sitting in the same config as `[meta]` → the stand-in's
//       counters say the accepted bearer arrived exactly once and the decoy never left here;
//   (2) hop wired to the WRONG file → the stand-in REFUSES, and the card carries
//       code=="http_401" (the exact sentence the live board printed for days), with the
//       refusal counted. `!ok` alone would be satisfied by any other failure; the code and the
//       counter are what make "which credential" a measured fact.
FLEET_CASE(memprobe, the_hop_presents_memoryds_credential_and_never_the_boards_own) {
  const TmpTokenFile memtok("memoryd-hop-bearer-not-a-secret\n", 0600);
  const TmpTokenFile decoy("board-inbound-bearer-not-a-secret\n", 0600);
  StandInMemoryd memd;
  memd.answer("Bearer memoryd-hop-bearer-not-a-secret"); // the hop's, and nothing else
  const int port = memd.port();

  // (1) THE WIRE. Decoy in [meta], the accepted file in [memory]: the shape of a correctly
  //     wired board, and the only shape that can pass since the fix.
  {
    const std::string toml =
        boardToml("authmem", "127.0.0.1", decoy.path, "127.0.0.1", port, memtok.path);
    const config::BoardConfig cfg = loadOrThrow(toml);
    FLEET_CHECK(cfg.memory.configured);
    col::Collector coll(cfg);
    coll.tick();
    const col::BoardState bs = coll.snapshot();
    const col::HostEntry* card = find_card(bs, "authmem");
    FLEET_CHECK(card != nullptr);
    FLEET_CHECK(card->memory.has_value());
    const col::MemorySlot& slot = *card->memory;
    FLEET_CHECK(slot.ok);
    FLEET_CHECK_EQ(slot.code, "OK");
    // The assertions that matter are on the server's side: WHICH bytes arrived, how many times.
    FLEET_CHECK_EQ(memd.hits_accepted.load(), 1);
    FLEET_CHECK_EQ(memd.hits_refused.load(), 0); // the inbound secret never left this process
  }

  // (2) THE REFUSAL IS OBSERVED. Same stand-in, same board shape, hop wired to the wrong file.
  {
    const std::string toml =
        boardToml("wrongmem", "127.0.0.1", decoy.path, "127.0.0.1", port, decoy.path);
    const config::BoardConfig cfg = loadOrThrow(toml);
    FLEET_CHECK(cfg.memory.configured);
    col::Collector coll(cfg);
    coll.tick();
    const col::BoardState bs = coll.snapshot();
    const col::HostEntry* card = find_card(bs, "wrongmem");
    FLEET_CHECK(card != nullptr);
    FLEET_CHECK(card->memory.has_value()); // this row IS the memoryd's: degraded, not null
    const col::MemorySlot& slot = *card->memory;
    FLEET_CHECK(!slot.ok);
    FLEET_CHECK_EQ(slot.code, "http_401");        // named, not merely "not OK"
    FLEET_CHECK_EQ(memd.hits_refused.load(), 1);  // the refusal happened, at the far end
    FLEET_CHECK_EQ(memd.hits_accepted.load(), 1); // and nothing else got in meanwhile
    FLEET_CHECK(!slot.message.empty());           // with the endpoint the run dialed in it
    // A refusal still fabricates nothing: every figure stays unobserved.
    FLEET_CHECK(!slot.t1.has_value());
    FLEET_CHECK(!slot.queue_depth.has_value());
  }
}
