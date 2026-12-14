// src/servers/projectsvc.cpp — the ground projectsvc.hpp stands on (P16-D).
//
// THE SHAPE. The door table below states the shape exactly: 55 rows over 49
// paths — 22 GET reads and 33 POST writes. Of the POSTs, four ride REMOTE roads
// (remote, fetch, pull, push) whose refusals are one sentence in one place;
// eight rows are the phase-E issues subsystem and seven the phase-H builds
// subsystem (local side files under <repo>/ols/, exclude-rider law on the
// Store declarations); the rest read and write `ols::gitcore` and the
// filesystem. No git subprocess anywhere (hpp:164-167): the builds runner
// spawns the operator's own command line, never git. No door authenticates
// itself (hpp:76-79 — the caller owns the
// `/api/` gate, auth.cpp:187-191); routing is exact-path (http_server.hpp:63-65)
// so ids ride the query string or the body (hpp:59-60), and every door here
// reads id from the QUERY first and falls back to the BODY, because the
// contract permits both and a door must not guess.
//
// THE ERROR PLUMBING (lead ruling A4, from the halfb-spec-crosscheck audit).
// The read doors carry `std::string& err`: the Store's string becomes the
// MESSAGE, and the hint is a door-class next-step sentence owned by the door —
// uniform per door, defined once below as kHint* constants. Every refusal this
// TU ships names its `fleet::Code` explicitly at the fail() site; the
// compile-silence of `Result::fail(c, message, hint = {})` (honesty.hpp:36) is
// enforced by pins, not by luck. list_json() has no channel and needs none:
// the empty registry is DATA and a registry that cannot be read answers
// {"error": ...} — the same shape as the image studio's failed gallery read
// (imagesvc.cpp's rule that a failed directory read is never an empty array);
// the page quotes it, when a page ships. A list door NEVER refuses: ruled.
//
// THE FETCH DOOR (lead ruling 2026-12-04 shape (a); the landing road landed
// 2026-12-12). The door reads the advertisement and lands it: every advertised
// branch whose value the project does not already stand at asks the remote for
// its objects through gitcore's fetchLanding, and the value lands on the
// landing zone refs/remotes/<remote>/* through one transaction. No branch a
// worktree stands on is moved here — the 2026-12-04 ruling's corrupting shape
// is honored by the landing zone itself, and the move of a checked-out branch
// is the pull door's road (landed 2026-12-12; the ruling stands at remote_op's
// pull branch). What already stands answers in the words the pin
// fetch_answers_the_advertisement_and_moves_no_ref keeps — no object moved and
// no ref moved — and a pin proves the branch oids unchanged after that answer,
// success path and refusal path alike.
//
// THE PULL DOOR (same ruling, rider included; the landing road landed
// 2026-12-12). Pull reads the advertisement, answers up-to-date with BOTH oids
// quoted in the message (lead's rider: "up to date" without the two oids is a
// claim, not a reading), and otherwise lands: the ancestry the store holds
// proves the fast-forward or refuses it in words, and what the store does not
// hold is fetched through gitcore's fetchLanding — objects into the store, the
// value onto the landing zone refs/remotes/<remote>/<branch> — then proved
// again. The proved fast-forward moves the branch HEAD stands on through one
// CAS; a branch that moved under the ask refuses. This door offers no force,
// ever, and merges nothing: a divergent history is a refusal, not a merge.
//
// THE PUSH DOOR (lead ruling 2026-12-10: the send-pack road landed). gitcore
// carries the client half — the command section and the delta walk
// (sendpack_wire.h) and the ask that posts them (sendpack_ask.h) — so the door
// posts the branch HEAD stands on, under its own ref name, with no force, and
// answers what the remote reported. The handler carries the ruling at remote_op's
// push branch; the pin is the_push_door_posts_its_ask_and_reads_the_report.
//
// THE WALL the remote roads state is the measured one (audit §3 B1, eight
// classes): https/TLS and other schemes (httpfetch.h:204-208, :211-215), any
// verb beyond GET/POST (fetch_http_fleet.cpp:56-64), a GET carrying a body
// (:65-73), a POST with no Content-Type (:92-101), a chunked answer
// (http_client.cpp:194 `Transfer-Encoding unsupported`, wrapped by
// fetch_http_fleet.cpp:112-116), framing garbage (http_client.cpp's reader),
// and a body over the cap. The cap chain, measured: core/http_client.hpp:92
// defaults max_body to 1 MiB, but that default reaches only direct callers that
// name no cap; every gitcore call passes maxReplyBytes and the seam forwards it
// (fetch_http_fleet.cpp:43 → :103-109), so the cap that speaks on these roads
// is gitcore's own kMaxFetchAnswerBytes (fetch.h:46, 65 MiB). This door states
// its RAM budget as kProjectFetchMaxBody below and static_asserts that
// gitcore's answer cap never exceeds it — a compile-time law, not a comment.
//
// REGISTRY AND REMOTES. The project table is this service's own small JSON file
// (Paths::registry): {"projects":[{"id","name","dir"}]}. REMOTES are NOT in it:
// a remote is data of its repository, so it lives in the repository's own
// config file ([remote "name"] url = ...), which is where git puts it and where
// an operator's git would find it. gitcore writes config in initBare but parses
// nothing (no config reader in refs.h/objects.h/diff.h/fetch.h — measured), so
// this TU carries the small reader and writer the remote doors need, and it
// preserves every line it does not own. add()/forget() are the C++ surface
// only — NO door reaches them (A5(b)); a POST that smuggles a dir-like field
// is refused naming the boundary.
//
// DEFERRALS, dated, so nobody mistakes current behavior for the plan:
//   LANDED (2026-12-12): fetch's object transfer and ref landing — gitcore's
//     fetchLanding landed the objects and the refs/remotes/<remote>/* landing
//     zone; the pins are fetch_lands_the_objects_and_moves_the_ref (the move)
//     and fetch_answers_the_advertisement_and_moves_no_ref (the up-to-date
//     shape that moves nothing).
//   LANDED (2026-12-12): pull's fast-forward road — the landing zone it
//     consumes stands, and the door moves the branch HEAD stands on through
//     one CAS when the store's ancestry proves a fast-forward; an unproved
//     move is refused in words with no force on offer. Pins:
//     pull_lands_the_move_and_answers_both_oids (the move) and
//     pull_refuses_an_unprovable_move_without_offering_force (the refusal).
//     The merge half stays unbuilt by law: pull moves branches forward, it
//     never merges a divergent history (gitcore's mergePull rides the pulls
//     doors, not this one).
//   LANDED (2026-12-10): push — the send-pack road, at remote_op's push branch
//     (the deferral line this replaces was stale the day it landed).

#include "projectsvc.hpp"

#include "core/bm25.hpp"
#include "core/honesty.hpp"
#include "core/http.hpp" // fleet::http::Request/Response, parse_query, percent_decode
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/ops.hpp"   // the one honesty-Code -> HTTP-status map (core/ops.cpp:7-37)
#include "core/store.hpp" // fleet::store::sha256_hex — issue ids hash through the store's SHA-256

#include "gitcore/blame.h"
#include "gitcore/zip_store.hpp"
#include "gitcore/bundle.h"
#include "gitcore/diff.h"
#include "gitcore/fetch.h"
#include "gitcore/fetch_http_fleet.hpp"
#include "gitcore/merge.h"
#include "gitcore/objects.h"
#include "gitcore/objectstore.h"
#include "gitcore/packfile.h"
#include "gitcore/receive.h"
#include "gitcore/refs.h"
#include "gitcore/sendpack_ask.h"
#include "gitcore/sendpack_wire.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <thread>
#include <vector>

// Phase H runs child processes. The two roads are stated once, here, and the
// runner below is the only place in this TU that spawns anything (hpp:164-167
// forbids a git SUBPROCESS; a build command is the operator's own data, not
// git). Windows takes CreateProcessA + TerminateProcess; POSIX takes
// fork + setsid + execl("/bin/sh") + kill(-pgid).
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // windows.h's min/max macros would break the std::min/std::max below
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fleet::projsvc {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;

namespace {

// ---------------------------------------------------------------------------
// Object reads that fall through to packfiles (phase D1h). The walk itself
// lives in gitcore now (objectstore.cpp), so the upload-pack door reads what
// this file reads: one implementation of the loose-then-pack law, not two.
// ---------------------------------------------------------------------------
bool read_object_any(const std::string& objects_dir, const gc::ObjectId& id, gc::LooseObject& out,
                     std::string& why) {
  return gc::readObjectAny(objects_dir, id, out, why);
}

// ---------------------------------------------------------------------------
// Named bounds. The precedent is gitcore's own kMaxDeltaChain: a stated number
// at a named constant, and a refusal that names the number when it bites.
// ---------------------------------------------------------------------------
constexpr std::int32_t kDefaultLogRows = 20; // the page sends no limit; 20 answers
constexpr std::int32_t kMaxLogRows =
    200; // walk ceiling; the door NAMES it in "words" when it bites
constexpr std::int32_t kDefaultSearchRows =
    20; // the search ask carries no limit; 20 per kind answers
constexpr std::int32_t kMaxSearchRows =
    200; // ceiling per kind; the ask is honored within it, never past it
constexpr std::size_t kMaxAncestorWalk = 10000;                   // ahead/behind and FF walks
constexpr std::size_t kMaxWalkFiles = 50000;                      // worktree and tree listings
constexpr std::uint64_t kMaxFileBytes = 8ull * 1024ull * 1024ull; // one file read
constexpr std::size_t kBinaryProbeBytes = 8000;                   // git's own NUL probe window
constexpr int kRemoteTimeoutMs = 10000;                           // the seam's own default, named
constexpr std::uint64_t kProjectFetchMaxBody = 72ull * 1024ull * 1024ull;
constexpr std::size_t kMaxDetailAdvertLines = 200; // fetch answer lines in detail

// The door's RAM budget for one remote answer (the buffer the transport holds).
// gitcore already bounds a fetch answer at kMaxFetchAnswerBytes (fetch.h:40-46)
// and the seam forwards that number to httpclient, whose own default is 1 MiB
// ONLY for callers that name nothing (http_client.hpp:92) — not this road. The
// static_assert is the law: if gitcore ever raises its answer cap past this
// door's budget, this TU stops compiling rather than surprises the box.
static_assert(kProjectFetchMaxBody >= gc::kMaxFetchAnswerBytes,
              "projectsvc's fetch budget must stay at or above gitcore's answer cap");

// ---------------------------------------------------------------------------
// The quartet plumbing — the same four fields and the same map the image
// studio answers with (shapes copied from imagesvc.cpp:93-100, :1610-1637,
// :1639-1673, so the two servers answer alike; see the file header).
// ---------------------------------------------------------------------------
Json honesty_json(const fleet::Result& r) {
  std::vector<Json::Pair> m;
  m.push_back({"code", Json::make_string(fleet::to_string(r.code))});
  m.push_back({"message", Json::make_string(r.message)});
  m.push_back({"detail", Json::make_string(r.detail)});
  m.push_back({"hint", Json::make_string(r.hint)});
  return Json::make_object(std::move(m));
}

void answer_json(fleet::http::Response& res, const Json& body) {
  res.set_header("Content-Type", "application/json");
  res.set_header("Cache-Control", "no-store");
  res.body = body.dump();
}

void answer_refusal(fleet::http::Response& res, const fleet::Result& r) {
  res.set_status(fleet::ops::status_for(r.code));
  answer_json(res, honesty_json(r));
}

void method_not_allowed(fleet::http::Response& res, const std::string& allow) {
  res.set_status(405);
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body =
      Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string("method not allowed")}})
          .dump();
}

bool read_body_json(const fleet::http::Request& req, Json& out, std::string& why) {
  std::string text(req.body); // lifetime rule (http_server.hpp:8-11): copy out now
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    why = "the body is not JSON: offset " + std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  out = std::move(*parsed);
  return true;
}

// ---------------------------------------------------------------------------
// base64, the strict house reading: every character one of A-Z a-z 0-9 + /,
// '=' standing only at the very end, one or two of them, the whole length a
// multiple of four. The tree's other base64 readings are looser — voicesvc
// skips whitespace, imagesvc fails a string whole on the first character that
// is not one of its own — and a bundle is bytes that must arrive as they left,
// so this one refuses anything else by naming it rather than decoding what it
// can. The bundle doors are the only carriers here; the codec stands with them.
// ---------------------------------------------------------------------------
namespace {

int b64_digit(char c) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

// How a character is named in a refusal: the printable ones quoted, the rest
// as the byte they are.
std::string b64_char_word(char c) {
  const auto uc = static_cast<unsigned char>(c);
  if (uc >= 0x20 && uc < 0x7f)
    return std::string("'") + c + "'";
  static const char kHex[] = "0123456789abcdef";
  return "byte 0x" + std::string(1, kHex[uc >> 4]) + std::string(1, kHex[uc & 0xf]);
}

std::string b64_encode(const std::string& in) {
  static const char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((in.size() + 2) / 3) * 4);
  std::size_t i = 0;
  while (i + 3 <= in.size()) {
    const std::uint32_t v = (static_cast<unsigned char>(in[i]) << 16) |
                            (static_cast<unsigned char>(in[i + 1]) << 8) |
                            static_cast<unsigned char>(in[i + 2]);
    out.push_back(kAlpha[(v >> 18) & 63]);
    out.push_back(kAlpha[(v >> 12) & 63]);
    out.push_back(kAlpha[(v >> 6) & 63]);
    out.push_back(kAlpha[v & 63]);
    i += 3;
  }
  const std::size_t rest = in.size() - i;
  if (rest == 1) {
    const std::uint32_t v = static_cast<unsigned char>(in[i]) << 16;
    out.push_back(kAlpha[(v >> 18) & 63]);
    out.push_back(kAlpha[(v >> 12) & 63]);
    out.push_back('=');
    out.push_back('=');
  } else if (rest == 2) {
    const std::uint32_t v =
        (static_cast<unsigned char>(in[i]) << 16) | (static_cast<unsigned char>(in[i + 1]) << 8);
    out.push_back(kAlpha[(v >> 18) & 63]);
    out.push_back(kAlpha[(v >> 12) & 63]);
    out.push_back(kAlpha[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

bool b64_decode(const std::string& in, std::string& out, std::string& why) {
  out.clear();
  const std::size_t pad = in.find('=');
  if (pad != std::string::npos) {
    const std::size_t pads = in.size() - pad;
    if (pads > 2 || in.size() % 4 != 0) {
      why = "the padding stands wrong: " + std::to_string(pads) + " equals-signs in " +
            std::to_string(in.size()) + " characters";
      return false;
    }
    for (std::size_t i = pad; i < in.size(); ++i) {
      if (in[i] != '=') {
        why = "a character stands after the padding at position " + std::to_string(pad);
        return false;
      }
    }
  } else if (in.size() % 4 != 0) {
    why = "the length " + std::to_string(in.size()) +
          " is not a multiple of four and carries no padding";
    return false;
  }
  const std::size_t body = (pad == std::string::npos) ? in.size() : pad;
  for (std::size_t i = 0; i < body; ++i) {
    if (b64_digit(in[i]) < 0) {
      why = b64_char_word(in[i]) + " stands at position " + std::to_string(i) +
            ", and base64 knows no such character";
      return false;
    }
  }
  int acc = 0;
  int bits = 0;
  for (std::size_t i = 0; i < body; ++i) {
    acc = (acc << 6) | b64_digit(in[i]);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((acc >> bits) & 0xFF));
    }
  }
  return true;
}

} // namespace

std::string query_value(const fleet::http::Request& req, const std::string& key) {
  for (const auto& kv : fleet::http::parse_query(req.raw_query)) {
    if (kv.first == key)
      return fleet::http::percent_decode(kv.second);
  }
  return {};
}

// The pull number an ask carries. Exact-path routing (hpp:59-60) gives no path
// slot for it, so it rides the query first and the body second — the contract
// permits both and a door reads both rather than guess which the caller meant.
// -1: a number was carried and is not one this door can carry. 0: none was.
int pull_number_of(const fleet::http::Request& req, const Json& body) {
  constexpr std::int64_t kMaxPull = 2147483647LL;
  const std::string q = query_value(req, "pull");
  if (!q.empty()) {
    if (q.size() > 10)
      return -1;
    for (char c : q) {
      if (!std::isdigit(static_cast<unsigned char>(c)))
        return -1;
    }
    const std::int64_t n = std::strtoll(q.c_str(), nullptr, 10);
    if (n < 1 || n > kMaxPull)
      return -1;
    return static_cast<int>(n);
  }
  const Json* jp = body.find("pull");
  if (jp == nullptr)
    return 0;
  if (!jp->is_number())
    return -1;
  const std::int64_t n = jp->as_int64();
  if (n < 1 || n > kMaxPull)
    return -1;
  return static_cast<int>(n);
}

// The one refusal voice for a pull number that is missing or unreadable. The
// hint names the door's own ask, because the missing thing is the ask's shape.
fleet::Result pull_number_refusal(int n, const std::string& ask) {
  if (n == 0) {
    return fleet::Result::fail(
        Code::BadArgs, "the door needs the pull request's number, in the query or the body", ask);
  }
  return fleet::Result::fail(
      Code::BadArgs,
      "the pull number carried is not one this door can carry: it is a whole "
      "number from 1 to 2147483647",
      ask);
}

bool allows(const std::string& allow, const std::string& verb) {
  std::size_t pos = 0;
  for (;;) {
    const std::size_t comma = allow.find(',', pos);
    const std::size_t end = (comma == std::string::npos) ? allow.size() : comma;
    std::size_t s = allow.find_first_not_of(" \t", pos);
    if (s != std::string::npos && s < end) {
      const std::size_t e = allow.find_last_not_of(" \t", end - 1);
      if (allow.substr(s, (e < s ? s : e) - s + 1) == verb)
        return true;
    }
    if (comma == std::string::npos)
      break;
    pos = comma + 1;
  }
  return false;
}

// G17: full ISO-8601 UTC seconds — gmtime_port, the same fixed-precision form as
// imagesvc.cpp:103-113 keeps (this repo has no shared ISO producer).
// gmtime_r is POSIX; the MSVC CRT names the same arithmetic gmtime_s with the
// arguments in the other order. One helper, two platforms: the Linux road calls
// gmtime_r exactly as it did, the Windows road calls gmtime_s.
#ifdef _WIN32
std::tm* gmtime_port(std::time_t const* t, std::tm* out) {
  return gmtime_s(out, t) == 0 ? out : nullptr;
}
#else
std::tm* gmtime_port(std::time_t const* t, std::tm* out) { return gmtime_r(t, out); }
#endif

std::string iso_at(std::int64_t epoch_seconds) {
  const std::time_t t = static_cast<std::time_t>(epoch_seconds);
  std::tm parts{};
  if (gmtime_port(&t, &parts) == nullptr)
    return {};
  char buf[32];
  const int n =
      std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", parts.tm_year + 1900,
                    parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
  if (n < 0 || n >= static_cast<int>(sizeof buf))
    return {};
  return std::string(buf, static_cast<std::size_t>(n));
}

std::int64_t now_epoch() { return static_cast<std::int64_t>(std::time(nullptr)); }

std::string now_reflog_when() { // "<epoch> <tz>", as refs.h:129-130 states it
  return std::to_string(now_epoch()) + " +0000";
}

std::string trim(const std::string& s) {
  const std::size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos)
    return {};
  const std::size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

// ---------------------------------------------------------------------------
// The door-class hints (lead ruling A4). One next-step sentence per door
// class, defined once, shipped on every refusal of that class — the hint is
// owned by the door here, not improvised at the fail() site.
// ---------------------------------------------------------------------------
const char kHintUnknownId[] =
    "the list door names the ids this machine knows: GET /api/project/list";
const char kHintFileDoor[] =
    "the file door reads a repo-relative path at a rev: GET /api/project/file?id=&rel=&rev=";
const char kHintDiffDoor[] =
    "the diff door filters with the same path law: GET /api/project/diff?id=&path=";
const char kHintReadDoor[] =
    "the read doors take the project by id and read only what the disk says; fix what the "
    "message names and ask again";
const char kHintBranchDoor[] =
    "the branch door answers {verb: create|rename|delete, name, from} against the local "
    "branches of the project only";
const char kHintTreeDoor[] =
    "the tree door answers {branch, ask: materialize|refresh|remove}, and remove carries "
    "{discard: true} for a dirty tree; the branches door answers every branch with its "
    "tree state";
const char kHintMigrateDoor[] =
    "the migrate door restructures a legacy shape into the canonical one: objects and refs "
    "copied into repo/, every branch's tree materialized and verified, the old shape renamed "
    "aside — never deleted";
const char kHintTagsDoor[] =
    "the tag doors: GET /api/project/tags?id= lists {name, oid}; POST /api/project/tags "
    "stands a light tag {name, rev?}; POST /api/project/tags/delete takes one down {name}";
const char kHintStashDoor[] =
    "the stash door answers {verb: push|pop|list} against the project's own worktree";
const char kHintPatchDoor[] =
    "the patch door takes the text the diff door wrote and checks it first: POST "
    "/api/project/patch?id=&check=1";
const char kHintRemoteDoor[] =
    "the remote door answers {verb: add|rename|remove, name, url}; the fetch, pull and push "
    "asks have their own doors";
const char kHintRemoteAsk[] =
    "the wall (projectsvc.hpp note 4): a plain http:// git remote on this network answers; "
    "chunked answers, TLS, and verbs beyond GET and POST do not. The detail carries "
    "gitcore's own words, reused not paraphrased.";
const char kHintKeysDoor[] =
    "the keys door answers {verb: store|remove} — store takes {remote, name, public_key}, the "
    "ssh public-key line <algorithm> <base64>, for a remote the project already carries; "
    "GET /api/project/keys lists what stands";
const char kHintTrustHostDoor[] =
    "the trust-host door answers {verb: record|remove} — record takes {host, key_type, "
    "key_b64}; GET /api/project/trust-host lists what stands. Nothing in the tree reads a "
    "recorded entry yet: the git roads are plain-HTTP";

// ---------------------------------------------------------------------------
// Small filesystem tools. Every call that can fail reports why; nothing here
// turns a failed reading into an empty one (imagesvc.cpp:24-26 is the law).
// ---------------------------------------------------------------------------
bool read_file_bytes(const fs::path& p, std::string& out, std::string& why) {
  std::error_code ec;
  const fs::file_status st = fs::status(p, ec);
  if (ec) {
    why = p.string() + ": " + ec.message();
    return false;
  }
  if (!fs::is_regular_file(st)) {
    why = p.string() + " is not a regular file";
    return false;
  }
  std::ifstream in;
  for (int attempt = 0; attempt < 5; ++attempt) {
    in.open(p, std::ios::binary);
    if (in)
      break;
#if defined(_WIN32)
    // A handle held elsewhere (a scanner, a reader mid-close) refuses the open
    // for a moment; the bytes are there a few milliseconds later. One file's
    // IO is not one syscall on this platform: it is a contention window.
    Sleep(20u * static_cast<DWORD>(attempt + 1));
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(20 * (attempt + 1)));
#endif
  }
  if (!in) {
    why = p.string() + ": the open failed";
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// tmp + rename, the way refs.h's writeLooseRef leaves a file (refs.h:220-223
// shape): a reader never sees a half-written registry.
bool atomic_write_bytes(const fs::path& p, const std::string& bytes, std::string& why) {
  const fs::path tmp = p.string() + ".new";
  {
    // A fresh data root carries no directories: the writer stands its own way up.
    std::error_code pcec;
    fs::create_directories(p.parent_path(), pcec);
  }
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      why = tmp.string() + ": the open failed";
      return false;
    }
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out) {
      why = tmp.string() + ": the write failed";
      return false;
    }
  }
#if defined(_WIN32)
  // MoveFileExW with REPLACE_EXISTING is the platform's own atomic replace;
  // fs::rename here refused onto a standing file with Access is denied. The
  // replace is retried while a holder keeps the target shut: ERROR_ACCESS_DENIED
  // and ERROR_SHARING_VIOLATION are the moments a scanner or a closing reader
  // still owns the name, and the bytes land the instant it lets go.
  std::error_code ec;
  for (int attempt = 0;; ++attempt) {
    if (::MoveFileExW(tmp.c_str(), p.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
      return true;
    const DWORD err = ::GetLastError();
    const bool retryable = err == ERROR_ACCESS_DENIED || err == ERROR_SHARING_VIOLATION ||
                           err == ERROR_LOCK_VIOLATION;
    if (!retryable || attempt >= 5) {
      why = p.string() + ": the rename failed: " + std::to_string(err);
      fs::remove(tmp, ec);
      return false;
    }
    Sleep(25u * static_cast<DWORD>(attempt + 1));
  }
#else
  std::error_code ec;
  fs::rename(tmp, p, ec);
  if (ec) {
    why = p.string() + ": the rename failed: " + ec.message();
    fs::remove(tmp, ec);
    return false;
  }
  return true;
#endif
}

std::string slug_id(const std::string& name) {
  std::string id;
  for (const char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      id += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (c == '-' || c == '_' || c == ' ' || c == '.' || c == '/') {
      if (!id.empty() && id.back() != '-')
        id += '-';
    }
  }
  while (!id.empty() && id.back() == '-')
    id.pop_back();
  return id;
}

// ---------------------------------------------------------------------------
// The repository config reader/writer. A remote of a project is [remote "name"]
// url = ... in the repository's own config file — git's own home for it, since
// gitcore carries no config parser to read it (measured absence, file header).
// Lines the doors do not own are preserved verbatim.
// ---------------------------------------------------------------------------
struct ConfigLine {
  bool is_section = false;
  std::string section, subsection; // "remote", "origin"
  bool is_key = false;
  std::string key, value; // "url", "http://..."
  std::string raw;        // a line the reader keeps to re-emit as it stands
};

bool config_parse(const fs::path& p, std::vector<ConfigLine>& out, std::string& why) {
  std::string bytes;
  if (!read_file_bytes(p, bytes, why))
    return false;
  std::size_t pos = 0;
  while (pos <= bytes.size()) {
    std::size_t eol = bytes.find('\n', pos);
    const bool last = (eol == std::string::npos);
    std::string line = bytes.substr(pos, last ? std::string::npos : eol - pos);
    pos = last ? bytes.size() + 1 : eol + 1;
    const std::string t = trim(line);
    ConfigLine cl;
    cl.raw = line;
    if (!t.empty() && t.front() == '[' && t.back() == ']') {
      cl.is_section = true;
      const std::string inner = trim(t.substr(1, t.size() - 2));
      const std::size_t sp = inner.find(' ');
      if (sp == std::string::npos) {
        cl.section = inner;
      } else {
        cl.section = inner.substr(0, sp);
        std::string sub = trim(inner.substr(sp + 1));
        if (sub.size() >= 2u && sub.front() == '"' && sub.back() == '"')
          sub = sub.substr(1, sub.size() - 2);
        cl.subsection = sub;
      }
    } else if (!t.empty() && t.front() != '#' && t.front() != ';') {
      const std::size_t eq = t.find('=');
      std::string k, v;
      if (eq != std::string::npos) {
        k = trim(t.substr(0, eq));
        v = trim(t.substr(eq + 1));
      } else {
        k = trim(t);
      }
      if (!k.empty()) {
        cl.is_key = true;
        cl.key = k;
        cl.value = v;
      } else {
        cl.raw = line; // a line that is neither: kept as it stands
      }
    }
    out.push_back(cl);
    if (last)
      break;
  }
  return true;
}

std::string config_serialize(const std::vector<ConfigLine>& lines) {
  std::string out;
  for (const ConfigLine& cl : lines) {
    if (cl.is_section) {
      out += "[" + cl.section;
      if (!cl.subsection.empty())
        out += " \"" + cl.subsection + "\"";
      out += "]\n";
    } else if (cl.is_key) {
      out += "\t" + cl.key;
      if (!cl.value.empty())
        out += " = " + cl.value;
      out += "\n";
    } else {
      out += cl.raw + "\n";
    }
  }
  return out;
}

// The first value of key under [section "sub"]; empty when absent. Keys belong
// to the section header that stands above them, so a single cursor walk owns
// the association — no second scan, no guess.
std::string config_get(const std::vector<ConfigLine>& lines, const std::string& section,
                       const std::string& sub, const std::string& key) {
  std::string cur_section, cur_sub;
  for (const ConfigLine& cl : lines) {
    if (cl.is_section) {
      cur_section = cl.section;
      cur_sub = cl.subsection;
      continue;
    }
    if (cl.is_key && cl.key == key && cur_section == section && cur_sub == sub)
      return cl.value;
  }
  return {};
}

struct RemoteRow {
  std::string name, url;
  // The credential reference: the NAME of the env key that holds the secret
  // (SPEC.md#project-studio, remotes-green-checks). The secret itself never
  // rides the table — only this pointer does.
  std::string cred;
};

std::vector<RemoteRow> config_remotes(const std::vector<ConfigLine>& lines) {
  std::vector<RemoteRow> out;
  std::string cur;
  bool in_remote = false;
  for (const ConfigLine& cl : lines) {
    if (cl.is_section) {
      in_remote = (cl.section == "remote");
      cur = cl.subsection;
      if (in_remote)
        out.push_back({cur, {}});
      continue;
    }
    if (in_remote && cl.is_key && cl.key == "url" && !out.empty() && out.back().name == cur)
      out.back().url = cl.value;
    if (in_remote && cl.is_key && cl.key == "olscred" && !out.empty() && out.back().name == cur)
      out.back().cred = cl.value;
  }
  return out;
}

} // namespace

// ---------------------------------------------------------------------------
// The concrete RepoPort over a real repository dir. gitcore_fakes.hpp:139 says
// of this very object: "the concrete RepoPort over a real repo dir is P16-D's".
// fetch and receive land objects through writeLoose, and the read roads fall
// through to packfiles since phase D1h: a repository that was cloned or
// fetched carries most of its history in packs, and this port reads what
// stands — loose first, then every pack the objects directory holds.
// ---------------------------------------------------------------------------
namespace {

class DirRepo : public gc::RepoAccess {
public:
  explicit DirRepo(std::string dir) : repo_(std::move(dir)) {}

  bool hasObject(const std::string& hex) const override {
    const gc::ObjectId id(hex);
    if (!id.valid())
      return false;
    std::string path;
    if (gc::looseObjectPath(objectsDir(), id, path)) {
      std::error_code ec;
      if (fs::exists(path, ec))
        return true;
    }
    // the pack road (phase D1h): a packed object stands just as true
    gc::LooseObject out;
    std::string why;
    return read_object_any(objectsDir(), id, out, why);
  }

  bool readObject(const std::string& hex, std::string& kindOut,
                  std::string& contentOut) const override {
    const gc::ObjectId id(hex);
    if (!id.valid())
      return false;
    gc::LooseObject out;
    std::string why;
    if (!read_object_any(objectsDir(), id, out, why))
      return false;
    kindOut = gc::kindName(out.kind);
    contentOut = out.content;
    return true;
  }

  bool writeLoose(const std::string& kind, const std::string& content,
                  std::string& oidHex) override {
    gc::ObjectKind k;
    std::string why;
    if (!gc::kindOfName(kind, k, why))
      return false;
    gc::ObjectId id;
    if (!gc::looseObjectWrite(objectsDir(), k, content, id, why))
      return false;
    oidHex = id.to_hex();
    return true;
  }

  bool refValue(const std::string& name, std::string& oidHex) const override {
    gc::ObjectId oid;
    if (repo_.resolveRef(name, oid) != gc::RefStatus::Ok)
      return false;
    oidHex = oid.to_hex();
    return true;
  }

  bool commitRefs(const std::vector<gc::RefUpdate>& updates) override {
    return repo_.commitRefs(updates);
  }

  bool deleteRefs(const std::vector<std::string>& names) override {
    for (const std::string& n : names) {
      if (!repo_.deleteLooseRef(n))
        return false;
    }
    return true;
  }

  gc::Repository& repo() { return repo_; }
  const gc::Repository& repo() const { return repo_; }

private:
  std::string objectsDir() const { return repo_.dir() + "/objects"; }
  gc::Repository repo_;
};

class DirFetchTarget : public gc::FetchTarget {
public:
  explicit DirFetchTarget(DirRepo& repo) : repo_(repo) {}
  gc::RepoAccess& repo() override { return repo_; }
  bool setHeadSymref(const std::string& target) override {
    return repo_.repo().setHeadSymref(target);
  }

private:
  DirRepo& repo_;
};

} // namespace

// ---------------------------------------------------------------------------
// Registry. Fresh from disk on every read — the file is small, and a reading
// taken at construction could outlive its truth. A missing file is an empty
// registry (a fact); an unreadable or malformed one is an error the list door
// answers as {"error": ...} and the write doors refuse with (never a
// blind overwrite of a file that does not parse).
// ---------------------------------------------------------------------------
namespace {

bool registry_load(const fs::path& p, std::vector<Project>& out, std::string& why) {
  out.clear();
  std::error_code ec;
  if (!fs::exists(p, ec))
    return true; // no file yet: the registry is empty — a fact
  std::string bytes;
  if (!read_file_bytes(p, bytes, why)) {
    why = "reading the project registry " + p.string() + ": " + why;
    return false;
  }
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(bytes, &pe);
  if (!parsed.has_value()) {
    why = "the project registry " + p.string() + " does not parse: offset " +
          std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  const Json& root = *parsed;
  const Json* arr = root.find("projects");
  if (arr == nullptr || !arr->is_array()) {
    why = "the project registry " + p.string() +
          " carries no \"projects\" array; this file is not the project table";
    return false;
  }
  for (const Json& e : arr->as_array()) {
    const Json* id = e.find("id");
    const Json* dir = e.find("dir");
    if (id == nullptr || dir == nullptr || !id->is_string() || !dir->is_string()) {
      why = "the project registry " + p.string() +
            " carries an entry without an id or a dir; the file is refused whole";
      return false;
    }
    Project pr;
    pr.id = id->as_string();
    if (const Json* n = e.find("name"); n != nullptr && n->is_string())
      pr.name = n->as_string();
    if (const Json* cr = e.find("created_at"); cr != nullptr && cr->is_string())
      pr.created_at = cr->as_string();
    if (const Json* rv = e.find("rev"); rv != nullptr && rv->is_number())
      pr.rev = static_cast<long long>(rv->as_double());
    pr.dir = dir->as_string();
    out.push_back(pr);
  }
  return true;
}

std::string registry_dump(const std::vector<Project>& rows) {
  std::vector<Json> items;
  for (const Project& p : rows) {
    std::vector<Json::Pair> pair = {{"id", Json::make_string(p.id)},
                                    {"name", Json::make_string(p.name)},
                                    {"dir", Json::make_string(p.dir.string())}};
    if (!p.created_at.empty())
      pair.push_back({"created_at", Json::make_string(p.created_at)});
    if (p.rev != 0)
      pair.push_back({"rev", Json::make_int(p.rev)});
    items.push_back(Json::make_object(std::move(pair)));
  }
  return Json::make_object(
             std::vector<Json::Pair>{{"projects", Json::make_array(std::move(items))}})
      .dump();
}

// ---------------------------------------------------------------------------
// Layout, branches, facts.
// ---------------------------------------------------------------------------
struct RepoLayout {
  bool readable = false;
  bool bare = false;
  // The canonical branch-tree layout (SPEC.md#branch-trees): the bare repo stands at
  // <root>/repo and each branch's persistent tree at <root>/<branch>. `root` is the
  // project directory either way; `canonical` says whether the repo lives in a repo/
  // child (canonical) or IS the project directory (the legacy shapes).
  bool canonical = false;
  fs::path root;
  std::string gitdir; // where HEAD/objects/refs stand, as a git path
  fs::path worktree;  // non-bare only; empty when bare or unreadable
  std::string why;    // when not readable
};

RepoLayout layout_of(const Project& p) {
  RepoLayout L;
  std::error_code ec;
  L.root = p.dir;
  // The canonical shape first: a bare repo at <root>/repo (HEAD + objects/ beside it).
  {
    const fs::path repo = p.dir / "repo";
    if (fs::is_regular_file(repo / "HEAD", ec) && fs::is_directory(repo / "objects", ec)) {
      L.readable = true;
      L.bare = true;
      L.canonical = true;
      L.gitdir = repo.string();
      return L;
    }
  }
  // Then the two legacy shapes, unchanged: a .git/ inside the project dir (non-bare),
  // or HEAD + objects/ standing as the project dir itself (bare).
  const fs::path git_sub = p.dir / ".git" / "HEAD";
  const fs::path head_top = p.dir / "HEAD";
  if (fs::is_regular_file(git_sub, ec)) {
    L.readable = true;
    L.bare = false;
    L.gitdir = (p.dir / ".git").string();
    L.worktree = p.dir;
    return L;
  }
  if (fs::is_regular_file(head_top, ec) && fs::is_directory(p.dir / "objects", ec)) {
    L.readable = true;
    L.bare = true;
    L.gitdir = p.dir.string();
    return L;
  }
  L.why = "the directory " + p.dir.string() +
          " carries no git repository: neither repo/HEAD nor .git/HEAD nor HEAD with objects/ "
          "stand there";
  return L;
}

std::string short_branch(const std::string& ref) {
  const std::string heads = "refs/heads/";
  if (ref.rfind(heads, 0) == 0)
    return ref.substr(heads.size());
  return ref;
}

// Branch and HEAD facts. branch "" only when detached or unreadable — and the
// two are told apart in words, never by printing "" as if it named a branch
// (projectsvc.hpp:135-137).
struct HeadFacts {
  std::string branch;
  std::string words; // the honest sentence when a field could not be read
  bool unborn = false;
  bool detached = false;
  bool readable = false;
  gc::ObjectId head_oid;
};

HeadFacts head_facts(const std::string& gitdir) {
  HeadFacts H;
  const gc::Repository r(gitdir);
  std::string target;
  if (r.isHeadSymref() && r.headTarget(target)) {
    H.branch = short_branch(target);
    H.readable = true;
    if (r.readHead(H.head_oid))
      return H;
    H.unborn = true;
    H.words = "the branch " + H.branch + " stands with no commits yet";
    return H;
  }
  // Not a symref: detached (HEAD names an id) or unreadable.
  gc::ObjectId oid;
  if (r.readHead(oid)) {
    H.readable = true;
    H.detached = true;
    H.head_oid = oid;
    H.words = "HEAD is detached at " + oid.to_hex();
    return H;
  }
  H.words = "HEAD does not read: its file carries neither a well-formed symref nor an id";
  return H;
}

// Flatten one tree, recursively, into path -> blob-hex. Bounded: a listing
// that stops at the bound says so (truncated) rather than answering whole.
bool flatten_tree(const std::string& gitdir, const gc::ObjectId& tree, const std::string& prefix,
                  std::map<std::string, std::string>& into, bool& truncated, std::string& why) {
  gc::LooseObject lo;
  if (!read_object_any(gitdir + "/objects", tree, lo, why))
    return false;
  if (lo.kind != gc::ObjectKind::Tree) {
    why = "the object " + tree.to_hex() + " is not a tree";
    return false;
  }
  gc::TreeObject t;
  if (!gc::treeParse(lo.content, t, why))
    return false;
  for (const gc::TreeEntry& e : t.entries) {
    const std::string path = prefix.empty() ? e.name : prefix + "/" + e.name;
    if (gc::treeModeDirectory(e.mode)) {
      if (!flatten_tree(gitdir, e.id, path, into, truncated, why))
        return false;
    } else {
      if (into.size() >= kMaxWalkFiles) {
        truncated = true;
        continue;
      }
      into[path] = e.id.to_hex();
    }
  }
  return true;
}

// git's own binary test, this window: a NUL anywhere in the first 8000 bytes.
bool binary_prefix(const std::string& bytes) {
  const std::size_t n = std::min(bytes.size(), kBinaryProbeBytes);
  for (std::size_t i = 0; i < n; ++i) {
    if (bytes[i] == '\0')
      return true;
  }
  return false;
}

// bytes <-> lines for the patch door: lines WITHOUT terminators; an empty text
// is no lines, and a final line without '\n' is still a line (the same law
// diff.h:32-40 states for the diff side, so diff output and patch input agree).
using LineVec = std::vector<std::string>;

LineVec split_text_lines(const std::string& bytes) {
  LineVec out;
  std::size_t pos = 0;
  while (pos < bytes.size()) {
    const std::size_t nl = bytes.find('\n', pos);
    if (nl == std::string::npos) {
      out.push_back(bytes.substr(pos));
      break;
    }
    out.push_back(bytes.substr(pos, nl - pos));
    pos = nl + 1;
  }
  return out;
}

std::string join_text_lines(const LineVec& lines, bool last_without_newline) {
  std::string out;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    out += lines[i];
    const bool last = (i + 1 == lines.size());
    if (!(last && last_without_newline))
      out += '\n';
  }
  return out;
}

// The sha1 hex of a blob's content — the same bytes a loose blob object hashes.
std::optional<std::string> hash_blob_hex(const std::string& content) {
  std::string raw, why;
  if (!gc::objectBytes(gc::ObjectKind::Blob, content, raw, why))
    return std::nullopt;
  gc::ObjectId id;
  if (!gc::objectOid(raw, gc::ObjectFormat::Sha1, id, why))
    return std::nullopt;
  return id.to_hex();
}

struct WalkState {
  bool truncated = false;
  bool too_big = false; // a file past the read cap was skipped
};

// The worktree listing: every regular file, .git skipped, hashed. Symlinks and
// directories are not blobs and pass. The exclude rider is honored: lines of
// <gitdir>/info/exclude that end in '/' name directory prefixes the walk never
// enters and never lists — the studio's own side files under ols/ live there.
// Prefix semantics only: gitignore's patterns, anchoring and negations are out
// of this walk's scope and are not claimed here.
bool list_worktree(const fs::path& worktree, const fs::path& gitdir,
                   std::map<std::string, std::string>& into, WalkState& st, std::string& why) {
  std::error_code ec;
  fs::recursive_directory_iterator it(worktree, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    why = "opening the worktree " + worktree.string() + ": " + ec.message();
    return false;
  }
  std::vector<std::string> ridden;
  {
    std::ifstream ex(gitdir / "info" / "exclude");
    std::string line;
    while (std::getline(ex, line)) {
      const std::string trimmed = trim(line);
      if (trimmed.empty() || trimmed[0] == '#')
        continue;
      if (trimmed.size() > 1 && trimmed.back() == '/')
        ridden.push_back(trimmed.substr(0, trimmed.size() - 1));
    }
  }
  {
    // The worktree's own .gitignore names the directories the author already
    // declared out of the picture (build outputs, live config). Plain
    // directory declarations — ends in '/', no wildcard, no negation, optional
    // leading anchor — ride the same prefix rule; pattern gitignore semantics
    // stay out of this walk's scope, as above.
    std::ifstream ig(worktree / ".gitignore");
    std::string line;
    while (std::getline(ig, line)) {
      std::string trimmed = trim(line);
      if (trimmed.empty() || trimmed[0] == '#')
        continue;
      if (trimmed[0] == '!')
        continue;
      if (!trimmed.empty() && trimmed[0] == '/')
        trimmed.erase(0, 1);
      if (trimmed.size() > 1 && trimmed.back() == '/') {
        const std::string dir = trimmed.substr(0, trimmed.size() - 1);
        if (dir.find('*') == std::string::npos && dir.find('?') == std::string::npos &&
            dir.find('[') == std::string::npos && dir.find('\\') == std::string::npos) {
          bool known = false;
          for (const std::string& p : ridden) {
            if (p == dir) {
              known = true;
              break;
            }
          }
          if (!known)
            ridden.push_back(dir);
        }
      }
    }
  }
  const auto ridden_prefix = [&](const std::string& rel) {
    for (const std::string& p : ridden) {
      if (rel == p || rel.compare(0, p.size() + 1, p + "/") == 0)
        return true;
    }
    return false;
  };
  const fs::path git_skip = worktree / ".git";
  for (; it != fs::recursive_directory_iterator(); ++it) {
    const fs::path& p =
        it->path(); // the iterator dereferences to the entry; the iterator itself has no path()
    std::error_code ec2;
    if (fs::is_symlink(fs::symlink_status(p, ec2)))
      continue;
    if (fs::is_directory(p, ec2)) {
      if (fs::equivalent(p, git_skip, ec2))
        it.disable_recursion_pending();
      continue;
    }
    if (!fs::is_regular_file(p, ec2))
      continue;
    std::error_code ec2r;
    const std::string rel = fs::relative(p, worktree, ec2r).generic_string();
    if (ec2r)
      continue;
    if (ridden_prefix(rel))
      continue;
    // A branch tree's .git is a FILE pointing at the administration
    // (SPEC.md#branch-trees, tree-shape); the directory skip above never sees
    // it, so the walk names it out — a tree's dirt is the author's dirt.
    if (rel == ".git")
      continue;
    if (into.size() >= kMaxWalkFiles) {
      st.truncated = true;
      continue;
    }
    std::string bytes;
    if (!read_file_bytes(p, bytes, why)) {
      why.clear(); // one unreadable file does not sink the listing...
      st.too_big = true;
      continue; // ...but the reading is not silent: the caller states it
    }
    if (bytes.size() > kMaxFileBytes) {
      st.too_big = true;
      continue;
    }
    // narrow-native path text with '/' separators; generic_string() is the
    // generic-format observer, and plain .string() would carry native separators.
    const std::optional<std::string> hex = hash_blob_hex(bytes);
    if (!hex.has_value()) {
      st.too_big = true;
      continue;
    }
    into[rel] = *hex;
  }
  return true;
}

// dirty = the worktree differs from HEAD's tree, or holds anything it does not
// (untracked files are dirty in git's meaning, and this door keeps it).
struct DirtyAnswer {
  bool dirty = false;
  bool stated = false; // false = the reading did not finish; dirty is NOT claimed
  std::string words;
};

DirtyAnswer dirty_of(const RepoLayout& L, const HeadFacts& H) {
  DirtyAnswer D;
  if (L.bare || L.worktree.empty()) {
    D.stated = true;
    D.dirty = false; // a bare repository has no worktree to be dirty
    return D;
  }
  std::map<std::string, std::string> head_files, work;
  bool trunc = false;
  std::string why;
  if (!H.unborn) {
    gc::LooseObject commit;
    if (!read_object_any(L.gitdir + "/objects", H.head_oid, commit, why) ||
        commit.kind != gc::ObjectKind::Commit) {
      D.words = "the worktree reading did not finish: the HEAD commit object does not read (" +
                why + "); dirty is not stated as clean";
      return D;
    }
    gc::CommitObject c;
    if (!gc::commitParse(commit.content, c, why)) {
      D.words = "the worktree reading did not finish: the HEAD commit does not parse; dirty is "
                "not stated as clean";
      return D;
    }
    if (!flatten_tree(L.gitdir, c.tree, "", head_files, trunc, why)) {
      D.words = "the worktree reading did not finish: the HEAD tree does not read; dirty is not "
                "stated as clean";
      return D;
    }
  }
  WalkState st;
  if (!list_worktree(L.worktree, L.gitdir, work, st, why)) {
    D.words = "the worktree reading did not finish: " + why + "; dirty is not stated as clean";
    return D;
  }
  if (st.truncated) {
    D.words = "the worktree walk stopped at the bound of " + std::to_string(kMaxWalkFiles) +
              " files; dirty is not stated as clean from a partial walk";
    return D;
  }
  if (st.too_big) {
    D.words = "the worktree walk skipped an unreadable or over-cap file; dirty is not stated "
              "as clean from a partial walk";
    return D;
  }
  for (const auto& kv : head_files) {
    const auto it = work.find(kv.first);
    if (it == work.end() || it->second != kv.second) {
      D.stated = true;
      D.dirty = true;
      return D;
    }
  }
  if (work.size() > head_files.size()) {
    D.stated = true;
    D.dirty = true; // something stands in the worktree that HEAD does not carry
    return D;
  }
  D.stated = true;
  return D;
}

// ---------------------------------------------------------------------------
// Branch trees (SPEC.md#branch-trees). A tree is a branch's persistent working
// tree: its files stand at <root>/<branch>, its administration at
// <gitdir>/worktrees/<branch>, and its .git file points there. The state walk
// is the dirty law's own walk — bounded by kMaxWalkFiles, every skip named,
// never a silent clean (tree-dirt).
// ---------------------------------------------------------------------------

// The tree directory a branch's tree stands at, or false when the shape
// carries no tree for that branch: a bare project's tree stands beside the
// repo at <root>/<branch>; a legacy non-bare project's root IS its HEAD
// branch's tree, and another branch's tree stands only after migration
// (tree-legacy).
bool tree_dir_of(const RepoLayout& L, const std::string& branch, const std::string& head_branch,
                 fs::path& out, std::string& why) {
  if (!L.bare) {
    if (branch != head_branch) {
      why = "another branch's tree stands only after the migrate door restructures the project";
      return false;
    }
    out = L.worktree;
    return true;
  }
  out = L.root / branch;
  return true;
}

struct TreeAnswer {
  std::string state; // absent | clean | dirty | partial
  std::string words; // the honest sentence when the state is not stated
  std::vector<std::string> stands; // what the tree holds that HEAD does not carry
};

// The words name what stands, bounded so the words stay words.
constexpr std::size_t kTreeStandsNamed = 12;

std::string stands_words(const std::vector<std::string>& stands) {
  std::string w;
  std::size_t shown = 0;
  for (const std::string& s : stands) {
    if (shown >= kTreeStandsNamed)
      break;
    w += (w.empty() ? std::string() : std::string(", ")) + s;
    ++shown;
  }
  if (stands.size() > shown)
    w += ", and " + std::to_string(stands.size() - shown) + " more";
  return w;
}

// The branch-name law the tree door and the save road share (SPEC.md#branch-trees):
// a name git would carry as a ref, and one that stands as a directory of the
// project — no climb, no backslash, no empty end. A branch with slashes nests
// as directories (tree-shape), which the path law allows.
bool tree_branch_name_ok(const std::string& branch, std::string& why) {
  if (branch.empty()) {
    why = "the branch is empty";
    return false;
  }
  if (!gc::isValidRefName("refs/heads/" + branch)) {
    why = "the branch " + branch + " is not a name git would carry as a ref";
    return false;
  }
  if (branch.find("..") != std::string::npos || branch.find('\\') != std::string::npos ||
      branch.front() == '/' || branch.back() == '/') {
    why = "the branch " + branch +
          " would not stand as a directory of the project; the tree door refuses it";
    return false;
  }
  return true;
}

TreeAnswer tree_state_of(const RepoLayout& L, const std::string& branch,
                         const fs::path& tree_dir) {
  TreeAnswer A;
  std::error_code ec;
  if (!fs::is_directory(tree_dir, ec)) {
    A.state = "absent";
    return A;
  }
  gc::Repository r(L.gitdir);
  gc::ObjectId oid;
  if (r.resolveRef("refs/heads/" + branch, oid) != gc::RefStatus::Ok) {
    A.state = "partial";
    A.words = "the branch " + branch + " stands as no ref of this project; the tree's state is "
              "not stated";
    return A;
  }
  gc::LooseObject commit;
  std::string why;
  if (!read_object_any(L.gitdir + "/objects", oid, commit, why) ||
      commit.kind != gc::ObjectKind::Commit) {
    A.state = "partial";
    A.words =
        "the tree's reading did not finish: the branch's commit object does not read (" + why +
        "); the state is not stated";
    return A;
  }
  gc::CommitObject c;
  if (!gc::commitParse(commit.content, c, why)) {
    A.state = "partial";
    A.words = "the tree's reading did not finish: the branch's commit does not parse; the state "
              "is not stated";
    return A;
  }
  std::map<std::string, std::string> head_files;
  bool trunc = false;
  if (!flatten_tree(L.gitdir, c.tree, "", head_files, trunc, why)) {
    A.state = "partial";
    A.words =
        "the tree's reading did not finish: the branch's tree does not read; the state is not "
        "stated";
    return A;
  }
  std::map<std::string, std::string> work;
  WalkState st;
  if (!list_worktree(tree_dir, L.gitdir, work, st, why)) {
    A.state = "partial";
    A.words = "the tree walk did not finish: " + why + "; the state is not stated";
    return A;
  }
  if (st.truncated) {
    A.state = "partial";
    A.words = "the tree walk stopped at the bound of " + std::to_string(kMaxWalkFiles) +
              " files; the state is not stated as clean from a partial walk";
    return A;
  }
  if (st.too_big) {
    A.state = "partial";
    A.words = "the tree walk skipped an unreadable or over-cap file; the state is not stated as "
              "clean from a partial walk";
    return A;
  }
  bool differs = false;
  for (const auto& kv : head_files) {
    const auto it = work.find(kv.first);
    if (it == work.end() || it->second != kv.second) {
      differs = true;
      break;
    }
  }
  if (!differs && work.size() == head_files.size()) {
    A.state = "clean";
    return A;
  }
  A.state = "dirty";
  for (const auto& kv : work)
    if (head_files.find(kv.first) == head_files.end())
      A.stands.push_back(kv.first);
  for (const auto& kv : head_files) {
    const auto it = work.find(kv.first);
    if (it == work.end() || it->second != kv.second)
      A.stands.push_back(
          kv.first + " (HEAD carries it; the tree does not, or carries other bytes)");
  }
  return A;
}

// The branches door's per-branch tree state (tree-many): one word, and the
// honest sentence when the state is not stated.
std::string tree_state_word(const RepoLayout& L, const std::string& head_branch,
                            const std::string& branch, std::string& words) {
  fs::path tree_dir;
  std::string why;
  if (!tree_dir_of(L, branch, head_branch, tree_dir, why)) {
    words = why;
    return "absent";
  }
  const TreeAnswer A = tree_state_of(L, branch, tree_dir);
  words = A.words;
  return A.state;
}

// Whether the tree standing at `tree_dir` is this branch's tree: its .git file
// points into this repo's worktrees/<branch>, or (the legacy non-bare shape)
// its .git directory IS the repo.
bool tree_is_ours(const RepoLayout& L, const std::string& branch, const fs::path& tree_dir) {
  std::error_code ec;
  const fs::path gitf = tree_dir / ".git";
  if (fs::is_directory(gitf, ec))
    return fs::equivalent(gitf, fs::path(L.gitdir), ec);
  std::string content, why;
  if (!fs::is_regular_file(gitf, ec) || !read_file_bytes(gitf, content, why))
    return false;
  if (content.rfind("gitdir:", 0) != 0)
    return false;
  const std::string target = trim(content.substr(7));
  if (target.empty())
    return false;
  const fs::path referenced = fs::weakly_canonical(tree_dir / fs::path(target));
  const fs::path expected = fs::weakly_canonical(fs::path(L.gitdir) / "worktrees" / branch);
  return fs::equivalent(referenced, expected, ec);
}

// The administration a tree's worktree stands: <gitdir>/worktrees/<branch>,
// holding HEAD, commondir, gitdir and a declared-empty index (tree-shape).
bool write_tree_administration(const std::string& gitdir, const std::string& branch,
                               const fs::path& tree_dir, std::string& why) {
  const fs::path admin = fs::path(gitdir) / "worktrees" / fs::path(branch);
  std::error_code ec;
  fs::create_directories(admin, ec);
  if (ec) {
    why = "the administration directory " + admin.string() + " does not stand: " + ec.message();
    return false;
  }
  if (!atomic_write_bytes(admin / "HEAD", "ref: refs/heads/" + branch + "\n", why))
    return false;
  std::error_code ec2;
  const std::string common = fs::relative(fs::path(gitdir), admin, ec2).generic_string();
  if (ec2) {
    why = "the commondir does not compute: " + ec2.message();
    return false;
  }
  if (!atomic_write_bytes(admin / "commondir", common + "\n", why))
    return false;
  const std::string gitdir_line = (tree_dir / ".git").string();
  if (!atomic_write_bytes(admin / "gitdir", gitdir_line + "\n", why))
    return false;
  // A declared-empty index: signature, version 2, zero entries. The trailing
  // checksum git appends is the index-reading door's to add when one stands.
  static const char kEmptyIndex[] = {'D', 'I', 'R', 'C', 0, 0, 0, 2, 0, 0, 0, 0};
  if (!atomic_write_bytes(admin / "index", std::string(kEmptyIndex, sizeof(kEmptyIndex)), why))
    return false;
  // The tree's .git file points at the administration (tree-shape): a file,
  // not a directory, carrying the gitdir the worktree stands under.
  std::error_code ec3;
  const std::string rel_admin = fs::relative(admin, tree_dir, ec3).generic_string();
  if (ec3) {
    why = "the tree's .git file cannot name the administration: " + ec3.message();
    return false;
  }
  if (!atomic_write_bytes(tree_dir / ".git", "gitdir: " + rel_admin + "\n", why))
    return false;
  return true;
}

// Per-tree locks (tree-many): what a tree can take — a commit, a file/set, a
// build against it — never interleaves on one tree, and two branches' trees
// never contend. Keyed by project id and branch.
class TreeLocks {
public:
  std::unique_lock<std::mutex> acquire(const std::string& id, const std::string& branch) {
    std::lock_guard<std::mutex> g(mu_);
    std::mutex& m = per_[id + "\n" + branch];
    return std::unique_lock<std::mutex>(m);
  }

private:
  std::mutex mu_;
  std::map<std::string, std::mutex> per_;
};
TreeLocks g_tree_locks;

// Bounded ancestor collection for ahead/behind. False when either walk hit the
// bound — the caller then omits the numbers and says why; a half-count is never
// shipped as a whole one.
bool collect_ancestors(const std::string& gitdir, const gc::ObjectId& tip,
                       std::set<std::string>& into, std::string& why) {
  std::vector<gc::ObjectId> stack{tip};
  while (!stack.empty()) {
    if (into.size() >= kMaxAncestorWalk) {
      why = "the walk passed the bound of " + std::to_string(kMaxAncestorWalk) + " commits";
      return false;
    }
    const gc::ObjectId cur = stack.back();
    stack.pop_back();
    if (!into.insert(cur.to_hex()).second)
      continue;
    gc::LooseObject lo;
    if (!read_object_any(gitdir + "/objects", cur, lo, why))
      return false;
    if (lo.kind != gc::ObjectKind::Commit)
      continue;
    gc::CommitObject c;
    if (!gc::commitParse(lo.content, c, why))
      return false;
    for (const gc::ObjectId& p : c.parents)
      stack.push_back(p);
  }
  return true;
}

// The one remote-ask refusal voice (lead ruling A1: the four POST roads only).
// Message: what was asked, verb and id; hint: the wall, uniform; detail: the
// machine's own words, reused not paraphrased (projectsvc.hpp:108-110).
fleet::Result remote_ask_refused(const std::string& verb, const std::string& id,
                                 const std::string& words) {
  fleet::Result r = fleet::Result::fail(
      fleet::Code::RemoteError,
      "the remote ask " + verb + " for project " + id + " did not complete", kHintRemoteAsk);
  r.detail = words;
  return r;
}

// The body fields that try to smuggle a registration or a path through a door
// that owns neither (A5(b), rider 5: the refusal names the boundary).
std::optional<std::string> smuggled_field(const Json& body) {
  static const char* kNames[] = {"dir", "path", "register", "registry", "add"};
  for (const char* n : kNames) {
    if (body.find(n) != nullptr)
      return std::string(n);
  }
  return std::nullopt;
}

} // namespace

// ---------------------------------------------------------------------------
// Store.
// ---------------------------------------------------------------------------
Store::Store(Paths paths) : paths_(std::move(paths)) {
  std::string why;
  (void)registry_load(paths_.registry, projects_, why); // cached for writes only
}

long long Store::rev_of(const std::string& id) const {
  for (const Project& p : projects_)
    if (p.id == id)
      return p.rev;
  return 0;
}

void Store::bump_rev(const std::string& id) {
  for (Project& p : projects_) {
    if (p.id != id)
      continue;
    ++p.rev;
    // Persistence is best-effort: the in-memory stamp gates the session, and a
    // registry that refuses the write leaves rev lower than held — the browser
    // then sees a mismatch and refetches, the safe direction of the pair.
    std::string why;
    atomic_write_bytes(paths_.registry, registry_dump(projects_), why);
    return;
  }
}

Json Store::list_json() const {
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why))
    return Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string(why)}});
  std::vector<Json> items;
  for (const Project& p : rows) {
    std::string branch, words;
    bool dirty = false, bare = false;
    const RepoLayout L = layout_of(p);
    bare = L.bare;
    if (!L.readable) {
      words = L.why;
    } else {
      const HeadFacts H = head_facts(L.gitdir);
      branch = H.branch;
      const DirtyAnswer D = dirty_of(L, H);
      dirty = D.dirty;
      std::string w;
      if (!H.words.empty())
        w = H.words;
      if (!D.words.empty())
        w += (w.empty() ? "" : "; ") + D.words;
      words = w;
    }
    items.push_back(
        Json::make_object(std::vector<Json::Pair>{{"id", Json::make_string(p.id)},
                                                  {"name", Json::make_string(p.name)},
                                                  {"branch", Json::make_string(branch)},
                                                  {"dirty", Json::make_bool(dirty)},
                                                  {"bare", Json::make_bool(bare)},
                                                  {"proj_rev", Json::make_int(p.rev)},
                                                  {"words", Json::make_string(words)}}));
  }
  return Json::make_array(std::move(items));
}

namespace {
// find fresh, or a refusal naming the id; the message is the store's, the
// hint the door's (A4 plumbing, file header).
std::optional<Project> find_fresh(const fs::path& registry, const std::string& id,
                                  fleet::Result& refusal) {
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(registry, rows, why)) {
    refusal = fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
    return std::nullopt;
  }
  for (const Project& p : rows) {
    if (p.id == id)
      return p;
  }
  refusal = fleet::Result::fail(
      fleet::Code::BadArgs, "no project carries the id " + id + "; this machine does not know it",
      kHintUnknownId);
  return std::nullopt;
}

// A door's refusal, set through the err channel: err = message, body = quartet.
Json refused(const fleet::Result& r, std::string& err) {
  err = r.message;
  return honesty_json(r);
}

fleet::Result layout_checked(const Project& p) {
  const RepoLayout L = layout_of(p);
  if (L.readable)
    return fleet::Result::success();
  return fleet::Result::fail(fleet::Code::StoreRejected,
                             "project " + p.id + " is not readable: " + L.why, kHintReadDoor);
}
} // namespace

Json Store::status_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  const HeadFacts H = head_facts(L.gitdir);
  const DirtyAnswer D = dirty_of(L, H);

  std::vector<Json::Pair> m;
  m.push_back({"id", Json::make_string(p->id)});
  m.push_back({"name", Json::make_string(p->name)});
  m.push_back({"branch", Json::make_string(H.branch)});
  m.push_back({"dirty", Json::make_bool(D.dirty)});
  m.push_back({"bare", Json::make_bool(L.bare)});
  if (!p->created_at.empty())
    m.push_back({"created_at", Json::make_string(p->created_at)});

  // ahead/behind only when an upstream ref exists and both walks finish
  // (rider 4: omitted WITH words, never a silent absence).
  std::string words;
  if (!H.words.empty())
    words = H.words;
  if (!D.words.empty())
    words += (words.empty() ? std::string() : std::string("; ")) + D.words;
  // The rail's first line: how many commits stand behind HEAD, walked to the
  // end. A walk that cannot finish says so in words; the count is never
  // guessed, and a silent absence would read as zero.
  {
    std::set<std::string> anchors;
    std::string w;
    if (H.unborn) {
      // An unborn HEAD stands behind zero commits: there is nothing to walk,
      // and walking it meant handing a default ObjectId to the object reader.
      // The count is zero as a fact, and the words say why.
      m.push_back({"commits", Json::make_int(0)});
    } else if (collect_ancestors(L.gitdir, H.head_oid, anchors, w))
      m.push_back({"commits", Json::make_int(static_cast<std::int64_t>(anchors.size()))});
    else {
      if (!words.empty())
        words += "; ";
      words += "the commit count is not stated: " + w;
    }
  }
  if (!H.branch.empty() && !H.unborn) {
    std::vector<ConfigLine> cfg;
    std::string why;
    std::error_code fec;
    const bool have_cfg = fs::exists(fs::path(L.gitdir) / "config", fec);
    if (!have_cfg || config_parse(fs::path(L.gitdir) / "config", cfg, why)) {
      const std::string remote = config_get(cfg, "branch", H.branch, "remote");
      const std::string merge = config_get(cfg, "branch", H.branch, "merge");
      std::string up_name;
      if (!remote.empty()) {
        const std::string heads = "refs/heads/";
        up_name = "refs/remotes/" + remote + "/" +
                  (merge.rfind(heads, 0) == 0 ? merge.substr(heads.size()) : merge);
      }
      if (!up_name.empty()) {
        gc::Repository r(L.gitdir);
        gc::ObjectId up_oid;
        if (r.resolveRef(up_name, up_oid) == gc::RefStatus::Ok) {
          std::set<std::string> a, b;
          std::string w1, w2;
          if (collect_ancestors(L.gitdir, H.head_oid, a, w1) &&
              collect_ancestors(L.gitdir, up_oid, b, w2)) {
            std::int64_t ahead = 0, behind = 0;
            for (const std::string& h : a) {
              if (b.find(h) == b.end())
                ++ahead;
            }
            for (const std::string& h : b) {
              if (a.find(h) == a.end())
                ++behind;
            }
            m.push_back({"ahead", Json::make_int(ahead)});
            m.push_back({"behind", Json::make_int(behind)});
          } else {
            words += (words.empty() ? std::string() : std::string("; ")) +
                     "ahead/behind is not stated: " + (w1.empty() ? w2 : w1);
          }
        } else {
          words += (words.empty() ? std::string() : std::string("; ")) + "the upstream ref " +
                   up_name + " does not stand here; ahead/behind is not stated";
        }
      } else {
        words += (words.empty() ? std::string() : std::string("; ")) + "the branch " + H.branch +
                 " names no upstream remote; ahead/behind is not stated";
      }
    } else {
      words += (words.empty() ? std::string() : std::string("; ")) + "the config of " + p->id +
               " does not read: " + why;
    }
  } else if (!H.unborn) {
    words += (words.empty() ? std::string() : std::string("; ")) +
             "ahead/behind is not stated without a named branch";
  }
  m.push_back({"in_flight", Json::make_int(0)}); // this service keeps no queue: 0 is the truth
  m.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(m));
}

Json Store::diff_json(const std::string& id, bool staged, const std::optional<std::string>& path,
                      std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);

  // FIX (lead ruling 2026-12-04): the path law comes FIRST — before the
  // staged fact, before the layout facts — exactly as file_json orders it
  // (:3237, "The path law first"). An illegal filter name is the caller's
  // error and answers in its own words; here it was answering 403 (bare)
  // where file answered 400 (traversal), breaking the each-fact-its-own-words
  // law stated at :5013-5016 below and pinned by the suite.
  std::string filter;
  if (path.has_value() && !path->empty()) {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, *path, abs);
    if (!r.ok())
      return refused(r, err);
    filter = *path;
    if (!filter.empty() && filter.back() == '/')
      filter.pop_back();
  }

  if (staged) { // lead ruling 1: BOTH halves — reason, then the next step.
    return refused(
        fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                            "the staged diff of project " + id +
                                " is not read: these studio repositories are bare-layout stores "
                                "and this road carries no Git index at all",
                            "the worktree diff is the door that answers here: GET "
                            "/api/project/diff?id=" +
                                id + " with staged unset or 0"),
        err);
  }
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  if (L.bare) {
    return refused(
        fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                            "the diff of project " + id +
                                " is not read: the repository is bare and has no worktree to "
                                "compare against",
                            "a bare repository answers for its files at the file door: GET "
                            "/api/project/file?id=" +
                                id + "&rel=&rev= (the object store holds them)"),
        err);
  }

  const HeadFacts H = head_facts(L.gitdir);
  std::map<std::string, std::string> head_files, work;
  bool trunc = false;
  std::string why;
  if (!H.unborn) {
    gc::LooseObject commit;
    if (!read_object_any(L.gitdir + "/objects", H.head_oid, commit, why) ||
        commit.kind != gc::ObjectKind::Commit) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "the diff of project " + id +
                                             " is not read: the HEAD commit does not read (" + why +
                                             ")",
                                         kHintDiffDoor),
                     err);
    }
    gc::CommitObject c;
    if (!gc::commitParse(commit.content, c, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "the diff of project " + id +
                                             " is not read: the HEAD commit does "
                                             "not parse",
                                         kHintDiffDoor),
                     err);
    }
    if (!flatten_tree(L.gitdir, c.tree, "", head_files, trunc, why) || trunc) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the diff of project " + id + " stopped at the walk bound of " +
                                  std::to_string(kMaxWalkFiles) +
                                  " files; a partial diff would read as a whole one",
                              "point the door at a subtree: GET /api/project/diff?id=" + id +
                                  "&path=<inside-dir>"),
          err);
    }
  }
  WalkState st;
  if (!list_worktree(L.worktree, L.gitdir, work, st, why)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the diff of project " + id + " is not read: " + why,
                                       kHintDiffDoor),
                   err);
  }
  if (st.truncated || st.too_big) {
    return refused(
        fleet::Result::fail(fleet::Code::BadArgs,
                            "the diff of project " + id + " stopped at the walk bound (" +
                                std::to_string(kMaxWalkFiles) +
                                " files) or skipped an unreadable one; it will not answer from a "
                                "partial walk",
                            "point the door at a subtree: GET /api/project/diff?id=" + id +
                                "&path=<inside-dir>"),
        err);
  }

  // Exact renames first: same oid, left one path, arrived at another (diff.h:146-147).
  std::vector<gc::ListingEntry> from, to;
  for (const auto& kv : head_files)
    from.push_back({kv.first, kv.second});
  for (const auto& kv : work)
    to.push_back({kv.first, kv.second});
  const std::vector<gc::RenamePair> renames = gc::detect_exact_renames(from, to);
  std::set<std::string> renamed_from, renamed_to;
  for (const gc::RenamePair& rp : renames) {
    renamed_from.insert(rp.from);
    renamed_to.insert(rp.to);
  }

  std::set<std::string> all;
  for (const auto& kv : head_files)
    all.insert(kv.first);
  for (const auto& kv : work)
    all.insert(kv.first);

  auto pass_filter = [&](const std::string& pth, const std::string& old_pth) {
    if (filter.empty())
      return true;
    for (const std::string* cand : {&pth, &old_pth}) {
      if (*cand == filter)
        return true;
      if (cand->size() > filter.size() && cand->rfind(filter, 0) == 0 &&
          (*cand)[filter.size()] == '/')
        return true;
    }
    return false;
  };

  std::vector<Json> rows;
  for (const std::string& pth : all) {
    const auto h = head_files.find(pth);
    const auto w = work.find(pth);
    const bool gone = (w == work.end());
    const std::string old_pth = gone ? "" : pth;
    if (renamed_from.count(pth) || renamed_to.count(pth))
      continue; // rename rows come from the pairs below
    if (!gone && h != head_files.end() && h->second == w->second)
      continue; // unchanged
    if (!pass_filter(pth, old_pth))
      continue;

    std::vector<Json::Pair> row;
    row.push_back({"path", Json::make_string(pth)});
    row.push_back({"old_path", Json::make_string("")});
    row.push_back({"added", Json::make_int(0)});
    row.push_back({"removed", Json::make_int(0)});
    row.push_back({"binary", Json::make_bool(false)});
    row.push_back({"patch", Json::make_string("")});

    std::string left_bytes, right_bytes;
    if (h != head_files.end()) {
      gc::LooseObject lo;
      if (read_object_any(L.gitdir + "/objects", gc::ObjectId(h->second), lo, why))
        left_bytes = lo.content;
    }
    if (!gone) {
      std::string w2;
      if (!read_file_bytes(L.worktree / pth, right_bytes, w2)) {
        return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                           "the diff of project " + id + " is not read: the file " +
                                               pth + " vanished between listing and reading",
                                           kHintDiffDoor),
                       err);
      }
    }

    if (binary_prefix(left_bytes) || binary_prefix(right_bytes)) {
      // binary is a FACT stated here, not an empty patch (projectsvc.hpp:151-152)
      row.back().value = Json::make_string("Binary files a/" + pth + " and b/" + pth + " differ\n");
      row[row.size() - 2].value = Json::make_bool(true); // binary
      rows.push_back(Json::make_object(std::move(row)));
      continue;
    }
    const gc::DiffResult d = gc::diff_blobs(left_bytes, right_bytes);
    gc::UnifiedInput ui;
    ui.pathA = (h == head_files.end()) ? "/dev/null" : pth;
    ui.pathB = gone ? "/dev/null" : pth;
    ui.oidA = (h != head_files.end()) ? h->second : "";
    ui.oidB = gone ? "" : [&] {
      const std::optional<std::string> hex = hash_blob_hex(right_bytes);
      return hex.has_value() ? *hex : std::string();
    }();
    std::int64_t added = 0, removed = 0;
    for (const gc::Hunk& hk : d.hunks) {
      for (const gc::HunkLine& hl : hk.lines) {
        if (hl.kind == 'a')
          ++added;
        if (hl.kind == 'd')
          ++removed;
      }
    }
    row[2].value = Json::make_int(added);
    row[3].value = Json::make_int(removed);
    row[5].value = Json::make_string(gc::render_unified(d, ui));
    rows.push_back(Json::make_object(std::move(row)));
  }
  for (const gc::RenamePair& rp : renames) {
    if (!pass_filter(rp.to, rp.from))
      continue;
    std::vector<Json::Pair> row;
    row.push_back({"path", Json::make_string(rp.to)});
    row.push_back({"old_path", Json::make_string(rp.from)});
    row.push_back({"added", Json::make_int(0)});
    row.push_back({"removed", Json::make_int(0)});
    row.push_back({"binary", Json::make_bool(false)});
    row.push_back(
        {"patch", Json::make_string("")}); // a rename moves bytes, it does not change them
    rows.push_back(Json::make_object(std::move(row)));
  }
  return Json::make_array(std::move(rows));
}

Json Store::log_json(const std::string& id, std::int32_t limit,
                     const std::optional<std::string>& branch, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  if (branch.has_value() && !branch->empty()) {
    if (!gc::isValidRefName("refs/heads/" + *branch)) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the branch name " + *branch + " is not a name git would carry",
                              kHintReadDoor),
          err);
    }
    if (r.resolveRef("refs/heads/" + *branch, tip) != gc::RefStatus::Ok) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the branch " + *branch + " does not stand in project " +
                                             id +
                                             "; the branches door "
                                             "lists what does",
                                         kHintReadDoor),
                     err);
    }
  } else {
    if (!r.readHead(tip)) {
      // unborn or detached-unreadable: HEAD answers no commits — an empty newest-first list
      std::vector<Json> none;
      std::vector<Json::Pair> empty_out;
      empty_out.push_back({"rows", Json::make_array(std::move(none))});
      empty_out.push_back({"commits", Json::make_int(0)});
      return Json::make_object(std::move(empty_out));
    }
  }

  std::int32_t want = limit;
  if (want <= 0)
    want = kDefaultLogRows;
  if (want > kMaxLogRows)
    want = kMaxLogRows;

  struct Row {
    std::string sha, subject, author, when;
    std::int64_t seconds = 0;
    std::vector<std::string> parents;
  };
  std::vector<Row> rows;
  std::set<std::string> seen;
  std::vector<gc::ObjectId> stack{tip};
  std::string why;
  while (!stack.empty() && rows.size() < kMaxLogRows) {
    const gc::ObjectId cur = stack.back();
    stack.pop_back();
    if (!seen.insert(cur.to_hex()).second)
      continue;
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "the log of project " + id + " stopped: the commit " +
                                             cur.to_hex() + " does not read (" + why + ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind != gc::ObjectKind::Commit)
      continue;
    gc::CommitObject c;
    if (!gc::commitParse(lo.content, c, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "the log of project " + id + " stopped: the commit " +
                                             cur.to_hex() + " does not parse",
                                         kHintReadDoor),
                     err);
    }
    Row row;
    row.sha = cur.to_hex();
    const std::size_t nl = c.message.find('\n');
    row.subject = c.message.substr(0, nl == std::string::npos ? std::string::npos : nl);
    row.author = c.author.name + " <" + c.author.email + ">";
    row.seconds = c.committer.seconds;
    row.when = iso_at(c.committer.seconds); // ISO at the edge, never raw epoch (hpp:158-159)
    for (const gc::ObjectId& par : c.parents)
      row.parents.push_back(par.to_hex());
    rows.push_back(std::move(row));
    for (const gc::ObjectId& par : c.parents)
      stack.push_back(par);
  }
  // THE DOOR'S OWN BOUNDARY, stated. Exiting the walk with the stack non-empty IS the fact "I
  // stopped with commits still reachable": free to measure, and it claims nothing beyond that —
  // the door does not know how many were reachable, so the sentence carries no number it has not
  // counted. It fires whenever the ceiling bit, INCLUDING when the caller asked for fewer rows than
  // the ceiling: the boundary is the door's fact, not the caller's preference, and (see the
  // traversal finding filed alongside this) which rows survive the ceiling is not simply the newest
  // N.
  const bool clamped = !stack.empty();

  std::stable_sort(rows.begin(), rows.end(),
                   [](const Row& a, const Row& b) { return a.seconds > b.seconds; });
  if (static_cast<std::int32_t>(rows.size()) > want)
    rows.resize(static_cast<std::size_t>(want));

  // The count beside the rows: every commit reachable from the tip, walked to
  // the end. The count has no ceiling — a count with a ceiling would be a lie
  // on exactly the repos that need one, and the rail reads it as a fact.
  std::int64_t total = 0;
  {
    std::set<std::string> seen_all;
    std::vector<gc::ObjectId> stack_all{tip};
    while (!stack_all.empty()) {
      const gc::ObjectId cur = stack_all.back();
      stack_all.pop_back();
      if (!seen_all.insert(cur.to_hex()).second)
        continue;
      gc::LooseObject lo;
      std::string why;
      if (!read_object_any(L.gitdir + "/objects", cur, lo, why))
        return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                           "the count of project " + id + " stopped: the commit " +
                                               cur.to_hex() + " does not read (" + why + ")",
                                           kHintReadDoor),
                       err);
      if (lo.kind != gc::ObjectKind::Commit)
        continue;
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why))
        return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                           "the count of project " + id + " stopped: the commit " +
                                               cur.to_hex() + " does not parse",
                                           kHintReadDoor),
                       err);
      ++total;
      for (const gc::ObjectId& par : c.parents)
        stack_all.push_back(par);
    }
  }

  std::vector<Json> items;
  for (const Row& row : rows) {
    std::vector<Json> ps;
    for (const std::string& h : row.parents)
      ps.push_back(Json::make_string(h));
    items.push_back(
        Json::make_object(std::vector<Json::Pair>{{"sha", Json::make_string(row.sha)},
                                                  {"subject", Json::make_string(row.subject)},
                                                  {"author", Json::make_string(row.author)},
                                                  {"when", Json::make_string(row.when)},
                                                  {"parents", Json::make_array(std::move(ps))}}));
  }
  // THE ANSWER SHAPE (was a bare array, which is why the clamp could be silent at all): the log
  // door answers {"rows":[…]} and adds "words" ONLY where it stopped at its ceiling. Absent when
  // the walk finished is truthfully absent — there is no "that was all of it" sentence, because
  // silence is honest where nothing was withheld. A read door with a bare array has no mouth; this
  // one does.
  std::vector<Json::Pair> out;
  out.push_back({"rows", Json::make_array(std::move(items))});
  out.push_back({"commits", Json::make_int(total)});
  if (clamped) {
    out.push_back(
        {"words",
         Json::make_string("the log door stopped at its ceiling of " + std::to_string(kMaxLogRows) +
                           " rows with commits still reachable: this list is not the whole "
                           "history — a stated fact, not a silence")});
  }
  return Json::make_object(std::move(out));
}

// ---------------------------------------------------------------------------
// The per-file history (phase D1e): walk the commit stack newest-first, reading
// ONE path out of each commit's tree. A commit rows only when the path's blob
// differs from the newest row already collected — the same edit twice is one
// fact, not two. Rows carry the log door's shape plus "change": added where the
// file stands for the first time on the walk, modified where it changed again.
// ---------------------------------------------------------------------------
Json Store::history_json(const std::string& id, const std::string& path, const std::string& rev,
                         std::int32_t limit, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  if (trim(path).empty()) {
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "the history ask carried no path; the door walks ONE file's years",
                            "GET /api/project/history?id=<id>&path=<rel>&rev=<rev>"),
        err);
  }
  {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, path, abs);
    if (!r.ok())
      return refused(r, err);
  }

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  if (rev.empty()) {
    if (!r.readHead(tip)) {
      const HeadFacts H = head_facts(L.gitdir);
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the history door found no rev to walk for project " + id + ": " +
                                  (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                              kHintReadDoor),
          err);
    }
  } else {
    gc::ObjectId o;
    if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(rev, o)) {
      tip = o;
    } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev " + rev + " answers no ref and no id of project " + id,
                              kHintReadDoor),
          err);
    }
  }

  std::vector<std::string> segs;
  {
    std::size_t at = 0;
    while (true) {
      const std::size_t slash = path.find('/', at);
      segs.push_back(path.substr(at, slash == std::string::npos ? std::string::npos : slash - at));
      if (slash == std::string::npos)
        break;
      at = slash + 1;
    }
  }

  std::string why;
  struct HRow {
    std::string sha, subject, author, when, change;
    std::int64_t seconds = 0;
  };
  std::vector<HRow> rows;
  std::set<std::string> seen;
  std::vector<gc::ObjectId> stack{tip};
  // The path's oid inside one commit's tree: false when the path does not
  // stand there. A corrupt or unreadable object leaves by the door's voice
  // (the word comes back non-empty); an absent path leaves the word clear.
  auto path_oid = [&](const gc::ObjectId& commit_id, gc::ObjectId& out, std::string& word) -> bool {
    gc::LooseObject clo;
    if (!read_object_any(L.gitdir + "/objects", commit_id, clo, word)) {
      word = "the commit " + commit_id.to_hex() + " does not read";
      return false;
    }
    if (clo.kind != gc::ObjectKind::Commit) {
      word = "the object " + commit_id.to_hex() + " is not a commit";
      return false;
    }
    gc::CommitObject cc;
    if (!gc::commitParse(clo.content, cc, word))
      return false;
    gc::ObjectId cur_id = cc.tree;
    for (const std::string& seg : segs) {
      gc::LooseObject tlo;
      if (!read_object_any(L.gitdir + "/objects", cur_id, tlo, word))
        return false;
      if (tlo.kind != gc::ObjectKind::Tree) {
        word.clear();
        return false; // the road runs through a blob: the path does not stand here
      }
      gc::TreeObject t;
      if (!gc::treeParse(tlo.content, t, word))
        return false;
      bool found = false;
      for (const gc::TreeEntry& e : t.entries) {
        if (e.name != seg)
          continue;
        cur_id = e.id;
        found = true;
        break;
      }
      if (!found) {
        word.clear();
        return false;
      }
    }
    out = cur_id;
    return true;
  };
  std::string pwhy;
  while (!stack.empty() && rows.size() < kMaxLogRows) {
    const gc::ObjectId cur = stack.back();
    stack.pop_back();
    if (!seen.insert(cur.to_hex()).second)
      continue;
    gc::CommitObject c;
    {
      gc::LooseObject lo;
      if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the history of project " + id +
                                               " stopped: the commit " + cur.to_hex() +
                                               " does not read (" + why + ")",
                                           kHintReadDoor),
                       err);
      }
      if (lo.kind != gc::ObjectKind::Commit)
        continue;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the history of project " + id +
                                               " stopped: the commit " + cur.to_hex() +
                                               " does not parse",
                                           kHintReadDoor),
                       err);
      }
    }
    gc::ObjectId cur_id;
    pwhy.clear();
    if (!path_oid(cur, cur_id, pwhy)) {
      if (!pwhy.empty()) {
        return refused(fleet::Result::fail(Code::StoreRejected, pwhy, kHintReadDoor), err);
      }
      // the path does not stand in this commit: no row, correctly
      for (const gc::ObjectId& par : c.parents)
        stack.push_back(par);
      continue;
    }
    // The row's story is parent-relative, and that is the whole definition:
    // "added" when the first parent does not carry the path, "modified" when
    // it carries it in another shape. A commit carrying the path in the SAME
    // shape changed nothing here — no row (the old sibling-dedup marked the
    // newest commit "added" whatever, which is not the file's history).
    std::string change;
    if (c.parents.empty()) {
      change = "added";
    } else {
      gc::ObjectId poid;
      pwhy.clear();
      const bool have = path_oid(c.parents[0], poid, pwhy);
      if (!have && !pwhy.empty()) {
        return refused(fleet::Result::fail(Code::StoreRejected, pwhy, kHintReadDoor), err);
      }
      if (!have) {
        change = "added";
      } else if (poid == cur_id) {
        for (const gc::ObjectId& par : c.parents)
          stack.push_back(par);
        continue; // same shape as the parent: this commit did not touch the path
      } else {
        change = "modified";
      }
    }
    HRow row;
    row.sha = cur.to_hex();
    const std::size_t nl = c.message.find('\n');
    row.subject = c.message.substr(0, nl == std::string::npos ? std::string::npos : nl);
    row.author = c.author.name + " <" + c.author.email + ">";
    row.seconds = c.committer.seconds;
    row.when = iso_at(c.committer.seconds); // ISO at the edge, never raw epoch
    row.change = change;
    rows.push_back(std::move(row));
    for (const gc::ObjectId& par : c.parents)
      stack.push_back(par);
  }
  // The door's own boundary, stated the way the log door states it (:1363).
  const bool clamped = !stack.empty();

  std::stable_sort(rows.begin(), rows.end(),
                   [](const HRow& a, const HRow& b) { return a.seconds > b.seconds; });
  std::int32_t want = limit;
  if (want <= 0)
    want = kDefaultLogRows;
  if (want > kMaxLogRows)
    want = kMaxLogRows;
  if (static_cast<std::int32_t>(rows.size()) > want)
    rows.resize(static_cast<std::size_t>(want));

  std::vector<Json> items;
  for (const HRow& row : rows) {
    items.push_back(
        Json::make_object(std::vector<Json::Pair>{{"sha", Json::make_string(row.sha)},
                                                  {"subject", Json::make_string(row.subject)},
                                                  {"author", Json::make_string(row.author)},
                                                  {"when", Json::make_string(row.when)},
                                                  {"change", Json::make_string(row.change)}}));
  }
  std::vector<Json::Pair> out;
  out.push_back({"rows", Json::make_array(std::move(items))});
  if (clamped) {
    out.push_back(
        {"words", Json::make_string("the history door stopped at its ceiling with commits still "
                                    "reachable: this list is not the whole story of the file")});
  }
  return Json::make_object(std::move(out));
}

// ---------------------------------------------------------------------------
// The blame door (kernel src/gitcore/blame.cpp, landed 2026-12-10): per-line
// attribution over the first-parent chain. The door is the kernel's mouth:
// rows are 1-based line numbers in the asked rev's copy of the path, commits
// oldest-first, and a walk that stopped early says so in words while the rows
// it never reached carry null. The commit cap is the kernel's own law stated
// at the door so the answer can never claim more than it walked.
// ---------------------------------------------------------------------------
constexpr std::uint64_t kBlameCommitCap = 4096;

Json Store::blame_json(const std::string& id, const std::string& path, const std::string& rev,
                       std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  if (trim(path).empty()) {
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "the blame ask carried no path; the door answers ONE file's lines",
                            "GET /api/project/blame?id=<id>&path=<rel>&rev=<rev>"),
        err);
  }
  {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, path, abs);
    if (!r.ok())
      return refused(r, err);
  }

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  if (rev.empty()) {
    if (!r.readHead(tip)) {
      const HeadFacts H = head_facts(L.gitdir);
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the blame door found no rev to walk for project " + id + ": " +
                                  (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                              kHintReadDoor),
          err);
    }
  } else {
    gc::ObjectId o;
    if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(rev, o)) {
      tip = o;
    } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev " + rev + " answers no ref and no id of project " + id,
                              kHintReadDoor),
          err);
    }
  }

  const gc::BlameResult b = gc::blame_path(L.gitdir + "/objects", tip, path, kBlameCommitCap);

  std::vector<Json> rows;
  rows.reserve(b.lines.size());
  for (std::size_t i = 0; i < b.lines.size(); ++i) {
    const gc::BlameLine& line = b.lines[i];
    rows.push_back(Json::make_object(std::vector<Json::Pair>{
        {"line", Json::make_int(static_cast<std::int64_t>(i) + 1)},
        {"commit", line.commit.is_null() ? Json() : Json::make_string(line.commit.to_hex())},
        {"line_in_commit", line.lineInCommit > 0 ? Json::make_int(line.lineInCommit) : Json()}}));
  }
  std::vector<Json> commits;
  commits.reserve(b.commits.size());
  for (const gc::ObjectId& c : b.commits) {
    std::string subject, when;
    gc::LooseObject lo;
    std::string why;
    if (read_object_any(L.gitdir + "/objects", c, lo, why) && lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject co;
      std::string perr;
      if (gc::commitParse(lo.content, co, perr)) {
        const std::size_t nl = co.message.find('\n');
        subject = co.message.substr(0, nl == std::string::npos ? std::string::npos : nl);
        when = iso_at(co.committer.seconds);
      }
    }
    commits.push_back(Json::make_object(
        std::vector<Json::Pair>{{"oid", Json::make_string(c.to_hex())},
                                {"subject", Json::make_string(std::move(subject))},
                                {"when", Json::make_string(std::move(when))}}));
  }
  std::vector<Json::Pair> out;
  out.push_back({"path", Json::make_string(path)});
  out.push_back({"rows", Json::make_array(std::move(rows))});
  out.push_back({"commits", Json::make_array(std::move(commits))});
  out.push_back({"complete", Json::make_bool(b.complete)});
  if (!b.why.empty())
    out.push_back({"words", Json::make_string(b.why)});
  return Json::make_object(std::move(out));
}

// ---------------------------------------------------------------------------
// The rev-vs-rev half of the diff door (phase D1e, plan: "diff?base=&head=").
// BOTH revs resolve through refs and ids, trees flatten through the same walk
// the worktree diff walks, and the comparison is blob against blob — which is
// why this half serves bare repositories too, where the worktree half refuses
// by design. One of the two missing: the caller is named the ask, not guessed.
// ---------------------------------------------------------------------------
Json Store::rev_diff_json(const std::string& id, const std::string& base, const std::string& head,
                          const std::optional<std::string>& path, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  std::string filter;
  if (path.has_value() && !path->empty()) {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, *path, abs);
    if (!r.ok())
      return refused(r, err);
    filter = *path;
    if (!filter.empty() && filter.back() == '/')
      filter.pop_back();
  }

  const gc::Repository r(L.gitdir);
  // rev -> tree oid, or the words of why it did not answer.
  auto resolve_tree = [&](const std::string& rev, const std::string& which,
                          gc::ObjectId& out_tree) -> std::optional<std::string> {
    gc::ObjectId tip;
    if (rev.empty()) {
      if (!r.readHead(tip))
        return std::string("HEAD does not answer");
    } else {
      gc::ObjectId o;
      if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
        tip = o;
      } else if (gc::ObjectId::parse(rev, o)) {
        tip = o;
      } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
        return "the rev " + rev + " answers no ref and no id of project " + id;
      }
    }
    std::string why;
    gc::ObjectId cur = tip;
    for (int hops = 0; hops < 8; ++hops) {
      gc::LooseObject lo;
      if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
        return "the " + which + " rev answers no readable object (" + why + ")";
      }
      if (lo.kind == gc::ObjectKind::Tree) {
        out_tree = cur;
        return std::nullopt;
      }
      if (lo.kind == gc::ObjectKind::Tag) {
        gc::TagObject t;
        if (!gc::tagParse(lo.content, t, why))
          return "the tag at the " + which + " rev does not parse";
        cur = t.target;
        continue;
      }
      if (lo.kind == gc::ObjectKind::Commit) {
        gc::CommitObject c;
        if (!gc::commitParse(lo.content, c, why))
          return "the commit at the " + which + " rev does not parse";
        cur = c.tree;
        continue; // deref again: the check below belongs to the NEW object, not this one
      }
      return "the " + which + " rev does not stand over a tree";
    }
    return "the " + which + " rev did not reach a tree within the walk bound";
  };

  gc::ObjectId base_tree, head_tree;
  if (const auto bad = resolve_tree(base, "base", base_tree)) {
    return refused(fleet::Result::fail(Code::BadArgs, *bad, kHintDiffDoor), err);
  }
  if (const auto bad = resolve_tree(head, "head", head_tree)) {
    return refused(fleet::Result::fail(Code::BadArgs, *bad, kHintDiffDoor), err);
  }

  std::map<std::string, std::string> left, right;
  bool trunc = false;
  std::string why;
  if (!flatten_tree(L.gitdir, base_tree, "", left, trunc, why) || trunc) {
    return refused(
        fleet::Result::fail(
            Code::BadArgs,
            "the rev diff stopped at the walk bound of " + std::to_string(kMaxWalkFiles) +
                " files; a partial diff would read as a whole one",
            "point the door at a subtree: GET /api/project/diff?id=" + id + "&path=<inside-dir>"),
        err);
  }
  trunc = false;
  if (!flatten_tree(L.gitdir, head_tree, "", right, trunc, why) || trunc) {
    return refused(
        fleet::Result::fail(
            Code::BadArgs,
            "the rev diff stopped at the walk bound of " + std::to_string(kMaxWalkFiles) +
                " files; a partial diff would read as a whole one",
            "point the door at a subtree: GET /api/project/diff?id=" + id + "&path=<inside-dir>"),
        err);
  }

  std::vector<gc::ListingEntry> from, to;
  for (const auto& kv : left)
    from.push_back({kv.first, kv.second});
  for (const auto& kv : right)
    to.push_back({kv.first, kv.second});
  const std::vector<gc::RenamePair> renames = gc::detect_exact_renames(from, to);
  std::set<std::string> renamed_from, renamed_to;
  for (const gc::RenamePair& rp : renames) {
    renamed_from.insert(rp.from);
    renamed_to.insert(rp.to);
  }

  std::set<std::string> all;
  for (const auto& kv : left)
    all.insert(kv.first);
  for (const auto& kv : right)
    all.insert(kv.first);

  auto pass_filter = [&](const std::string& pth, const std::string& old_pth) {
    if (filter.empty())
      return true;
    for (const std::string* cand : {&pth, &old_pth}) {
      if (*cand == filter)
        return true;
      if (cand->size() > filter.size() && cand->rfind(filter, 0) == 0 &&
          (*cand)[filter.size()] == '/')
        return true;
    }
    return false;
  };

  std::vector<Json> rows;
  for (const std::string& pth : all) {
    const auto h = left.find(pth);
    const auto w = right.find(pth);
    const bool gone = (w == right.end());
    if (renamed_from.count(pth) || renamed_to.count(pth))
      continue; // rename rows come below
    if (!gone && h != left.end() && h->second == w->second)
      continue; // unchanged
    if (!pass_filter(pth, gone ? "" : pth))
      continue;

    std::vector<Json::Pair> row;
    row.push_back({"path", Json::make_string(pth)});
    row.push_back({"old_path", Json::make_string("")});
    row.push_back({"added", Json::make_int(0)});
    row.push_back({"removed", Json::make_int(0)});
    row.push_back({"binary", Json::make_bool(false)});
    row.push_back({"patch", Json::make_string("")});

    std::string left_bytes, right_bytes;
    if (h != left.end()) {
      gc::LooseObject lo;
      if (!read_object_any(L.gitdir + "/objects", gc::ObjectId(h->second), lo, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the rev diff of project " + id +
                                               " is not read: the base blob of " + pth +
                                               " does not read (" + why + ")",
                                           kHintDiffDoor),
                       err);
      }
      left_bytes = lo.content;
    }
    if (!gone) {
      gc::LooseObject lo;
      if (!read_object_any(L.gitdir + "/objects", gc::ObjectId(w->second), lo, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the rev diff of project " + id +
                                               " is not read: the head blob of " + pth +
                                               " does not read (" + why + ")",
                                           kHintDiffDoor),
                       err);
      }
      right_bytes = lo.content;
    }

    if (binary_prefix(left_bytes) || binary_prefix(right_bytes)) {
      row.back().value = Json::make_string("Binary files a/" + pth + " and b/" + pth + " differ\n");
      row[row.size() - 2].value = Json::make_bool(true);
      rows.push_back(Json::make_object(std::move(row)));
      continue;
    }
    const gc::DiffResult d = gc::diff_blobs(left_bytes, right_bytes);
    gc::UnifiedInput ui;
    ui.pathA = (h == left.end()) ? "/dev/null" : pth;
    ui.pathB = gone ? "/dev/null" : pth;
    ui.oidA = (h != left.end()) ? h->second : "";
    ui.oidB = gone ? std::string() : w->second;
    std::int64_t added = 0, removed = 0;
    for (const gc::Hunk& hk : d.hunks) {
      for (const gc::HunkLine& hl : hk.lines) {
        if (hl.kind == 'a')
          ++added;
        if (hl.kind == 'd')
          ++removed;
      }
    }
    row[2].value = Json::make_int(added);
    row[3].value = Json::make_int(removed);
    row[5].value = Json::make_string(gc::render_unified(d, ui));
    rows.push_back(Json::make_object(std::move(row)));
  }
  for (const gc::RenamePair& rp : renames) {
    if (!pass_filter(rp.to, rp.from))
      continue;
    std::vector<Json::Pair> row;
    row.push_back({"path", Json::make_string(rp.to)});
    row.push_back({"old_path", Json::make_string(rp.from)});
    row.push_back({"added", Json::make_int(0)});
    row.push_back({"removed", Json::make_int(0)});
    row.push_back({"binary", Json::make_bool(false)});
    row.push_back(
        {"patch", Json::make_string("")}); // a rename moves bytes, it does not change them
    rows.push_back(Json::make_object(std::move(row)));
  }
  return Json::make_array(std::move(rows));
}

// ---------------------------------------------------------------------------
// Phase F — pull requests (spec §5.5, §3.4). The doors below are the only
// writers of <repo>/ols/pulls/<n>/record.json. Storage law, the exclude rider
// and the numbering scheme are declared on the Store methods in the hpp.
//
// THE MERGE RIDES GITCORE. merge.h owns the three-way merge; this TU owns the
// door around it: read the two tips, ask mergePull, and move the base ref
// through a CAS on the oid that was read (RefUpdate::expectedOldOid), so a
// branch that moved under the ask refuses instead of being overwritten. No
// commit is made that gitcore did not make, and no ref moves that gitcore did
// not answer for. The worktree is NOT rewritten: a merge answers for the
// branch, and the sentence that says so rides in `detail`.
//
// THE CONFLICT ANSWER IS AN ANSWER, NOT A REFUSAL (spec §3.4: "the studio
// answers conflict:true with per-file ours/theirs/base blobs"). Nothing was
// asked wrong and nothing was stored wrong, so the quartet carrying it is code
// "OK" with `conflict:true` beside it and the record left exactly as it was.
// A UI keys on `conflict`, never on `code`.
//
// THE CLOSE REFUSAL SPEAKS. A pull whose head branch carries commits the base
// has not seen refuses to close, and the words say how many and where they
// are — a refusal with a number in it is a refusal the operator can act on.
// ---------------------------------------------------------------------------
namespace {

struct PullApproval {
  std::string who;
  std::string verdict; // "approve" | "request-changes"
  std::string at;      // ISO-8601 UTC
  std::string body;
};

struct PullComment {
  std::string who;
  std::string at;
  std::string body;
};

struct PullMerge {
  std::string style;           // "ff" | "merge-commit" | "squash"; empty until merged
  std::string merged_at;       // ISO-8601 UTC
  std::string merge_commit;    // the oid the base ref now stands at
  std::string base_oid_before; // the oid the base stood at when the merge read it
  std::string head_oid;        // the oid the head stood at
};

// One settled path: the answer a human gave for a path the merge could not
// settle (spec §3.4 — the merge's conflict answer asks for exactly this, and
// gitcore's resolution overload — merge.h:94-163 — carries it). The content is
// what the settled blob carries when delete_file is false; when it is true the
// path does not stand at all in the landed tree.
struct PullResolution {
  std::string path;
  std::string content;
  bool delete_file = false;
  std::string who;
  std::string at; // ISO-8601 UTC
};

struct Pull {
  int number = 0;
  std::string title;
  std::string state = "open"; // open | merged | closed
  std::string head;           // branch name
  std::string base;           // branch name
  std::string body;
  std::string author = "studio";
  std::vector<PullApproval> approvals;
  std::vector<PullComment> comments;
  PullMerge merge;
  std::vector<PullResolution> resolutions;
  std::string created_at;
  std::string updated_at;
};

bool all_digits(const std::string& s) {
  if (s.empty())
    return false;
  for (char c : s) {
    if (!std::isdigit(static_cast<unsigned char>(c)))
      return false;
  }
  return true;
}

// The pulls home: <repo>/ols/pulls. A bare project refuses for the reason
// issues give — there is no worktree to stand beside.
fleet::Result pulls_home_for(const RepoLayout& L, fs::path& dir) {
  if (L.bare) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the project stands bare: pull requests live beside a worktree in <repo>/ols/pulls, "
        "and a bare repository keeps no worktree",
        kHintReadDoor);
  }
  if (!L.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, L.why, kHintReadDoor);
  }
  dir = L.worktree / "ols" / "pulls";
  return fleet::Result::success();
}

// The per-project settings the pulls and the branch list read: the default
// branch, the protected list, the merge-style policy, the approval threshold
// and the issue-label vocabulary (spec §5.8, SPEC.md#project-studio
// settings-fields). <repo>/ols/studio.json, and NOTHING writes it yet —
// the settings tab is the writer, and until it stands the file is the
// operator's to place by hand. Absent is a fact with defaults; corrupt is
// named and fell back on, never silently ignored.
struct StudioSettings {
  std::string default_branch;
  std::vector<std::string> protected_branches;
  std::vector<std::string> merge_styles; // empty = every style the engine knows
  int approval_threshold = 1;
  std::vector<std::string> labels; // the issue-label vocabulary (SPEC.md:910)
};

bool read_studio(const RepoLayout& L, StudioSettings& out, std::string& words) {
  out = StudioSettings{};
  const fs::path f = L.worktree / "ols" / "studio.json";
  std::error_code ec;
  if (!fs::exists(f, ec)) {
    words = "no ols/studio.json stands in the project; the defaults answer "
            "(approval threshold 1, every merge style, no protected branch)";
    out.merge_styles = {"ff", "merge-commit", "squash"};
    return true;
  }
  std::string bytes;
  std::string why;
  if (!read_file_bytes(f, bytes, why)) {
    words = "the studio settings " + f.string() + " do not read: " + why;
    out.merge_styles = {"ff", "merge-commit", "squash"};
    return false;
  }
  const std::optional<Json> parsed = Json::parse(bytes);
  if (!parsed.has_value()) {
    words = "the studio settings " + f.string() + " do not parse";
    out.merge_styles = {"ff", "merge-commit", "squash"};
    return false;
  }
  const Json& root = *parsed;
  if (!root.is_object()) {
    words = "the studio settings " + f.string() + " are not an object";
    out.merge_styles = {"ff", "merge-commit", "squash"};
    return false;
  }
  if (const Json* jd = root.find("default_branch"); jd != nullptr) {
    if (jd->is_string())
      out.default_branch = jd->as_string();
    else {
      words = "the studio settings' default_branch is not a string";
      return false;
    }
  }
  if (const Json* jp = root.find("protected"); jp != nullptr) {
    if (!jp->is_array()) {
      words = "the studio settings' protected is not an array";
      return false;
    }
    for (const Json& e : jp->as_array()) {
      if (!e.is_string()) {
        words = "the studio settings' protected carries a non-string";
        return false;
      }
      out.protected_branches.push_back(e.as_string());
    }
  }
  if (const Json* jm = root.find("merge_styles"); jm != nullptr) {
    if (!jm->is_array()) {
      words = "the studio settings' merge_styles is not an array";
      return false;
    }
    for (const Json& e : jm->as_array()) {
      if (!e.is_string()) {
        words = "the studio settings' merge_styles carries a non-string";
        return false;
      }
      out.merge_styles.push_back(e.as_string());
    }
  }
  if (const Json* jl = root.find("labels"); jl != nullptr) {
    if (!jl->is_array()) {
      words = "the studio settings' labels is not an array";
      return false;
    }
    for (const Json& e : jl->as_array()) {
      if (!e.is_string()) {
        words = "the studio settings' labels carries a non-string";
        return false;
      }
      out.labels.push_back(e.as_string());
    }
  }
  if (const Json* jt = root.find("approval_threshold"); jt != nullptr) {
    if (!jt->is_number()) {
      words = "the studio settings' approval_threshold is not a number";
      return false;
    }
    const std::int64_t n = jt->as_int64();
    if (n < 1) {
      words = "the studio settings' approval_threshold is " + std::to_string(n) +
              "; a threshold below one asks for nothing";
      return false;
    }
    out.approval_threshold = static_cast<int>(n);
  }
  if (out.merge_styles.empty())
    out.merge_styles = {"ff", "merge-commit", "squash"};
  return true;
}

bool pull_state_ok(const std::string& s) { return s == "open" || s == "merged" || s == "closed"; }

bool verdict_ok(const std::string& s) { return s == "approve" || s == "request-changes"; }

// The standing verdict of one reviewer: the last word they spoke. A request
// that a later approve overrides is overridden; the other way round is not.
std::map<std::string, std::string> verdict_standings(const Pull& p) {
  std::map<std::string, std::string> out;
  for (const PullApproval& a : p.approvals)
    out[a.who] = a.verdict;
  return out;
}

int approve_count(const Pull& p) {
  int n = 0;
  for (const auto& kv : verdict_standings(p)) {
    if (kv.second == "approve")
      ++n;
  }
  return n;
}

bool changes_requested(const Pull& p) {
  for (const auto& kv : verdict_standings(p)) {
    if (kv.second == "request-changes")
      return true;
  }
  return false;
}

Json pull_to_json(const Pull& p, bool compact) {
  std::vector<Json> approvals;
  for (const PullApproval& a : p.approvals) {
    approvals.push_back(
        Json::make_object(std::vector<Json::Pair>{{"who", Json::make_string(a.who)},
                                                  {"verdict", Json::make_string(a.verdict)},
                                                  {"at", Json::make_string(a.at)},
                                                  {"body", Json::make_string(a.body)}}));
  }
  std::vector<Json> comments;
  for (const PullComment& c : p.comments) {
    comments.push_back(
        Json::make_object(std::vector<Json::Pair>{{"who", Json::make_string(c.who)},
                                                  {"at", Json::make_string(c.at)},
                                                  {"body", Json::make_string(c.body)}}));
  }
  std::vector<Json> resolutions;
  for (const PullResolution& x : p.resolutions) {
    resolutions.push_back(
        Json::make_object(std::vector<Json::Pair>{{"path", Json::make_string(x.path)},
                                                  {"content", Json::make_string(x.content)},
                                                  {"delete", Json::make_bool(x.delete_file)},
                                                  {"who", Json::make_string(x.who)},
                                                  {"at", Json::make_string(x.at)}}));
  }
  if (compact) {
    return Json::make_object(std::vector<Json::Pair>{
        {"number", Json::make_int(p.number)},
        {"title", Json::make_string(p.title)},
        {"state", Json::make_string(p.state)},
        {"head", Json::make_string(p.head)},
        {"base", Json::make_string(p.base)},
        {"approvals", Json::make_int(approve_count(p))},
        {"comments", Json::make_int(static_cast<std::int64_t>(p.comments.size()))},
        {"resolutions", Json::make_int(static_cast<std::int64_t>(p.resolutions.size()))},
        {"updated_at", Json::make_string(p.updated_at)}});
  }
  const Json merge = Json::make_object(
      std::vector<Json::Pair>{{"style", Json::make_string(p.merge.style)},
                              {"merged_at", Json::make_string(p.merge.merged_at)},
                              {"merge_commit", Json::make_string(p.merge.merge_commit)},
                              {"base_oid_before", Json::make_string(p.merge.base_oid_before)},
                              {"head_oid", Json::make_string(p.merge.head_oid)}});
  return Json::make_object(
      std::vector<Json::Pair>{{"number", Json::make_int(p.number)},
                              {"title", Json::make_string(p.title)},
                              {"state", Json::make_string(p.state)},
                              {"head", Json::make_string(p.head)},
                              {"base", Json::make_string(p.base)},
                              {"body", Json::make_string(p.body)},
                              {"author", Json::make_string(p.author)},
                              {"approvals", Json::make_array(std::move(approvals))},
                              {"comments", Json::make_array(std::move(comments))},
                              {"merge", std::move(merge)},
                              {"resolutions", Json::make_array(std::move(resolutions))},
                              {"created_at", Json::make_string(p.created_at)},
                              {"updated_at", Json::make_string(p.updated_at)}});
}

bool pull_from_json(const Json& j, Pull& out, std::string& why) {
  if (!j.is_object()) {
    why = "the stored record is not an object";
    return false;
  }
  const Json* jn = j.find("number");
  if (jn == nullptr || !jn->is_number()) {
    why = "the stored record carries no number";
    return false;
  }
  const std::int64_t n = jn->as_int64();
  if (n < 1 || n > static_cast<std::int64_t>(std::numeric_limits<int>::max())) {
    why = "the stored number " + std::to_string(n) + " is not a pull number";
    return false;
  }
  out = Pull{};
  out.number = static_cast<int>(n);
  const Json* jt = j.find("title");
  if (jt != nullptr && jt->is_string())
    out.title = jt->as_string();
  const Json* js = j.find("state");
  if (js != nullptr && js->is_string()) {
    if (!pull_state_ok(js->as_string())) {
      why = "the stored state \"" + js->as_string() + "\" is not open, merged or closed";
      return false;
    }
    out.state = js->as_string();
  }
  const Json* jh = j.find("head");
  if (jh != nullptr && jh->is_string())
    out.head = jh->as_string();
  const Json* jb = j.find("base");
  if (jb != nullptr && jb->is_string())
    out.base = jb->as_string();
  const Json* jbody = j.find("body");
  if (jbody != nullptr && jbody->is_string())
    out.body = jbody->as_string();
  const Json* ja = j.find("author");
  if (ja != nullptr && ja->is_string())
    out.author = ja->as_string();
  if (const Json* jap = j.find("approvals"); jap != nullptr && jap->is_array()) {
    for (const Json& e : jap->as_array()) {
      if (!e.is_object()) {
        why = "a stored approval is not an object";
        return false;
      }
      PullApproval a;
      const Json* kw = e.find("who");
      if (kw != nullptr && kw->is_string())
        a.who = kw->as_string();
      const Json* kv = e.find("verdict");
      if (kv != nullptr && kv->is_string()) {
        if (!verdict_ok(kv->as_string())) {
          why = "a stored approval carries the verdict \"" + kv->as_string() + "\"";
          return false;
        }
        a.verdict = kv->as_string();
      }
      const Json* ka = e.find("at");
      if (ka != nullptr && ka->is_string())
        a.at = ka->as_string();
      const Json* kb = e.find("body");
      if (kb != nullptr && kb->is_string())
        a.body = kb->as_string();
      out.approvals.push_back(a);
    }
  }
  if (const Json* jc = j.find("comments"); jc != nullptr && jc->is_array()) {
    for (const Json& e : jc->as_array()) {
      if (!e.is_object()) {
        why = "a stored comment is not an object";
        return false;
      }
      PullComment c;
      const Json* kw = e.find("who");
      if (kw != nullptr && kw->is_string())
        c.who = kw->as_string();
      const Json* ka = e.find("at");
      if (ka != nullptr && ka->is_string())
        c.at = ka->as_string();
      const Json* kb = e.find("body");
      if (kb != nullptr && kb->is_string())
        c.body = kb->as_string();
      out.comments.push_back(c);
    }
  }
  if (const Json* jm = j.find("merge"); jm != nullptr && jm->is_object()) {
    const Json* ks = jm->find("style");
    if (ks != nullptr && ks->is_string())
      out.merge.style = ks->as_string();
    const Json* kma = jm->find("merged_at");
    if (kma != nullptr && kma->is_string())
      out.merge.merged_at = kma->as_string();
    const Json* kmc = jm->find("merge_commit");
    if (kmc != nullptr && kmc->is_string())
      out.merge.merge_commit = kmc->as_string();
    const Json* kbb = jm->find("base_oid_before");
    if (kbb != nullptr && kbb->is_string())
      out.merge.base_oid_before = kbb->as_string();
    const Json* kh = jm->find("head_oid");
    if (kh != nullptr && kh->is_string())
      out.merge.head_oid = kh->as_string();
  }
  const Json* jcr = j.find("created_at");
  if (jcr != nullptr && jcr->is_string())
    out.created_at = jcr->as_string();
  const Json* ju = j.find("updated_at");
  if (ju != nullptr && ju->is_string())
    out.updated_at = ju->as_string();
  if (const Json* jx = j.find("resolutions"); jx != nullptr) {
    if (!jx->is_array()) {
      why = "the stored record's resolutions is not an array";
      return false;
    }
    for (const Json& e : jx->as_array()) {
      if (!e.is_object()) {
        why = "a stored resolution is not an object";
        return false;
      }
      PullResolution x;
      const Json* kp = e.find("path");
      if (kp == nullptr || !kp->is_string() || kp->as_string().empty()) {
        why = "a stored resolution carries no path";
        return false;
      }
      x.path = kp->as_string();
      const Json* kc = e.find("content");
      if (kc != nullptr && kc->is_string())
        x.content = kc->as_string();
      const Json* kd = e.find("delete");
      if (kd != nullptr && kd->is_bool())
        x.delete_file = kd->as_bool();
      const Json* kw = e.find("who");
      if (kw != nullptr && kw->is_string())
        x.who = kw->as_string();
      const Json* ka = e.find("at");
      if (ka != nullptr && ka->is_string())
        x.at = ka->as_string();
      out.resolutions.push_back(x);
    }
  }
  return true;
}

// Every stored pull, numbered. Corrupt files are NAMED in `corrupt`, never
// silently dropped — the same law load_issues keeps.
std::vector<Pull> load_pulls(const fs::path& home, std::vector<std::string>& corrupt,
                             std::string& why) {
  std::vector<Pull> out;
  std::error_code ec;
  if (!fs::is_directory(home, ec))
    return out;
  std::vector<fs::path> nums;
  for (const auto& e : fs::directory_iterator(home, ec)) {
    if (ec)
      break;
    if (!fs::is_directory(e.path(), ec))
      continue;
    const std::string n = e.path().filename().string();
    if (all_digits(n))
      nums.push_back(e.path());
  }
  if (ec) {
    why = "the pulls directory does not list: " + ec.message();
    return out;
  }
  std::sort(nums.begin(), nums.end(), [](const fs::path& a, const fs::path& b) {
    return std::stoull(a.filename().string()) < std::stoull(b.filename().string());
  });
  for (const fs::path& d : nums) {
    const fs::path f = d / "record.json";
    std::string bytes, pwhy;
    if (!read_file_bytes(f, bytes, pwhy)) {
      corrupt.push_back(d.filename().string() + "/record.json (" + pwhy + ")");
      continue;
    }
    const std::optional<Json> parsed = Json::parse(bytes);
    if (!parsed.has_value()) {
      corrupt.push_back(d.filename().string() + "/record.json (not JSON)");
      continue;
    }
    Pull p;
    if (!pull_from_json(*parsed, p, pwhy)) {
      corrupt.push_back(d.filename().string() + "/record.json (" + pwhy + ")");
      continue;
    }
    out.push_back(std::move(p));
  }
  return out;
}

fleet::Result open_pull(const fs::path& home, int number, Pull& out) {
  std::error_code ec;
  const fs::path f = home / std::to_string(number) / "record.json";
  std::string bytes, pwhy;
  if (!read_file_bytes(f, bytes, pwhy)) {
    return fleet::Result::fail(
        Code::BadArgs,
        "no pull request carries the number " + std::to_string(number) +
            "; this project holds no such record",
        "list the project's pull requests and carry a number from that list");
  }
  const std::optional<Json> parsed = Json::parse(bytes);
  if (!parsed.has_value()) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the stored record " + std::to_string(number) + " does not parse",
                               "the record on disk is corrupt; do not retry the ask");
  }
  Pull p;
  if (!pull_from_json(*parsed, p, pwhy)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the stored record " + std::to_string(number) +
                                   " is not a decodable pull request: " + pwhy,
                               "the record on disk is corrupt; do not retry the ask");
  }
  if (p.number != number) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the file " + std::to_string(number) +
                                   "/record.json stores the "
                                   "number " +
                                   std::to_string(p.number),
                               "the record on disk disagrees with its name; do not retry");
  }
  out = std::move(p);
  return fleet::Result::success();
}

fleet::Result write_pull(const fs::path& path, const Pull& p, const std::string& project,
                         std::string& why) {
  std::vector<Json> approvals;
  for (const PullApproval& a : p.approvals) {
    approvals.push_back(
        Json::make_object(std::vector<Json::Pair>{{"who", Json::make_string(a.who)},
                                                  {"verdict", Json::make_string(a.verdict)},
                                                  {"at", Json::make_string(a.at)},
                                                  {"body", Json::make_string(a.body)}}));
  }
  std::vector<Json> comments;
  for (const PullComment& c : p.comments) {
    comments.push_back(
        Json::make_object(std::vector<Json::Pair>{{"who", Json::make_string(c.who)},
                                                  {"at", Json::make_string(c.at)},
                                                  {"body", Json::make_string(c.body)}}));
  }
  std::vector<Json> resolutions;
  for (const PullResolution& x : p.resolutions) {
    resolutions.push_back(
        Json::make_object(std::vector<Json::Pair>{{"path", Json::make_string(x.path)},
                                                  {"content", Json::make_string(x.content)},
                                                  {"delete", Json::make_bool(x.delete_file)},
                                                  {"who", Json::make_string(x.who)},
                                                  {"at", Json::make_string(x.at)}}));
  }
  const Json rec = Json::make_object(std::vector<Json::Pair>{
      {"number", Json::make_int(p.number)},
      {"project", Json::make_string(project)},
      {"title", Json::make_string(p.title)},
      {"state", Json::make_string(p.state)},
      {"head", Json::make_string(p.head)},
      {"base", Json::make_string(p.base)},
      {"body", Json::make_string(p.body)},
      {"author", Json::make_string(p.author)},
      {"approvals", Json::make_array(std::move(approvals))},
      {"comments", Json::make_array(std::move(comments))},
      {"resolutions", Json::make_array(std::move(resolutions))},
      {"merge", Json::make_object(std::vector<Json::Pair>{
                    {"style", Json::make_string(p.merge.style)},
                    {"merged_at", Json::make_string(p.merge.merged_at)},
                    {"merge_commit", Json::make_string(p.merge.merge_commit)},
                    {"base_oid_before", Json::make_string(p.merge.base_oid_before)},
                    {"head_oid", Json::make_string(p.merge.head_oid)}})},
      {"created_at", Json::make_string(p.created_at)},
      {"updated_at", Json::make_string(p.updated_at)}});
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  if (ec) {
    why = "cannot create " + path.parent_path().string() + ": " + ec.message();
    return fleet::Result::fail(Code::StoreRejected, why, kHintReadDoor);
  }
  if (!atomic_write_bytes(path, rec.dump(), why)) {
    return fleet::Result::fail(Code::StoreRejected, why, kHintReadDoor);
  }
  return fleet::Result::success();
}

// One past the highest number that stands, corrupt directories included: a
// number is never reused behind a record that did not read.
int mint_pull_number(const std::vector<Pull>& loaded, const fs::path& home) {
  int max_n = 0;
  for (const Pull& p : loaded)
    max_n = std::max(max_n, p.number);
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(home, ec)) {
    if (ec)
      break;
    if (!fs::is_directory(e.path(), ec))
      continue;
    const std::string n = e.path().filename().string();
    if (all_digits(n))
      max_n = std::max(max_n, static_cast<int>(std::strtoll(n.c_str(), nullptr, 10)));
  }
  return max_n + 1;
}

// The open pulls by head branch: the branch list's "open-pr" pill and its
// count both read this. A directory that does not read is named in `words`.
std::map<std::string, int> open_pulls_by_head(const fs::path& home, std::string& words) {
  std::map<std::string, int> out;
  std::vector<std::string> corrupt;
  std::string why;
  const std::vector<Pull> all = load_pulls(home, corrupt, why);
  if (!why.empty()) {
    words = "the pull requests do not read: " + why;
    return out;
  }
  for (const Pull& p : all) {
    if (p.state == "open")
      out[p.head] += 1;
  }
  return out;
}

} // namespace

Json Store::tags_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  const gc::Repository r(L.gitdir);
  std::vector<gc::RefInfo> refs;
  if (!r.allRefs(refs)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the refs of project " + id + " do not read", kHintTagsDoor),
                   err);
  }
  // The tag list is the refs under refs/tags/, by name; an annotated tag's peel
  // line is not answered here (the object road is not stood), and the row says
  // only what the ref states.
  std::vector<Json> items;
  for (const gc::RefInfo& ri : refs) {
    if (ri.name.rfind("refs/tags/", 0) != 0)
      continue;
    std::vector<Json::Pair> m;
    m.push_back({"name", Json::make_string(ri.name.substr(10))});
    m.push_back({"oid", Json::make_string(ri.oid.to_hex())});
    // The peeled commit the tag stands on, when the ref's object reads: a tag
    // object peels to its target, a light ref's object is the commit itself.
    gc::LooseObject lo;
    std::string pwhy;
    if (gc::looseObjectReadAt(L.gitdir + "/objects", ri.oid, lo, pwhy)) {
      if (lo.kind == gc::ObjectKind::Tag) {
        gc::TagObject t;
        std::string twhy;
        if (gc::tagParse(lo.content, t, twhy))
          m.push_back({"target", Json::make_string(t.target.to_hex())});
      } else {
        m.push_back({"target", Json::make_string(ri.oid.to_hex())});
      }
    }
    items.push_back(Json::make_object(std::move(m)));
  }
  return Json::make_array(std::move(items));
}

fleet::Result Store::tag_create(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);

  const Json* jn = body.find("name");
  if (jn == nullptr || !jn->is_string() || jn->as_string().empty())
    return fleet::Result::fail(fleet::Code::BadArgs, "the tag door needs a name in the body",
                               kHintTagsDoor);
  const std::string name = jn->as_string();
  const Json* jm = body.find("message");
  if (jm != nullptr && (!jm->is_string() || jm->as_string().empty()))
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the annotated tag carries a message; an empty one is no message",
                               kHintTagsDoor);
  if (body.find("annotated") != nullptr)
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the door reads the message key; the annotated key is no road",
                               kHintTagsDoor);
  const bool annotated = jm != nullptr;
  if (name.rfind("refs/", 0) == 0)
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the tag door adds refs/tags/ itself; name the tag, not the full ref (" + name + ")",
        kHintTagsDoor);
  const std::string full = "refs/tags/" + name;
  if (!gc::isValidRefName(full))
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the name " + name + " is not a name git would carry as a tag",
                               kHintTagsDoor);

  gc::Repository r(L.gitdir);
  gc::ObjectId exists;
  if (r.resolveRef(full, exists) == gc::RefStatus::Ok)
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the tag " + name + " already stands; the door will not move it",
                               "delete it first, or name a new tag");

  gc::ObjectId at;
  const Json* jr = body.find("rev");
  std::string rev;
  if (jr != nullptr && jr->is_string())
    rev = jr->as_string();
  if (rev.empty()) {
    if (!r.readHead(at))
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "the tag " + name + " cannot stand: HEAD does not answer; nothing stands to point at",
          kHintTagsDoor);
  } else if (gc::isValidRefName("refs/heads/" + rev) &&
             r.resolveRef("refs/heads/" + rev, at) == gc::RefStatus::Ok) {
    // a branch name
  } else if (gc::isValidRefName("refs/tags/" + rev) &&
             r.resolveRef("refs/tags/" + rev, at) == gc::RefStatus::Ok) {
    // a tag name
  } else if (gc::isValidOidHex(rev) && gc::ObjectId::parse(rev, at)) {
    // a bare id
  } else {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the rev " + rev + " stands as no branch, tag or id of this project",
                               kHintTagsDoor);
  }
  if (annotated) {
    // The annotated road: a tag OBJECT points at the target, and the ref
    // points at the tag object. The target must read loose — a packed target
    // is refused in words, never guessed.
    gc::LooseObject to;
    std::string kwhy;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", at, to, kwhy))
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the object the tag would point at does not read loose: " + kwhy,
                                 kHintTagsDoor);
    gc::TagObject t;
    t.target = at;
    t.targetKind = to.kind;
    t.name = name;
    t.tagger = gc::Person{"project studio", "studio@fleet.local", now_epoch(), "+0000"};
    t.message = jm->as_string();
    std::string bytes;
    std::string swhy;
    if (!gc::tagSerialize(t, bytes, swhy))
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the tag object did not serialize: " + swhy, kHintTagsDoor);
    gc::ObjectId tag_oid;
    std::string wwhy;
    if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Tag, bytes, tag_oid, wwhy))
      return fleet::Result::fail(fleet::Code::StoreRejected, "the tag object did not write",
                                 kHintTagsDoor);
    at = tag_oid;
  }
  if (!r.writeLooseRef(full, at))
    return fleet::Result::fail(fleet::Code::StoreRejected, "the ref " + full + " was not written",
                               kHintTagsDoor);
  bump_rev(id);
  fleet::Result ok;
  ok.detail = name;
  return ok;
}

fleet::Result Store::tag_delete(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);

  const Json* jn = body.find("name");
  if (jn == nullptr || !jn->is_string() || jn->as_string().empty())
    return fleet::Result::fail(fleet::Code::BadArgs, "the tag door needs a name in the body",
                               kHintTagsDoor);
  const std::string name = jn->as_string();
  if (name.rfind("refs/", 0) == 0)
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the tag door adds refs/tags/ itself; name the tag, not the full ref (" + name + ")",
        kHintTagsDoor);
  const std::string full = "refs/tags/" + name;
  if (!gc::isValidRefName(full))
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the name " + name + " is not a name git would carry as a tag",
                               kHintTagsDoor);

  gc::Repository r(L.gitdir);
  gc::ObjectId exists;
  if (r.resolveRef(full, exists) != gc::RefStatus::Ok)
    return fleet::Result::fail(fleet::Code::BadArgs, "no tag stands by that name: " + name,
                               kHintTagsDoor);
  if (r.deleteLooseRef(full)) {
    bump_rev(id);
    fleet::Result ok;
    ok.detail = name;
    return ok;
  }
  // Loose did not carry it: the packed table does. Rewrite it without the entry.
  std::vector<gc::PackedRefEntry> entries;
  if (!r.readPackedRefs(entries))
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               "the refs of project " + id + " do not read", kHintTagsDoor);
  std::vector<gc::PackedRefEntry> kept;
  bool found = false;
  for (const gc::PackedRefEntry& e : entries) {
    if (e.name == full) {
      found = true;
      continue;
    }
    kept.push_back(e);
  }
  if (!found)
    return fleet::Result::fail(fleet::Code::BadArgs, "no tag stands by that name: " + name,
                               kHintTagsDoor);
  if (!r.writePackedRefs(kept))
    return fleet::Result::fail(fleet::Code::StoreRejected, "the packed refs did not write",
                               kHintTagsDoor);
  bump_rev(id);
  fleet::Result ok;
  ok.detail = name;
  return ok;
}

Json Store::branches_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  const gc::Repository r(L.gitdir);
  std::vector<gc::RefInfo> refs;
  if (!r.allRefs(refs)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the refs of project " + id + " do not read", kHintReadDoor),
                   err);
  }
  std::string head_target;
  const bool sym = r.isHeadSymref() && r.headTarget(head_target);

  // The non-bare shape's HEAD branch: its root IS that branch's tree
  // (SPEC.md#branch-trees, tree-legacy).
  std::string head_branch;
  if (sym)
    head_branch = short_branch(head_target);

  // Phase F — the branch list is a first-class surface (spec §5.5): ahead and
  // behind against the DEFAULT branch, the status pill, the protected flag.
  // One fact per field, and a fact that could not be read says so in `words`
  // rather than standing absent (rider 4's law, kept here).
  StudioSettings st;
  std::string swhy;
  const bool st_ok = read_studio(L, st, swhy);
  std::string top_words = st_ok ? std::string() : swhy;
  std::string default_branch = st.default_branch;
  if (default_branch.empty()) {
    std::string target;
    if (r.isHeadSymref() && r.headTarget(target))
      default_branch = short_branch(target);
  }
  std::set<std::string> default_anc;
  bool default_walked = false;
  if (!default_branch.empty()) {
    gc::ObjectId doid;
    if (r.resolveRef("refs/heads/" + default_branch, doid) == gc::RefStatus::Ok) {
      std::string w;
      default_walked = collect_ancestors(L.gitdir, doid, default_anc, w);
      if (!default_walked && top_words.empty())
        top_words = "ahead/behind is not stated: " + w;
    } else if (top_words.empty()) {
      top_words = "the default branch " + default_branch + " stands as no ref of this project";
    }
  } else if (top_words.empty()) {
    top_words = "no default branch is named: HEAD is detached or unborn";
  }
  std::map<std::string, int> open_heads;
  if (!L.bare) {
    std::string pwhy;
    open_heads = open_pulls_by_head(L.worktree / "ols" / "pulls", pwhy);
    if (!pwhy.empty())
      top_words += (top_words.empty() ? std::string() : std::string("; ")) + pwhy;
  }

  std::vector<Json> items;
  for (const gc::RefInfo& ri : refs) {
    if (ri.name.rfind("refs/heads/", 0) != 0)
      continue;
    const std::string short_name = short_branch(ri.name);
    const bool is_head = sym && ri.name == head_target;
    const bool is_default = !default_branch.empty() && short_name == default_branch;
    bool is_protected = false;
    if (st_ok) {
      for (const std::string& pb : st.protected_branches) {
        if (pb == short_name)
          is_protected = true;
      }
    }
    std::string row_words;
    std::int64_t ahead = 0, behind = 0;
    bool counts_stated = true;
    if (is_default) {
      // The default branch is its own base: nothing ahead of it, nothing
      // behind it, and the pill is never "merged" (it IS the base).
    } else if (default_walked) {
      std::set<std::string> mine;
      std::string w;
      if (collect_ancestors(L.gitdir, ri.oid, mine, w)) {
        for (const std::string& h : mine) {
          if (default_anc.find(h) == default_anc.end())
            ++ahead;
        }
        for (const std::string& h : default_anc) {
          if (mine.find(h) == mine.end())
            ++behind;
        }
      } else {
        counts_stated = false;
        row_words = "ahead/behind is not stated: " + w;
      }
    } else {
      counts_stated = false;
    }
    // The pill, in the order the spec lists them (§5.5): merged, open-pr,
    // stale, protected. Nothing matches and no pill is answered.
    std::string pill;
    if (!is_default && default_walked && default_anc.count(ri.oid.to_hex()) != 0) {
      pill = "merged";
    } else if (open_heads.count(short_name) != 0 && open_heads.at(short_name) > 0) {
      pill = "open-pr";
    } else if (counts_stated && behind > 0) {
      pill = "stale";
    } else if (is_protected) {
      pill = "protected";
    }
    std::vector<Json::Pair> m;
    m.push_back({"name", Json::make_string(short_name)});
    m.push_back({"oid", Json::make_string(ri.oid.to_hex())});
    m.push_back({"head", Json::make_bool(is_head)});
    m.push_back({"default", Json::make_bool(is_default)});
    m.push_back({"protected", Json::make_bool(is_protected)});
    if (counts_stated) {
      m.push_back({"ahead", Json::make_int(ahead)});
      m.push_back({"behind", Json::make_int(behind)});
    }
    m.push_back({"status", Json::make_string(pill)});
    m.push_back(
        {"open_prs",
         Json::make_int(open_heads.count(short_name) != 0 ? open_heads.at(short_name) : 0)});
    // The branch's own tree state (tree-many): every branch answers with its
    // own; no branch's state is derived from another's.
    std::string tree_words;
    const std::string tree_state = tree_state_word(L, head_branch, short_name, tree_words);
    m.push_back({"tree", Json::make_string(tree_state)});
    if (!tree_words.empty())
      row_words = row_words.empty() ? tree_words : row_words + "; " + tree_words;
    std::string all_words = top_words;
    if (!row_words.empty())
      all_words += (all_words.empty() ? std::string() : std::string("; ")) + row_words;
    if (!all_words.empty())
      m.push_back({"words", Json::make_string(all_words)});
    items.push_back(Json::make_object(std::move(m)));
  }
  if (!sym) {
    // "local branches and what HEAD is" (hpp:93): detached HEAD is a row with no
    // name — the page prints --, never a made-up name, the same discipline the
    // branch field keeps at hpp:140-142.
    const HeadFacts H = head_facts(L.gitdir);
    Json::Pair pairs[] = {{"name", Json::make_string("")},
                          {"oid", Json::make_string(H.head_oid.to_hex())},
                          {"head", Json::make_bool(true)},
                          {"detached", Json::make_bool(true)},
                          {"default", Json::make_bool(false)},
                          {"protected", Json::make_bool(false)},
                          {"status", Json::make_string("")},
                          {"open_prs", Json::make_int(0)},
                          {"words", Json::make_string(H.words.empty() ? top_words : H.words)}};
    items.push_back(Json::make_object(std::vector<Json::Pair>(pairs, pairs + 9)));
  }
  return Json::make_array(std::move(items));
}

Json Store::remotes_json(const std::string& id, std::string& err) const {
  // A1 ruling: this is a LOCAL read of the repository's own remote table, not a
  // transport ask — its refusal voice is the other read doors', and an empty
  // table is DATA.
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  std::vector<ConfigLine> cfg;
  std::string why;
  if (!config_parse(fs::path(L.gitdir) / "config", cfg, why)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the config of project " + id + " does not read: " + why,
                                       kHintRemoteDoor),
                   err);
  }
  std::vector<Json> items;
  for (const RemoteRow& rr : config_remotes(cfg)) {
    items.push_back(Json::make_object(std::vector<Json::Pair>{{"name", Json::make_string(rr.name)},
                                                              {"url", Json::make_string(rr.url)},
                                                              {"cred", Json::make_string(rr.cred)}}));
  }
  return Json::make_array(std::move(items));
}

Json Store::file_json(const std::string& id, const std::string& rel, const std::string& rev,
                      std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  // The path law first — an illegal name is refused before anything is read, in
  // its own words per class (resolve_rel below; hpp:199-205).
  fs::path abs;
  {
    const fleet::Result r = resolve_rel(id, rel, abs);
    if (!r.ok())
      return refused(r, err);
  }

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  std::string rev_shown = rev;
  if (rev.empty()) {
    if (!r.readHead(tip)) {
      const HeadFacts H = head_facts(L.gitdir);
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the file door found no rev to read for project " + id + ": " +
                                  (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                              kHintFileDoor),
          err);
    }
    rev_shown = "HEAD";
  } else {
    gc::ObjectId o;
    if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(rev, o)) {
      tip = o; // a bare id the caller holds
    } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the rev " + rev + " answers no ref and no id of project " + id,
                              kHintFileDoor),
          err);
    }
  }

  // Walk HEAD-or-rev: commit (or a tag peeled to one) to its tree.
  std::string why;
  gc::ObjectId cur = tip;
  // The oid the walk STARTS from is the rev the caller asked for, and it must be kept: `cur` is a
  // working variable that the walk feeds forward — :1558 replaces it with the commit's tree, and
  // the segment loop (:1604) with each entry's id — so by the response (:1636) it holds the BLOB
  // the file's content lives in. Answering the field named "rev" with that was the defect the
  // measured: the response carried the id of the bytes under the name of the state. It was not a
  // wrong-bytes bug (the walk honors `rev`), but the field was non-replayable — feed it back and
  // this door refuses it, because a blob does not stand over a tree (:1564) — and it could not
  // distinguish two revs whose content matches, which is the one job a field named for state has.
  // rev_shown (:1488) already carries what was asked for in PROSE; this is the same fact on the
  // wire as a canonical oid, so a caller that asked by branch name still gets something it can
  // re-ask.
  const gc::ObjectId rev_oid = tip;
  for (int hops = 0; hops < 8; ++hops) {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the rev " + rev_shown +
                                             " answers no readable object in project " + id + " (" +
                                             why + ")",
                                         kHintFileDoor),
                     err);
    }
    if (lo.kind == gc::ObjectKind::Tag) {
      gc::TagObject t;
      if (!gc::tagParse(lo.content, t, why)) {
        return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                           "the tag at the rev does not parse", kHintFileDoor),
                       err);
      }
      cur = t.target;
      continue;
    }
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                           "the commit at the rev does not parse", kHintFileDoor),
                       err);
      }
      cur = c.tree;
    }
    if (lo.kind != gc::ObjectKind::Tree && lo.kind != gc::ObjectKind::Commit) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the rev " + rev_shown + " of project " + id +
                                             " does not stand over a tree",
                                         kHintFileDoor),
                     err);
    }
    break;
  }

  // Descend the path segment by segment; absent-at-rev is its own fact, stated
  // differently from every illegal form (hpp:202-203).
  std::string remaining = rel;
  while (!remaining.empty()) {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the rev " + rev_shown + " of project " + id +
                                             " does not carry the directory " + rel,
                                         kHintFileDoor),
                     err);
    }
    if (lo.kind != gc::ObjectKind::Tree) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the path " + rel + " runs through " + rev_shown +
                                             " which is not a tree at that point",
                                         kHintFileDoor),
                     err);
    }
    gc::TreeObject t;
    if (!gc::treeParse(lo.content, t, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "a tree of the rev does not parse", kHintFileDoor),
                     err);
    }
    const std::size_t slash = remaining.find('/');
    const std::string seg = remaining.substr(0, slash);
    const std::string rest = (slash == std::string::npos) ? "" : remaining.substr(slash + 1);
    bool found = false;
    for (const gc::TreeEntry& e : t.entries) {
      if (e.name != seg)
        continue;
      cur = e.id;
      remaining = rest;
      found = true;
      break;
    }
    if (!found) {
      return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                         "the path " + rel +
                                             " is legal and the project reads; the rev " +
                                             rev_shown + " simply carries no file there",
                                         kHintFileDoor),
                     err);
    }
  }

  gc::LooseObject blob;
  if (!read_object_any(L.gitdir + "/objects", cur, blob, why)) {
    return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                       "the rev " + rev_shown + " answers no object for " + rel,
                                       kHintFileDoor),
                   err);
  }
  if (blob.kind != gc::ObjectKind::Blob) {
    return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                       rel + " of project " + id + " is a " +
                                           gc::kindName(blob.kind) + ", not a file",
                                       kHintFileDoor),
                   err);
  }
  std::vector<Json::Pair> m;
  m.push_back({"rel", Json::make_string(rel)});
  m.push_back({"rev", Json::make_string(rev_oid.to_hex())});
  if (binary_prefix(blob.content) || blob.content.size() > kMaxFileBytes) {
    // stated binary, content withheld from a text surface — never an empty
    // reading passed off as a clean one
    m.push_back({"binary", Json::make_bool(true)});
    m.push_back(
        {"words", Json::make_string("the object at " + rel + " in " + rev_shown +
                                    " is binary or past the read cap; its bytes are not text for "
                                    "the diff view")});
  } else {
    m.push_back({"binary", Json::make_bool(false)});
    m.push_back({"content", Json::make_string(blob.content)});
  }
  return Json::make_object(std::move(m));
}

// ---------------------------------------------------------------------------
// The lazy tree door (phase D1b): one directory of one rev, listed honestly.
// The rev law is the file door's law in its own words - empty rev = HEAD, a
// ref or a bare id stands or is refused by name. The dir law is the wire's:
// segments carry no separator, no dot-dot, no drive letter; and an absent
// directory at a readable rev is a DIFFERENT sentence from an illegal name
// (the relative-path law's distinction, carried into tree space).
// ---------------------------------------------------------------------------
namespace {

bool legal_tree_seg(const std::string& s) {
  if (s.empty())
    return false;
  if (s.find('/') != std::string::npos)
    return false;
  if (s.find('\\') != std::string::npos)
    return false;
  if (s.find(':') != std::string::npos)
    return false;
  if (s == "." || s == "..")
    return false;
  return true;
}

// The tree badges' age walk (spec §5.3): the commit stack walked newest-first,
// the listed directory's tree read once per commit, and its name→oid map held
// against the previous commit's. The first difference is the last change to
// that entry, and the newer commit's committer seconds become its age. Entries
// that never differ inside the cap carry no age; the walk says so in words
// rather than guessing (the house law on caps: named, never hidden).
void tree_badges_when(const RepoLayout& L, const std::string& rev, const std::string& dir,
                      const std::vector<std::string>& names,
                      std::map<std::string, std::string>& out,
                      std::map<std::string, std::string>& owners,
                      std::map<std::string, std::string>& subjects, std::string& words) {
  constexpr std::size_t kWalkCap = 128;
  gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  bool haveTip = false;
  if (!rev.empty()) {
    if (gc::ObjectId::parse(rev, tip))
      haveTip = true;
    else if (r.resolveRef(rev, tip) == gc::RefStatus::Ok)
      haveTip = true;
    else if (r.resolveRef("refs/heads/" + rev, tip) == gc::RefStatus::Ok)
      haveTip = true;
  } else {
    haveTip = r.readHead(tip);
  }
  if (!haveTip) {
    words = "the tree badge walk found no rev to walk from; no ages are stated";
    return;
  }
  std::vector<std::string> segs;
  {
    std::size_t at = 0;
    while (true) {
      const std::size_t slash = dir.find('/', at);
      segs.push_back(dir.substr(at, slash == std::string::npos ? std::string::npos : slash - at));
      if (slash == std::string::npos)
        break;
      at = slash + 1;
    }
    if (!segs.empty() && segs[0].empty())
      segs.clear(); // the listing's own directory is the root
  }
  std::vector<std::string> unresolved = names;
  std::vector<gc::ObjectId> stack{tip};
  bool haveMap = false;
  std::map<std::string, std::string> prevMap;
  std::string prevIso;
  std::string prevOid;
  std::string prevSubj;
  std::string why;
  std::size_t steps = 0;
  while (!stack.empty() && !unresolved.empty() && steps < kWalkCap) {
    const gc::ObjectId c = stack.back();
    stack.pop_back();
    ++steps;
    gc::LooseObject clo;
    if (!read_object_any(L.gitdir + "/objects", c, clo, why)) {
      words = "the tree badge walk stopped: " + why;
      return;
    }
    if (clo.kind != gc::ObjectKind::Commit)
      continue;
    gc::CommitObject cm;
    if (!gc::commitParse(clo.content, cm, why)) {
      words = "the tree badge walk stopped: " + why;
      return;
    }
    std::map<std::string, std::string> m;
    gc::ObjectId cur = cm.tree;
    bool ok = true;
    for (const std::string& seg : segs) {
      gc::LooseObject tlo;
      if (!read_object_any(L.gitdir + "/objects", cur, tlo, why) ||
          tlo.kind != gc::ObjectKind::Tree) {
        ok = false;
        break;
      }
      gc::TreeObject t;
      if (!gc::treeParse(tlo.content, t, why)) {
        ok = false;
        break;
      }
      const gc::TreeEntry* hit = nullptr;
      for (const gc::TreeEntry& e : t.entries)
        if (e.name == seg)
          hit = &e;
      if (!hit) {
        ok = false;
        break;
      }
      cur = hit->id;
    }
    if (ok) {
      gc::LooseObject tlo;
      if (!read_object_any(L.gitdir + "/objects", cur, tlo, why) ||
          tlo.kind != gc::ObjectKind::Tree)
        ok = false;
      if (ok) {
        gc::TreeObject t;
        if (!gc::treeParse(tlo.content, t, why))
          ok = false;
        else
          for (const gc::TreeEntry& e : t.entries)
            m[e.name] = e.id.to_hex();
      }
    }
    if (!ok) {
      words = "the tree badge walk could not read a directory tree on the way; ages stop here";
      return;
    }
    if (haveMap) {
      std::vector<std::string> keep;
      for (const std::string& n : unresolved) {
        const std::string nowv = m.count(n) ? m[n] : std::string();
        const std::string prevv = prevMap.count(n) ? prevMap[n] : std::string();
        if (nowv != prevv) {
          out[n] = prevIso;
          owners[n] = prevOid;
          subjects[n] = prevSubj;
        } else
          keep.push_back(n);
      }
      unresolved.swap(keep);
    }
    haveMap = true;
    prevMap = std::move(m);
    prevIso = iso_at(cm.committer.seconds);
    prevOid = c.to_hex();
    {
      std::string subj = cm.message;
      const std::size_t nl = subj.find('\n');
      if (nl != std::string::npos)
        subj = subj.substr(0, nl);
      prevSubj = subj;
    }
    if (!cm.parents.empty())
      stack.push_back(cm.parents[0]);
  }
  if (!unresolved.empty()) {
    // Names the walk never saw change: the newest provable age is the oldest
    // commit it reached, and the words say so rather than leaving them bare.
    for (const std::string& n : unresolved) {
      out[n] = prevIso;
      owners[n] = prevOid;
      subjects[n] = prevSubj;
    }
    words = "the walk reached its start; names it never saw change stand at "
            "the age of the oldest commit it reached";
  }
}

} // namespace

// The issue-count badges: path -> how many issues name it. The Issue type and
// its loader stand further down the file with the issue doors; the tree door
// needs the counts before that, so the tally lives behind this declaration.
void issue_counts_for(const RepoLayout& L, std::map<std::string, int>& out);

// The branch's tree, standing or materialized on demand (tree-birth): the
// save road's road. Defined with the tree door below; declared here because
// the save road rides it (SPEC.md#branch-trees).
fleet::Result branch_tree_dir(const RepoLayout& L, const std::string& branch,
                              const std::string& head_branch, fs::path& out);

// The write half of the file door, parameterized by the root it writes into:
// the worktree for the no-branch ask, a branch's tree for the branch ask.
fleet::Result file_set_into(const fs::path& root_in, const Json& body) {
  const Json* jr = body.find("rel");
  const Json* jc = body.find("content");
  if (jr == nullptr || !jr->is_string() || jr->as_string().empty())
    return fleet::Result::fail(Code::BadArgs,
                               "the file/set door needs a rel: the worktree-relative path",
                               kHintUnknownId);
  if (jc == nullptr || !jc->is_string())
    return fleet::Result::fail(Code::BadArgs,
                               "the file/set door needs content: the whole file, as text",
                               kHintUnknownId);
  const std::string rel = jr->as_string();
  if (rel.size() > 1 && (rel[0] == '/' || rel[0] == '\\'))
    return fleet::Result::fail(
        Code::BadArgs, "the file/set door takes worktree-relative paths only: " + rel,
        kHintUnknownId);
  for (std::size_t i = 0; i <= rel.size();) {
    const std::size_t j = rel.find('/', i);
    const std::string seg = rel.substr(i, j == std::string::npos ? std::string::npos : j - i);
    if (seg == "..")
      return fleet::Result::fail(
          Code::BadArgs, "the file/set door refuses to climb out of the worktree: " + rel,
          kHintUnknownId);
    if (j == std::string::npos)
      break;
    i = j + 1;
  }
  const fs::path root = fs::weakly_canonical(root_in);
  const fs::path target = fs::weakly_canonical(root / rel);
  const std::string ts = target.string(), rs = root.string();
  if (ts.size() <= rs.size() || ts.compare(0, rs.size(), rs) != 0)
    return fleet::Result::fail(Code::BadArgs,
                               "the resolved path " + ts +
                                   " does not stand under the worktree " + rs,
                               kHintUnknownId);
  std::error_code ec;
  fs::create_directories(target.parent_path(), ec);
  if (ec)
    return fleet::Result::fail(
        Code::StoreRejected,
        "the directory " + target.parent_path().string() + " would not make: " + ec.message(),
        kHintReadDoor);
  std::string why;
  if (!atomic_write_bytes(target, jc->as_string(), why))
    return fleet::Result::fail(Code::StoreRejected,
                               "writing " + target.string() + ": " + why, kHintReadDoor);
  fleet::Result ok;
  ok.detail = rel + " now carries " + std::to_string(jc->as_string().size()) + " bytes";
  return ok;
}

fleet::Result Store::file_set(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  // The branch ask (SPEC.md#branch-trees, tree-birth): a save against a branch
  // lands in that branch's tree, materialized on demand — the editor never
  // meets a bare refusal for want of a tree.
  std::string branch;
  const Json* jb = body.find("branch");
  if (jb != nullptr) {
    if (!jb->is_string())
      return fleet::Result::fail(Code::BadArgs, "the branch ask is not a string", kHintTreeDoor);
    branch = trim(jb->as_string());
  }
  if (!branch.empty()) {
    std::string bwhy;
    if (!tree_branch_name_ok(branch, bwhy))
      return fleet::Result::fail(Code::BadArgs, bwhy, kHintTreeDoor);
    // The per-tree lock: the save against the commit never interleave on one tree.
    const std::unique_lock<std::mutex> lock = g_tree_locks.acquire(id, branch);
    const HeadFacts H = head_facts(L.gitdir);
    fs::path tree_dir;
    fleet::Result ensured = branch_tree_dir(L, branch, H.branch, tree_dir);
    if (!ensured.ok())
      return ensured;
    return file_set_into(tree_dir, body);
  }
  if (L.bare || L.worktree.empty())
    return fleet::Result::fail(Code::StoreRejected,
                               "project " + id +
                                   " stands bare: there is no worktree for a file to land in",
                               kHintReadDoor);
  return file_set_into(L.worktree, body);
}

Json Store::tree_json(const std::string& id, const std::string& rev, const std::string& dir,
                      std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  std::string shown = rev;
  if (rev.empty()) {
    if (!r.readHead(tip)) {
      const HeadFacts H = head_facts(L.gitdir);
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the tree door found no rev to list for project " + id + ": " +
                                  (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                              kHintReadDoor),
          err);
    }
    shown = "HEAD";
  } else {
    gc::ObjectId o;
    if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(rev, o)) {
      tip = o; // a bare id the caller holds
    } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev " + rev + " answers no ref and no id of project " + id,
                              kHintReadDoor),
          err);
    }
  }

  // To a tree, the same hops the file door makes: tag peels, commit states.
  std::string why;
  gc::ObjectId cur = tip;
  for (int hops = 0; hops < 8; ++hops) {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the rev " + shown +
                                             " answers no readable object in project " + id + " (" +
                                             why + ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind == gc::ObjectKind::Tag) {
      gc::TagObject t;
      if (!gc::tagParse(lo.content, t, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected, "the tag at the rev does not parse",
                                           kHintReadDoor),
                       err);
      }
      cur = t.target;
      continue;
    }
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the commit at the rev does not parse", kHintReadDoor),
                       err);
      }
      cur = c.tree;
    }
    if (lo.kind != gc::ObjectKind::Tree && lo.kind != gc::ObjectKind::Commit) {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev " + shown + " of project " + id +
                                  " does not stand over a tree; the tree door lists trees",
                              kHintReadDoor),
          err);
    }
    break;
  }

  // The asked directory, segment by segment, in the same honest voice.
  std::vector<std::string> segs;
  if (!dir.empty()) {
    std::size_t at = 0;
    while (true) {
      const std::size_t slash = dir.find('/', at);
      const std::string seg =
          dir.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
      if (!legal_tree_seg(seg)) {
        return refused(
            fleet::Result::fail(Code::BadArgs,
                                "the directory ask " + dir + " carries a segment (" + seg +
                                    ") that is not a path segment: no separator, dot-dot or drive "
                                    "letter inside",
                                kHintReadDoor),
            err);
      }
      segs.push_back(seg);
      if (slash == std::string::npos)
        break;
      at = slash + 1;
    }
  }
  for (const std::string& seg : segs) {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the rev " + shown + " of project " + id +
                                             " does not carry the directory " + dir + " (" + why +
                                             ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind != gc::ObjectKind::Tree) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the ask " + dir + " runs through " + shown +
                                             " which is not a tree at that point",
                                         kHintReadDoor),
                     err);
    }
    gc::TreeObject t;
    if (!gc::treeParse(lo.content, t, why)) {
      return refused(fleet::Result::fail(Code::StoreRejected, "a tree of the rev does not parse",
                                         kHintReadDoor),
                     err);
    }
    bool found = false;
    for (const gc::TreeEntry& e : t.entries) {
      if (e.name != seg)
        continue;
      cur = e.id;
      found = true;
      break;
    }
    if (!found) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the ask " + dir + " is a legal shape; the rev " + shown +
                                             " simply carries no directory there",
                                         kHintReadDoor),
                     err);
    }
  }

  // The listing itself: names, kinds, modes, oids; blob sizes where they read.
  gc::LooseObject lo;
  if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       "the rev " + shown + " of project " + id +
                                           " answers no object for " + dir,
                                       kHintReadDoor),
                   err);
  }
  if (lo.kind != gc::ObjectKind::Tree) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       "the ask " + dir + " of project " + id + " is a " +
                                           std::string(gc::kindName(lo.kind)) +
                                           ", not a directory; the tree "
                                           "door lists directories",
                                       kHintReadDoor),
                   err);
  }
  gc::TreeObject t;
  if (!gc::treeParse(lo.content, t, why)) {
    return refused(
        fleet::Result::fail(Code::StoreRejected, "a tree of the rev does not parse", kHintReadDoor),
        err);
  }
  // The badges (spec §5.3): the age walk over the entries of this listing —
  // blobs AND directories alike, since the reference file table carries the
  // Last commit and Last update columns on both — and the issue counts over
  // the project's issues, both keyed by entry name.
  std::vector<std::string> listedNames;
  for (const gc::TreeEntry& e : t.entries)
    listedNames.push_back(e.name);
  std::map<std::string, std::string> ages;
  std::map<std::string, std::string> commitOwners;
  std::map<std::string, std::string> commitSubjects;
  std::string badgeWords;
  tree_badges_when(L, rev, dir, listedNames, ages, commitOwners, commitSubjects, badgeWords);
  std::map<std::string, int> issueCount;
  issue_counts_for(L, issueCount);
  std::vector<Json> rows;
  const std::size_t cap = 512;
  std::string words;
  for (std::size_t i = 0; i < t.entries.size(); ++i) {
    if (rows.size() >= cap) {
      words = "listed the first " + std::to_string(cap) + " of " +
              std::to_string(t.entries.size()) + " entries; the rest stand but are not listed";
      break;
    }
    const gc::TreeEntry& e = t.entries[i];
    const std::string kind =
        gc::treeModeDirectory(e.mode) ? "tree" : (e.mode == "120000" ? "link" : "blob");
    std::vector<Json::Pair> m{
        {"name", Json::make_string(e.name)},
        {"kind", Json::make_string(kind)},
        {"mode", Json::make_string(e.mode)},
        {"oid", Json::make_string(e.id.to_hex())},
    };
    if (kind == "blob") {
      gc::LooseObject bl;
      if (read_object_any(L.gitdir + "/objects", e.id, bl, why)) {
        m.push_back({"size", Json::make_int(static_cast<std::int64_t>(bl.content.size()))});
      } else {
        words = words.empty() ? ("an entry's bytes would not read (" + why + ")")
                              : (words + "; an entry's bytes would not read (" + why + ")");
      }
    }
    const auto ageIt = ages.find(e.name);
    if (ageIt != ages.end() && !ageIt->second.empty())
      m.push_back({"when", Json::make_string(ageIt->second)});
    const auto ownIt = commitOwners.find(e.name);
    if (ownIt != commitOwners.end() && !ownIt->second.empty())
      m.push_back({"commit", Json::make_string(ownIt->second)});
    const auto subjIt = commitSubjects.find(e.name);
    if (subjIt != commitSubjects.end() && !subjIt->second.empty())
      m.push_back({"subject", Json::make_string(subjIt->second)});
    const auto issIt = issueCount.find(dir.empty() ? e.name : dir + "/" + e.name);
    if (issIt != issueCount.end() && issIt->second > 0)
      m.push_back({"issues", Json::make_int(issIt->second)});
    rows.push_back(Json::make_object(std::move(m)));
  }
  if (!badgeWords.empty())
    words = words.empty() ? badgeWords : words + "; " + badgeWords;
  std::vector<Json::Pair> out{
      {"dir", Json::make_string(dir)},
      {"rev", Json::make_string(shown)},
      {"tree", Json::make_string(cur.to_hex())},
      {"entries", Json::make_array(std::move(rows))},
  };
  if (!words.empty())
    out.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(out));
}

// ---------------------------------------------------------------------------
// The outline scanner (phase D1c, spec §5.3): a deliberately simple scanner,
// not a parser — line-based patterns per language family. The facts panel and
// the outline tree consume its output; an honest empty is better than a
// guessed structure. Cached forever by blob oid (content is immutable).
// ---------------------------------------------------------------------------
namespace {

std::string lang_of_path(const std::string& path) {
  const std::size_t dot = path.rfind('.');
  if (dot == std::string::npos)
    return "text";
  const std::string ext = path.substr(dot + 1);
  if (ext == "c" || ext == "h")
    return "c";
  if (ext == "cc" || ext == "cpp" || ext == "cxx" || ext == "hpp" || ext == "hh" || ext == "hxx")
    return "cpp";
  if (ext == "js" || ext == "mjs" || ext == "cjs")
    return "javascript";
  if (ext == "ts" || ext == "tsx")
    return "typescript";
  if (ext == "py")
    return "python";
  if (ext == "rs")
    return "rust";
  if (ext == "go")
    return "go";
  if (ext == "sh" || ext == "bash" || ext == "zsh")
    return "shell";
  if (ext == "md" || ext == "markdown")
    return "markdown";
  return "text";
}

bool alnum_or_us(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// The identifier starting at `from`, or empty.
std::string ident_at(const std::string& s, std::size_t from) {
  std::string out;
  std::size_t i = from;
  while (i < s.size() && alnum_or_us(s[i])) {
    out.push_back(s[i]);
    ++i;
  }
  return out;
}

// Word-boundary keyword search: the identifier following `kw`, anywhere in a
// line that starts with it. `class` inside `<class>` still matches — the spec
// asks for a simple scanner, and a false symbol is cheaper than a false floor.
bool kw_ident(const std::string& line, const std::string& kw, std::string& out) {
  std::size_t at = 0;
  while (at < line.size()) {
    const std::size_t pos = line.find(kw, at);
    if (pos == std::string::npos)
      return false;
    const bool left_ok = pos == 0 || !(alnum_or_us(line[pos - 1]) || line[pos - 1] == ':');
    const std::size_t after = pos + kw.size();
    const bool right_ok = after >= line.size() || !(alnum_or_us(line[after]) || line[after] == '_');
    at = after;
    if (!left_ok || !right_ok)
      continue;
    std::size_t i = after;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '*'))
      ++i;
    out = ident_at(line, i);
    return !out.empty();
  }
  return false;
}

struct OutlineSym {
  std::string name;
  std::string kind;
  int line;
};

std::vector<OutlineSym> scan_outline(const std::string& bytes, const std::string& lang) {
  std::vector<OutlineSym> syms;
  std::string line;
  int lineno = 0;
  std::size_t at = 0;
  while (at <= bytes.size()) {
    const std::size_t nl = bytes.find('\n', at);
    line = bytes.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
    at = (nl == std::string::npos) ? bytes.size() + 1 : nl + 1;
    ++lineno;
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const std::size_t bs = line.find_first_not_of(" \t");
    const std::string t = (bs == std::string::npos) ? std::string() : line.substr(bs);

    if (lang == "markdown") {
      std::size_t h = 0;
      while (h < line.size() && line[h] == '#')
        ++h;
      if (h >= 1 && h <= 6 && (h == line.size() || line[h] == ' ')) {
        std::string name = line.substr(h);
        const std::size_t b2 = name.find_first_not_of(' ');
        if (b2 != std::string::npos)
          name = name.substr(b2);
        const std::size_t e2 = name.find_last_not_of(' ');
        if (e2 != std::string::npos)
          name = name.substr(0, e2 + 1);
        if (!name.empty())
          syms.push_back({name, "heading", lineno});
      }
      continue;
    }
    if (t.empty())
      continue;

    if (lang == "python") {
      std::string name;
      if (t.rfind("async def ", 0) == 0) {
        name = ident_at(t, 10);
        syms.push_back({name, "def", lineno});
      } else if (t.rfind("def ", 0) == 0) {
        name = ident_at(t, 4);
        syms.push_back({name, "def", lineno});
      } else if (t.rfind("class ", 0) == 0) {
        name = ident_at(t, 6);
        syms.push_back({name, "class", lineno});
      }
      continue;
    }
    if (lang == "javascript" || lang == "typescript") {
      std::string s = t;
      if (s.rfind("export default ", 0) == 0)
        s = s.substr(15);
      else if (s.rfind("export ", 0) == 0)
        s = s.substr(7);
      if (s.rfind("async function ", 0) == 0)
        s = s.substr(14);
      std::string name;
      if (s.rfind("function ", 0) == 0 || s.rfind("function* ", 0) == 0) {
        name = ident_at(s, 9);
        syms.push_back({name, "function", lineno});
      } else if (s.rfind("class ", 0) == 0) {
        name = ident_at(s, 6);
        syms.push_back({name, "class", lineno});
      } else if ((s.rfind("const ", 0) == 0 || s.rfind("let ", 0) == 0) &&
                 (s.find("=>") != std::string::npos || s.find("function") != std::string::npos)) {
        name = ident_at(s, s.rfind("const ", 0) == 0 ? 6 : 4);
        syms.push_back({name, "function", lineno});
      }
      continue;
    }
    if (lang == "rust") {
      std::string s = t;
      while (s.rfind("pub ", 0) == 0)
        s = s.substr(4);
      static const char* const kws[] = {"fn", "struct", "enum", "trait", "impl", "mod"};
      for (const char* k : kws) {
        std::string name;
        if (kw_ident(s, k, name)) {
          syms.push_back({name, k, lineno});
          break;
        }
      }
      continue;
    }
    if (lang == "go") {
      std::string name;
      if (t.rfind("func ", 0) == 0) {
        const std::size_t par = t.find('(', 5);
        if (par != std::string::npos) {
          const std::size_t close = t.find(')', par);
          if (close != std::string::npos) {
            std::size_t i = close + 1;
            while (i < t.size() && (t[i] == ' ' || t[i] == '[' || t[i] == ']'))
              ++i;
            name = ident_at(t, i);
          }
        } else {
          name = ident_at(t, 5);
        }
        if (!name.empty())
          syms.push_back({name, "func", lineno});
      } else if (t.rfind("type ", 0) == 0) {
        name = ident_at(t, 5);
        if (!name.empty())
          syms.push_back({name, "type", lineno});
      }
      continue;
    }
    if (lang == "shell") {
      std::string name;
      if (t.rfind("function ", 0) == 0) {
        name = ident_at(t, 9);
      } else {
        const std::size_t par = t.find("()");
        if (par != std::string::npos) {
          std::size_t e = par;
          while (e > 0 && alnum_or_us(t[e - 1]))
            --e;
          name = t.substr(e, par - e);
        }
      }
      if (!name.empty())
        syms.push_back({name, "func", lineno});
      continue;
    }
    if (lang == "c" || lang == "cpp") {
      std::string name;
      if (kw_ident(line, "class", name)) {
        syms.push_back({name, "class", lineno});
      } else if (kw_ident(line, "struct", name)) {
        syms.push_back({name, "struct", lineno});
      } else if (kw_ident(line, "enum", name)) {
        syms.push_back({name, "enum", lineno});
      } else if (kw_ident(line, "namespace", name)) {
        syms.push_back({name, "namespace", lineno});
      } else if (!line.empty() && alnum_or_us(line[0])) {
        const std::size_t paren = line.find('(');
        if (paren != std::string::npos) {
          std::size_t e = paren;
          while (e > 0 && alnum_or_us(line[e - 1]))
            --e;
          const std::string cand = line.substr(e, paren - e);
          static const char* const ctrl[] = {"if",     "for",    "while", "switch", "catch",
                                             "return", "sizeof", "else",  "do"};
          bool is_ctrl = false;
          for (const char* c : ctrl)
            if (cand == c)
              is_ctrl = true;
          if (!is_ctrl && !cand.empty())
            syms.push_back({cand, "function", lineno});
        }
      }
      continue;
    }
    // text and unknown kinds: no pattern is known; the caller's words field
    // says so out loud rather than passing an empty list off as a clean one.
  }
  return syms;
}

} // namespace

Json Store::outline_json(const std::string& id, const std::string& rel, const std::string& rev,
                         std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  if (rel.empty()) {
    return refused(fleet::Result::fail(
                       Code::BadArgs,
                       "the outline ask carried no file; the door needs rel, as the file door does",
                       kHintReadDoor),
                   err);
  }
  {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, rel, abs);
    if (!r.ok())
      return refused(r, err);
  }
  const std::string lang = lang_of_path(rel);

  // The rev law, in the outline's own words: empty = HEAD, a ref or a bare id
  // stands or is refused by name (the file door's law, :1489-1513).
  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  std::string shown = rev;
  if (rev.empty()) {
    if (!r.readHead(tip)) {
      const HeadFacts H = head_facts(L.gitdir);
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the outline door found no rev to read for project " + id + ": " +
                                  (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                              kHintReadDoor),
          err);
    }
    shown = "HEAD";
  } else {
    gc::ObjectId o;
    if (gc::ObjectId::parse(rev, o) && r.resolveRef(rev, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(rev, o)) {
      tip = o; // a bare id the caller holds
    } else if (r.resolveRef("refs/heads/" + rev, tip) != gc::RefStatus::Ok) {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev " + rev + " answers no ref and no id of project " + id,
                              kHintReadDoor),
          err);
    }
  }

  // To a tree, then down the path segment by segment — the file door's walk,
  // in the outline's voice.
  std::string why;
  gc::ObjectId cur = tip;
  for (int hops = 0; hops < 8; ++hops) {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the rev " + shown +
                                             " answers no readable object in project " + id + " (" +
                                             why + ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind == gc::ObjectKind::Tag) {
      gc::TagObject t;
      if (!gc::tagParse(lo.content, t, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected, "the tag at the rev does not parse",
                                           kHintReadDoor),
                       err);
      }
      cur = t.target;
      continue;
    }
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the commit at the rev does not parse", kHintReadDoor),
                       err);
      }
      cur = c.tree;
    }
    if (lo.kind != gc::ObjectKind::Tree && lo.kind != gc::ObjectKind::Commit) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the rev " + shown + " of project " + id +
                                             " does not stand over a tree",
                                         kHintReadDoor),
                     err);
    }
    break;
  }
  {
    std::string remaining = rel;
    while (!remaining.empty()) {
      gc::LooseObject lo;
      if (!read_object_any(L.gitdir + "/objects", cur, lo, why)) {
        return refused(fleet::Result::fail(Code::BadArgs,
                                           "the rev " + shown + " of project " + id +
                                               " does not carry the path " + rel + " (" + why + ")",
                                           kHintReadDoor),
                       err);
      }
      if (lo.kind != gc::ObjectKind::Tree) {
        return refused(fleet::Result::fail(Code::BadArgs,
                                           "the path " + rel + " runs through " + shown +
                                               " which is not a tree at that point",
                                           kHintReadDoor),
                       err);
      }
      gc::TreeObject t;
      if (!gc::treeParse(lo.content, t, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected, "a tree of the rev does not parse",
                                           kHintReadDoor),
                       err);
      }
      const std::size_t slash = remaining.find('/');
      const std::string seg = remaining.substr(0, slash);
      bool found = false;
      for (const gc::TreeEntry& e : t.entries) {
        if (e.name != seg)
          continue;
        cur = e.id;
        found = true;
        break;
      }
      if (!found) {
        return refused(fleet::Result::fail(Code::BadArgs,
                                           "the path " + rel +
                                               " is legal and the project reads; the rev " + shown +
                                               " simply carries no file there",
                                           kHintReadDoor),
                       err);
      }
      if (slash == std::string::npos)
        break;
      remaining = remaining.substr(slash + 1);
    }
  }

  gc::LooseObject blob;
  if (!read_object_any(L.gitdir + "/objects", cur, blob, why)) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       "the rev " + shown + " answers no object for " + rel,
                                       kHintReadDoor),
                   err);
  }
  if (blob.kind != gc::ObjectKind::Blob) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       rel + " of project " + id + " is a " +
                                           std::string(gc::kindName(blob.kind)) + ", not a file",
                                       kHintReadDoor),
                   err);
  }
  if (blob.content.size() > kMaxFileBytes) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       rel + " of project " + id + " is past the read cap (" +
                                           std::to_string(kMaxFileBytes) +
                                           " bytes); no outline is computed for it",
                                       kHintReadDoor),
                   err);
  }

  const std::string oid_hex = cur.to_hex();
  bool binary = binary_prefix(blob.content);

  // The cache: blob oid -> symbols. Content is immutable, so forever is honest.
  Json symbols = Json::make_array({});
  bool hit = false;
  {
    std::lock_guard<std::mutex> lk(outline_mu_);
    auto it = outline_cache_.find(oid_hex);
    if (it != outline_cache_.end()) {
      symbols = it->second;
      hit = true;
    }
  }
  if (!hit && !binary) {
    const std::vector<OutlineSym> syms = scan_outline(blob.content, lang);
    std::vector<Json> arr;
    arr.reserve(syms.size());
    for (const OutlineSym& s : syms) {
      arr.push_back(Json::make_object({{"name", Json::make_string(s.name)},
                                       {"kind", Json::make_string(s.kind)},
                                       {"line", Json::make_int(s.line)}}));
    }
    symbols = Json::make_array(std::move(arr));
    std::lock_guard<std::mutex> lk(outline_mu_);
    outline_cache_.emplace(oid_hex, symbols);
  }

  std::vector<Json::Pair> out{
      {"rel", Json::make_string(rel)},
      {"rev", Json::make_string(shown)},
      {"lang", Json::make_string(lang)},
      {"symbols", symbols},
  };
  if (binary) {
    out.push_back(
        {"words", Json::make_string("the file is binary; no outline is computed for it, and "
                                    "the empty symbol list says so rather than passing as "
                                    "structure-free")});
  } else if (lang == "text") {
    out.push_back(
        {"words", Json::make_string("no symbol pattern is known for this kind of file; the "
                                    "empty list says the machine found no pattern, not that "
                                    "the file has no structure")});
  }
  return Json::make_object(std::move(out));
}

fleet::Result Store::add(const std::string& name, const fs::path& dir) {
  if (trim(name).empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "add: the project name is empty",
                               "name the project as the operator would say it");
  }
  const std::string id = slug_id(name);
  if (id.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "add: the name " + name + " leaves no id when it is slugged",
                               "use a name carrying letters or digits");
  }
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "add: the directory " + dir.string() +
                                   " does not answer as a directory",
                               "the repository must stand on disk before the registry names it");
  }
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  for (const Project& p : rows) {
    if (p.id == id) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "a project is already registered with the id " + id,
                                 "give the project a different name, or forget the old one first");
    }
    if (p.dir == dir) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the directory " + dir.string() + " is already registered as project " + p.id +
              "; one repository carries one registration",
          "forget that entry first (POST /api/project/projects/delete), or point the ask at a "
          "directory no registration stands on");
    }
  }
  Project pr;
  pr.id = id;
  pr.name = trim(name);
  pr.dir = dir;
  pr.created_at = iso_at(now_epoch());
  rows.push_back(pr);
  if (!atomic_write_bytes(paths_.registry, registry_dump(rows), why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  projects_ = rows;
  fleet::Result ok;
  ok.detail = id;
  return ok;
}

fleet::Result Store::rename(const std::string& id, const std::string& name) {
  const std::string trimmed = trim(name);
  if (trimmed.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "rename: the new name is empty",
                               "give the project the name the operator would say it");
  }
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  for (Project& p : rows) {
    if (p.id == id) {
      p.name = trimmed; // the id stays: it is the wire key every door names by
      if (!atomic_write_bytes(paths_.registry, registry_dump(rows), why)) {
        return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
      }
      projects_ = rows;
      fleet::Result ok;
      ok.detail = id;
      return ok;
    }
  }
  return fleet::Result::fail(fleet::Code::BadArgs,
                             "no project carries the id " + id + "; there is nothing to rename",
                             kHintUnknownId);
}

// ---------------------------------------------------------------------------
// The license texts the studio can write today (phase D1d, spec §5.2). The
// studio knows the YEAR and not the AUTHOR: the holder stays an unmistakable
// placeholder the project's author sets before publishing. Apache-2.0 and
// GPL-3.0 are not here yet, and the create door NAMES them as absent rather
// than dropping the ask silently (door-say law, G15).
// ---------------------------------------------------------------------------
namespace {

std::string license_year_token() {
  const std::time_t now = std::time(nullptr);
  std::tm gtm{};
  gmtime_port(&now, &gtm); // same line the file already walks (iso_at)
  return std::to_string(1900 + gtm.tm_year);
}

std::string mit_license_text() {
  return std::string("MIT License\n\nCopyright (c) ") + license_year_token() +
         " <HOLDER - the studio sets the year and not the author; this line is the "
         "project's to complete>\n\n"
         "Permission is hereby granted, free of charge, to any person obtaining a copy "
         "of this software and associated documentation files (the \"Software\"), to "
         "deal in the Software without restriction, including without limitation the "
         "rights to use, copy, modify, merge, publish, distribute, sublicense, and/or "
         "sell copies of the Software, and to permit persons to whom the Software is "
         "furnished to do so, subject to the following conditions:\n\n"
         "The above copyright notice and this permission notice shall be included in "
         "all copies or substantial portions of the Software.\n\n"
         "THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR "
         "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, "
         "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE "
         "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER "
         "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING "
         "FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER "
         "DEALINGS IN THE SOFTWARE.\n";
}

std::string bsd3_license_text() {
  return std::string("BSD 3-Clause License\n\nCopyright (c) ") + license_year_token() +
         " <HOLDER - the studio sets the year and not the author; this line is the "
         "project's to complete>\nAll rights reserved.\n\n"
         "Redistribution and use in source and binary forms, with or without "
         "modification, are permitted provided that the following conditions are met:\n\n"
         "1. Redistributions of source code must retain the above copyright notice, "
         "this list of conditions and the following disclaimer.\n\n"
         "2. Redistributions in binary form must reproduce the above copyright notice, "
         "this list of conditions and the following disclaimer in the documentation "
         "and/or other materials provided with the distribution.\n\n"
         "3. Neither the name of the copyright holder nor the names of its contributors "
         "may be used to endorse or promote products derived from this software without "
         "specific prior written permission.\n\n"
         "THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS \"AS IS\" "
         "AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE "
         "IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE "
         "DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE "
         "FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL "
         "DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR "
         "SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER "
         "CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, "
         "OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE "
         "OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.\n";
}

} // namespace

fleet::Result Store::create(const std::string& name, const std::optional<std::string>& dir,
                            bool readme, const std::string& license) {
  if (trim(name).empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "create: the project name is empty",
                               "name the project as the operator would say it");
  }
  if (license != "none" && license != "MIT" && license != "BSD-3") {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "create: the license \"" + license + "\" is not one this studio writes today",
        "it embeds MIT and BSD-3; Apache-2.0 and GPL-3.0 are named here as not yet "
        "embedded rather than dropped silently");
  }
  const std::string id = slug_id(name);
  if (id.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "create: the name " + name + " leaves no id when it is slugged",
                               "use a name carrying letters or digits");
  }
  std::error_code ec;
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  fs::path target = dir.has_value() ? fs::path(*dir) : (paths_.registry.parent_path() / id);
  for (const Project& p : rows) {
    if (p.id == id) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "a project is already registered with the id " + id,
                                 "give the project a different name, or forget the old one first");
    }
    if (p.dir == target) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the directory " + target.string() + " is already registered as project " + p.id,
          "one repository carries one registration; forget that entry first");
    }
  }
  if (fs::exists(target, ec)) {
    if (!fs::is_directory(target, ec)) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "create: " + target.string() + " stands, and is not a directory",
          "a new project asks for a directory that does not stand yet, or one that "
          "stands empty");
    }
    bool empty = true;
    for (const auto& e : fs::directory_iterator(target, ec)) {
      (void)e;
      empty = false;
      break;
    }
    if (!empty) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "create: " + target.string() + " stands and is not empty",
          "a new project asks for a directory that does not stand yet, or one that "
          "stands empty; use the adopt door for what already stands");
    }
  }

  // The worktree skeleton: a non-bare repository is a directory with a .git inside.
  const fs::path gitdir = target / ".git";
  for (const fs::path& sub :
       {gitdir / "objects" / "info", gitdir / "objects" / "pack", gitdir / "refs" / "heads",
        gitdir / "refs" / "tags", gitdir / "logs" / "refs" / "heads"}) {
    fs::create_directories(sub, ec);
    if (ec) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the skeleton directory " + sub.string() +
                                     " would not build (" + ec.message() + ")",
                                 "check what stands at " + target.string());
    }
  }
  {
    std::string w;
    if (!atomic_write_bytes(gitdir / "HEAD", "ref: refs/heads/main\n", w)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: HEAD would not write (" + w + ")", kHintReadDoor);
    }
    if (!atomic_write_bytes(gitdir / "config",
                            "[core]\n\trepositoryformatversion = 0\n"
                            "\tfilemode = false\n",
                            w)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: config would not write (" + w + ")", kHintReadDoor);
    }
  }

  // The files of the first commit: README and/or license, when asked for.
  std::vector<std::pair<std::string, std::string>> files;
  if (readme) {
    files.emplace_back("README.md",
                       "# " + trim(name) + "\n\nCreated by the fleet studio on this machine.\n");
  }
  if (license == "MIT") {
    files.emplace_back("LICENSE", mit_license_text());
  } else if (license == "BSD-3") {
    files.emplace_back("LICENSE", bsd3_license_text());
  }

  // Objects, tree, commit — gitcore's object layer, the same road the test
  // fixtures walk. The registry entry comes last: a refusal after the repo
  // stands names the fact, and never pretends the directory was never touched.
  const std::string objects = (gitdir / "objects").string();
  std::vector<gc::TreeEntry> entries;
  for (const auto& f : files) {
    gc::ObjectId oid;
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Blob, f.second, oid, why)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "create: the blob of " + f.first + " would not write (" + why + ")", kHintReadDoor);
    }
    entries.push_back(gc::TreeEntry{"100644", f.first, oid});
  }
  gc::ObjectId tree_oid;
  {
    std::sort(entries.begin(), entries.end(), [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
      return gc::treeEntryCompare(a, b) < 0;
    });
    gc::TreeObject t;
    t.entries = entries;
    std::string content;
    if (!gc::treeSerialize(t, content, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the root tree would not serialize (" + why + ")",
                                 kHintReadDoor);
    }
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Tree, content, tree_oid, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the root tree would not write (" + why + ")",
                                 kHintReadDoor);
    }
  }
  gc::CommitObject com;
  com.tree = tree_oid;
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
  com.author = {"Fleet Studio", "studio@fleet.local", now, "+0000"};
  com.committer = com.author;
  com.message = "create " + trim(name);
  gc::ObjectId commit_oid;
  {
    std::string content;
    if (!gc::commitSerialize(com, content, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the commit would not serialize (" + why + ")",
                                 kHintReadDoor);
    }
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Commit, content, commit_oid, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the commit would not write (" + why + ")", kHintReadDoor);
    }
  }
  {
    gc::Repository repo(gitdir.string());
    gc::RefUpdate u;
    u.name = "refs/heads/main";
    u.newOid = commit_oid;
    u.expectedOldOid = gc::ObjectId(std::string(40, '0'));
    // The NULL expectation for a fresh ref is an ENGAGED 40-zeros oid, not the
    // empty one: ObjectId("") is null but not valid (refs.h:85-86), and Phase A
    // of commitRefs refuses an invalid expected oid (the stash door's FIX note
    // at the stash push spells the same trap out — this door walked into it).
    if (!repo.commitRefs({u})) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "create: the ref move to refs/heads/main was refused",
                                 kHintReadDoor);
    }
    gc::ReflogEntry le;
    le.oldOid = std::string(40, '0');
    le.newOid = commit_oid.to_hex();
    le.who = "Fleet Studio <studio@fleet.local>";
    le.when = std::to_string(now) + " +0000";
    le.msg = "commit (new project)";
    repo.reflogAppend("refs/heads/main", le);
  }

  // The checkout: the worktree carries the files the commit records.
  for (const auto& f : files) {
    std::string w;
    if (!atomic_write_bytes(target / f.first, f.second, w)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "create: the checkout file " + f.first + " would not write (" + w + ")", kHintReadDoor);
    }
  }

  // The registry entry, on the same atomic road add() takes.
  Project pr;
  pr.id = id;
  pr.name = trim(name);
  pr.dir = target;
  rows.push_back(pr);
  if (!atomic_write_bytes(paths_.registry, registry_dump(rows), why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  projects_ = rows;
  fleet::Result ok;
  ok.detail = id;
  return ok;
}

// ---------------------------------------------------------------------------
// The commit door (phase D1f): the whole worktree becomes one commit on HEAD's
// branch. This studio keeps no index, so there is no staging to honor — what
// stands in the worktree is what commits, and the door says so in its own
// words when it refuses (bare: no worktree; detached HEAD: no branch to move).
// ---------------------------------------------------------------------------
fleet::Result Store::commit(const std::string& id, const std::string& message) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  if (trim(message).empty()) {
    return fleet::Result::fail(
        Code::BadArgs,
        "the commit ask carries no message; a commit without words is a commit "
        "nobody can read back",
        "POST /api/project/commit?id=<id> with {\"message\": \"...\"}");
  }
  if (L.bare) {
    return fleet::Result::fail(
        Code::CapabilityUnavailable,
        "the project " + id + " is bare and has no worktree to commit from",
        "a commit records a worktree; this repository keeps nothing but its objects");
  }
  gc::Repository repo(L.gitdir);
  if (!repo.isHeadSymref()) {
    return fleet::Result::fail(
        Code::CapabilityUnavailable,
        "HEAD of project " + id +
            " is detached; the commit door moves a branch, "
            "not a detached head",
        "point HEAD at a branch first — the log and branch doors name what stands");
  }
  std::string target;
  if (!repo.headTarget(target)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the HEAD of project " + id + " answers no branch target",
                               kHintReadDoor);
  }
  // HEAD's own story: unborn (a root commit is coming) or born (CAS on its oid).
  const HeadFacts H = head_facts(L.gitdir);
  gc::ObjectId expected; // born: HEAD's oid. Unborn stays default here; the
                         // ref update below substitutes the engaged 40-zeros
                         // NULL expectation (an empty oid is invalid to Phase A).
  if (!H.unborn && !repo.readHead(expected)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the commit of project " + id + " stopped: HEAD does not read",
                               kHintReadDoor);
  }

  std::map<std::string, std::string> work;
  WalkState st;
  std::string why;
  if (!list_worktree(L.worktree, L.gitdir, work, st, why)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the worktree of project " + id + " does not read: " + why,
                               kHintReadDoor);
  }
  if (st.truncated || st.too_big) {
    return fleet::Result::fail(
        Code::BadArgs,
        "the commit stopped at the walk bound (" + std::to_string(kMaxWalkFiles) +
            " files) or skipped an unreadable one; it will not commit from a partial walk",
        "empty or trim the worktree, then commit again");
  }

  // Every file becomes a blob, then the flat list is stitched into nested
  // trees — the shape git stores, built from what stands. Deepest dirs first,
  // so a parent always finds its children's oids already written.
  const std::string objects = (L.gitdir + "/objects");
  std::map<std::string, std::vector<gc::TreeEntry>> blobs_by_dir;
  std::map<std::string, std::set<std::string>> child_dirs; // parent dir -> child names
  for (const auto& kv : work) {
    const std::size_t slash = kv.first.rfind('/');
    const std::string dir =
        (slash == std::string::npos) ? std::string() : kv.first.substr(0, slash);
    const std::string name = (slash == std::string::npos) ? kv.first : kv.first.substr(slash + 1);
    // The walk's map holds blob OIDs (dirty_of compares them against HEAD's
    // tree); the commit needs the BYTES. Read each file back, prove the
    // walk's oid still stands over it — the worktree did not move under the
    // commit between walk and write — and write the bytes as the blob.
    std::string bytes, rwhy;
    if (!read_file_bytes(L.worktree / kv.first, bytes, rwhy)) {
      return fleet::Result::fail(
          Code::StoreRejected,
          "the commit stopped: " + kv.first + " would not read back (" + rwhy + ")", kHintReadDoor);
    }
    if (bytes.size() > kMaxFileBytes) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the commit stopped: " + kv.first + " is past the read cap (" +
                                     std::to_string(kMaxFileBytes) +
                                     " bytes); it will not be carried",
                                 "shrink or remove the file, then commit again");
    }
    const std::optional<std::string> again = hash_blob_hex(bytes);
    if (!again.has_value() || *again != kv.second) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit stopped: the worktree moved under " + kv.first +
                                     " between the walk and the write; ask again on a still tree",
                                 kHintReadDoor);
    }
    gc::ObjectId oid;
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Blob, bytes, oid, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the blob of " + kv.first + " would not write (" + why + ")",
                                 kHintReadDoor);
    }
    blobs_by_dir[dir].push_back(gc::TreeEntry{"100644", name, oid});
    // register every ancestor: parent -> child name
    std::string parent;
    std::size_t at = 0;
    while (at <= dir.size()) {
      const std::size_t next = dir.find('/', at);
      const std::string seg =
          dir.substr(at, next == std::string::npos ? std::string::npos : next - at);
      if (!seg.empty())
        child_dirs[parent].insert(seg);
      parent = parent.empty() ? seg : parent + "/" + seg;
      if (next == std::string::npos)
        break;
      at = next + 1;
    }
  }

  std::set<std::string> all_dirs;
  all_dirs.insert("");
  for (const auto& kv : blobs_by_dir)
    all_dirs.insert(kv.first);
  for (const auto& kv : child_dirs) {
    all_dirs.insert(kv.first);
    for (const std::string& child : kv.second) {
      all_dirs.insert(kv.first.empty() ? child : kv.first + "/" + child);
    }
  }
  std::vector<std::string> dirs(all_dirs.begin(), all_dirs.end());
  // Deepest first. Depth is the slash count MINUS one for the root: the root's
  // direct children carry no slash either, and a tie at the top would let the
  // root be stitched before the directories it names — the commit refused
  // whole worktrees whose first directory stood at the root.
  const auto depth = [](const std::string& p) {
    return static_cast<int>(std::count(p.begin(), p.end(), '/')) - (p.empty() ? 1 : 0);
  };
  std::stable_sort(dirs.begin(), dirs.end(),
                   [&](const std::string& a, const std::string& b) { return depth(a) > depth(b); });
  std::map<std::string, gc::ObjectId> dir_oid;
  for (const std::string& d : dirs) { // deepest first; "" (the root) comes last
    std::vector<gc::TreeEntry> entries;
    const auto it = blobs_by_dir.find(d);
    if (it != blobs_by_dir.end()) {
      entries.insert(entries.end(), it->second.begin(), it->second.end());
    }
    const auto kids = child_dirs.find(d);
    if (kids != child_dirs.end()) {
      for (const std::string& child : kids->second) {
        const auto sub = dir_oid.find(d.empty() ? child : d + "/" + child);
        if (sub == dir_oid.end() || sub->second.is_null()) {
          return fleet::Result::fail(Code::StoreRejected,
                                     "the commit of project " + id + " stopped: the directory " +
                                         (d.empty() ? std::string("the root") : d) +
                                         " would not write: its child " +
                                         (d.empty() ? child : d + "/" + child) + " has no tree yet",
                                     kHintReadDoor);
        }
        entries.push_back(gc::TreeEntry{"40000", child, sub->second});
      }
    }
    std::sort(entries.begin(), entries.end(), [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
      return gc::treeEntryCompare(a, b) < 0;
    });
    gc::TreeObject t;
    t.entries = entries;
    std::string content;
    if (!gc::treeSerialize(t, content, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id +
                                     " stopped: a tree would not serialize (" + why + ")",
                                 kHintReadDoor);
    }
    gc::ObjectId oid;
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Tree, content, oid, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id +
                                     " stopped: a tree would not write (" + why + ")",
                                 kHintReadDoor);
    }
    dir_oid[d] = oid;
  }
  const auto root = dir_oid.find("");
  if (root == dir_oid.end() || root->second.is_null()) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the commit of project " + id + " stopped: the root tree is gone",
                               kHintReadDoor);
  }

  gc::CommitObject com;
  com.tree = root->second;
  if (!H.unborn)
    com.parents.push_back(expected);
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
  com.author = {"Fleet Studio", "studio@fleet.local", now, "+0000"};
  com.committer = com.author;
  com.message = message;
  gc::ObjectId commit_oid;
  {
    std::string content;
    if (!gc::commitSerialize(com, content, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit would not serialize (" + why + ")", kHintReadDoor);
    }
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Commit, content, commit_oid, why)) {
      return fleet::Result::fail(Code::StoreRejected, "the commit would not write (" + why + ")",
                                 kHintReadDoor);
    }
  }
  {
    gc::RefUpdate u;
    u.name = target;
    u.newOid = commit_oid;
    u.expectedOldOid = H.unborn ? gc::ObjectId(std::string(40, '0')) : expected;
    // unborn: the engaged 40-zeros NULL says "the ref must NOT stand" — the
    // empty oid would be refused as invalid (the stash FIX note names the trap).
    if (!repo.commitRefs({u})) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id + " stopped: the ref move to " +
                                     target + " was refused (the branch moved under us?)",
                                 kHintReadDoor);
    }
    gc::ReflogEntry le;
    le.oldOid = H.unborn ? std::string(40, '0') : expected.to_hex();
    le.newOid = commit_oid.to_hex();
    le.who = "Fleet Studio <studio@fleet.local>";
    le.when = std::to_string(now) + " +0000";
    le.msg = "commit";
    repo.reflogAppend(target, le);
  }
  fleet::Result ok;
  ok.detail = commit_oid.to_hex();
  return ok;
}

// The branch road of the save (SPEC.md#branch-trees, tree-birth): the commit
// lands the branch's tree and moves that branch's ref; HEAD never moves. The
// middle mirrors the HEAD door's commit road above — walk, blobs, trees, the
// commit object, the ref move — kept side by side by law until a third road
// appears, at which point the middle extracts to one place.
fleet::Result Store::commit_branch(const std::string& id, const std::string& message,
                                   const std::string& branch) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  if (trim(message).empty()) {
    return fleet::Result::fail(
        Code::BadArgs,
        "the commit ask carries no message; a commit without words is a commit "
        "nobody can read back",
        "POST /api/project/commit?id=<id> with {\"message\": \"...\"}");
  }
  std::string bwhy;
  if (!tree_branch_name_ok(branch, bwhy))
    return fleet::Result::fail(Code::BadArgs, bwhy, kHintTreeDoor);
  // The per-tree lock: the write against the commit never interleave on one tree.
  const std::unique_lock<std::mutex> lock = g_tree_locks.acquire(id, branch);
  const HeadFacts H = head_facts(L.gitdir);
  fs::path tree_dir;
  fleet::Result ensured = branch_tree_dir(L, branch, H.branch, tree_dir);
  if (!ensured.ok())
    return ensured;

  // The branch's own ref is the parent; HEAD never moves on this road.
  gc::Repository repo(L.gitdir);
  gc::ObjectId parent;
  const bool unborn = repo.resolveRef("refs/heads/" + branch, parent) != gc::RefStatus::Ok;

  std::map<std::string, std::string> work;
  WalkState st;
  std::string why;
  if (!list_worktree(tree_dir, L.gitdir, work, st, why)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree of project " + id + " does not read: " + why,
                               kHintReadDoor);
  }
  if (st.truncated || st.too_big) {
    return fleet::Result::fail(
        Code::BadArgs,
        "the commit stopped at the walk bound (" + std::to_string(kMaxWalkFiles) +
            " files) or skipped an unreadable one; it will not commit from a partial walk",
        "empty or trim the tree, then commit again");
  }

  // Every file becomes a blob, then the flat list is stitched into nested
  // trees — the shape git stores, built from what stands. Deepest dirs first,
  // so a parent always finds its children's oids already written.
  const std::string objects = (L.gitdir + "/objects");
  std::map<std::string, std::vector<gc::TreeEntry>> blobs_by_dir;
  std::map<std::string, std::set<std::string>> child_dirs;
  for (const auto& kv : work) {
    const std::size_t slash = kv.first.rfind('/');
    const std::string dir =
        (slash == std::string::npos) ? std::string() : kv.first.substr(0, slash);
    const std::string name = (slash == std::string::npos) ? kv.first : kv.first.substr(slash + 1);
    // The walk's map holds blob OIDs; the commit needs the BYTES. Read each
    // file back and prove the walk's oid still stands over it.
    std::string bytes, rwhy;
    if (!read_file_bytes(tree_dir / kv.first, bytes, rwhy)) {
      return fleet::Result::fail(
          Code::StoreRejected,
          "the commit stopped: " + kv.first + " would not read back (" + rwhy + ")", kHintReadDoor);
    }
    if (bytes.size() > kMaxFileBytes) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the commit stopped: " + kv.first + " is past the read cap (" +
              std::to_string(kMaxFileBytes) +
              " bytes); it will not be carried",
          "shrink or remove the file, then commit again");
    }
    const std::optional<std::string> again = hash_blob_hex(bytes);
    if (!again.has_value() || *again != kv.second) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit stopped: the tree moved under " + kv.first +
                                     " between the walk and the write; ask again on a still tree",
                                 kHintReadDoor);
    }
    gc::ObjectId oid;
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Blob, bytes, oid, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the blob of " + kv.first + " would not write (" + why + ")",
                                 kHintReadDoor);
    }
    blobs_by_dir[dir].push_back(gc::TreeEntry{"100644", name, oid});
    // register every ancestor: parent -> child name
    std::string parent_dir;
    std::size_t at = 0;
    while (at <= dir.size()) {
      const std::size_t next = dir.find('/', at);
      const std::string seg =
          dir.substr(at, next == std::string::npos ? std::string::npos : next - at);
      if (!seg.empty())
        child_dirs[parent_dir].insert(seg);
      parent_dir = parent_dir.empty() ? seg : parent_dir + "/" + seg;
      if (next == std::string::npos)
        break;
      at = next + 1;
    }
  }

  std::set<std::string> all_dirs;
  all_dirs.insert("");
  for (const auto& kv : blobs_by_dir)
    all_dirs.insert(kv.first);
  for (const auto& kv : child_dirs) {
    all_dirs.insert(kv.first);
    for (const std::string& child : kv.second) {
      all_dirs.insert(kv.first.empty() ? child : kv.first + "/" + child);
    }
  }
  std::vector<std::string> dirs(all_dirs.begin(), all_dirs.end());
  const auto depth = [](const std::string& p) {
    return static_cast<int>(std::count(p.begin(), p.end(), '/')) - (p.empty() ? 1 : 0);
  };
  std::stable_sort(dirs.begin(), dirs.end(),
                   [&](const std::string& a, const std::string& b) { return depth(a) > depth(b); });
  std::map<std::string, gc::ObjectId> dir_oid;
  for (const std::string& d : dirs) { // deepest first; "" (the root) comes last
    std::vector<gc::TreeEntry> entries;
    const auto it = blobs_by_dir.find(d);
    if (it != blobs_by_dir.end()) {
      entries.insert(entries.end(), it->second.begin(), it->second.end());
    }
    const auto kids = child_dirs.find(d);
    if (kids != child_dirs.end()) {
      for (const std::string& child : kids->second) {
        const auto sub = dir_oid.find(d.empty() ? child : d + "/" + child);
        if (sub == dir_oid.end() || sub->second.is_null()) {
          return fleet::Result::fail(Code::StoreRejected,
                                     "the commit of project " + id + " stopped: the directory " +
                                         (d.empty() ? std::string("the root") : d) +
                                         " would not write: its child " +
                                         (d.empty() ? child : d + "/" + child) + " has no tree yet",
                                     kHintReadDoor);
        }
        entries.push_back(gc::TreeEntry{"40000", child, sub->second});
      }
    }
    std::sort(entries.begin(), entries.end(), [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
      return gc::treeEntryCompare(a, b) < 0;
    });
    gc::TreeObject t;
    t.entries = entries;
    std::string content;
    if (!gc::treeSerialize(t, content, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id +
                                     " stopped: a tree would not serialize (" + why + ")",
                                 kHintReadDoor);
    }
    gc::ObjectId oid;
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Tree, content, oid, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id +
                                     " stopped: a tree would not write (" + why + ")",
                                 kHintReadDoor);
    }
    dir_oid[d] = oid;
  }
  const auto root = dir_oid.find("");
  if (root == dir_oid.end() || root->second.is_null()) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the commit of project " + id + " stopped: the root tree is gone",
                               kHintReadDoor);
  }

  gc::CommitObject com;
  com.tree = root->second;
  if (!unborn)
    com.parents.push_back(parent);
  const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
  com.author = {"Fleet Studio", "studio@fleet.local", now, "+0000"};
  com.committer = com.author;
  com.message = message;
  gc::ObjectId commit_oid;
  {
    std::string content;
    if (!gc::commitSerialize(com, content, why)) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit would not serialize (" + why + ")", kHintReadDoor);
    }
    if (!gc::looseObjectWrite(objects, gc::ObjectKind::Commit, content, commit_oid, why)) {
      return fleet::Result::fail(Code::StoreRejected, "the commit would not write (" + why + ")",
                                 kHintReadDoor);
    }
  }
  {
    const std::string ref_name = "refs/heads/" + branch;
    gc::RefUpdate u;
    u.name = ref_name;
    u.newOid = commit_oid;
    u.expectedOldOid = unborn ? gc::ObjectId(std::string(40, '0')) : parent;
    if (!repo.commitRefs({u})) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "the commit of project " + id + " stopped: the ref move to " +
                                     ref_name + " was refused (the branch moved under us?)",
                                 kHintReadDoor);
    }
    gc::ReflogEntry le;
    le.oldOid = unborn ? std::string(40, '0') : parent.to_hex();
    le.newOid = commit_oid.to_hex();
    le.who = "Fleet Studio <studio@fleet.local>";
    le.when = std::to_string(now) + " +0000";
    le.msg = "commit";
    repo.reflogAppend(ref_name, le);
  }
  fleet::Result ok;
  ok.detail = commit_oid.to_hex();
  return ok;
}

// ---------------------------------------------------------------------------
// The studio meta (phase D1g, spec §5.3): the project's own checklist of what
// it PLANS to carry, kept as meta.json beside the repository — untracked by
// git on purpose, since it is the studio's note ABOUT the project, not the
// project's content. Corruption is stated, never papered over.
// ---------------------------------------------------------------------------
namespace {

// The shape law: {"planned":[{"text": non-empty string, "done": bool}, ...]}.
bool meta_shape_ok(const Json& body, std::string& why) {
  const Json* pl = body.find("planned");
  if (pl == nullptr || !pl->is_array()) {
    why = "the meta body carries no \"planned\" array";
    return false;
  }
  for (const Json& item : pl->as_array()) {
    const Json* t = item.find("text");
    const Json* d = item.find("done");
    if (t == nullptr || !t->is_string() || trim(t->as_string()).empty()) {
      why = "every planned item needs a non-empty \"text\" string";
      return false;
    }
    if (d == nullptr || !d->is_bool()) {
      why = "every planned item needs a \"done\" true or false";
      return false;
    }
  }
  return true;
}

} // namespace

Json Store::meta_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const fs::path file = p->dir / "meta.json";
  std::error_code ec;
  if (!fs::exists(file, ec)) {
    return Json::make_object(std::vector<Json::Pair>{
        {"planned", Json::make_array({})},
        {"words",
         Json::make_string(
             "no meta.json stands in the project yet; the POST door writes the first one")}});
  }
  std::string text, why;
  if (!read_file_bytes(file, text, why)) {
    return refused(fleet::Result::fail(Code::StoreRejected,
                                       "the meta of project " + id + " does not read: " + why,
                                       kHintReadDoor),
                   err);
  }
  Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    return refused(
        fleet::Result::fail(Code::StoreRejected,
                            "the meta.json of project " + id + " does not parse: " + pe.message,
                            kHintReadDoor),
        err);
  }
  if (!parsed->is_object()) {
    return refused(fleet::Result::fail(Code::StoreRejected,
                                       "the meta.json of project " + id + " is not an object",
                                       kHintReadDoor),
                   err);
  }
  std::string shape_why;
  if (!meta_shape_ok(*parsed, shape_why)) {
    return refused(
        fleet::Result::fail(Code::StoreRejected,
                            "the meta.json of project " + id + " is corrupt: " + shape_why,
                            kHintReadDoor),
        err);
  }
  return *parsed;
}

fleet::Result Store::meta_write(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  if (!body.is_object()) {
    return fleet::Result::fail(Code::BadArgs, "the meta ask is not an object",
                               "send the shape /api/project/meta answers");
  }
  for (const Json::Pair& kv : body.members()) {
    if (kv.key == "planned")
      continue;
    return fleet::Result::fail(Code::BadArgs,
                               "the meta ask carries a key (" + kv.key +
                                   ") this door does not read; it reads planned",
                               "send the shape /api/project/meta answers");
  }
  std::string why;
  if (!meta_shape_ok(body, why)) {
    return fleet::Result::fail(Code::BadArgs, "the meta ask: " + why,
                               "send the shape /api/project/meta answers");
  }
  const Json* pl = body.find("planned");
  const std::string text = body.dump() + "\n";
  if (!atomic_write_bytes(p->dir / "meta.json", text, why)) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the meta of project " + id + " would not write: " + why,
                               kHintReadDoor);
  }
  fleet::Result ok;
  ok.detail = "wrote " + std::to_string(pl->as_array().size()) + " planned item(s)";
  return ok;
}

fleet::Result
Store::forget(const std::string& id) { // the REGISTRY entry only; the disk is never touched
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  const std::size_t before = rows.size();
  rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Project& p) { return p.id == id; }),
             rows.end());
  if (rows.size() == before) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "no project carries the id " + id + "; there is nothing to forget",
                               kHintUnknownId);
  }
  if (!atomic_write_bytes(paths_.registry, registry_dump(rows), why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  projects_ = rows;
  fleet::Result ok;
  ok.detail = id;
  return ok;
}

// ---------------------------------------------------------------------------
// The relative-path law (stated at :6460 below, syntactic half): five illegal
// facts, each its own words, in the most-specific-first order imagesvc keeps.
// Illegal and absent are different facts, and "absent" is never judged here —
// the read that follows states it with its own sentence.
// ---------------------------------------------------------------------------
fleet::Result Store::resolve_rel(const std::string& id, const std::string& rel,
                                 fs::path& out) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;

  if (rel.find('\0') != std::string::npos) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the path carries a NUL byte; no file is named by bytes a path "
                               "cannot carry",
                               kHintFileDoor);
  }
  if (rel.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the path is empty: it names no file",
                               kHintFileDoor);
  }
  if (rel.front() == '/' || rel.front() == '\\') {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the path " + rel +
            " starts at a separator; a repo-relative path starts inside the project",
        kHintFileDoor);
  }
  if (rel.size() >= 2u && std::isalpha(static_cast<unsigned char>(rel[0])) && rel[1] == ':') {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the path " + rel +
                                   " carries a drive letter; no door crosses volumes from the wire",
                               kHintFileDoor);
  }
  {
    std::size_t pos = 0;
    for (;;) {
      const std::size_t next = rel.find_first_of("/\\", pos);
      const std::string seg =
          rel.substr(pos, (next == std::string::npos) ? std::string::npos : next - pos);
      if (seg == "..") {
        return fleet::Result::fail(
            fleet::Code::BadArgs,
            "the path " + rel + " steps out of the project with a '..' segment", kHintFileDoor);
      }
      if (next == std::string::npos)
        break;
      pos = next + 1;
    }
  }
  const fs::path base = p->dir.lexically_normal();
  const fs::path joined = (p->dir / rel).lexically_normal();
  const std::string bs = base.string(), js = joined.string();
  bool inside = (js == bs);
  if (!inside && js.size() > bs.size() && js.rfind(bs, 0) == 0) {
    inside =
        (bs.back() == '/' || bs.back() == '\\') || js[bs.size()] == '/' || js[bs.size()] == '\\';
  }
  if (!inside) {
    // the join escaped after normalization — the sixth distinct fact
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the path " + rel +
            " resolves outside the project directory once normalized; it is refused",
        kHintFileDoor);
  }
  // The check is lexical (imagesvc's law keeps the same shape): a symlink that
  // escapes the project is the operator's filesystem, not a wire path, and the
  // door names it here so nobody mistakes the law for a sandbox.
  out = joined;
  return fleet::Result::success();
}

// ---------------------------------------------------------------------------
// branch door.
// ---------------------------------------------------------------------------
fleet::Result Store::branch_op(const std::string& id, const Json& body) {
  if (const std::optional<std::string> f = smuggled_field(body)) {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the branch door refuses the field \"" + *f +
            "\": the project registry is operator-side; "
            "no door adds projects. No door takes a filesystem path from the wire",
        kHintBranchDoor);
  }
  const Json* jv = body.find("verb");
  const std::string verb = (jv != nullptr && jv->is_string()) ? trim(jv->as_string()) : "";
  const Json* jn = body.find("name");
  const std::string name = (jn != nullptr && jn->is_string()) ? trim(jn->as_string()) : "";
  const Json* jf = body.find("from");
  const std::string from = (jf != nullptr && jf->is_string()) ? trim(jf->as_string()) : "";

  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);

  gc::Repository r(L.gitdir);
  auto check_name = [&](const std::string& n) -> fleet::Result {
    if (n.empty()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "the branch door needs a name in the body",
                                 kHintBranchDoor);
    }
    if (n.rfind("refs/", 0) == 0) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the branch door adds refs/heads/ itself; name the branch, not the full ref (" + n + ")",
          kHintBranchDoor);
    }
    if (!gc::isValidRefName("refs/heads/" + n)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the name " + n + " is not a name git would carry as a branch",
                                 kHintBranchDoor);
    }
    return fleet::Result::success();
  };

  if (verb == "create") {
    if (const fleet::Result v = check_name(name); !v.ok())
      return v;
    const std::string full = "refs/heads/" + name;
    gc::ObjectId at;
    if (!from.empty()) {
      if (!gc::isValidRefName("refs/heads/" + from)) {
        return fleet::Result::fail(
            fleet::Code::BadArgs, "the name " + from + " is not a name git would carry as a branch",
            kHintBranchDoor);
      }
      if (r.resolveRef("refs/heads/" + from, at) != gc::RefStatus::Ok) {
        return fleet::Result::fail(
            fleet::Code::BadArgs,
            "the branch " + from + " does not stand; the new branch has no start", kHintBranchDoor);
      }
    } else {
      if (!r.readHead(at)) {
        const HeadFacts H = head_facts(L.gitdir);
        return fleet::Result::fail(
            fleet::Code::CapabilityUnavailable,
            "the branch " + name + " cannot be created: " +
                (H.words.empty() ? std::string("HEAD does not answer; nothing stands to point at")
                                 : "nothing stands to point at (" + H.words + ")"),
            kHintBranchDoor);
      }
    }
    gc::ObjectId exists;
    if (r.resolveRef(full, exists) == gc::RefStatus::Ok) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the branch " + name + " already stands; the door will not move it",
          "rename or delete is what the door answers for a branch that exists");
    }
    if (!gc::isValidRefName(full)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the name " + name + " is not a name git would carry as a branch",
                                 kHintBranchDoor);
    }
    if (!r.writeLooseRef(full, at)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the ref " + full + " was not written",
                                 kHintBranchDoor);
    }
    fleet::Result ok;
    ok.detail = name;
    return ok;
  }
  if (verb == "delete") {
    if (const fleet::Result v = check_name(name); !v.ok())
      return v;
    const std::string full = "refs/heads/" + name;
    std::string head_target;
    if (r.isHeadSymref() && r.headTarget(head_target) && head_target == full) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the branch door will not delete the branch you stand on: " + name +
              " is where HEAD points",
          "move HEAD with the branch door's create and a checkout the operator makes, then delete");
    }
    gc::ObjectId stands_at; // resolveRef answers through a real lvalue, never a temporary
    if (r.resolveRef(full, stands_at) != gc::RefStatus::Ok) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the branch " + name + " does not stand in project " + id,
                                 kHintBranchDoor);
    }
    if (!r.deleteLooseRef(full)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the ref " + full + " was not removed",
                                 kHintBranchDoor);
    }
    fleet::Result ok;
    ok.detail = name;
    return ok;
  }
  if (verb == "rename") {
    if (const fleet::Result v = check_name(from); !v.ok())
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the rename takes both names: \"from\" is what it is, \"name\" what "
          "it becomes — " +
              from + " is not a branch name",
          kHintBranchDoor);
    if (const fleet::Result v = check_name(name); !v.ok())
      return v;
    const std::string full_from = "refs/heads/" + from, full_to = "refs/heads/" + name;
    gc::ObjectId at;
    if (r.resolveRef(full_from, at) != gc::RefStatus::Ok) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the branch " + from + " does not stand; there is nothing to rename", kHintBranchDoor);
    }
    gc::ObjectId t;
    if (r.resolveRef(full_to, t) == gc::RefStatus::Ok) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the branch " + name +
                                     " already stands; the door will not overwrite it",
                                 kHintBranchDoor);
    }
    std::vector<gc::RefUpdate> ups;
    ups.push_back(gc::RefUpdate{full_to, at, std::nullopt});
    if (!r.commitRefs(ups)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the renamed ref was not written",
                                 kHintBranchDoor);
    }
    if (!r.deleteLooseRef(full_from)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "the new branch " + name + " stands but the old " + from +
              " would not leave: the rename is half done",
          "finish it by hand and tell no one it is atomic — the door says what happened");
    }
    fleet::Result ok;
    ok.detail = from + " -> " + name;
    return ok;
  }
  return fleet::Result::fail(fleet::Code::BadArgs,
                             "the branch door answers create, rename and delete; the verb \"" +
                                 verb + "\" is none of them",
                             kHintBranchDoor);
}

// ---------------------------------------------------------------------------
// stash door.
// ---------------------------------------------------------------------------
// DELETED by the 2026-12-04 fix, reasoning kept at the site: a drafted
// `build_worktree_tree` helper once lived here carrying its own `/* replaced
// below */` marker and never had a caller — the stash door builds its trees
// with the `write_tree_covering` lambda inside stash_op below, which is the
// single tree-builder in this TU. Two builders would be two chances to drift;
// the orphan went, and the compiler no longer warns about a function nothing
// calls.

fleet::Result Store::stash_op(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  if (L.bare) {
    return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                               "the stash door needs a worktree; project " + id +
                                   " is bare and has none",
                               "a bare repository holds no working files to stash; this door "
                               "answers for checked-out projects");
  }

  if (const std::optional<std::string> f = smuggled_field(body)) {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the stash door refuses the field \"" + *f +
            "\": the project registry is operator-side; "
            "no door adds projects. No door takes a filesystem path from the wire",
        kHintStashDoor);
  }
  const Json* jv = body.find("verb");
  const std::string verb = (jv != nullptr && jv->is_string()) ? trim(jv->as_string()) : "";

  gc::Repository r(L.gitdir);
  const HeadFacts H = head_facts(L.gitdir);

  if (verb == "list") {
    std::vector<gc::ReflogEntry> log;
    std::string out;
    std::size_t i = 0;
    if (r.reflogRead("refs/stash", log)) {
      for (auto it = log.rbegin(); it != log.rend(); ++it, ++i) {
        out += "stash@{" + std::to_string(i) + "}: " + it->msg + "\n";
      }
    }
    if (out.empty())
      out = "the stash is empty — a stated fact, not a silence";
    fleet::Result ok;
    ok.detail = out;
    return ok;
  }

  if (verb == "push") {
    gc::ObjectId head_oid;
    if (!r.readHead(head_oid)) {
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "nothing to stash: " + (H.words.empty() ? std::string("HEAD does not answer") : H.words),
          kHintStashDoor);
    }
    const DirtyAnswer D = dirty_of(L, H);
    if (!D.stated) {
      return fleet::Result::fail(fleet::Code::StoreRejected, D.words, kHintStashDoor);
    }
    if (!D.dirty) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the worktree is clean; there is nothing to stash", kHintStashDoor);
    }
    // Worktree listing -> blobs -> trees (bottom-up) -> commit -> refs/stash + reflog.
    std::map<std::string, std::string> files;
    WalkState st;
    std::string why;
    if (!list_worktree(L.worktree, L.gitdir, files, st, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash read failed: " + why,
                                 kHintStashDoor);
    }
    if (st.truncated || st.too_big) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the stash door will not store a partial walk of the worktree",
                                 kHintStashDoor);
    }
    auto write_tree_covering = [&](const std::vector<std::string>& paths,
                                   const std::string& suffix) -> std::optional<std::string> {
      (void)suffix;
      std::map<std::string, std::string> dir_hex;
      // group paths by parent; recursion over the path set
      std::set<std::string> dirs;
      for (const std::string& path : paths) {
        std::size_t pos = path.find('/');
        while (pos != std::string::npos) {
          dirs.insert(path.substr(0, pos));
          pos = path.find('/', pos + 1);
        }
      }
      std::vector<std::string> ordered(dirs.rbegin(), dirs.rend());
      std::sort(ordered.begin(), ordered.end(), [](const std::string& a, const std::string& b) {
        const std::size_t da = std::count(a.begin(), a.end(), '/');
        const std::size_t db = std::count(b.begin(), b.end(), '/');
        if (da != db)
          return da > db;
        return a > b;
      });
      auto entries_for = [&](const std::string& dir) {
        std::vector<gc::TreeEntry> entries;
        std::set<std::string> seen;
        const std::string pref = dir.empty() ? "" : dir + "/";
        for (const std::string& path : paths) {
          if (!dir.empty() && path.rfind(pref, 0) != 0)
            continue;
          const std::string rest = path.substr(pref.size());
          const std::size_t slash = rest.find('/');
          const std::string seg = rest.substr(0, slash);
          if (seen.count(seg))
            continue;
          seen.insert(seg);
          gc::TreeEntry e;
          e.name = seg;
          if (slash == std::string::npos) {
            e.mode = "100644";
            e.id = gc::ObjectId(files[path]);
          } else {
            e.mode = "40000";
            e.id = gc::ObjectId(dir_hex[pref + seg]);
          }
          entries.push_back(e);
        }
        // FIX (2026-12-04): std::sort wants a strict-weak-ordering bool;
        // gc::treeEntryCompare answers three-way (-1/0/+1), and raw it reports
        // BOTH a<b and b<a for any pair — even an already-sorted two-entry tree
        // landed swapped, and treeSerialize's order guard (objects.cpp:1496-1502)
        // refused the stash door's own tree: "a tree is not kept in the order git
        // keeps it". LAW: an int-returning comparator in std::sort is UB — every
        // unequal pair compares less; production precedent merge.cpp:690 and
        // :1012 both wrap with `< 0`. Never pass the three-way comparator raw.
        std::sort(entries.begin(), entries.end(),
                  [](const gc::TreeEntry& a, const gc::TreeEntry& b) {
                    return gc::treeEntryCompare(a, b) < 0;
                  });
        return entries;
      };
      for (const std::string& d : ordered) {
        gc::TreeObject t;
        t.entries = entries_for(d);
        std::string content;
        if (!gc::treeSerialize(t, content, why))
          return std::nullopt;
        gc::ObjectId id;
        if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Tree, content, id, why))
          return std::nullopt;
        dir_hex[d] = id.to_hex();
      }
      // root
      gc::TreeObject root;
      root.entries = entries_for("");
      std::string content;
      if (!gc::treeSerialize(root, content, why))
        return std::nullopt;
      gc::ObjectId id;
      if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Tree, content, id, why))
        return std::nullopt;
      return id.to_hex();
    };
    std::vector<std::string> paths;
    paths.reserve(files.size());
    for (const auto& kv : files)
      paths.push_back(kv.first);
    // FIX (2026-12-04; found by a journey pop, located by a probe
    // of the walk): the worktree walk HASHES bytes and writes nothing
    // (`hash_blob_hex` into the files map, no object emitted) — push then built
    // trees and a commit over blob ids that only existed if the file was
    // ALREADY in the store. A worktree-only file's stash was a silently-broken
    // record: 200 + "stashed <oid>" + reflog line, and the pop 500s on the
    // missing blob ("the stash blob for X does not read") — the new content
    // lived only in the worktree. Persist each listed blob HERE, in push, and
    // never in the walk helper: dirty_of and the diff door read that function,
    // and a read road that writes objects is a new disease. Re-writing an
    // existing blob is idempotent under content-addressing. INTEGRITY LAW at
    // the site: the written object must hash back to the very id the tree
    // will carry — if walk-hash and disk-disagree, the disk moved mid-walk,
    // and that is refused loudly, never stashed.
    // THE DOOR LAW (lead, 2026-12-04): a 200 means every object the record
    // names reads back — this loop is where push earns that sentence.
    // COVERAGE of that law: the POSITIVE leg is pinned end to end by the
    // journey case — pop reads every blob back BY THE ID THE TREE CARRIES
    // (`:2250`, each blob read by the id the tree carries), so "hashes to the id the record names"
    // is what its restore asserts measure on disk. The two refusals below are the DEFENSIVE legs of
    // a race no wire form can provoke (the file stops reading, or hashes differently, between the
    // walk and this loop): DEFERRED (2026-12-04) — pinning them needs a thread racing the walk,
    // not another door call.
    for (const auto& kv : files) {
      std::string bytes;
      std::string rw;
      if (!read_file_bytes(L.worktree / kv.first, bytes, rw)) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the stash could not be stored: the file " + kv.first +
                                       " does not read (" + rw + ")",
                                   kHintStashDoor);
      }
      gc::ObjectId blob_id;
      if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Blob, bytes, blob_id, why) ||
          blob_id.to_hex() != kv.second) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the stash could not be stored: the blob for " + kv.first +
                                       " does not hash to the id the walk reported",
                                   kHintStashDoor);
      }
    }
    const std::optional<std::string> tree_hex = write_tree_covering(paths, "");
    if (!tree_hex.has_value()) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the stash tree was not written: " + why, kHintStashDoor);
    }
    gc::CommitObject c;
    c.tree = gc::ObjectId(*tree_hex);
    c.parents = {head_oid};
    c.author = gc::Person{"project studio", "studio@fleet.local", now_epoch(), "+0000"};
    c.committer = c.author;
    c.message = "WIP on " + (H.branch.empty() ? std::string("detached") : H.branch) + ": " +
                head_oid.to_hex().substr(0, 7);
    std::string commit_bytes;
    if (!gc::commitSerialize(c, commit_bytes, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the stash commit does not serialize: " + why, kHintStashDoor);
    }
    gc::ObjectId stash_oid;
    if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Commit, commit_bytes,
                              stash_oid, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the stash commit was not written: " + why, kHintStashDoor);
    }
    gc::ObjectId old_stash;
    const bool had = (r.resolveRef("refs/stash", old_stash) == gc::RefStatus::Ok);
    std::vector<gc::RefUpdate> ups;
    if (had) {
      ups.push_back(gc::RefUpdate{"refs/stash", stash_oid, old_stash});
    } else {
      // FIX (2026-12-04; found by a journey pin walking the
      // success road for the first time): the expectation for a fresh ref is
      // git's NULL OID — an engaged optional holding the 40-zeros oid means
      // "the ref must not be there at all" (refs.cpp:1034-1044, force-with-
      // lease on a fresh ref). ObjectId("") is INVALID, so commitRefs refused
      // in Phase A (refs.cpp:1006-1008) and EVERY worktree project's first-
      // ever stash push answered 500 permanently. The reflog two lines down
      // already spells this same fact as 40 zeros — that inconsistency was
      // the bug's signature, and it is now gone. The trap that made it
      // writable: empty hex is NULL but not VALID (refs.h:85-86 — is_null()
      // accepts "", isValidOidHex does not); Phase A refuses, correctly.
      ups.push_back(gc::RefUpdate{"refs/stash", stash_oid, gc::ObjectId(std::string(40, '0'))});
    }
    if (!r.commitRefs(ups)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "refs/stash was not moved",
                                 kHintStashDoor);
    }
    gc::ReflogEntry entry;
    entry.oldOid = had ? old_stash.to_hex() : std::string(40, '0');
    entry.newOid = stash_oid.to_hex();
    entry.who = "project studio <studio@fleet.local>";
    entry.when = now_reflog_when();
    entry.msg = c.message;
    r.reflogAppend("refs/stash", entry); // the list is the point; a failed log says nothing on disk
    // THE MODEL, stated on the wire so the verb cannot be misread: push RECORDS the
    // worktree — nothing is deleted or rewritten — and pop WRITES IT BACK while HEAD
    // still stands where the stash was made. This is deliberately NOT git's
    // save-and-reset: a reset whose pop could be refused (head moved) would strand
    // the user's work behind a door that then refuses to open it. With
    // push-never-touches, nothing is ever stranded; the cost is that the worktree
    // stays dirty between push and pop, and the door says so.
    fleet::Result ok;
    ok.message =
        "the stash door stored the worktree of project " + id +
        " as a checkpoint; the worktree stands untouched — pop restores what this push recorded";
    ok.detail = "stashed " + stash_oid.to_hex();
    return ok;
  }

  if (verb == "pop") {
    gc::ObjectId stash_oid;
    if (r.resolveRef("refs/stash", stash_oid) != gc::RefStatus::Ok) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the stash is empty; there is nothing to pop", kHintStashDoor);
    }
    std::string why;
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", stash_oid, lo, why) ||
        lo.kind != gc::ObjectKind::Commit) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the stash commit " + stash_oid.to_hex() + " does not read",
                                 kHintStashDoor);
    }
    gc::CommitObject c;
    if (!gc::commitParse(lo.content, c, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash commit does not parse",
                                 kHintStashDoor);
    }
    gc::ObjectId head_oid;
    if (!r.readHead(head_oid) || c.parents.empty() || !(c.parents[0] == head_oid)) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the head moved since the stash stood on it: the door would overwrite work it did not "
          "record, so it writes nothing",
          "the door will not force; the three-way merge of a stash onto a moved head lands with "
          "the live-remote batch");
    }
    // Restore every path of the stash tree, and delete tracked paths it does not carry.
    std::map<std::string, std::string> stash_files;
    bool trunc = false;
    if (!flatten_tree(L.gitdir, c.tree, "", stash_files, trunc, why) || trunc) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash tree does not read whole",
                                 kHintStashDoor);
    }
    std::size_t wrote = 0;
    for (const auto& kv : stash_files) {
      gc::LooseObject blob;
      if (!read_object_any(L.gitdir + "/objects", gc::ObjectId(kv.second), blob, why)) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the stash blob for " + kv.first + " does not read",
                                   kHintStashDoor);
      }
      const fs::path target = L.worktree / fs::path(kv.first);
      std::error_code ec;
      fs::create_directories(target.parent_path(), ec);
      if (ec) {
        return fleet::Result::fail(
            fleet::Code::StoreRejected,
            "the directory for " + kv.first + " was not made: " + ec.message(), kHintStashDoor);
      }
      std::string w;
      if (!atomic_write_bytes(target, blob.content, w)) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the file " + kv.first + " was not written: " + w,
                                   kHintStashDoor);
      }
      ++wrote;
    }
    fleet::Result ok;
    ok.detail = "restored " + std::to_string(wrote) + " file(s) from " + stash_oid.to_hex();
    // Drop the entry: refs/stash back to where it stood before this stash push.
    std::vector<gc::ReflogEntry> log;
    const bool log_read = r.reflogRead("refs/stash", log);
    bool moved = true;
    if (log_read && log.size() >= 2) {
      const std::string prev = log[log.size() - 2].newOid; // entries[0] is the oldest line
      gc::ObjectId prev_oid;
      if (gc::ObjectId::parse(prev, prev_oid)) {
        std::vector<gc::RefUpdate> ups;
        ups.push_back(gc::RefUpdate{"refs/stash", prev_oid, stash_oid});
        moved = r.commitRefs(ups);
      } else {
        // The log's own previous line names an oid that will not parse. The ref cannot be moved
        // back safely, so the line stays too: list and ref remain consistent even though both are
        // stale. Leaving `moved` true here would rewrite the log against an unmoved ref — the
        // exact under-statement this gate exists to prevent, arriving through the side
        // door.
        moved = false;
      }
    } else {
      r.deleteLooseRef("refs/stash");
    }
    // THE LIST IS THE REFLOG (:1980-1987), so dropping an entry means dropping its LINE. The ref
    // moving back alone left the popped stash on the board — measured red until this
    // fix (the journey pin at test :1149), which is a stash that no longer exists being offered for
    // a second pop. gitcore gives append (refs.cpp:1020), read (:1101) and prune-to-keep (:1125);
    // there is no drop-last, so the rewrite lives here. Every surviving line goes back through
    // gc::formatReflogLine rather than splicing bytes, because the line format is gitcore's
    // (refs.h:183-186: "<old> <new> <who> <when>\t<msg>", a msg carrying tab or newline refused
    // rather than folded in) and its output already carries its own newline (refs.cpp:521-552
    // appends the line as-is) — so NO separator is added here, and an extra one would show up as
    // an empty line that parseReflogLine skips (:1112) but a byte-diffing operator would not.
    //
    // One block, one truth: commitRefs is only authoritative if its result is read. A failed ref
    // move with the log line dropped would make the list UNDER-state the stack — the same lie in
    // the other direction, so the rewrite is gated on `moved` and a failure says so out
    // loud.
    if (!moved) {
      ok.detail += " — the stash ref did not move, so its log line was left where it stood";
    } else if (log_read) {
      std::string text;
      bool shaped = true;
      for (std::size_t i = 0; i + 1 < log.size(); ++i) { // every line but the newest
        std::string line;
        if (!gc::formatReflogLine(log[i], line)) {
          shaped = false;
          break;
        }
        text += line;
      }
      std::string lw;
      const fs::path log_file = fs::path(L.gitdir) / "logs" / "refs" / "stash";
      if (!shaped || !atomic_write_bytes(log_file, text, lw)) {
        // The work WAS restored, so a 500 here would be a different lie — the files are on disk
        // and saying nothing happened would strand the operator worse than the stale line does. The
        // list is the one thing this door can no longer vouch for, so the answer names exactly
        // that.
        ok.detail +=
            " — the entry moved but the stash log did not rewrite; the list may still show "
            "an entry the stash no longer has";
      }
    } else {
      ok.detail += " — the stash log did not parse, so its entries were left exactly as they were";
    }
    return ok;
  }

  return fleet::Result::fail(fleet::Code::BadArgs,
                             "the stash door answers push, pop and list; the verb \"" + verb +
                                 "\" is none of them",
                             kHintStashDoor);
}

// ---------------------------------------------------------------------------
// patch door: unified-diff text in, whole tree or nothing out.
// ---------------------------------------------------------------------------
fleet::Result Store::apply_patch(const std::string& id, const std::string& patch, bool check_only) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  if (L.bare) {
    return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                               "the patch door needs a worktree; project " + id +
                                   " is bare and has none",
                               "a bare repository takes no working files; the patch door answers "
                               "for checked-out projects");
  }
  if (patch.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the patch is empty; there is nothing to apply", kHintPatchDoor);
  }

  // Parse: sections of "diff --git" / "--- a/x" / "+++ b/y" / "@@ -l,c +l,c @@" + body.
  struct Hunk {
    int start_a = 0, count_a = 0, start_b = 0, count_b = 0;
    std::vector<std::pair<char, std::string>> lines; // ' ', '+', '-'
    bool old_no_nl = false;                          // "\ No newline" stood after a '-' or ' ' line
    bool new_no_nl = false;                          // ... after a '+' or ' ' line
  };
  struct File {
    std::string old_path, new_path;
    std::vector<Hunk> hunks;
  };
  std::vector<File> files;
  {
    std::istringstream in(patch);
    std::string line;
    File cur;
    bool in_file = false;
    Hunk hk;
    bool have_hunk = false;
    auto close_hunk = [&]() {
      if (have_hunk) {
        cur.hunks.push_back(hk);
        hk = Hunk();
        have_hunk = false;
      }
    };
    auto close_file = [&]() {
      close_hunk();
      if (in_file) {
        files.push_back(cur);
        cur = File();
        in_file = false;
      }
    };
    auto strip_prefix = [](const std::string& s, const std::string& pre) -> std::string {
      if (s.rfind(pre, 0) == 0)
        return s.substr(pre.size());
      return s;
    };
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line.rfind("diff --git ", 0) == 0) {
        close_file();
        in_file = true; // paths come from the --- / +++ lines below
        continue;
      }
      if (line.rfind("--- ", 0) == 0) {
        if (!in_file) {
          in_file = true;
          cur = File();
        }
        std::string a = trim(line.substr(4));
        if (a != "/dev/null")
          a = strip_prefix(a, "a/");
        cur.old_path = a;
        continue;
      }
      if (line.rfind("+++ ", 0) == 0) {
        std::string b = trim(line.substr(4));
        if (b != "/dev/null")
          b = strip_prefix(b, "b/");
        cur.new_path = b;
        if (!cur.hunks.empty()) {
          // a new file header without closing hunk: shouldn't happen; keep strict
        }
        continue;
      }
      if (line.rfind("@@ ", 0) == 0) {
        close_hunk();
        // "@@ -l,c +l,c @@" or "@@ -l +l @@"
        const std::size_t sp1 = line.find(' ', 3);
        const std::size_t sp2 = line.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) {
          return fleet::Result::fail(
              fleet::Code::BadArgs,
              "the patch does not parse: an @@ header without two ranges: " + line, kHintPatchDoor);
        }
        const std::string ra = line.substr(3, sp1 - 3);
        const std::string rb = line.substr(sp1 + 1, sp2 - sp1 - 1);
        const std::size_t ca = ra.find(',');
        const std::size_t cb = rb.find(',');
        try {
          hk.start_a = std::stoi(ca == std::string::npos ? ra : ra.substr(1, ca - 1));
          hk.count_a = ca == std::string::npos ? 1 : std::stoi(ra.substr(ca + 1));
          hk.start_b = std::stoi(cb == std::string::npos ? rb : rb.substr(1, cb - 1));
          hk.count_b = cb == std::string::npos ? 1 : std::stoi(rb.substr(cb + 1));
        } catch (...) {
          return fleet::Result::fail(
              fleet::Code::BadArgs,
              "the patch does not parse: an @@ range that is not a number: " + line,
              kHintPatchDoor);
        }
        have_hunk = true;
        in_file = true;
        continue;
      }
      if (line.rfind("\\ No newline", 0) == 0) {
        if (have_hunk && !hk.lines.empty()) {
          const char k = hk.lines.back().first;
          if (k == '-' || k == ' ')
            hk.old_no_nl = true;
          if (k == '+' || k == ' ')
            hk.new_no_nl = true;
        }
        continue;
      }
      if (!line.empty() && (line[0] == ' ' || line[0] == '+' || line[0] == '-')) {
        if (!have_hunk) {
          return fleet::Result::fail(fleet::Code::BadArgs,
                                     "the patch does not parse: a body line before any @@ header",
                                     kHintPatchDoor);
        }
        hk.lines.push_back({line[0], line.substr(1)});
        continue;
      }
      if (trim(line).empty())
        continue; // blank between sections
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the patch does not parse: a line that is neither header nor body: " + line,
          kHintPatchDoor);
    }
    close_file();
  }
  bool any_hunk = false;
  for (const File& f : files) {
    if (!f.hunks.empty()) {
      any_hunk = true;
      break;
    }
  }
  if (files.empty() || !any_hunk) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the patch does not parse: it carries no hunk for any file",
                               kHintPatchDoor);
  }

  // Validate everything against the disk FIRST — a refused patch leaves the tree
  // whole, and check-only stops here (hpp:91-93, design B8).
  struct Plan {
    fs::path target;
    std::string content;
    bool remove = false;
    bool create = false;
  };
  std::vector<Plan> plans;
  for (const File& f : files) {
    const bool is_delete = (f.new_path == "/dev/null" || f.new_path.empty());
    const bool is_create = (f.old_path == "/dev/null" || f.old_path.empty());
    const std::string rel = is_delete ? f.old_path : f.new_path;
    if (rel.empty()) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the patch carries a file with neither path; it does not parse",
                                 kHintPatchDoor);
    }
    fs::path abs;
    if (const fleet::Result r = resolve_rel(id, rel, abs); !r.ok())
      return r;
    std::string old_bytes;
    std::string why;
    const bool on_disk = read_file_bytes(abs, old_bytes, why);
    if (is_create && on_disk) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the hunk creates " + rel +
                                     ", which already stands on disk; the patch does not land",
                                 kHintPatchDoor);
    }
    if (!is_create && !on_disk) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the hunk expects content in " + rel +
                                     " that is not on disk; the patch does not land",
                                 kHintPatchDoor);
    }
    if (is_delete) {
      Plan pl;
      pl.target = abs;
      pl.remove = true;
      plans.push_back(pl);
      continue;
    }
    // Apply hunks line-wise against old_bytes.
    const LineVec old_lines = split_text_lines(old_bytes);
    LineVec new_lines;
    std::size_t cursor = 0; // 0-based index into old_lines
    for (const Hunk& hk : f.hunks) {
      // Locate the hunk: exact at the stated offset, else a unique scan.
      auto hunk_matches = [&](std::size_t at) -> bool {
        std::size_t i = at;
        for (const auto& hl : hk.lines) {
          if (hl.first == '+')
            continue;
          if (i >= old_lines.size())
            return false;
          if (old_lines[i] != hl.second)
            return false;
          ++i;
        }
        return true;
      };
      std::size_t at = 0;
      if (hk.start_a > 0)
        at = static_cast<std::size_t>(hk.start_a - 1);
      if (hk.count_a == 0 && hk.start_a > 0) {
        // git's "@@ -N,0 @@" shape: no old lines are touched; the additions land
        // AFTER old line N, so the insertion point is index N, not N-1.
        ++at;
      }
      if (at > old_lines.size()) {
        // A pure insert points past the file's end; without this guard the
        // tail-copy below would build iterators past end() (found while pinning
        // the -N,0 rule; pinned by the second leg of the pure-insert case).
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   "the hunk at " + rel + " @@ -" + std::to_string(hk.start_a) +
                                       "," + std::to_string(hk.count_a) +
                                       " does not land: it points past the end of the file",
                                   kHintPatchDoor);
      }
      bool ok_at = hunk_matches(at);
      if (!ok_at) {
        std::size_t found = old_lines.size() + 1;
        std::size_t hits = 0;
        for (std::size_t i = 0; i <= old_lines.size(); ++i) {
          if (hunk_matches(i)) {
            ++hits;
            if (found > old_lines.size())
              found = i;
          }
        }
        if (hits != 1) {
          return fleet::Result::fail(fleet::Code::BadArgs,
                                     "the hunk at " + rel + " @@ -" + std::to_string(hk.start_a) +
                                         "," + std::to_string(hk.count_a) + " does not land: " +
                                         (hits == 0 ? "the context does not match"
                                                    : "the context matches in more than one place"),
                                     kHintPatchDoor);
        }
        at = found;
      }
      if (cursor > at) {
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   "the hunks of " + rel +
                                       " overlap or run backwards; the patch is refused",
                                   kHintPatchDoor);
      }
      new_lines.insert(new_lines.end(), old_lines.begin() + static_cast<std::ptrdiff_t>(cursor),
                       old_lines.begin() + static_cast<std::ptrdiff_t>(at));
      for (const auto& hl : hk.lines) {
        if (hl.first == ' ')
          new_lines.push_back(hl.second);
        if (hl.first == '+')
          new_lines.push_back(hl.second);
      }
      std::size_t consumed = 0;
      for (const auto& hl : hk.lines) {
        if (hl.first != '+')
          ++consumed;
      }
      cursor = at + consumed;
    }
    new_lines.insert(new_lines.end(), old_lines.begin() + static_cast<std::ptrdiff_t>(cursor),
                     old_lines.end());
    // The TRUE EOF rule: a carried tail keeps the old file's own terminator state;
    // only when the hunks reach the end does the last hunk's NEW-side marker
    // govern (git always states that marker when it is absent from disk).
    const bool tail_carried = (cursor < old_lines.size());
    const bool old_last_no_nl = (!old_bytes.empty() && old_bytes.back() != '\n');
    bool no_newline = false;
    if (tail_carried) {
      no_newline = old_last_no_nl;
    } else if (!f.hunks.empty()) {
      no_newline = f.hunks.back().new_no_nl;
    }
    Plan pl;
    pl.target = abs;
    pl.content = join_text_lines(new_lines, no_newline);
    pl.create = !on_disk;
    plans.push_back(pl);
  }

  if (check_only) {
    fleet::Result ok;
    ok.detail = "the patch checks: " + std::to_string(files.size()) +
                " file(s) would apply; nothing was written";
    return ok;
  }
  for (const Plan& pl : plans) {
    if (pl.remove) {
      std::error_code ec;
      fs::remove(pl.target, ec);
      if (ec) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the patch landed its writes up to the removal of " +
                                       pl.target.string() + ": " + ec.message(),
                                   "the tree is between states: the door names what happened "
                                   "rather than pretend rollback");
      }
      continue;
    }
    std::string w;
    if (!atomic_write_bytes(pl.target, pl.content, w)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "the patch was refused before this file and written through the ones named; " + w,
          "the door checked everything first; this is a disk failure mid-write, and the door says "
          "so");
    }
  }
  fleet::Result ok;
  ok.detail = "the patch landed: " + std::to_string(plans.size()) + " file(s) written";
  return ok;
}

// Does the env file carry this key? Read line-wise, the same shape the config
// doors use; a file that does not read is "no", and an empty env_file path is
// "no" too — the caller never guesses where secrets live.
bool env_has(const std::string& file, const std::string& key) {
  if (file.empty() || key.empty())
    return false;
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return false;
  std::string line;
  while (std::getline(in, line)) {
    const std::string::size_type eq = line.find('=');
    if (eq == std::string::npos)
      continue;
    if (line.substr(0, eq) == key)
      return true;
  }
  return false;
}

// The probe (SPEC.md#project-studio, remotes-green-checks): one answer per
// remote, and the answer is real. An http remote is asked for real — lsRemote,
// the advertisement read, nothing lands. An https or ssh remote names R-15:
// the transport this tree has not built yet, in the same words the fetch roads
// use, so the wait is one story told one way. The credential ref is answered
// with the secret's PRESENCE, never the secret: the env file is read, the key
// is looked for, the answer is whether it stands.
Json Store::remotes_probe_json(const std::string& id, const std::string& name, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  std::vector<ConfigLine> cfg;
  std::string why;
  if (!config_parse(fs::path(L.gitdir) / "config", cfg, why)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the config of project " + id + " does not read: " + why,
                                       kHintRemoteDoor),
                   err);
  }
  const std::vector<RemoteRow> rows = config_remotes(cfg);
  const RemoteRow* found = nullptr;
  for (const RemoteRow& rr : rows)
    if (rr.name == name) {
      found = &rr;
      break;
    }
  if (found == nullptr) {
    return refused(fleet::Result::fail(fleet::Code::BadArgs,
                                       "the project " + id + " carries no remote named " + name,
                                       kHintRemoteDoor),
                   err);
  }
  const std::string url = found->url;

  // The transport's own words, one voice with the fetch roads.
  std::string state, transport, words;
  std::vector<Json> refs;
  if (url.rfind("http://", 0) == 0) {
    transport = "http";
    ols::http::FleetHttpFetch http(kRemoteTimeoutMs);
    std::vector<gc::AdvertisedRef> advertised;
    std::string probe_words;
    if (gc::lsRemote(http, url, "", advertised, probe_words)) {
      state = "probed";
      for (const gc::AdvertisedRef& ar : advertised) {
        std::vector<Json::Pair> pairs{
            {"name", Json::make_string(ar.name)},
            {"oid", Json::make_string(ar.oid)},
        };
        if (ar.unborn)
          pairs.push_back({"unborn", Json::make_bool(true)});
        refs.push_back(Json::make_object(std::move(pairs)));
      }
      words = probe_words.empty() ? "the advertisement read clean" : probe_words;
    } else {
      state = "refused";
      words = probe_words.empty() ? "the remote gave no words" : probe_words;
    }
  } else if (url.rfind("https://", 0) == 0) {
    transport = "https";
    state = "waits-r15";
    words = "this tree carries no TLS layer: https waits on R-15, "
            "the same wait the fetch roads name";
  } else if (url.rfind("ssh://", 0) == 0 || url.rfind("git@", 0) == 0) {
    transport = "ssh";
    state = "waits-r15";
    words = "ssh waits on R-15's vendored OpenSSH pipe: "
            "this tree has no transport for it yet";
  } else {
    transport = "other";
    state = "refused";
    words = "the url is not a transport this door knows: " + url;
  }

  // The credential: the env file is read, the key looked for, the answer is
  // whether the secret stands — never the secret itself.
  std::string cred_state;
  if (found->cred.empty()) {
    cred_state = "none";
  } else if (paths_.env_file.empty()) {
    cred_state = "no-env-file";
  } else {
    cred_state = env_has(paths_.env_file.string(), "OLS_GIT_CRED_" + found->cred) ? "present" : "absent";
  }

  std::vector<Json::Pair> answer{
      {"remote", Json::make_string(found->name)},
      {"url", Json::make_string(url)},
      {"transport", Json::make_string(transport)},
      {"state", Json::make_string(state)},
      {"refs", Json::make_array(std::move(refs))},
      {"cred", Json::make_object(std::vector<Json::Pair>{
                  {"name", Json::make_string(found->cred)},
                  {"secret", Json::make_string(cred_state)},
                  {"key", Json::make_string("OLS_GIT_CRED_" + found->cred)}})},
      {"words", Json::make_string(words)},
  };
  return Json::make_object(std::move(answer));
}

// ---------------------------------------------------------------------------
// The five remote roads — remote_op (lead ruling A1: the identical-sentence
// law covers THESE four POST roads; GET /api/project/remotes is remotes_json,
// a local read pinned with its own voice).
// ---------------------------------------------------------------------------
fleet::Result Store::remote_op(const std::string& id, const std::string& verb, const Json& body) {
  if (const std::optional<std::string> f = smuggled_field(body)) {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the remote door refuses the field \"" + *f +
            "\": the project registry is operator-side; "
            "no door adds projects. No door takes a filesystem path from the wire",
        kHintRemoteDoor);
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal; // the id is refused BEFORE any socket ask (pinned)
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);

  const Json* jn = body.find("name");
  const std::string name = (jn != nullptr && jn->is_string()) ? trim(jn->as_string()) : "";
  const Json* ju = body.find("url");
  const std::string url = (ju != nullptr && ju->is_string()) ? trim(ju->as_string()) : "";
  const Json* jc = body.find("cred");
  std::string cred;
  if (jc != nullptr) {
    if (!jc->is_string())
      return fleet::Result::fail(fleet::Code::BadArgs, "the remote door's cred is not a string",
                                 kHintRemoteDoor);
    cred = trim(jc->as_string());
  }
  const Json* jf = body.find("from");
  const std::string from = (jf != nullptr && jf->is_string()) ? trim(jf->as_string()) : "";
  const Json* jr = body.find("remote");
  const std::string remote = (jr != nullptr && jr->is_string()) ? trim(jr->as_string()) : "";

  const fs::path cfg_path = fs::path(L.gitdir) / "config";

  auto valid_remote_name = [&](const std::string& n) -> bool {
    if (n.empty())
      return false;
    for (const char c : n) {
      if (c == '"' || c == '[' || c == ']' || c == '=' || c == ' ' || c == '\t')
        return false;
    }
    return true;
  };

  if (verb == "add") {
    if (!valid_remote_name(name)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the remote door needs a name without spaces or quotes",
                                 kHintRemoteDoor);
    }
    if (url.empty()) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the remote door needs {\"url\": ...} beside the name",
                                 kHintRemoteDoor);
    }
    // The gate every remote road passes the same way: gitcore's own address
    // split, so an https url is refused HERE naming TLS (httpfetch.h:206-208),
    // in the same words the fetch roads would surface — one voice, no socket.
    std::string host, target, why;
    std::uint16_t port = 0;
    if (!ols::http::splitUrl(url, host, port, target, why)) {
      // verb "add": the four POST roads share ONE message template; the verb slot
      // holds add/fetch/pull/push, never two-word forms.
      return remote_ask_refused("add", id, why);
    }
    std::vector<ConfigLine> cfg;
    if (!config_parse(cfg_path, cfg, why)) {
      // no config yet is legal — git would have created one; so is an empty file
      if (why.find("does not read") == std::string::npos &&
          why.find("not a regular file") != std::string::npos) {
        cfg.clear();
      } else {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the config of project " + id + " does not read: " + why,
                                   kHintRemoteDoor);
      }
    }
    for (const RemoteRow& rr : config_remotes(cfg)) {
      if (rr.name == name) {
        return fleet::Result::fail(
            fleet::Code::BadArgs, "the project " + id + " already carries the remote " + name,
            "rename or remove is what the door answers for a remote that exists");
      }
    }
    if (cfg.empty() || (!cfg.back().raw.empty()))
      cfg.push_back(ConfigLine{});
    ConfigLine sec;
    sec.is_section = true;
    sec.section = "remote";
    sec.subsection = name;
    cfg.push_back(sec);
    ConfigLine ul;
    ul.is_key = true;
    ul.key = "url";
    ul.value = url;
    cfg.push_back(ul);
    if (!cred.empty()) {
      ConfigLine cl;
      cl.is_key = true;
      cl.key = "olscred";
      cl.value = cred;
      cfg.push_back(cl);
    }
    if (!atomic_write_bytes(cfg_path, config_serialize(cfg), why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintRemoteDoor);
    }
    fleet::Result ok;
    ok.detail = name + " -> " + url;
    return ok;
  }
  if (verb == "remove") {
    std::vector<ConfigLine> cfg;
    std::string why;
    if (!config_parse(cfg_path, cfg, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the config of project " + id + " does not read: " + why,
                                 kHintRemoteDoor);
    }
    bool seen = false;
    std::string cur; // the remote whose keys belong to it; "" outside remote sections
    std::vector<ConfigLine> kept;
    for (const ConfigLine& cl : cfg) {
      if (cl.is_section) {
        if (cl.section == "remote" && cl.subsection == name) {
          seen = true; // drop the section header itself
          continue;
        }
        cur = (cl.section == "remote") ? cl.subsection : std::string();
        kept.push_back(cl);
        continue;
      }
      if (cl.is_key && cur == name)
        continue; // a key under the removed section
      kept.push_back(cl);
    }
    if (!seen) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the project " + id + " carries no remote named " + name +
                                     "; the remotes door lists what it does",
                                 kHintRemoteDoor);
    }
    if (!atomic_write_bytes(cfg_path, config_serialize(kept), why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintRemoteDoor);
    }
    fleet::Result ok;
    ok.detail = name;
    return ok;
  }
  if (verb == "rename") {
    if (!valid_remote_name(name)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the remote door needs the new name without spaces or quotes",
                                 kHintRemoteDoor);
    }
    std::vector<ConfigLine> cfg;
    std::string why;
    if (!config_parse(cfg_path, cfg, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the config of project " + id + " does not read: " + why,
                                 kHintRemoteDoor);
    }
    bool found = false;
    for (ConfigLine& cl : cfg) {
      if (cl.is_section && cl.section == "remote" && cl.subsection == from) {
        cl.subsection = name;
        found = true;
      }
    }
    if (!found) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the project " + id + " carries no remote named " + from +
                                     "; the remotes door lists what it does",
                                 kHintRemoteDoor);
    }
    if (!atomic_write_bytes(cfg_path, config_serialize(cfg), why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintRemoteDoor);
    }
    fleet::Result ok;
    ok.detail = from + " -> " + name;
    return ok;
  }

  // ---- the three ask roads: fetch / pull / push ----
  std::string remote_name = remote.empty() ? name : remote;
  if (remote_name.empty())
    remote_name = "origin";
  std::vector<ConfigLine> cfg;
  std::string why;
  if (!config_parse(cfg_path, cfg, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               "the config of project " + id + " does not read: " + why,
                               kHintRemoteDoor);
  }
  std::string remote_url;
  for (const RemoteRow& rr : config_remotes(cfg)) {
    if (rr.name == remote_name) {
      remote_url = rr.url;
      break;
    }
  }
  if (remote_url.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the project " + id + " carries no remote named " + remote_name +
                                   "; the remotes door lists what it does",
                               kHintRemoteDoor);
  }

  // The gate, before any socket (pinned for pull and fetch alike).
  {
    std::string host, target, w;
    std::uint16_t port = 0;
    if (!ols::http::splitUrl(remote_url, host, port, target, w)) {
      return remote_ask_refused(verb, id, w);
    }
  }

  ols::http::FleetHttpFetch http(kRemoteTimeoutMs);
  std::vector<gc::AdvertisedRef> refs;
  std::string words;
  if (!gc::lsRemote(http, remote_url, "", refs, words)) {
    return remote_ask_refused(verb, id, words);
  }

  if (verb == "fetch") {
    // RULING (the landing road, landed 2026-12-12): the door reads the
    // advertisement and lands it. Every advertised branch whose value the
    // project does not already stand at asks the remote for its objects, and
    // the value lands on the landing zone refs/remotes/<remote>/* through one
    // transaction (gitcore's fetchLanding); no branch a worktree stands on is
    // touched here — that move is the pull door's, and its road is still
    // ahead (the dated note below). What stands already stands: the door says
    // so in the words the pin fetch_answers_the_advertisement_and_moves_no_ref
    // keeps, and moves nothing.
    gc::Repository repo(L.gitdir);
    std::vector<gc::Landing> landings;
    std::map<std::string, std::string> landingOf; // advertised name -> landing name
    std::size_t upToDate = 0;
    for (const gc::AdvertisedRef& ar : refs) {
      if (ar.name.rfind("refs/heads/", 0) != 0 || ar.unborn)
        continue; // an unborn branch carries nothing to land
      const std::string branch = ar.name.substr(11);
      gc::ObjectId localOid;
      if (repo.resolveRef(ar.name, localOid) == gc::RefStatus::Ok && localOid.to_hex() == ar.oid) {
        ++upToDate; // the branch already stands exactly where it is advertised
        continue;
      }
      gc::Landing landing;
      landing.advertised = ar.name;
      landing.landing = "refs/remotes/" + remote_name + "/" + branch;
      landings.push_back(landing);
      landingOf[ar.name] = landing.landing;
    }

    if (landings.empty()) {
      // Nothing stood to move: the advertisement, in the words the pin keeps.
      std::string detail;
      std::size_t shown = 0;
      for (const gc::AdvertisedRef& ar : refs) {
        if (shown >= kMaxDetailAdvertLines) {
          detail += "... the advertisement carries more; only the first " +
                    std::to_string(kMaxDetailAdvertLines) + " lines are stated\n";
          break;
        }
        detail += ar.name + " " + (ar.unborn ? "(unborn)" : ar.oid) + "\n";
        ++shown;
      }
      if (detail.empty())
        detail = "the remote carries no refs — a stated fact, not a silence";
      fleet::Result ok;
      ok.message = "the fetch door read the advertisement of " + remote_name + " for project " +
                   id + ": " + std::to_string(refs.size()) +
                   " refs stand there; no object moved and no ref moved";
      ok.detail = detail;
      ok.hint = "nothing stood to move: every branch the advertisement names already stands at "
                "its value here; this door never moves a checked-out branch";
      return ok;
    }

    // The landing ask: the objects into the store, the landing refs through
    // one transaction, and HEAD never touched.
    DirRepo dirRepo(L.gitdir);
    DirFetchTarget fetchTarget(dirRepo);
    std::vector<std::string> moved;
    std::string words;
    if (!gc::fetchLanding(fetchTarget, http, remote_url, landings, "", moved, words)) {
      return remote_ask_refused(verb, id, words);
    }

    std::string detail;
    std::size_t shown = 0;
    for (const gc::AdvertisedRef& ar : refs) {
      if (ar.name.rfind("refs/heads/", 0) != 0 || ar.unborn)
        continue;
      if (shown >= kMaxDetailAdvertLines) {
        detail += "... the advertisement carries more; only the first " +
                  std::to_string(kMaxDetailAdvertLines) + " landing lines are stated\n";
        break;
      }
      const std::string landing = landingOf[ar.name];
      const bool movedIt = std::find(moved.begin(), moved.end(), landing) != moved.end();
      detail += landing + " " + ar.oid + (movedIt ? "" : " stood") + "\n";
      ++shown;
    }
    fleet::Result ok;
    ok.message = "the fetch door landed the advertisement of " + remote_name + " for project " +
                 id + ": " + std::to_string(moved.size()) + " ref(s) moved, " +
                 std::to_string(landings.size() - moved.size()) + " stood, " +
                 std::to_string(upToDate) + " up to date";
    ok.detail = detail;
    ok.hint = "pull moves the branch you stand on to what the landing zone holds; this door moved "
              "no branch";
    return ok;
  }

  if (verb == "pull") {
    const gc::Repository r(L.gitdir);
    const HeadFacts H = head_facts(L.gitdir);
    if (H.detached) {
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "pull lands a branch into the branch you stand on, and HEAD is detached: " + H.words,
          "check out a branch the operator owns, then pull it");
    }
    if (H.branch.empty()) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the branch door found no branch to pull: " + H.words,
                                 kHintRemoteDoor);
    }
    const std::string full = "refs/heads/" + H.branch;
    gc::ObjectId local_oid;
    const bool born = (r.resolveRef(full, local_oid) == gc::RefStatus::Ok);
    const std::string want = full;
    const gc::AdvertisedRef* adv = nullptr;
    for (const gc::AdvertisedRef& ar : refs) {
      if (ar.name == want) {
        adv = &ar;
        break;
      }
    }
    if (adv == nullptr) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the remote " + remote_name + " advertises no branch " + H.branch +
                                     "; pull has nothing to land",
                                 kHintRemoteDoor);
    }
    if (adv->unborn) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the remote " + remote_name + " carries no commits on " +
                                     H.branch + "; there is nothing to pull",
                                 kHintRemoteDoor);
    }
    if (born && adv->oid == local_oid.to_hex()) {
      // lead's rider: the comparison it made, quoted — never a claim.
      fleet::Result ok;
      ok.message = "the branch " + H.branch + " of project " + id + " already stands where " +
                   remote_name + " advertises: local " + local_oid.to_hex() + " = advertised " +
                   adv->oid + "; nothing to pull";
      ok.detail = "local " + local_oid.to_hex() + "\nadvertised " + adv->oid + "\n";
      return ok;
    }
    // RULING (the pull landing road, landed 2026-12-12): pull is fetch's
    // landing plus the one move the landing zone exists for — the branch HEAD
    // stands on, forward and no other way. The fast-forward proof is the
    // ancestry the store holds: the local tip must stand under the advertised
    // tip. What the store already holds is proved without a socket; what it
    // does not hold is fetched through gitcore's fetchLanding — the objects
    // into the store, the value onto the landing zone
    // refs/remotes/<remote>/<branch> — and the proof runs again over what now
    // stands. A move no proof carries is refused in words; this door offers no
    // force, ever, and a branch that moved under the ask refuses instead of
    // being overwritten (the CAS below).
    if (!born) {
      fleet::Result refuse = fleet::Result::fail( // NOT `r` here: `r` is the Repository this
                                                  // block reads
          fleet::Code::CapabilityUnavailable,
          "the remote ask pull for project " + id + " did not complete",
          "this door moves a branch that stands and offers no force: pull lands no new branch, "
          "and the remote-tracking landing zone moves a branch forward or not at all");
      refuse.detail = "local " + full +
                      " does not stand: pull moves the branch HEAD stands on "
                      "forward, and there is nothing standing to move; " +
                      remote_name + " advertises " + adv->oid;
      return refuse;
    }

    const std::string landing_ref = "refs/remotes/" + remote_name + "/" + H.branch;
    const std::string local_hex = local_oid.to_hex();
    DirRepo port(L.gitdir);
    std::set<std::string> under;
    std::string cwhy;
    bool walked = collect_ancestors(L.gitdir, gc::ObjectId(adv->oid), under, cwhy);
    bool landed = false; // objects crossed the wire through fetchLanding
    if (!walked) {
      // The store does not hold the advertised tip (or its ancestry is out of
      // reach yet): the landing road fetches what the proof needs, then the
      // proof runs again over what now stands. fetchLanding moves nothing on
      // a fatal or a pack that does not stand, and HEAD never moves under it.
      gc::Landing landing;
      landing.advertised = adv->name;
      landing.landing = landing_ref;
      DirFetchTarget fetchTarget(port);
      std::vector<std::string> moved;
      std::string words;
      if (!gc::fetchLanding(fetchTarget, http, remote_url, {landing}, "", moved, words))
        return remote_ask_refused(verb, id, words);
      landed = true;
      under.clear();
      cwhy.clear();
      walked = collect_ancestors(L.gitdir, gc::ObjectId(adv->oid), under, cwhy);
    }

    const bool fastForward = walked && under.count(local_hex) != 0;
    if (!fastForward) {
      const std::string proof =
          walked
              ? "the local tip does not stand under the advertised tip in the ancestry the store "
                "holds"
              : ("the ancestry could not be proved: " + cwhy);
      fleet::Result refuse = fleet::Result::fail( // NOT `r` here: `r` is the Repository this
                                                  // block reads
          fleet::Code::CapabilityUnavailable,
          "the remote ask pull for project " + id + " did not complete",
          "this door offers no force: a branch moves forward on a proven fast-forward or not at "
          "all");
      refuse.detail = "local " + full + " stands at " + local_hex + "; " + remote_name +
                      " advertises " + adv->oid +
                      ". The move is not proven a fast-forward: " + proof +
                      ". The remote-tracking landing zone stands the advertisement, and "
                      "the branch moves only on the proof this door holds.";
      return refuse;
    }

    // The proved fast-forward: one CAS on the oid the branch stood at when the
    // ask arrived. The landing zone already stands where fetchLanding put it;
    // the branch rides to the same value, and nothing else moves.
    gc::RefUpdate u;
    u.name = full;
    u.newOid = gc::ObjectId(adv->oid);
    u.expectedOldOid = local_oid;
    if (!port.commitRefs({u})) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "the pull of project " + id + " could not move " + full + ": the ref transaction refused",
          "the branch moved under the ask or the store refused the move; nothing was "
          "overwritten and no force stands here");
    }

    fleet::Result ok;
    ok.message = "the pull door landed " + remote_name + " for project " + id + ": " + full +
                 " moved " + local_hex + " -> " + adv->oid;
    ok.detail = full + " " + local_hex + " -> " + adv->oid + "\n";
    if (landed)
      ok.detail += landing_ref + " " + adv->oid + " (landed)\n";
    else
      ok.detail += "nothing to land: the store already held every commit the proof read\n";
    ok.hint = "the branch stands where the remote advertises; the worktree still carries the "
              "bytes it stood on — this door moves refs, it rewrites no file";
    return ok;
  }

  if (verb == "push") {
    // RULING (lead, 2026-12-10): the send-pack road landed. gitcore carries the
    // client half — the command section and the delta walk (sendpack_wire.h) and
    // the ask that posts them (sendpack_ask.h) — so this door pushes the branch
    // HEAD stands on, under its own ref name, and answers what the remote
    // reported: a refused ref is a line in the report, never a status
    // (serve_receive.cpp:14-15, read back from the other side). No force: the
    // move carries no "+" and the remote's own checks decide.
    const gc::Repository r(L.gitdir);
    const HeadFacts H = head_facts(L.gitdir);
    if (H.detached) {
      return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                                 "push moves a named branch, and HEAD is detached: " + H.words,
                                 "check out the branch the push should move, then push it");
    }
    if (H.branch.empty()) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the push door found no branch to push: " + H.words,
                                 kHintRemoteDoor);
    }
    const std::string full = "refs/heads/" + H.branch;
    gc::ObjectId local_oid;
    if (r.resolveRef(full, local_oid) != gc::RefStatus::Ok) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the branch " + H.branch + " of project " + id +
                                     " is unborn; there is nothing to push",
                                 kHintRemoteDoor);
    }
    std::string old_tip;
    for (const gc::AdvertisedRef& ar : refs) {
      if (ar.name == full && !ar.unborn) {
        old_tip = ar.oid;
        break;
      }
    }
    std::vector<gc::SendPackMove> moves;
    moves.push_back(gc::SendPackMove{old_tip, local_oid.to_hex(), full});
    std::vector<std::string> new_tips;
    new_tips.push_back(local_oid.to_hex());
    std::vector<std::string> old_tips;
    if (!old_tip.empty()) {
      old_tips.push_back(old_tip);
    }
    gc::SendPackReport report;
    std::string words;
    if (!gc::sendPackAsk(http, remote_url, moves, L.gitdir + "/objects", new_tips, old_tips, "",
                         report, words)) {
      return remote_ask_refused(verb, id, words);
    }
    std::size_t moved = 0;
    std::size_t refused = 0;
    std::string lines;
    for (const std::pair<std::string, std::string>& row : report.refs) {
      if (row.second == "ok") {
        ++moved;
      } else {
        ++refused;
      }
      lines += row.first + " " + row.second + "\n";
    }
    fleet::Result ok;
    ok.message = "the push door posted the ask for project " + id + " to " + remote_name + ": " +
                 std::to_string(moved) + " ref(s) answered ok, " + std::to_string(refused) + " ng";
    ok.detail = report.unpack_ok ? (lines.empty() ? "the report carries no ref lines" : lines)
                                 : ("the pack did not unpack: " + report.unpack_reason);
    return ok;
  }

  return fleet::Result::fail(
      fleet::Code::BadArgs,
      "the remote door answers add, rename and remove, and the fetch, pull and push asks ride "
      "their own doors; the verb \"" +
          verb + "\" is none of these",
      kHintRemoteDoor);
}

// ---------------------------------------------------------------------------
// Phase E — issues. The doors below are the only writers of <repo>/ols/issues/;
// every read aggregations the same directory. Storage law and the exclude rider
// are declared on the Store methods in the hpp. The spec's `{did,words}` idiom
// (SPEC.md#project-studio) is this tree's quartet: success answers
// code "OK" with the did-sentence in `message` (see honesty_json above).
// ---------------------------------------------------------------------------
namespace {

struct IssueFile {
  std::string path;
  int line = 0;       // 0 = no line tag
  std::string commit; // empty = no commit tag
};

struct IssueComment {
  std::string at; // ISO-8601 UTC
  std::string who;
  std::string body;
};

struct Issue {
  std::string id;
  std::string title;
  std::string state = "open";
  std::string severity = "note";
  std::string body;
  std::vector<IssueFile> files;
  std::vector<std::string> labels;
  std::vector<IssueComment> comments;
  std::vector<int> prs;
  std::vector<std::string> commits;
  std::string created_at;
  std::string updated_at;
};

bool hex_len(const std::string& s, std::size_t lo, std::size_t hi) {
  if (s.size() < lo || s.size() > hi)
    return false;
  for (char c : s) {
    if (!std::isxdigit(static_cast<unsigned char>(c)))
      return false;
  }
  return true;
}

bool issue_id_shape_ok(const std::string& s) {
  // issue-<12hex>-<8hex>; the id is a filename stem, so the shape is law.
  if (s.size() != 27)
    return false;
  if (s.compare(0, 6, "issue-") != 0)
    return false;
  if (s[18] != '-')
    return false;
  for (std::size_t i = 0; i < 12; ++i) {
    if (!std::isxdigit(static_cast<unsigned char>(s[6 + i])))
      return false;
  }
  for (std::size_t i = 0; i < 8; ++i) {
    if (!std::isxdigit(static_cast<unsigned char>(s[19 + i])))
      return false;
  }
  return true;
}

// Relative-path law, syntactic half: repo-relative, no leading separator, no
// ".." segment, no drive letter, no NUL. Issue tags NAME paths; they never open
// them, so the resolve-inside-the-project half (resolve_rel) is not applied.
bool issue_path_ok(const std::string& p) {
  if (p.empty() || p.size() > 4096)
    return false;
  if (p.find('\0') != std::string::npos)
    return false;
  if (p[0] == '/' || p[0] == '\\')
    return false;
  if (p.size() >= 2 && p[1] == ':')
    return false;
  std::size_t pos = 0;
  while (pos <= p.size()) {
    const std::size_t nx = p.find('/', pos);
    const std::string seg = p.substr(pos, nx == std::string::npos ? std::string::npos : nx - pos);
    if (seg == "..")
      return false;
    if (nx == std::string::npos)
      break;
    pos = nx + 1;
  }
  return true;
}

bool severity_ok(const std::string& s) {
  return s == "note" || s == "bug" || s == "want" || s == "blocker";
}

// File tags: an array of {path, line?, commit?}. Every rule names its field.
bool parse_issue_files(const Json& arr, std::vector<IssueFile>& out, std::string& why) {
  std::size_t i = 0;
  for (const Json& e : arr.as_array()) {
    const std::string at = "files[" + std::to_string(i) + "]";
    ++i;
    if (!e.is_object()) {
      why = at + " must be an object {path, line?, commit?}";
      return false;
    }
    const Json* jp = e.find("path");
    if (jp == nullptr || !jp->is_string()) {
      why = at + ".path must be a string";
      return false;
    }
    if (!issue_path_ok(jp->as_string())) {
      why = at + ".path must be a repo-relative path: no leading separator, no "
                 "\"..\" segment, no drive letter";
      return false;
    }
    IssueFile f;
    f.path = jp->as_string();
    for (const IssueFile& d : out) {
      if (d.path == f.path) {
        why = at + ".path tags a path the same ask already tags: " + f.path;
        return false;
      }
    }
    const Json* jl = e.find("line");
    if (jl != nullptr) {
      if (!jl->is_number()) {
        why = at + ".line must be a number";
        return false;
      }
      const std::int64_t ln = jl->as_int64();
      if (ln < 1) {
        why = at + ".line must be at least 1; line 0 is not a line";
        return false;
      }
      f.line = static_cast<int>(ln);
    }
    const Json* jc = e.find("commit");
    if (jc != nullptr) {
      if (!jc->is_string() || !hex_len(jc->as_string(), 4, 40)) {
        why = at + ".commit must be 4..40 hex chars";
        return false;
      }
      f.commit = jc->as_string();
    }
    out.push_back(f);
  }
  return true;
}

bool parse_issue_labels(const Json& arr, std::vector<std::string>& out, std::string& why) {
  std::size_t i = 0;
  for (const Json& e : arr.as_array()) {
    const std::string at = "labels[" + std::to_string(i) + "]";
    ++i;
    if (!e.is_string()) {
      why = at + " must be a string";
      return false;
    }
    const std::string& s = e.as_string();
    if (s.empty() || s.size() > 40) {
      why = at + " must be 1..40 chars";
      return false;
    }
    out.push_back(s);
  }
  if (out.size() > 8) {
    why = "labels carries more than 8 entries; the studio holds eight";
    return false;
  }
  return true;
}

Json issue_file_json(const IssueFile& f) {
  std::vector<Json::Pair> m{{"path", Json::make_string(f.path)}};
  if (f.line != 0)
    m.push_back({"line", Json::make_int(f.line)});
  if (!f.commit.empty())
    m.push_back({"commit", Json::make_string(f.commit)});
  return Json::make_object(std::move(m));
}

Json issue_to_json(const Issue& is, bool compact) {
  std::vector<Json> files;
  for (const IssueFile& f : is.files) {
    files.push_back(compact ? Json::make_string(f.path) : issue_file_json(f));
  }
  if (compact) {
    return Json::make_object(
        std::vector<Json::Pair>{{"id", Json::make_string(is.id)},
                                {"title", Json::make_string(is.title)},
                                {"state", Json::make_string(is.state)},
                                {"severity", Json::make_string(is.severity)},
                                {"files", Json::make_array(std::move(files))}});
  }
  std::vector<Json> labels;
  for (const std::string& l : is.labels)
    labels.push_back(Json::make_string(l));
  std::vector<Json> comments;
  for (const IssueComment& c : is.comments) {
    comments.push_back(
        Json::make_object(std::vector<Json::Pair>{{"at", Json::make_string(c.at)},
                                                  {"who", Json::make_string(c.who)},
                                                  {"body", Json::make_string(c.body)}}));
  }
  std::vector<Json> prs;
  for (int n : is.prs)
    prs.push_back(Json::make_int(n));
  std::vector<Json> commits;
  for (const std::string& c : is.commits)
    commits.push_back(Json::make_string(c));
  return Json::make_object(std::vector<Json::Pair>{
      {"id", Json::make_string(is.id)},
      {"title", Json::make_string(is.title)},
      {"state", Json::make_string(is.state)},
      {"severity", Json::make_string(is.severity)},
      {"body", Json::make_string(is.body)},
      {"files", Json::make_array(std::move(files))},
      {"labels", Json::make_array(std::move(labels))},
      {"comments", Json::make_array(std::move(comments))},
      {"comments_count", Json::make_int(static_cast<std::int64_t>(is.comments.size()))},
      {"links", Json::make_object(
                    std::vector<Json::Pair>{{"prs", Json::make_array(std::move(prs))},
                                            {"commits", Json::make_array(std::move(commits))}})},
      {"created_at", Json::make_string(is.created_at)},
      {"updated_at", Json::make_string(is.updated_at)}});
}

bool issue_from_json(const Json& j, Issue& out, std::string& why) {
  if (!j.is_object()) {
    why = "the stored record is not an object";
    return false;
  }
  const Json* ji = j.find("id");
  if (ji == nullptr || !ji->is_string()) {
    why = "the stored record carries no id";
    return false;
  }
  out = Issue{};
  out.id = ji->as_string();
  const Json* jt = j.find("title");
  if (jt != nullptr && jt->is_string())
    out.title = jt->as_string();
  const Json* js = j.find("state");
  if (js != nullptr && js->is_string())
    out.state = js->as_string();
  const Json* jv = j.find("severity");
  if (jv != nullptr && jv->is_string())
    out.severity = jv->as_string();
  const Json* jb = j.find("body");
  if (jb != nullptr && jb->is_string())
    out.body = jb->as_string();
  const Json* jf = j.find("files");
  if (jf != nullptr && jf->is_array() && !parse_issue_files(*jf, out.files, why))
    return false;
  const Json* jl = j.find("labels");
  if (jl != nullptr && jl->is_array() && !parse_issue_labels(*jl, out.labels, why))
    return false;
  const Json* jc = j.find("comments");
  if (jc != nullptr && jc->is_array()) {
    for (const Json& e : jc->as_array()) {
      if (!e.is_object()) {
        why = "a stored comment is not an object";
        return false;
      }
      IssueComment c;
      const Json* ka = e.find("at");
      if (ka != nullptr && ka->is_string())
        c.at = ka->as_string();
      const Json* kw = e.find("who");
      if (kw != nullptr && kw->is_string())
        c.who = kw->as_string();
      const Json* kb = e.find("body");
      if (kb != nullptr && kb->is_string())
        c.body = kb->as_string();
      out.comments.push_back(c);
    }
  }
  const Json* jk = j.find("links");
  if (jk != nullptr && jk->is_object()) {
    const Json* kp = jk->find("prs");
    if (kp != nullptr && kp->is_array()) {
      for (const Json& e : kp->as_array()) {
        if (!e.is_number()) {
          why = "a stored links.prs entry is not a number";
          return false;
        }
        out.prs.push_back(static_cast<int>(e.as_int64()));
      }
    }
    const Json* kc = jk->find("commits");
    if (kc != nullptr && kc->is_array()) {
      for (const Json& e : kc->as_array()) {
        if (!e.is_string()) {
          why = "a stored links.commits entry is not a string";
          return false;
        }
        out.commits.push_back(e.as_string());
      }
    }
  }
  const Json* jcr = j.find("created_at");
  if (jcr != nullptr && jcr->is_string())
    out.created_at = jcr->as_string();
  const Json* ju = j.find("updated_at");
  if (ju != nullptr && ju->is_string())
    out.updated_at = ju->as_string();
  return true;
}

} // namespace
// ---------------------------------------------------------------------------
// Issues: home resolution, the exclude rider, directory listing, and the Store
// doors themselves (declared in the hpp under the meta pair). Mutations answer
// the quartet; success carries the did-sentence in `message` (the spec's
// `{did,words}` idiom, in this tree's words).
// ---------------------------------------------------------------------------
namespace {

fleet::Result issues_home_for(const RepoLayout& L, fs::path& dir, std::string& why) {
  (void)why; // the bare/unreadable refusals carry their own sentences
  if (L.bare) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the project stands bare: issues live beside a worktree in <repo>/ols/issues, "
        "and a bare repository keeps no worktree",
        kHintReadDoor);
  }
  if (!L.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, L.why, kHintReadDoor);
  }
  dir = L.worktree / "ols" / "issues";
  return fleet::Result::success();
}

// The exclude rider: `ols/` in .git/info/exclude, once. Untracked files are
// dirty in git's meaning (dirty_of keeps that law), and the studio's own side
// files must not dirty the worktree they stand in. The rider names the whole
// `ols/` tree, so phase F's pulls (<repo>/ols/pulls/) ride the same line phase
// E's issues wrote — one entry, two subsystems, no second writer.
fleet::Result ensure_ols_exclude(const RepoLayout& L, std::string& why) {
  const fs::path ex = fs::path(L.gitdir) / "info" / "exclude";
  std::string cur;
  if (fs::exists(ex)) {
    if (!read_file_bytes(ex, cur, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
    }
  }
  {
    std::istringstream in(cur);
    std::string line;
    while (std::getline(in, line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
        line.pop_back();
      if (line == "ols/")
        return fleet::Result::success();
    }
  }
  std::error_code ec;
  fs::create_directories(ex.parent_path(), ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               std::string("cannot create ") + ex.parent_path().string() + ": " +
                                   ec.message(),
                               kHintReadDoor);
  }
  std::string want = cur;
  if (!want.empty() && want.back() != '\n')
    want += "\n";
  want += "ols/\n";
  if (!atomic_write_bytes(ex, want, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  return fleet::Result::success();
}

// Every stored record in the directory, newest first (updated_at desc, id
// tie-break). Corrupt files are NAMED in `corrupt`, never silently dropped.
std::vector<Issue> load_issues(const fs::path& dir, std::vector<std::string>& corrupt,
                               std::string& why) {
  std::vector<Issue> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return out;
  std::vector<fs::path> names;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    if (ec)
      break;
    if (!fs::is_regular_file(e.path()))
      continue;
    const std::string n = e.path().filename().string();
    if (n.size() > 12 && n.compare(0, 6, "issue-") == 0 &&
        n.compare(n.size() - 5, 5, ".json") == 0) {
      names.push_back(e.path());
    }
  }
  if (ec) {
    why = "the issues directory does not list: " + ec.message();
    return out;
  }
  std::sort(names.begin(), names.end());
  for (const fs::path& p : names) {
    std::string bytes, pwhy;
    if (!read_file_bytes(p, bytes, pwhy)) {
      corrupt.push_back(p.filename().string() + " (" + pwhy + ")");
      continue;
    }
    const std::optional<Json> parsed = Json::parse(bytes);
    if (!parsed.has_value()) {
      corrupt.push_back(p.filename().string() + " (not JSON)");
      continue;
    }
    Issue is;
    if (!issue_from_json(*parsed, is, pwhy)) {
      corrupt.push_back(p.filename().string() + " (" + pwhy + ")");
      continue;
    }
    out.push_back(std::move(is));
  }
  std::sort(out.begin(), out.end(), [](const Issue& a, const Issue& b) {
    if (a.updated_at != b.updated_at)
      return a.updated_at > b.updated_at;
    return a.id < b.id;
  });
  return out;
}

fleet::Result open_issue(const fs::path& home, const std::string& issue_id, Issue& out) {
  if (!issue_id_shape_ok(issue_id)) {
    return fleet::Result::fail(
        Code::BadArgs, "the issue id \"" + issue_id + "\" is not the shape issue-<12hex>-<8hex>",
        "the id names one stored file; carry it verbatim from a listing");
  }
  const fs::path f = home / (issue_id + ".json");
  std::string bytes, pwhy;
  if (!read_file_bytes(f, bytes, pwhy)) {
    return fleet::Result::fail(Code::BadArgs,
                               "no issue carries the id " + issue_id +
                                   "; this project holds no such record",
                               "list the project's issues and carry an id from that list");
  }
  const std::optional<Json> parsed = Json::parse(bytes);
  if (!parsed.has_value()) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the stored record " + issue_id + " does not parse",
                               "the record on disk is corrupt; do not retry the ask");
  }
  if (!issue_from_json(*parsed, out, pwhy)) {
    return fleet::Result::fail(
        Code::StoreRejected, "the stored record " + issue_id + " is not a decodable issue: " + pwhy,
        "the record on disk is corrupt; do not retry the ask");
  }
  if (out.id != issue_id) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the file " + issue_id + ".json stores the id " + out.id,
                               "the record on disk disagrees with its name; do not retry");
  }
  return fleet::Result::success();
}

fleet::Result write_issue(const fs::path& path, const Issue& is, const std::string& project,
                          std::string& why) {
  std::vector<Json> files;
  for (const IssueFile& f : is.files)
    files.push_back(issue_file_json(f));
  std::vector<Json> labels;
  for (const std::string& l : is.labels)
    labels.push_back(Json::make_string(l));
  std::vector<Json> comments;
  for (const IssueComment& c : is.comments) {
    comments.push_back(
        Json::make_object(std::vector<Json::Pair>{{"at", Json::make_string(c.at)},
                                                  {"who", Json::make_string(c.who)},
                                                  {"body", Json::make_string(c.body)}}));
  }
  std::vector<Json> prs;
  for (int n : is.prs)
    prs.push_back(Json::make_int(n));
  std::vector<Json> commits;
  for (const std::string& c : is.commits)
    commits.push_back(Json::make_string(c));
  const Json rec = Json::make_object(
      std::vector<Json::Pair>{{"id", Json::make_string(is.id)},
                              {"project", Json::make_string(project)},
                              {"title", Json::make_string(is.title)},
                              {"state", Json::make_string(is.state)},
                              {"severity", Json::make_string(is.severity)},
                              {"body", Json::make_string(is.body)},
                              {"files", Json::make_array(std::move(files))},
                              {"labels", Json::make_array(std::move(labels))},
                              {"comments", Json::make_array(std::move(comments))},
                              {"links", Json::make_object(std::vector<Json::Pair>{
                                            {"prs", Json::make_array(std::move(prs))},
                                            {"commits", Json::make_array(std::move(commits))}})},
                              {"created_at", Json::make_string(is.created_at)},
                              {"updated_at", Json::make_string(is.updated_at)}});
  if (!atomic_write_bytes(path, rec.dump(), why)) {
    return fleet::Result::fail(Code::StoreRejected, why, kHintReadDoor);
  }
  return fleet::Result::success();
}

} // namespace

// ---------------------------------------------------------------------------
// The studio settings writer (spec §5.8). The reader half — read_studio above —
// has always answered pulls, merge and the branch list; these two are the door
// the settings tab stands on. GET answers the settings that stand (or the
// defaults when nothing does); POST writes the whole resolved document to
// <worktree>/ols/studio.json, riding the one `ols/` exclude rider so it never
// dirties the worktree. A bare or unreadable project refuses: settings stand
// beside the worktree like every other ols/ side file.
// ---------------------------------------------------------------------------
Json Store::settings_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable || L.bare || L.worktree.empty())
    return refused(fleet::Result::fail(
                       Code::StoreRejected,
                       "the project " + id +
                           " stands bare or unreadable; studio settings live beside the worktree "
                           "in ols/studio.json, and there is no worktree here",
                       kHintReadDoor),
                   err);
  StudioSettings st;
  std::string words;
  read_studio(L, st, words); // false names a corrupt file; the defaults still answer
  std::vector<Json> prot;
  for (const std::string& b : st.protected_branches)
    prot.push_back(Json::make_string(b));
  std::vector<Json> styles;
  for (const std::string& s : st.merge_styles)
    styles.push_back(Json::make_string(s));
  std::vector<Json> labels;
  for (const std::string& l : st.labels)
    labels.push_back(Json::make_string(l));
  return Json::make_object(std::vector<Json::Pair>{
      {"default_branch", Json::make_string(st.default_branch)},
      {"protected", Json::make_array(std::move(prot))},
      {"merge_styles", Json::make_array(std::move(styles))},
      {"labels", Json::make_array(std::move(labels))},
      {"approval_threshold", Json::make_int(st.approval_threshold)},
      {"words", Json::make_string(words)},
  });
}

fleet::Result Store::settings_write(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  if (!body.is_object())
    return fleet::Result::fail(Code::BadArgs, "the settings ask is not an object",
                               "send the shape /api/project/settings answers");
  const RepoLayout L = layout_of(*p);
  if (!L.readable || L.bare || L.worktree.empty())
    return fleet::Result::fail(
        Code::BadArgs,
        "the project " + id +
            " stands bare or unreadable; studio settings live beside the worktree in "
            "ols/studio.json, and there is no worktree here",
        "register a project that stands as a checked-out repository");
  // An unknown key is named, never swallowed; a known one is read by find().
  for (const Json::Pair& kv : body.members()) {
    const std::string& k = kv.key;
    if (k == "default_branch" || k == "protected" || k == "merge_styles" ||
        k == "labels" || k == "approval_threshold")
      continue;
    return fleet::Result::fail(
        Code::BadArgs,
        "the settings ask carries a key (" + k +
            ") this door does not read; it reads default_branch, protected, merge_styles, "
            "labels and approval_threshold",
        "send the shape /api/project/settings answers");
  }
  // Start from what stands (the defaults when nothing does), overlay the ask.
  StudioSettings st;
  std::string words;
  read_studio(L, st, words);
  if (const Json* jd = body.find("default_branch"); jd != nullptr) {
    if (!jd->is_string())
      return fleet::Result::fail(Code::BadArgs, "the settings' default_branch is not a string",
                                 "send the shape /api/project/settings answers");
    st.default_branch = jd->as_string();
  }
  if (const Json* jp = body.find("protected"); jp != nullptr) {
    if (!jp->is_array())
      return fleet::Result::fail(Code::BadArgs, "the settings' protected is not an array",
                                 "send the shape /api/project/settings answers");
    std::vector<std::string> prot;
    for (const Json& e : jp->as_array()) {
      if (!e.is_string())
        return fleet::Result::fail(Code::BadArgs, "the settings' protected carries a non-string",
                                   "send the shape /api/project/settings answers");
      prot.push_back(e.as_string());
    }
    st.protected_branches = std::move(prot);
  }
  if (const Json* jm = body.find("merge_styles"); jm != nullptr) {
    if (!jm->is_array())
      return fleet::Result::fail(Code::BadArgs, "the settings' merge_styles is not an array",
                                 "send the shape /api/project/settings answers");
    std::vector<std::string> styles;
    for (const Json& e : jm->as_array()) {
      if (!e.is_string())
        return fleet::Result::fail(Code::BadArgs, "the settings' merge_styles carries a non-string",
                                   "send the shape /api/project/settings answers");
      const std::string s = e.as_string();
      if (s != "ff" && s != "merge-commit" && s != "squash")
        return fleet::Result::fail(
            Code::BadArgs,
            "the merge style \"" + s +
                "\" is not one this engine knows; it knows ff, merge-commit and squash",
            "send the shape /api/project/settings answers");
      styles.push_back(s);
    }
    st.merge_styles = std::move(styles);
  }
  if (const Json* jl = body.find("labels"); jl != nullptr) {
    if (!jl->is_array())
      return fleet::Result::fail(Code::BadArgs, "the settings' labels is not an array",
                                 "send the shape /api/project/settings answers");
    std::vector<std::string> labs;
    for (const Json& e : jl->as_array()) {
      if (!e.is_string())
        return fleet::Result::fail(Code::BadArgs, "the settings' labels carries a non-string",
                                   "send the shape /api/project/settings answers");
      labs.push_back(e.as_string());
    }
    st.labels = std::move(labs);
  }
  if (const Json* jt = body.find("approval_threshold"); jt != nullptr) {
    if (!jt->is_number())
      return fleet::Result::fail(Code::BadArgs, "the settings' approval_threshold is not a number",
                                 "send the shape /api/project/settings answers");
    const std::int64_t n = jt->as_int64();
    if (n < 1)
      return fleet::Result::fail(Code::BadArgs,
                                 "the settings' approval_threshold is " + std::to_string(n) +
                                     "; a threshold below one asks for nothing",
                                 "send the shape /api/project/settings answers");
    st.approval_threshold = static_cast<int>(n);
  }
  if (st.merge_styles.empty())
    st.merge_styles = {"ff", "merge-commit", "squash"};
  // The file is the settings, not a patch: write the whole resolved document.
  std::vector<Json> prot;
  for (const std::string& b : st.protected_branches)
    prot.push_back(Json::make_string(b));
  std::vector<Json> styles;
  for (const std::string& s : st.merge_styles)
    styles.push_back(Json::make_string(s));
  std::vector<Json> labels;
  for (const std::string& l : st.labels)
    labels.push_back(Json::make_string(l));
  const Json doc = Json::make_object(std::vector<Json::Pair>{
      {"default_branch", Json::make_string(st.default_branch)},
      {"protected", Json::make_array(std::move(prot))},
      {"merge_styles", Json::make_array(std::move(styles))},
      {"labels", Json::make_array(std::move(labels))},
      {"approval_threshold", Json::make_int(st.approval_threshold)},
  });
  const fs::path file = L.worktree / "ols" / "studio.json";
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  if (ec)
    return fleet::Result::fail(Code::StoreRejected,
                               "the settings directory would not stand: " + ec.message(),
                               kHintReadDoor);
  if (fleet::Result ek = ensure_ols_exclude(L, words); !ek.ok())
    return ek;
  std::string why;
  if (!atomic_write_bytes(file, doc.dump() + "\n", why))
    return fleet::Result::fail(Code::StoreRejected, "the studio settings would not write: " + why,
                               kHintReadDoor);
  fleet::Result ok;
  ok.detail = "wrote the studio settings for " + id;
  return ok;
}

// ---------------------------------------------------------------------------
// The settings tab's two facts and its one action (SPEC.md#project-studio,
// settings-fields): repo size stats, and the packfile housekeeping door.
// ---------------------------------------------------------------------------

namespace {

// The loose objects standing in the objects directory, as (oid hex, path).
// Only well-formed loose ground is walked: a two-hex-named directory carrying
// thirty-eight-hex files. info/, pack/ and any malformed neighbour are not
// loose ground and are not walked as such.
bool loose_ground(const std::string& objects_dir,
                  std::vector<std::pair<std::string, fs::path>>& out, std::string& err) {
  std::error_code ec;
  if (!fs::is_directory(objects_dir, ec)) {
    err = "the objects directory " + objects_dir + " does not stand";
    return false;
  }
  const auto is_hex = [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  };
  for (const auto& e : fs::directory_iterator(objects_dir, ec)) {
    if (ec) {
      err = "the objects directory does not read: " + ec.message();
      return false;
    }
    if (!e.is_directory())
      continue;
    const std::string d = e.path().filename().string();
    if (d.size() != 2 || !is_hex(d[0]) || !is_hex(d[1]))
      continue;
    for (const auto& f : fs::directory_iterator(e.path(), ec)) {
      if (ec) {
        err = "the objects directory does not read: " + ec.message();
        return false;
      }
      if (!f.is_regular_file())
        continue;
      const std::string n = f.path().filename().string();
      if (n.size() != 38)
        continue;
      bool ok = true;
      for (const char c : n)
        ok = ok && is_hex(c);
      if (!ok)
        continue;
      out.emplace_back(d + n, f.path());
    }
  }
  return true;
}

std::uint64_t file_bytes(const fs::path& p) {
  std::error_code ec;
  const auto n = fs::file_size(p, ec);
  return ec ? 0 : static_cast<std::uint64_t>(n);
}

} // namespace

Json Store::stats_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(
        fleet::Result::fail(Code::StoreRejected,
                            "the project " + id + " does not stand: " + L.why, kHintReadDoor),
        err);
  const std::string objects_dir = L.gitdir + "/objects";
  std::vector<std::pair<std::string, fs::path>> loose;
  std::string why;
  if (!loose_ground(objects_dir, loose, why))
    return refused(fleet::Result::fail(Code::StoreRejected, why, kHintReadDoor), err);
  std::uint64_t loose_bytes = 0;
  for (const auto& lp : loose)
    loose_bytes += file_bytes(lp.second);
  // The packs: every .pack the pack directory carries, its bytes, and its
  // object count from the idx beside it when that idx stands and reads.
  std::uint64_t pack_bytes = 0, pack_objects = 0;
  std::size_t pack_count = 0;
  std::size_t unreadable_idx = 0;
  std::error_code ec;
  const fs::path pack_dir = fs::path(objects_dir) / "pack";
  if (fs::is_directory(pack_dir, ec)) {
    for (const auto& e : fs::directory_iterator(pack_dir, ec)) {
      if (ec)
        break;
      if (!e.is_regular_file())
        continue;
      const std::string n = e.path().filename().string();
      if (n.size() < 5 || n.compare(n.size() - 5, 5, ".pack") != 0)
        continue;
      ++pack_count;
      pack_bytes += file_bytes(e.path());
      const std::string stem = n.substr(0, n.size() - 5);
      std::string idx_bytes;
      std::vector<gc::IndexEntry> entries;
      std::string idx_why;
      if (!read_file_bytes(e.path().parent_path() / (stem + ".idx"), idx_bytes, idx_why) ||
          !gc::readIdx(std::vector<std::uint8_t>(idx_bytes.begin(), idx_bytes.end()), entries,
                       idx_why)) {
        ++unreadable_idx; // the pack stands; its count is not in this answer
        continue;
      }
      pack_objects += entries.size();
    }
  }
  std::string words = "the objects directory holds " + std::to_string(loose.size()) +
                      " loose object(s) (" + std::to_string(loose_bytes) + " bytes) and " +
                      std::to_string(pack_count) + " pack(s) (" + std::to_string(pack_objects) +
                      " objects, " + std::to_string(pack_bytes) + " bytes)";
  if (unreadable_idx > 0)
    words += "; the idx beside " + std::to_string(unreadable_idx) +
             " pack(s) does not read, so their object counts are not in this answer";
  return Json::make_object(std::vector<Json::Pair>{
      {"loose", Json::make_object(std::vector<Json::Pair>{
                    {"count", Json::make_int(static_cast<std::int64_t>(loose.size()))},
                    {"bytes", Json::make_int(static_cast<std::int64_t>(loose_bytes))},
                })},
      {"packed", Json::make_object(std::vector<Json::Pair>{
                     {"packs", Json::make_int(static_cast<std::int64_t>(pack_count))},
                     {"objects", Json::make_int(static_cast<std::int64_t>(pack_objects))},
                     {"bytes", Json::make_int(static_cast<std::int64_t>(pack_bytes))},
                 })},
      {"total", Json::make_object(std::vector<Json::Pair>{
                    {"objects", Json::make_int(
                                     static_cast<std::int64_t>(loose.size() + pack_objects))},
                    {"bytes", Json::make_int(
                                     static_cast<std::int64_t>(loose_bytes + pack_bytes))},
                })},
      {"words", Json::make_string(words)},
  });
}

fleet::Result Store::gc_run(const std::string& id) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return fleet::Result::fail(Code::StoreRejected,
                               "the project " + id + " does not stand: " + L.why, kHintReadDoor);
  const std::string objects_dir = L.gitdir + "/objects";
  std::vector<std::pair<std::string, fs::path>> loose;
  std::string why;
  if (!loose_ground(objects_dir, loose, why))
    return fleet::Result::fail(Code::StoreRejected, why, kHintReadDoor);
  if (loose.empty()) {
    fleet::Result ok;
    ok.detail = "nothing loose stands in the project's objects directory; the housekeeping "
                "had nothing to pack";
    return ok;
  }
  // Read every loose object first: one that will not read refuses the whole
  // ask by name, and no byte of the pack is stood until all of them stand.
  std::vector<gc::LooseForPack> objects;
  objects.reserve(loose.size());
  std::vector<fs::path> packed;
  for (const auto& lp : loose) {
    std::string bytes, inflated;
    if (!read_file_bytes(lp.second, bytes, why))
      return fleet::Result::fail(Code::StoreRejected,
                                 "the loose object " + lp.first + " does not read: " + why,
                                 kHintReadDoor);
    if (!gc::inflateZlib(bytes, inflated, why))
      return fleet::Result::fail(Code::StoreRejected,
                                 "the loose object " + lp.first + " does not inflate: " + why,
                                 kHintReadDoor);
    gc::ObjectKind kind;
    std::uint64_t size = 0;
    std::string content;
    if (!gc::objectSplit(inflated, kind, size, content, why))
      return fleet::Result::fail(Code::StoreRejected,
                                 "the loose object " + lp.first + " does not split: " + why,
                                 kHintReadDoor);
    gc::LooseForPack lf;
    switch (kind) {
    case gc::ObjectKind::Blob:
      lf.kind = gc::RecordKind::Blob;
      break;
    case gc::ObjectKind::Commit:
      lf.kind = gc::RecordKind::Commit;
      break;
    case gc::ObjectKind::Tree:
      lf.kind = gc::RecordKind::Tree;
      break;
    case gc::ObjectKind::Tag:
      lf.kind = gc::RecordKind::Tag;
      break;
    }
    lf.content.assign(content.begin(), content.end());
    objects.push_back(std::move(lf));
    packed.push_back(lp.second);
  }
  std::vector<std::uint8_t> pack;
  std::vector<gc::IndexEntry> entries;
  if (!gc::writePack(objects, pack, entries))
    return fleet::Result::fail(Code::StoreRejected,
                               "the pack would not write: the writer refused its own objects",
                               kHintReadDoor);
  std::sort(entries.begin(), entries.end(),
            [](const gc::IndexEntry& a, const gc::IndexEntry& b) { return a.oid < b.oid; });
  if (pack.size() < 20)
    return fleet::Result::fail(Code::StoreRejected,
                               "the pack came back shorter than its own trailer", kHintReadDoor);
  std::array<std::uint8_t, 20> pack_checksum{};
  std::copy(pack.end() - 20, pack.end(), pack_checksum.begin());
  std::vector<std::uint8_t> idx;
  if (!gc::writeIdx(entries, pack_checksum, idx, why))
    return fleet::Result::fail(Code::StoreRejected, "the index would not write: " + why,
                               kHintReadDoor);
  // The pair is verified before a byte lands: an open that reproduces the idx
  // exactly, both checksums agreeing, every base present.
  gc::Packfile pf;
  if (!pf.open(pack, idx, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the pack and its index do not agree: " + why, kHintReadDoor);
  if (pf.count() != entries.size())
    return fleet::Result::fail(
        Code::StoreRejected,
        "the pack holds " + std::to_string(pf.count()) + " objects and the index " +
            std::to_string(entries.size()),
        kHintReadDoor);
  // The pair stands: name it the way git names it (the pack's own sha-1) and
  // land it, then the loose copies go.
  static const char* kHex = "0123456789abcdef";
  std::string pack_hex(40, '0');
  for (std::size_t i = 0; i < 20; ++i) {
    pack_hex[2 * i] = kHex[pack_checksum[i] >> 4];
    pack_hex[2 * i + 1] = kHex[pack_checksum[i] & 0x0fu];
  }
  const fs::path pack_dir = fs::path(objects_dir) / "pack";
  std::error_code ec;
  fs::create_directories(pack_dir, ec);
  if (ec)
    return fleet::Result::fail(Code::StoreRejected,
                               "the pack directory would not stand: " + ec.message(),
                               kHintReadDoor);
  const fs::path pack_file = pack_dir / ("pack-" + pack_hex + ".pack");
  const fs::path idx_file = pack_dir / ("pack-" + pack_hex + ".idx");
  std::string why2;
  if (!atomic_write_bytes(pack_file, std::string(pack.begin(), pack.end()), why2))
    return fleet::Result::fail(Code::StoreRejected, "the pack would not land: " + why2,
                               kHintReadDoor);
  if (!atomic_write_bytes(idx_file, std::string(idx.begin(), idx.end()), why2)) {
    fs::remove(pack_file, ec); // the idx failed: the half-landed pack goes with it
    return fleet::Result::fail(Code::StoreRejected, "the index would not land: " + why2,
                               kHintReadDoor);
  }
  std::size_t removed = 0;
  for (const auto& path : packed)
    removed += fs::remove(path, ec);
  fleet::Result ok;
  ok.detail = "packed " + std::to_string(removed) + " loose objects into " +
              pack_file.filename().string() +
              "; unreachable-object pruning and reflog expiry are not this door's scope";
  return ok;
}

// ---------------------------------------------------------------------------
// The bundle road (SPEC.md#project-studio, studio-bundles, bundles-export).
// Export walks every ref the project's repo carries and states them as one git
// bundle: the closure behind sendPackDelta, the pack behind writePack, the
// frame behind bundle.h. Import lands one the way a push lands: the pack
// through receive.cpp — objects first, then the refs, all of them or none — so
// a bundle that does not stand refuses in the words the pack road already
// speaks. The ols/ sidecar half of the requirement is not here: no zip unit
// stands in the tree, and the register row names the distance.
// ---------------------------------------------------------------------------
Json Store::bundle_export_json(const std::string& id, const std::string& format,
                               std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  gc::Repository repo(L.gitdir);
  std::vector<gc::RefInfo> all;
  if (!repo.allRefs(all))
    return refused(fleet::Result::fail(
                       Code::StoreRejected,
                       "the project's repo refuses to list its own refs: a bundle could not be "
                       "stated from a repo that will not say what it holds",
                       kHintReadDoor),
                   err);
  std::vector<gc::BundleRef> refs;
  std::vector<std::string> tips;
  for (const gc::RefInfo& ri : all) {
    if (ri.name == "HEAD")
      continue; // HEAD is the repo's own pointer, not a ref a bundle carries
    if (ri.oid.to_hex().empty())
      return refused(
          fleet::Result::fail(Code::StoreRejected,
                              "the project's repo holds a ref that resolves to no id: " + ri.name,
                              kHintReadDoor),
          err);
    gc::BundleRef br;
    br.name = ri.name;
    br.oid = ri.oid.to_hex();
    // The tip is stated BEFORE br moves into refs: a moved-from string says
    // nothing, and a tip that says nothing is a tip sendPackDelta refuses.
    tips.push_back(br.oid);
    refs.push_back(std::move(br));
  }
  if (refs.empty())
    return refused(fleet::Result::fail(
                       Code::BadArgs, "the project holds no ref, so a bundle would carry no move",
                       "a bundle carries the repo's refs; this repo has none to carry"),
                   err);

  std::vector<gc::LooseForPack> loose;
  std::string why;
  if (!gc::sendPackDelta(L.gitdir + "/objects", tips, {}, loose, why))
    return refused(fleet::Result::fail(Code::StoreRejected, "the export does not stand: " + why,
                                       kHintReadDoor),
                   err);
  std::vector<std::uint8_t> pack;
  std::vector<gc::IndexEntry> entries;
  if (!gc::writePack(loose, pack, entries))
    return refused(fleet::Result::fail(Code::StoreRejected,
                                       "the objects do not pack: the writer refused them",
                                       kHintReadDoor),
                   err);
  std::string bundle;
  if (!gc::bundleWrite(refs, pack, bundle, why))
    return refused(fleet::Result::fail(Code::StoreRejected, "the bundle does not write: " + why,
                                       kHintReadDoor),
                   err);

  if (format == "zip") {
    // SPEC's bundles-export form: the bundle and the ols/ sidecar as one zip.
    // The sidecar is whatever ols/ actually holds; the manifest says what the
    // zip carries so a reader never has to guess at the member list.
    std::vector<gc::ZipEntry> entries;
    gc::ZipEntry bundle_member;
    bundle_member.name = "bundle.bundle";
    bundle_member.bytes.assign(bundle.begin(), bundle.end());
    entries.push_back(std::move(bundle_member));
    std::size_t sidecar = 0;
    const fs::path ols_root = L.worktree.empty() ? fs::path() : L.worktree / "ols";
    if (!ols_root.empty()) {
      std::error_code ec;
      for (fs::recursive_directory_iterator it(ols_root, fs::directory_options::skip_permission_denied, ec),
           end;
           it != end; it.increment(ec)) {
        if (ec)
          break;
        const fs::path& p = it->path();
        std::error_code sec;
        if (!fs::is_regular_file(p, sec) || sec)
          continue;
        std::string rel = fs::relative(p, ols_root, ec).generic_string();
        if (ec || rel.empty())
          continue;
        std::string bytes;
        if (!read_file_bytes(p, bytes, why))
          return refused(fleet::Result::fail(Code::StoreRejected,
                                             "the sidecar does not read: " + why,
                                             kHintReadDoor),
                          err);
        gc::ZipEntry member;
        member.name = "ols/" + rel;
        member.bytes.assign(bytes.begin(), bytes.end());
        entries.push_back(std::move(member));
        ++sidecar;
      }
    }
    std::vector<Json> ref_names;
    for (const gc::BundleRef& br : refs)
      ref_names.push_back(Json::make_string(br.name));
    std::vector<Json::Pair> meta;
    meta.push_back({"kind", Json::make_string("bundle-export")});
    meta.push_back({"project_id", Json::make_string(id)});
    meta.push_back({"sidecar_files", Json::make_int(static_cast<std::int64_t>(sidecar))});
    meta.push_back({"refs", Json::make_array(ref_names)});
    const std::string meta_s = Json::make_object(std::move(meta)).dump();
    gc::ZipEntry manifest;
    manifest.name = "manifest.json";
    manifest.bytes.assign(meta_s.begin(), meta_s.end());
    entries.push_back(std::move(manifest));
    std::string zip;
    if (!gc::zipWrite(entries, zip, why))
      return refused(
          fleet::Result::fail(Code::StoreRejected, "the zip does not write: " + why,
                              kHintReadDoor),
          err);
    std::vector<Json> zip_refs;
    for (const gc::BundleRef& br : refs) {
      zip_refs.push_back(Json::make_object(std::vector<Json::Pair>{
          {"name", Json::make_string(br.name)}, {"oid", Json::make_string(br.oid)}}));
    }
    return Json::make_object(std::vector<Json::Pair>{
        {"zip_b64", Json::make_string(b64_encode(zip))},
        {"byte_count", Json::make_int(static_cast<std::int64_t>(zip.size()))},
        {"object_count", Json::make_int(static_cast<std::int64_t>(loose.size()))},
        {"refs", Json::make_array(std::move(zip_refs))}});
  }

  std::vector<Json> ref_rows;
  for (const gc::BundleRef& br : refs) {
    ref_rows.push_back(Json::make_object(std::vector<Json::Pair>{
        {"name", Json::make_string(br.name)}, {"oid", Json::make_string(br.oid)}}));
  }
  return Json::make_object(std::vector<Json::Pair>{
      {"bundle_b64", Json::make_string(b64_encode(bundle))},
      {"byte_count", Json::make_int(static_cast<std::int64_t>(bundle.size()))},
      {"object_count", Json::make_int(static_cast<std::int64_t>(loose.size()))},
      {"refs", Json::make_array(std::move(ref_rows))}});
}

Json Store::bundle_import_json(const std::string& id, const Json& body, std::string& err) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  const Json* zb = body.find("zip_b64");
  const Json* jb = body.find("bundle_b64");
  std::string raw;
  if (zb != nullptr && zb->is_string()) {
    std::string zipb;
    std::string b64why;
    if (!b64_decode(zb->as_string(), zipb, b64why))
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the zip is not base64 this door can decode: " + b64why,
                                         "the zip rides as one base64 string under zip_b64"),
                     err);
    std::vector<gc::ZipFile> members;
    if (!gc::zipRead(zipb, members, b64why))
      return refused(fleet::Result::fail(Code::BadArgs, "the zip does not stand: " + b64why,
                                         "a zip is a store-method container: the bundle member "
                                         "first, the ols/ sidecar beside it"),
                     err);
    std::size_t bundle_at = members.size();
    for (std::size_t i = 0; i < members.size(); ++i) {
      const std::string& nm = members[i].name;
      if (nm.size() >= 7 && nm.compare(nm.size() - 7, 7, ".bundle") == 0) {
        if (bundle_at != members.size())
          return refused(fleet::Result::fail(Code::BadArgs,
                                             "two members claim the bundle slot",
                                             "one zip carries one bundle"),
                         err);
        bundle_at = i;
      }
    }
    if (bundle_at == members.size())
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the zip carries no .bundle member",
                                         "the export's zip names its bundle member bundle.bundle"),
                     err);
    raw.assign(members[bundle_at].bytes.begin(), members[bundle_at].bytes.end());
    for (std::size_t i = 0; i < members.size(); ++i) {
      if (i == bundle_at)
        continue;
      const std::string& nm = members[i].name;
      if (nm == "manifest.json")
        continue; // the zip's own manifest, not the sidecar
      if (nm.rfind("ols/", 0) != 0)
        return refused(fleet::Result::fail(Code::BadArgs,
                                           "the member " + nm + " is not under ols/",
                                           "a zip's other members are the ols/ sidecar"),
                       err);
      if (L.bare || L.worktree.empty())
        return refused(fleet::Result::fail(Code::BadArgs,
                                           "a bare project has no worktree to receive the sidecar",
                                           "import the zip where the project stands in a worktree"),
                       err);
      const fs::path dst = L.worktree / nm.substr(4);
      std::error_code ec;
      fs::create_directories(dst.parent_path(), ec);
      if (ec)
        return refused(fleet::Result::fail(Code::Internal,
                                           "making the way for " + nm + ": " + ec.message(),
                                           "the sidecar lands only where its way can stand"),
                       err);
      std::ofstream out(dst, std::ios::binary);
      if (!out)
        return refused(fleet::Result::fail(Code::Internal,
                                           "opening " + nm + " for the write",
                                           "the sidecar lands only where its way can stand"),
                       err);
      out.write(reinterpret_cast<const char*>(members[i].bytes.data()),
                static_cast<std::streamsize>(members[i].bytes.size()));
      out.close();
    }
  } else if (jb != nullptr && jb->is_string()) {
    std::string b64why;
    if (!b64_decode(jb->as_string(), raw, b64why))
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the bundle is not base64 this door can decode: " + b64why,
                                         "the bundle rides as one base64 string under bundle_b64"),
                     err);
  } else {
    return refused(fleet::Result::fail(
                       Code::BadArgs,
                       "the import ask carries no bundle: bundle_b64 or zip_b64 must be a string",
                       "POST /api/project/bundle/import?id=<id> with {\"bundle_b64\": \"...\"} "
                       "or {\"zip_b64\": \"...\"}"),
                   err);
  }
  std::vector<gc::BundleRef> refs;
  std::vector<std::uint8_t> pack;
  std::string pwhy;
  if (!gc::bundleParse(raw, refs, pack, pwhy))
    return refused(fleet::Result::fail(Code::BadArgs, "the bundle does not stand: " + pwhy,
                                       "a bundle is one git bundle: a header line, the refs it "
                                       "carries, and the pack behind them"),
                   err);
  if (refs.empty())
    return refused(fleet::Result::fail(
                       Code::BadArgs, "the bundle carries no ref, so import would move nothing",
                       "a bundle that carries no move is not a bundle; export one that does"),
                   err);

  DirRepo port(L.gitdir);
  std::vector<gc::ReceiveCommand> cmds;
  for (const gc::BundleRef& br : refs) {
    gc::ReceiveCommand c;
    c.name = br.name;
    c.oldOid = std::string(40, '0'); // a create: the old id git states for a new ref
    c.newOid = br.oid;
    cmds.push_back(std::move(c));
  }
  gc::ReceivePolicy policy; // the house defaults: the 64 MiB bound, no protected names, no force
  std::vector<std::pair<std::string, std::string>> results;
  bool pack_failed = false;
  std::string rwhy;
  if (!gc::receive(port, pack, cmds, policy, results, pack_failed, rwhy))
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            pack_failed ? "the bundle does not land: " + rwhy
                                        : "the bundle's refs do not move as one: " + rwhy,
                            "a bundle lands through the road a push lands: objects first, then the "
                            "refs, all of them or none"),
        err);

  std::string refused_words;
  std::vector<Json> moved;
  for (std::size_t i = 0; i < results.size(); ++i) {
    if (!results[i].second.empty()) {
      if (!refused_words.empty())
        refused_words += "; ";
      refused_words += results[i].first + ": " + results[i].second;
    } else {
      moved.push_back(
          Json::make_object(std::vector<Json::Pair>{{"name", Json::make_string(results[i].first)},
                                                    {"oid", Json::make_string(cmds[i].newOid)}}));
    }
  }
  if (!refused_words.empty())
    return refused(fleet::Result::fail(
                       Code::BadArgs, "the bundle's refs do not all land: " + refused_words,
                       "import creates refs and moves nothing that stands: a ref already under "
                       "another id is named here and left as it is, and the objects that passed "
                       "are kept, the way a push keeps what it received"),
                   err);

  return Json::make_object(std::vector<Json::Pair>{
      {"refs_moved", Json::make_int(static_cast<std::int64_t>(moved.size()))},
      {"moved", Json::make_array(std::move(moved))}});
}

// The search door (register §A row "search (paths+issues)"): one query, two
// ranked answers — paths over the project's text at HEAD and issues over their
// title and body — on fleet::bm25, the engine memoryd already rides (its call
// shape is memoryd's: rebuild from (id, text) pairs, search(query, k), hits in
// score-DESC/id-ASC order). An empty query and an unknown id refuse in the
// house quartet; a bare project answers its paths and says in words that no
// issues stand beside it to search.
Json Store::search_json(const std::string& id, const std::string& q, std::int32_t limit,
                        std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);

  // The query law: nothing to rank is a refusal in words, never the corpus
  // answered as if it were the ask. Whitespace is nothing.
  const std::string query = trim(q);
  if (query.empty()) {
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "the search ask carries no query: a search ranks words against the "
                            "project's text and issues",
                            "GET /api/project/search?id=<id>&q=<words>"),
        err);
  }

  const gc::Repository r(L.gitdir);
  gc::ObjectId tip;
  if (!r.readHead(tip)) {
    const HeadFacts H = head_facts(L.gitdir);
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "the search door found no rev to read for project " + id + ": " +
                                (H.words.empty() ? std::string("HEAD does not answer") : H.words),
                            kHintReadDoor),
        err);
  }

  // HEAD's tree: the relation the file and tree doors walk — a commit states a
  // tree; anything else under HEAD is not a state to search.
  std::string why;
  gc::ObjectId tree_id;
  {
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", tip, lo, why)) {
      return refused(fleet::Result::fail(Code::BadArgs,
                                         "the rev HEAD of project " + id +
                                             " answers no readable object (" + why + ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(fleet::Result::fail(Code::StoreRejected,
                                           "the commit at HEAD does not parse: " + why,
                                           kHintReadDoor),
                       err);
      }
      tree_id = c.tree;
    } else if (lo.kind == gc::ObjectKind::Tree) {
      tree_id = tip;
    } else {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the rev HEAD of project " + id + " does not stand over a tree",
                              kHintReadDoor),
          err);
    }
  }

  // The walk: every blob under that tree, in the tree door's own ceiling of
  // files (kMaxWalkFiles). A walk that hits the ceiling says so; a blob over
  // the read cap (kMaxFileBytes) or bearing a NUL in git's probe window
  // (kBinaryProbeBytes) stays out — the door ranks text, and git's own binary
  // reading is the house's.
  std::vector<std::pair<std::string, std::string>> path_docs; // (path, text)
  std::vector<std::pair<gc::ObjectId, std::string>> stack{{tree_id, ""}};
  std::string words;
  bool capped = false;
  while (!stack.empty() && !capped) {
    const auto frame = stack.back();
    stack.pop_back();
    gc::LooseObject lo;
    if (!read_object_any(L.gitdir + "/objects", frame.first, lo, why)) {
      return refused(fleet::Result::fail(Code::StoreRejected,
                                         "the tree of HEAD does not read: " + why, kHintReadDoor),
                     err);
    }
    gc::TreeObject t;
    if (!gc::treeParse(lo.content, t, why)) {
      return refused(fleet::Result::fail(Code::StoreRejected,
                                         "a tree of HEAD does not parse: " + why, kHintReadDoor),
                     err);
    }
    for (const gc::TreeEntry& e : t.entries) {
      if (gc::treeModeDirectory(e.mode)) {
        stack.emplace_back(e.id, frame.second + e.name + "/");
        continue;
      }
      if (path_docs.size() >= kMaxWalkFiles) {
        capped = true;
        break;
      }
      gc::LooseObject bl;
      if (!read_object_any(L.gitdir + "/objects", e.id, bl, why)) {
        return refused(
            fleet::Result::fail(Code::StoreRejected,
                                "the blob " + frame.second + e.name + " does not read: " + why,
                                kHintReadDoor),
            err);
      }
      if (bl.size > kMaxFileBytes)
        continue; // over the door's own read cap: nothing to rank here
      const std::size_t probe = std::min<std::size_t>(bl.content.size(), kBinaryProbeBytes);
      if (bl.content.substr(0, probe).find('\0') != std::string::npos)
        continue; // git's own binary reading: a NUL in the probe window
      path_docs.emplace_back(frame.second + e.name, std::move(bl.content));
    }
  }
  if (capped) {
    words = "the walk stopped at the ceiling of " + std::to_string(kMaxWalkFiles) +
            " files; paths beyond it were not searched";
  }

  // The issues index: title and body of every stored issue, id = the issue id.
  // A bare project keeps no worktree, so no issues stand beside it; the path
  // half still answers and the words name why the issue half is empty — an
  // absence stated, never silent.
  fs::path home;
  std::string iwhy;
  const fleet::Result hk = issues_home_for(L, home, iwhy);
  std::vector<Issue> issues;
  if (hk.ok()) {
    std::vector<std::string> corrupt;
    std::string lwhy;
    issues = load_issues(home, corrupt, lwhy);
    if (!lwhy.empty())
      words = words.empty() ? lwhy : words + "; " + lwhy;
    if (!corrupt.empty()) {
      std::string named;
      for (const std::string& c : corrupt) {
        if (!named.empty())
          named += "; ";
        named += c;
      }
      const std::string part =
          std::to_string(corrupt.size()) + " stored issue file(s) did not read: " + named;
      words = words.empty() ? part : words + "; " + part;
    }
  } else {
    words = words.empty() ? hk.message : words + "; " + hk.message;
  }
  std::vector<std::pair<std::string, std::string>> issue_docs;
  issue_docs.reserve(issues.size());
  for (const Issue& is : issues)
    issue_docs.emplace_back(is.id, is.title + " " + is.body);
  bm25::Index issue_index;
  issue_index.rebuild(std::move(issue_docs));

  bm25::Index path_index;
  path_index.rebuild(std::move(path_docs));

  const std::int32_t cap =
      limit <= 0 ? kDefaultSearchRows : (limit > kMaxSearchRows ? kMaxSearchRows : limit);
  const std::size_t k = static_cast<std::size_t>(cap);

  std::vector<Json> path_rows;
  for (const bm25::Hit& h : path_index.search(query, k)) {
    path_rows.push_back(Json::make_object(std::vector<Json::Pair>{
        {"path", Json::make_string(h.id)}, {"score", Json::make_double(h.score)}}));
  }
  std::vector<Json> issue_rows;
  for (const bm25::Hit& h : issue_index.search(query, k)) {
    const Issue* ip = nullptr;
    for (const Issue& is : issues) {
      if (is.id == h.id) {
        ip = &is;
        break;
      }
    }
    if (ip == nullptr)
      continue; // the index is built from issues; the miss is unreachable
    issue_rows.push_back(
        Json::make_object(std::vector<Json::Pair>{{"id", Json::make_string(ip->id)},
                                                  {"title", Json::make_string(ip->title)},
                                                  {"state", Json::make_string(ip->state)},
                                                  {"severity", Json::make_string(ip->severity)},
                                                  {"score", Json::make_double(h.score)}}));
  }

  std::vector<Json::Pair> body{{"q", Json::make_string(query)},
                               {"paths", Json::make_array(std::move(path_rows))},
                               {"issues", Json::make_array(std::move(issue_rows))}};
  if (!words.empty())
    body.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(body));
}

// ---------------------------------------------------------------------------
// The ssh identity family (register §A row "keys GET / new / trust-host";
// SPEC.md#project-studio remotes-credstore-ssh and remotes-known-hosts): the
// RECORD half of the family, and nothing else — the public half of a key for a
// named remote, and a known-hosts entry, under <worktree>/ols/ssh/ riding the
// one `ols/` exclude rider. What does NOT stand here is named in the hpp block
// above: no keypair generation (crypto.cpp is sha256/hmac), no TOFU probe, no
// dialing, and no reader — the git roads are plain-HTTP and sshx is the control
// plane's executor, documented as not verifying host keys (sshx.hpp:10). The
// answers are redacted: fingerprint and metadata, never the key bytes, and a
// private-key block refuses by name (lead ruling 2026-12-12, ck-1).
// ---------------------------------------------------------------------------
namespace {

// The ssh public-key line law: exactly two tokens, <algorithm> <base64>, and
// the algorithm charset OpenSSH's key types live inside ([A-Za-z0-9@._-] covers
// ssh-ed25519, ssh-rsa, ecdsa-sha2-nistp* and the sk-*@openssh.com families). A
// comment is not part of that shape: the record carries the operator's own
// name, and a third token is refused by naming the shape.
bool valid_ssh_algo_name(const std::string& algo, std::string& why) {
  if (algo.empty() || algo.size() > 64) {
    why = "an algorithm name is 1 to 64 characters; this one is " + std::to_string(algo.size());
    return false;
  }
  for (const char c : algo) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '@' || c == '.' || c == '_' || c == '-';
    if (!ok) {
      why = std::string("'") + c +
            "' is not an algorithm character: an ssh key type is letters, digits, "
            "@, ., _ and -";
      return false;
    }
  }
  return true;
}

// The wire shape of an ssh public key blob: the base64 of the <algorithm> <b64>
// line decodes to the key blob, and the key blob ITSELF opens with the
// algorithm as one length-prefixed string (uint32 big-endian), then the key
// material as the next. This is the shape check — it catches a blob pasted
// under the wrong algorithm — not a key-type check: this tree holds no
// key-pair crypto, so what a key stands for is never asserted here.
bool ssh_blob_shape_ok(const std::string& algo, const std::string& blob, std::string& why) {
  auto read_u32 = [&](std::size_t at, std::uint32_t& out) -> bool {
    if (at + 4 > blob.size())
      return false;
    out = (static_cast<unsigned char>(blob[at]) << 24) |
          (static_cast<unsigned char>(blob[at + 1]) << 16) |
          (static_cast<unsigned char>(blob[at + 2]) << 8) |
          static_cast<unsigned char>(blob[at + 3]);
    return true;
  };
  std::uint32_t algo_len = 0, mat_len = 0;
  if (!read_u32(0, algo_len) || algo_len != algo.size()) {
    why = "the blob does not open with its algorithm as a length-prefixed string";
    return false;
  }
  const std::size_t mat_at = 4 + algo_len;
  if (!read_u32(mat_at, mat_len) || mat_at + 4 + mat_len != blob.size()) {
    why = "the blob does not carry its key material as the next length-prefixed string";
    return false;
  }
  return true;
}

// Fold a hex digest to raw bytes: base64 rides on bytes, and the tree's sha256
// answers hex (store.cpp:439). sha256_hex only ever answers its own alphabet,
// so a pair that does not fold is the caller's fault, never a silent skip.
std::string hex_to_bytes(const std::string& hex) {
  std::string out;
  out.reserve(hex.size() / 2);
  const auto val = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    const int hi = val(hex[i]), lo = val(hex[i + 1]);
    out.push_back(static_cast<char>((hi << 4) | lo));
  }
  return out;
}

// The fingerprint, the shape ssh-keygen -lf answers: "SHA256:" + base64 (no
// padding) of the SHA-256 over the decoded blob.
std::string ssh_fingerprint(const std::string& blob) {
  std::string fp = "SHA256:" + b64_encode(hex_to_bytes(fleet::store::sha256_hex(blob)));
  while (!fp.empty() && fp.back() == '=')
    fp.pop_back();
  return fp;
}

// The private-key guard (lead ruling 2026-12-12): a field that takes "the
// public half" will be pasted a private key by a human within a week. Text
// carrying a PEM private-key header — "BEGIN" with "PRIVATE" standing within
// the next 64 characters — refuses by name; the door never stores what arrived,
// and no answer echoes it.
bool private_key_header_hit(const std::string& text) {
  std::string lower = text;
  for (char& c : lower)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  std::size_t at = 0;
  while ((at = lower.find("begin", at)) != std::string::npos) {
    const std::size_t window = std::min(at + 64, lower.size());
    // The subrange, not find("private", at, window - at): the three-argument overload means "find
    // the string made of the first `count` characters of the literal", so a count of 64 asks for
    // 56 bytes past the end of "private" and matches nothing. Measured (clang++ -std=c++23, same
    // translation unit semantics): two-argument find answers 19, three-argument with count 64
    // answers npos, this subrange answers 14. The three-argument form made this guard dead code
    // from the day it landed - a PEM block walked past it to the line law.
    if (std::string_view(lower).substr(at, window - at).find("private") != std::string_view::npos)
      return true;
    at += 5;
  }
  return false;
}

// The records as they stand on disk: <worktree>/ols/ssh/keys.json and
// <worktree>/ols/ssh/hosts.json, each one JSON array. The public half and the
// host-key blob ARE stored — they are the record — but the answers never echo
// them: fingerprint and metadata only.
struct KeyRecord {
  std::string name, remote, algorithm, fingerprint, public_key, created;
};
struct HostRecord {
  std::string host, key_type, fingerprint, key_b64, created;
};

// The family's home, one directory under the studio's own `ols/` rider. Bare
// projects refuse: no worktree, no home — issues_home_for's law (:6992).
fleet::Result ssh_home_for(const RepoLayout& L, fs::path& dir) {
  if (L.bare) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the project stands bare: the ssh identity lives beside a worktree in <repo>/ols/ssh/, "
        "and a bare repository keeps no worktree",
        kHintReadDoor);
  }
  if (!L.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, L.why, kHintReadDoor);
  }
  dir = L.worktree / "ols" / "ssh";
  return fleet::Result::success();
}

// One record array in, one vector out. An absent file is DATA — nothing stored
// yet is the state a fresh project stands in — and a file that is not the shape
// this door writes refuses by naming the path.
template <typename Rec>
bool load_ssh_records(const fs::path& file, std::vector<Rec>& out, std::string& why) {
  std::error_code ec;
  if (!fs::exists(file, ec)) {
    out.clear();
    return true;
  }
  std::string bytes;
  if (!read_file_bytes(file, bytes, why))
    return false;
  const std::optional<Json> parsed = Json::parse(bytes);
  if (!parsed.has_value() || !parsed->is_array()) {
    why = file.string() + " is not the JSON array of records this door writes";
    return false;
  }
  out.clear();
  for (const Json& row : parsed->as_array()) {
    if (!row.is_object()) {
      why = "a row of " + file.string() + " is not an object";
      return false;
    }
    Rec r;
    bool complete = true;
    const auto take = [&row, &complete](const char* k, std::string& dst) {
      const Json* j = row.find(k);
      if (j == nullptr || !j->is_string()) {
        complete = false;
        return;
      }
      dst = j->as_string();
    };
    if constexpr (std::is_same_v<Rec, KeyRecord>) {
      take("name", r.name);
      take("remote", r.remote);
      take("algorithm", r.algorithm);
      take("fingerprint", r.fingerprint);
      take("public_key", r.public_key);
      take("created", r.created);
    } else {
      take("host", r.host);
      take("key_type", r.key_type);
      take("fingerprint", r.fingerprint);
      take("key_b64", r.key_b64);
      take("created", r.created);
    }
    if (!complete) {
      why = "a row of " + file.string() + " does not carry all its fields as strings";
      return false;
    }
    out.push_back(std::move(r));
  }
  return true;
}

Json key_record_json(const KeyRecord& r) {
  return Json::make_object(
      std::vector<Json::Pair>{{"name", Json::make_string(r.name)},
                              {"remote", Json::make_string(r.remote)},
                              {"algorithm", Json::make_string(r.algorithm)},
                              {"fingerprint", Json::make_string(r.fingerprint)},
                              {"public_key", Json::make_string(r.public_key)},
                              {"created", Json::make_string(r.created)}});
}

Json host_record_json(const HostRecord& r) {
  return Json::make_object(
      std::vector<Json::Pair>{{"host", Json::make_string(r.host)},
                              {"key_type", Json::make_string(r.key_type)},
                              {"fingerprint", Json::make_string(r.fingerprint)},
                              {"key_b64", Json::make_string(r.key_b64)},
                              {"created", Json::make_string(r.created)}});
}

std::string ssh_records_dump(const std::vector<Json>& rows) {
  return Json::make_array(rows).dump();
}

} // namespace

Json Store::keys_json(const std::string& id, std::string& err) const {
  // The redacted answer (lead ruling 2026-12-12): fingerprint and metadata,
  // never the key bytes — the public line stands on disk as the record, and the
  // answer says what a key IS by its fingerprint. An empty table is DATA (the
  // remotes law, :3344).
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  fs::path home;
  fleet::Result hk = ssh_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  std::vector<KeyRecord> recs;
  std::string why;
  const fs::path file = home / "keys.json";
  if (!load_ssh_records(file, recs, why)) {
    err = why;
    return honesty_json(fleet::Result::fail(Code::StoreRejected, why, kHintKeysDoor));
  }
  std::vector<Json> items;
  for (const KeyRecord& r : recs) {
    items.push_back(
        Json::make_object(std::vector<Json::Pair>{{"name", Json::make_string(r.name)},
                                                  {"remote", Json::make_string(r.remote)},
                                                  {"algorithm", Json::make_string(r.algorithm)},
                                                  {"fingerprint", Json::make_string(r.fingerprint)},
                                                  {"created", Json::make_string(r.created)}}));
  }
  return Json::make_array(std::move(items));
}

fleet::Result Store::keys_op(const std::string& id, const std::string& verb, const Json& body) {
  // The unknown-field law by name: store takes {verb, remote, name, public_key},
  // remove takes {verb, name}; anything else is refused, not swallowed.
  static const char* kAllowed[] = {"verb", "remote", "name", "public_key"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a) {
        known = true;
        break;
      }
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the keys door refuses the field \"" + kv.key +
              "\": store takes {remote, name, public_key}, remove takes {name}",
          kHintKeysDoor);
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  fs::path home;
  fleet::Result hk = ssh_home_for(L, home);
  if (!hk.ok())
    return hk;

  std::vector<KeyRecord> recs;
  std::string why;
  const fs::path file = home / "keys.json";
  if (!load_ssh_records(file, recs, why)) {
    return fleet::Result::fail(Code::StoreRejected, why, kHintKeysDoor);
  }

  if (verb == "store") {
    const Json* jn = body.find("name");
    const std::string name = (jn != nullptr && jn->is_string()) ? trim(jn->as_string()) : "";
    const Json* jr = body.find("remote");
    const std::string remote = (jr != nullptr && jr->is_string()) ? trim(jr->as_string()) : "";
    const Json* jp = body.find("public_key");
    const std::string public_key = (jp != nullptr && jp->is_string()) ? trim(jp->as_string()) : "";
    if (name.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the keys ask carries no name: the record stands under the name "
                                 "the operator gives it",
                                 kHintKeysDoor);
    }
    for (const char c : name) {
      if (c == '"' || c == '[' || c == ']' || c == '=' || c == ' ' || c == '\t') {
        return fleet::Result::fail(Code::BadArgs,
                                   "the key name \"" + name +
                                       "\" carries a character the "
                                       "record cannot carry: no spaces or quotes",
                                   kHintKeysDoor);
      }
    }
    if (remote.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the keys door stores a key FOR A NAMED REMOTE: the ask carries "
                                 "no remote",
                                 kHintKeysDoor);
    }
    if (public_key.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the keys ask carries no public_key: the ssh public-key line "
                                 "<algorithm> <base64> is what stands",
                                 kHintKeysDoor);
    }
    // The private-key guard BEFORE any parse: what arrived is named and refused,
    // never stored, never echoed (lead ruling 2026-12-12).
    if (private_key_header_hit(public_key)) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the public_key field carries a private-key block: the keys door stores the PUBLIC "
          "half only, and a private key is never written to any file this tree owns",
          kHintKeysDoor);
    }
    // The line law: exactly two tokens.
    std::vector<std::string> tokens;
    {
      std::istringstream in(public_key);
      std::string tok;
      while (in >> tok)
        tokens.push_back(tok);
    }
    if (tokens.size() != 2) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the public_key field is not the shape <algorithm> <base64>: it carries " +
              std::to_string(tokens.size()) +
              " tokens, and the door takes exactly two — a "
              "comment is not part of that shape",
          kHintKeysDoor);
    }
    std::string algo_why;
    if (!valid_ssh_algo_name(tokens[0], algo_why)) {
      return fleet::Result::fail(
          Code::BadArgs, "the algorithm \"" + tokens[0] + "\" is not an ssh key type: " + algo_why,
          kHintKeysDoor);
    }
    std::string blob;
    if (!b64_decode(tokens[1], blob, algo_why)) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the base64 of the public_key line does not decode: " + algo_why,
                                 kHintKeysDoor);
    }
    if (blob.empty()) {
      return fleet::Result::fail(
          Code::BadArgs, "the base64 of the public_key line decodes to nothing", kHintKeysDoor);
    }
    if (!ssh_blob_shape_ok(tokens[0], blob, algo_why)) {
      return fleet::Result::fail(
          Code::BadArgs, "the public_key line does not stand whole: " + algo_why, kHintKeysDoor);
    }
    // The key stands FOR a remote the project already carries: the remote table
    // is the ask's ground, and a key for a remote that does not stand refuses by
    // naming the remotes that do. No config yet is legal — the remote table is
    // simply empty (remote_op's law, :6221).
    std::vector<ConfigLine> cfg;
    if (!config_parse(fs::path(L.gitdir) / "config", cfg, why)) {
      if (why.find("does not read") == std::string::npos &&
          why.find("not a regular file") != std::string::npos) {
        cfg.clear();
      } else {
        return fleet::Result::fail(Code::StoreRejected,
                                   "the config of project " + id + " does not read: " + why,
                                   kHintKeysDoor);
      }
    }
    std::vector<std::string> known;
    bool remote_stands = false;
    for (const RemoteRow& rr : config_remotes(cfg)) {
      known.push_back(rr.name);
      if (rr.name == remote)
        remote_stands = true;
    }
    if (!remote_stands) {
      std::string named;
      for (std::size_t i = 0; i < known.size(); ++i) {
        if (i)
          named += ", ";
        named += known[i];
      }
      return fleet::Result::fail(Code::BadArgs,
                                 "the project " + id + " does not carry the remote " + remote +
                                     (named.empty() ? std::string("; no remote stands at all")
                                                    : "; the remotes that stand are: " + named),
                                 kHintKeysDoor);
    }
    for (const KeyRecord& r : recs) {
      if (r.name == name) {
        return fleet::Result::fail(Code::BadArgs,
                                   "the project " + id + " already carries the key " + name,
                                   "remove the standing record first, or store under another name");
      }
    }
    KeyRecord r;
    r.name = name;
    r.remote = remote;
    r.algorithm = tokens[0];
    r.fingerprint = ssh_fingerprint(blob);
    r.public_key = tokens[0] + " " + tokens[1];
    r.created = iso_at(now_epoch());
    if (fleet::Result ek = ensure_ols_exclude(L, why); !ek.ok())
      return fleet::Result::fail(Code::StoreRejected, why, kHintKeysDoor);
    std::error_code ec;
    fs::create_directories(home, ec);
    if (ec) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "cannot create " + home.string() + ": " + ec.message(),
                                 kHintKeysDoor);
    }
    recs.push_back(r);
    std::vector<Json> rows;
    for (const KeyRecord& k : recs)
      rows.push_back(key_record_json(k));
    if (!atomic_write_bytes(file, ssh_records_dump(rows), why)) {
      return fleet::Result::fail(Code::StoreRejected, why, kHintKeysDoor);
    }
    fleet::Result ok;
    ok.detail = name + " -> " + remote + ": " + r.fingerprint;
    return ok;
  }

  if (verb == "remove") {
    const Json* jn = body.find("name");
    const std::string name = (jn != nullptr && jn->is_string()) ? trim(jn->as_string()) : "";
    if (name.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the remove ask carries no name: the record stands under the "
                                 "name the operator gave it",
                                 kHintKeysDoor);
    }
    std::size_t found = recs.size();
    for (std::size_t i = 0; i < recs.size(); ++i) {
      if (recs[i].name == name) {
        found = i;
        break;
      }
    }
    if (found == recs.size()) {
      return fleet::Result::fail(
          Code::BadArgs, "no key stands by the name " + name + " for project " + id, kHintKeysDoor);
    }
    recs.erase(recs.begin() + static_cast<std::ptrdiff_t>(found));
    std::vector<Json> rows;
    for (const KeyRecord& k : recs)
      rows.push_back(key_record_json(k));
    if (!atomic_write_bytes(file, ssh_records_dump(rows), why)) {
      return fleet::Result::fail(Code::StoreRejected, why, kHintKeysDoor);
    }
    fleet::Result ok;
    ok.detail = "the key record " + name + " was removed";
    return ok;
  }

  return fleet::Result::fail(
      Code::BadArgs, "the keys door answers store and remove; the ask carried \"" + verb + "\"",
      kHintKeysDoor);
}

Json Store::trust_hosts_json(const std::string& id, std::string& err) const {
  // The redacted answer: host, key type, fingerprint — the shape a known-hosts
  // entry is compared by, never the recorded blob itself. An empty table is
  // DATA (the remotes law, :3344).
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(layout_checked(*p), err);
  fs::path home;
  fleet::Result hk = ssh_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  std::vector<HostRecord> recs;
  std::string why;
  const fs::path file = home / "hosts.json";
  if (!load_ssh_records(file, recs, why)) {
    err = why;
    return honesty_json(fleet::Result::fail(Code::StoreRejected, why, kHintTrustHostDoor));
  }
  std::vector<Json> items;
  for (const HostRecord& r : recs) {
    items.push_back(
        Json::make_object(std::vector<Json::Pair>{{"host", Json::make_string(r.host)},
                                                  {"key_type", Json::make_string(r.key_type)},
                                                  {"fingerprint", Json::make_string(r.fingerprint)},
                                                  {"created", Json::make_string(r.created)}}));
  }
  return Json::make_array(std::move(items));
}

fleet::Result Store::trust_host_op(const std::string& id, const std::string& verb,
                                   const Json& body) {
  static const char* kAllowed[] = {"verb", "host", "key_type", "key_b64"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a) {
        known = true;
        break;
      }
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the trust-host door refuses the field \"" + kv.key +
              "\": record takes {host, key_type, key_b64}, remove takes {host}",
          kHintTrustHostDoor);
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  fs::path home;
  fleet::Result hk = ssh_home_for(L, home);
  if (!hk.ok())
    return hk;

  std::vector<HostRecord> recs;
  std::string why;
  const fs::path file = home / "hosts.json";
  if (!load_ssh_records(file, recs, why)) {
    return fleet::Result::fail(Code::StoreRejected, why, kHintTrustHostDoor);
  }

  if (verb == "record") {
    const Json* jh = body.find("host");
    const std::string host = (jh != nullptr && jh->is_string()) ? trim(jh->as_string()) : "";
    const Json* jt = body.find("key_type");
    const std::string key_type = (jt != nullptr && jt->is_string()) ? trim(jt->as_string()) : "";
    const Json* jb = body.find("key_b64");
    const std::string key_b64 = (jb != nullptr && jb->is_string()) ? trim(jb->as_string()) : "";
    if (host.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the trust-host ask carries no host: the record stands under "
                                 "the host the operator names",
                                 kHintTrustHostDoor);
    }
    if (host.size() > 255) {
      return fleet::Result::fail(Code::BadArgs, "the host \"" + host + "\" is over 255 characters",
                                 kHintTrustHostDoor);
    }
    for (const char c : host) {
      if (c <= ' ' || c == '|' || c == '*') {
        return fleet::Result::fail(
            Code::BadArgs,
            "the host \"" + host +
                "\" carries a character a known-hosts entry cannot carry: "
                "no whitespace, no pipe (the hash separator), no star (the wildcard)",
            kHintTrustHostDoor);
      }
    }
    if (key_type.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the trust-host ask carries no key_type: ssh-ed25519, ssh-rsa "
                                 "and the ecdsa-sha2-nistp* types are what a host stands by",
                                 kHintTrustHostDoor);
    }
    std::string algo_why;
    if (!valid_ssh_algo_name(key_type, algo_why)) {
      return fleet::Result::fail(
          Code::BadArgs, "the key_type \"" + key_type + "\" is not an ssh key type: " + algo_why,
          kHintTrustHostDoor);
    }
    if (key_b64.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the trust-host ask carries no key_b64: the host key rides as "
                                 "one base64 string",
                                 kHintTrustHostDoor);
    }
    // The private-key guard (lead ruling 2026-12-12): named, refused, never stored.
    if (private_key_header_hit(key_b64)) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the key_b64 field carries a private-key block: the trust-host door records the "
          "host's PUBLIC key only, and a private key is never written to any file this tree owns",
          kHintTrustHostDoor);
    }
    std::string blob;
    if (!b64_decode(key_b64, blob, algo_why)) {
      return fleet::Result::fail(Code::BadArgs, "the key_b64 does not decode: " + algo_why,
                                 kHintTrustHostDoor);
    }
    if (blob.empty()) {
      return fleet::Result::fail(Code::BadArgs, "the key_b64 decodes to nothing",
                                 kHintTrustHostDoor);
    }
    // Duplicate law: the same host and type already standing with the SAME key
    // refuses as already recorded; with a DIFFERENT key it refuses as a host-key
    // change, naming the fingerprint recorded — a changed key is a fact the
    // operator decides on, never a record this door silently replaces.
    for (const HostRecord& r : recs) {
      if (r.host == host && r.key_type == key_type) {
        if (r.key_b64 == key_b64) {
          return fleet::Result::fail(
              Code::BadArgs, "the project " + id + " already records " + host + " " + key_type,
              "remove the standing entry first, or record another key type for the host");
        }
        return fleet::Result::fail(
            Code::BadArgs,
            "the project " + id + " already records " + host + " " + key_type +
                " under a "
                "different key: the recorded fingerprint is " +
                r.fingerprint +
                ", and a host-key change is the operator's decision, not a silent overwrite",
            kHintTrustHostDoor);
      }
    }
    HostRecord r;
    r.host = host;
    r.key_type = key_type;
    r.key_b64 = key_b64;
    r.fingerprint = ssh_fingerprint(blob);
    r.created = iso_at(now_epoch());
    if (fleet::Result ek = ensure_ols_exclude(L, why); !ek.ok())
      return fleet::Result::fail(Code::StoreRejected, why, kHintTrustHostDoor);
    std::error_code ec;
    fs::create_directories(home, ec);
    if (ec) {
      return fleet::Result::fail(Code::StoreRejected,
                                 "cannot create " + home.string() + ": " + ec.message(),
                                 kHintTrustHostDoor);
    }
    recs.push_back(r);
    std::vector<Json> rows;
    for (const HostRecord& h : recs)
      rows.push_back(host_record_json(h));
    if (!atomic_write_bytes(file, ssh_records_dump(rows), why)) {
      return fleet::Result::fail(Code::StoreRejected, why, kHintTrustHostDoor);
    }
    fleet::Result ok;
    ok.detail = host + " " + key_type + ": " + r.fingerprint;
    return ok;
  }

  if (verb == "remove") {
    const Json* jh = body.find("host");
    const std::string host = (jh != nullptr && jh->is_string()) ? trim(jh->as_string()) : "";
    if (host.empty()) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the remove ask carries no host: the entry stands under the "
                                 "host the operator named",
                                 kHintTrustHostDoor);
    }
    std::vector<HostRecord> kept;
    std::size_t dropped = 0;
    for (const HostRecord& r : recs) {
      if (r.host == host) {
        ++dropped;
        continue;
      }
      kept.push_back(r);
    }
    if (dropped == 0) {
      return fleet::Result::fail(Code::BadArgs,
                                 "no entry stands for the host " + host + " in project " + id,
                                 kHintTrustHostDoor);
    }
    std::vector<Json> rows;
    for (const HostRecord& h : kept)
      rows.push_back(host_record_json(h));
    if (!atomic_write_bytes(file, ssh_records_dump(rows), why)) {
      return fleet::Result::fail(Code::StoreRejected, why, kHintTrustHostDoor);
    }
    fleet::Result ok;
    ok.detail = std::to_string(dropped) + " entr" + (dropped == 1 ? "y was" : "ies were") +
                " removed for " + host;
    return ok;
  }

  return fleet::Result::fail(Code::BadArgs,
                             "the trust-host door answers record and remove; the ask carried \"" +
                                 verb + "\"",
                             kHintTrustHostDoor);
}

// The tree door's issue-count badges: path -> how many issues name it. Every
// stored issue counts, open or closed; the count is a weight, not a state.
// It stands outside the anonymous namespace because the tree door and this
// tally are one translation unit's two ends of a single name.
void issue_counts_for(const RepoLayout& L, std::map<std::string, int>& out) {
  fs::path home;
  std::string why;
  if (!issues_home_for(L, home, why).ok())
    return;
  std::vector<std::string> corrupt;
  std::string lwhy;
  for (const Issue& is : load_issues(home, corrupt, lwhy)) {
    for (const IssueFile& f : is.files)
      out[f.path] += 1;
  }
}

Json Store::issues_json(const std::string& id, const std::string& state, const std::string& file,
                        bool compact, std::int32_t limit, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) {
    err = refusal.message;
    return honesty_json(refusal);
  }
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok()) {
    // The refusal sentence lives in the Result; `why` stays empty on the bare
    // and unreadable branches, so the door must carry the Result's message or
    // the read answers 200 with a refusal inside (off by one code, loud once).
    err = hk.message;
    return honesty_json(hk);
  }
  if (!state.empty() && state != "open" && state != "closed" && state != "all") {
    const std::string bw = "the state ask \"" + state + "\" is not open, closed or all";
    err = bw;
    return honesty_json(fleet::Result::fail(
        Code::BadArgs, bw, "GET /api/project/issues?id=<id>&state=open|closed|all"));
  }
  std::vector<std::string> corrupt;
  std::string lwhy;
  const std::vector<Issue> all = load_issues(home, corrupt, lwhy);
  if (!lwhy.empty()) {
    err = lwhy;
    return honesty_json(fleet::Result::fail(Code::StoreRejected, lwhy, kHintReadDoor));
  }
  std::vector<const Issue*> match;
  for (const Issue& is : all) {
    if (state == "open" && is.state != "open")
      continue;
    if (state == "closed" && is.state != "closed")
      continue;
    if (!file.empty()) {
      bool hit = false;
      for (const IssueFile& f : is.files) {
        if (f.path == file)
          hit = true;
      }
      if (!hit)
        continue;
    }
    match.push_back(&is);
  }
  std::vector<Json> rows;
  std::string words;
  const std::size_t cap = limit > 0 ? static_cast<std::size_t>(limit) : 200;
  if (match.size() > cap) {
    words = "the listing stopped at " + std::to_string(cap) + "; " +
            std::to_string(match.size() - cap) + " more stand beyond the ceiling";
    match.resize(cap);
  }
  for (const Issue* ip : match)
    rows.push_back(issue_to_json(*ip, compact));
  if (!corrupt.empty()) {
    std::string named;
    for (const std::string& c : corrupt) {
      if (!named.empty())
        named += "; ";
      named += c;
    }
    const std::string part =
        std::to_string(corrupt.size()) + " stored issue file(s) did not read: " + named;
    words = words.empty() ? part : words + "; " + part;
  }
  std::vector<Json::Pair> body{{"issues", Json::make_array(std::move(rows))}};
  if (!words.empty())
    body.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(body));
}

Json Store::issue_json(const std::string& id, const std::string& issue_id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) {
    err = refusal.message;
    return honesty_json(refusal);
  }
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok()) {
    err = hk.message; // as in issues_json: the door carries the Result's sentence
    return honesty_json(hk);
  }
  Issue is;
  const fleet::Result op = open_issue(home, issue_id, is);
  if (!op.ok()) {
    err = op.message;
    return honesty_json(op);
  }
  return issue_to_json(is, false);
}

fleet::Result Store::issue_new(const std::string& id, const Json& body) {
  static const char* kAllowed[] = {"title", "body", "severity", "files", "labels"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a)
        known = true;
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the new-issue ask carries a key (" + kv.key +
              ") this door does not read; it reads title, body, severity, files and labels",
          "POST /api/project/issues?id=<id> with {title, body?, severity?, files?, labels?}");
    }
  }
  const Json* jt = body.find("title");
  if (jt == nullptr || !jt->is_string()) {
    return fleet::Result::fail(Code::BadArgs, "the new-issue ask carries no title string",
                               "POST /api/project/issues?id=<id> with {title, ...}");
  }
  const std::string title = jt->as_string();
  if (title.empty() || title.size() > 200) {
    return fleet::Result::fail(Code::BadArgs,
                               "the title must be 1..200 chars; this ask's is " +
                                   std::to_string(title.size()),
                               "carry a title of 1..200 chars");
  }
  std::string body_text;
  if (const Json* jb = body.find("body")) {
    if (!jb->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the body, when carried, must be a string",
                                 "carry body as a string or leave it out");
    }
    body_text = jb->as_string();
    if (body_text.size() > 65536) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the body is " + std::to_string(body_text.size()) +
                                     " chars; the ceiling is 65536",
                                 "carry a body of at most 65536 chars");
    }
  }
  std::string severity = "note";
  if (const Json* js = body.find("severity")) {
    if (!js->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "severity must be a string when carried",
                                 "carry note, bug, want or blocker");
    }
    severity = js->as_string();
    if (!severity_ok(severity)) {
      return fleet::Result::fail(Code::BadArgs,
                                 "severity \"" + severity + "\" is not note, bug, want or blocker",
                                 "carry note, bug, want or blocker");
    }
  }
  std::vector<IssueFile> files;
  if (const Json* jf = body.find("files")) {
    if (!jf->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "files must be an array",
                                 "carry files as [{path, line?, commit?}, ...]");
    }
    std::string fwhy;
    if (!parse_issue_files(*jf, files, fwhy)) {
      return fleet::Result::fail(Code::BadArgs, fwhy,
                                 "carry files as [{path, line?, commit?}, ...]");
    }
  }
  std::vector<std::string> labels;
  if (const Json* jl = body.find("labels")) {
    if (!jl->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "labels must be an array",
                                 "carry labels as [\"tag\", ...]");
    }
    std::string lwhy;
    if (!parse_issue_labels(*jl, labels, lwhy)) {
      return fleet::Result::fail(Code::BadArgs, lwhy, "carry at most 8 labels of 1..40 chars");
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok())
    return hk;
  fleet::Result ek = ensure_ols_exclude(L, why);
  if (!ek.ok())
    return ek;
  std::error_code ec;
  fs::create_directories(home, ec);
  if (ec) {
    return fleet::Result::fail(Code::StoreRejected,
                               std::string("cannot create ") + home.string() + ": " + ec.message(),
                               kHintReadDoor);
  }
  const std::int64_t now = std::time(nullptr);
  const std::string created = iso_at(now);
  const std::string h8 = fleet::store::sha256_hex(title).substr(0, 8);
  std::string stem;
  for (int seq = 1; seq <= 999 && stem.empty(); ++seq) {
    const std::string h12 =
        fleet::store::sha256_hex(id + "|" + title + "|" + created + "|" + std::to_string(seq))
            .substr(0, 12);
    const std::string cand = "issue-" + h12 + "-" + h8;
    std::error_code ee;
    if (!fs::exists(home / (cand + ".json"), ee))
      stem = cand;
  }
  if (stem.empty()) {
    return fleet::Result::fail(Code::StoreRejected,
                               "the directory already holds 999 same-second issues of this "
                               "title; wait a second and file again",
                               kHintReadDoor);
  }
  Issue is;
  is.id = stem;
  is.title = title;
  is.body = body_text;
  is.severity = severity;
  is.files = std::move(files);
  is.labels = std::move(labels);
  is.created_at = created;
  is.updated_at = created;
  const fleet::Result w = write_issue(home / (stem + ".json"), is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = "filed " + stem + ": " + title + " under project " + id;
  ok.detail = (home / (stem + ".json")).string() + "\n";
  return ok;
}

fleet::Result Store::issue_edit(const std::string& id, const std::string& issue_id,
                                const Json& body) {
  static const char* kAllowed[] = {"title", "body", "severity", "files", "labels"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a)
        known = true;
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the edit ask carries a key (" + kv.key +
              ") this door does not read; it reads title, body, severity, files and labels, "
              "and state moves only through close/reopen",
          "POST /api/project/issues/edit?id=<id>&issue=<issue-id> with the fields to change");
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok())
    return hk;
  Issue is;
  const fleet::Result op = open_issue(home, issue_id, is);
  if (!op.ok())
    return op;
  if (const Json* jt = body.find("title")) {
    if (!jt->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the title, when carried, must be a string",
                                 "carry a 1..200 char title");
    }
    const std::string t = jt->as_string();
    if (t.empty() || t.size() > 200) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the title must be 1..200 chars; this edit's is " +
                                     std::to_string(t.size()),
                                 "carry a title of 1..200 chars");
    }
    is.title = t;
  }
  if (const Json* jb = body.find("body")) {
    if (!jb->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the body, when carried, must be a string",
                                 "carry body as a string");
    }
    const std::string b = jb->as_string();
    if (b.size() > 65536) {
      return fleet::Result::fail(
          Code::BadArgs, "the body is " + std::to_string(b.size()) + " chars; the ceiling is 65536",
          "carry a body of at most 65536 chars");
    }
    is.body = b;
  }
  if (const Json* js = body.find("severity")) {
    if (!js->is_string() || !severity_ok(js->as_string())) {
      return fleet::Result::fail(Code::BadArgs,
                                 "severity must be note, bug, want or blocker when carried",
                                 "carry note, bug, want or blocker");
    }
    is.severity = js->as_string();
  }
  if (const Json* jf = body.find("files")) {
    if (!jf->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "files must be an array",
                                 "carry files as [{path, line?, commit?}, ...]");
    }
    std::vector<IssueFile> fs2;
    std::string fwhy;
    if (!parse_issue_files(*jf, fs2, fwhy)) {
      return fleet::Result::fail(Code::BadArgs, fwhy,
                                 "carry files as [{path, line?, commit?}, ...]");
    }
    is.files = std::move(fs2);
  }
  if (const Json* jl = body.find("labels")) {
    if (!jl->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "labels must be an array",
                                 "carry labels as [\"tag\", ...]");
    }
    std::vector<std::string> ls;
    std::string lwhy;
    if (!parse_issue_labels(*jl, ls, lwhy)) {
      return fleet::Result::fail(Code::BadArgs, lwhy, "carry at most 8 labels of 1..40 chars");
    }
    is.labels = std::move(ls);
  }
  is.updated_at = iso_at(std::time(nullptr));
  const fleet::Result w = write_issue(home / (issue_id + ".json"), is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = "edited " + issue_id + ": " + is.title;
  ok.detail = (home / (issue_id + ".json")).string() + "\n";
  return ok;
}

fleet::Result Store::issue_comment(const std::string& id, const std::string& issue_id,
                                   const Json& body) {
  for (const Json::Pair& kv : body.members()) {
    if (kv.key != "body") {
      return fleet::Result::fail(Code::BadArgs,
                                 "the comment ask carries a key (" + kv.key +
                                     ") this door does not read; it reads body",
                                 "POST /api/project/issues/comment?id=<id>&issue=<issue-id> "
                                 "with {body}");
    }
  }
  const Json* jb = body.find("body");
  if (jb == nullptr || !jb->is_string()) {
    return fleet::Result::fail(Code::BadArgs, "the comment ask carries no body string",
                               "carry {body: \"...\"} in the ask");
  }
  const std::string text = jb->as_string();
  if (text.empty()) {
    return fleet::Result::fail(Code::BadArgs, "the comment body is empty; a comment says something",
                               "carry a non-empty body");
  }
  if (text.size() > 16384) {
    return fleet::Result::fail(Code::BadArgs,
                               "the comment is " + std::to_string(text.size()) +
                                   " chars; the ceiling is 16384",
                               "carry a comment of at most 16384 chars");
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok())
    return hk;
  Issue is;
  const fleet::Result op = open_issue(home, issue_id, is);
  if (!op.ok())
    return op;
  IssueComment c;
  c.at = iso_at(std::time(nullptr));
  c.who = "studio";
  c.body = text;
  is.comments.push_back(c);
  is.updated_at = c.at;
  const fleet::Result w = write_issue(home / (issue_id + ".json"), is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message =
      "comment added to " + issue_id + " (" + std::to_string(is.comments.size()) + " total)";
  return ok;
}

fleet::Result Store::issue_state(const std::string& id, const std::string& issue_id, bool open) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok())
    return hk;
  Issue is;
  const fleet::Result op = open_issue(home, issue_id, is);
  if (!op.ok())
    return op;
  if (open) {
    if (is.state == "open") {
      return fleet::Result::fail(Code::BadArgs,
                                 "issue " + issue_id +
                                     " is already open; reopening what is open says nothing new",
                                 "list the project's closed issues and carve one");
    }
    is.state = "open";
  } else {
    if (is.state == "closed") {
      return fleet::Result::fail(Code::BadArgs,
                                 "issue " + issue_id +
                                     " is already closed; closing what is closed says nothing "
                                     "new",
                                 "list the project's open issues and carve one");
    }
    is.state = "closed";
  }
  is.updated_at = iso_at(std::time(nullptr));
  const fleet::Result w = write_issue(home / (issue_id + ".json"), is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = std::string(open ? "reopened " : "closed ") + issue_id + ": " + is.title;
  return ok;
}

fleet::Result Store::issue_link(const std::string& id, const std::string& issue_id,
                                const Json& body) {
  for (const Json::Pair& kv : body.members()) {
    if (kv.key != "prs" && kv.key != "commits") {
      return fleet::Result::fail(Code::BadArgs,
                                 "the link ask carries a key (" + kv.key +
                                     ") this door does not read; it reads prs and commits",
                                 "POST /api/project/issues/link?id=<id>&issue=<issue-id> with "
                                 "{prs?, commits?}");
    }
  }
  std::vector<int> prs;
  std::vector<std::string> commits;
  if (const Json* jp = body.find("prs")) {
    if (!jp->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "prs must be an array of numbers",
                                 "carry prs as [12, 13, ...]");
    }
    std::size_t i = 0;
    for (const Json& e : jp->as_array()) {
      const std::string at = "prs[" + std::to_string(i) + "]";
      ++i;
      if (!e.is_number()) {
        return fleet::Result::fail(Code::BadArgs, at + " must be a number", "carry pr numbers");
      }
      const std::int64_t n = e.as_int64();
      if (n < 1) {
        return fleet::Result::fail(Code::BadArgs, at + " must be at least 1",
                                   "a pull request number starts at 1");
      }
      prs.push_back(static_cast<int>(n));
    }
  }
  if (const Json* jc = body.find("commits")) {
    if (!jc->is_array()) {
      return fleet::Result::fail(Code::BadArgs, "commits must be an array of strings",
                                 "carry commits as [\"abc123...\", ...]");
    }
    std::size_t i = 0;
    for (const Json& e : jc->as_array()) {
      const std::string at = "commits[" + std::to_string(i) + "]";
      ++i;
      if (!e.is_string() || !hex_len(e.as_string(), 4, 40)) {
        return fleet::Result::fail(Code::BadArgs, at + " must be 4..40 hex chars",
                                   "carry commit shas or their unique prefixes");
      }
      commits.push_back(e.as_string());
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  std::string why;
  fleet::Result hk = issues_home_for(L, home, why);
  if (!hk.ok())
    return hk;
  Issue is;
  const fleet::Result op = open_issue(home, issue_id, is);
  if (!op.ok())
    return op;
  int added = 0;
  for (int n : prs) {
    bool seen = false;
    for (int have : is.prs) {
      if (have == n)
        seen = true;
    }
    if (!seen) {
      is.prs.push_back(n);
      ++added;
    }
  }
  for (const std::string& c : commits) {
    bool seen = false;
    for (const std::string& have : is.commits) {
      if (have == c)
        seen = true;
    }
    if (!seen) {
      is.commits.push_back(c);
      ++added;
    }
  }
  is.updated_at = iso_at(std::time(nullptr));
  const fleet::Result w = write_issue(home / (issue_id + ".json"), is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = added == 0 ? "the links to " + issue_id + " were already all there; nothing changed"
                          : "linked " + std::to_string(added) + " new entr" +
                                (added == 1 ? "y" : "ies") + " to " + issue_id;
  return ok;
}

// ---------------------------------------------------------------------------
// The Store doors of phase F.
// ---------------------------------------------------------------------------

Json Store::pulls_json(const std::string& id, const std::string& state, bool compact,
                       std::int32_t limit, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  if (!state.empty() && state != "open" && state != "merged" && state != "closed" &&
      state != "all") {
    const std::string bw = "the state ask \"" + state + "\" is not open, merged, closed or all";
    err = bw;
    return honesty_json(fleet::Result::fail(
        Code::BadArgs, bw, "GET /api/project/pulls?id=<id>&state=open|merged|closed|all"));
  }
  std::vector<std::string> corrupt;
  std::string lwhy;
  std::vector<Pull> all = load_pulls(home, corrupt, lwhy);
  if (!lwhy.empty()) {
    err = lwhy;
    return honesty_json(fleet::Result::fail(Code::StoreRejected, lwhy, kHintReadDoor));
  }
  std::vector<const Pull*> match;
  for (const Pull& p : all) {
    if (!state.empty() && state != "all" && p.state != state)
      continue;
    match.push_back(&p);
  }
  std::sort(match.begin(), match.end(), [](const Pull* a, const Pull* b) {
    return a->number > b->number; // newest first: the list reads top-down
  });
  std::vector<Json> rows;
  std::string words;
  const std::size_t cap = limit > 0 ? static_cast<std::size_t>(limit) : 200;
  if (match.size() > cap) {
    words = "the listing stopped at " + std::to_string(cap) + "; " +
            std::to_string(match.size() - cap) + " more stand beyond the ceiling";
    match.resize(cap);
  }
  for (const Pull* pp : match)
    rows.push_back(pull_to_json(*pp, compact));
  if (!corrupt.empty()) {
    std::string named;
    for (const std::string& c : corrupt) {
      if (!named.empty())
        named += "; ";
      named += c;
    }
    const std::string part =
        std::to_string(corrupt.size()) + " stored pull file(s) did not read: " + named;
    words = words.empty() ? part : words + "; " + part;
  }
  std::vector<Json::Pair> body{{"pulls", Json::make_array(std::move(rows))}};
  if (!words.empty())
    body.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(body));
}

Json Store::pull_json(const std::string& id, std::int32_t pull_no, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return refused(op, err);
  return pull_to_json(is, false);
}

fleet::Result Store::pull_new(const std::string& id, const Json& body) {
  static const char* kAllowed[] = {"head", "base", "title", "body", "who"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a)
        known = true;
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the pull ask carries a key (" + kv.key +
              ") this door does not read; it reads head, base, title, body and who",
          "POST /api/project/pulls?id=<id> with {head, base, title, body?, who?}");
    }
  }
  const Json* jh = body.find("head");
  const Json* jb = body.find("base");
  const Json* jt = body.find("title");
  if (jh == nullptr || !jh->is_string() || jh->as_string().empty()) {
    return fleet::Result::fail(Code::BadArgs, "the pull ask carries no head branch",
                               "POST /api/project/pulls?id=<id> with {head, base, title, ...}");
  }
  if (jb == nullptr || !jb->is_string() || jb->as_string().empty()) {
    return fleet::Result::fail(Code::BadArgs, "the pull ask carries no base branch",
                               "POST /api/project/pulls?id=<id> with {head, base, title, ...}");
  }
  if (jt == nullptr || !jt->is_string()) {
    return fleet::Result::fail(Code::BadArgs, "the pull ask carries no title string",
                               "POST /api/project/pulls?id=<id> with {head, base, title, ...}");
  }
  const std::string head = jh->as_string();
  const std::string base = jb->as_string();
  const std::string title = jt->as_string();
  if (title.empty() || title.size() > 200) {
    return fleet::Result::fail(Code::BadArgs,
                               "the title must be 1..200 chars; this ask's is " +
                                   std::to_string(title.size()),
                               "carry a title of 1..200 chars");
  }
  std::string body_text;
  if (const Json* jbody = body.find("body")) {
    if (!jbody->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the body, when carried, must be a string",
                                 "carry body as a string or leave it out");
    }
    body_text = jbody->as_string();
    if (body_text.size() > 65536) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the body is " + std::to_string(body_text.size()) +
                                     " chars; the ceiling is 65536",
                                 "carry a body of at most 65536 chars");
    }
  }
  std::string who = "studio";
  if (const Json* jw = body.find("who")) {
    if (!jw->is_string() || jw->as_string().empty()) {
      return fleet::Result::fail(Code::BadArgs, "the who, when carried, must be a non-empty string",
                                 "carry who as a string or leave it out");
    }
    who = jw->as_string();
    if (who.size() > 120) {
      return fleet::Result::fail(
          Code::BadArgs, "the who is " + std::to_string(who.size()) + " chars; the ceiling is 120",
          "carry a who of at most 120 chars");
    }
  }
  if (head == base) {
    return fleet::Result::fail(Code::BadArgs,
                               "a pull request does not run into the branch it comes from: head "
                               "and base are both \"" +
                                   head + "\"",
                               "name two branches: the one that carries the work and the one it "
                               "lands in");
  }
  fleet::Result refusal;
  const std::optional<Project> pr = find_fresh(paths_.registry, id, refusal);
  if (!pr.has_value())
    return refusal;
  const RepoLayout L = layout_of(*pr);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  fleet::Result ek;
  {
    std::string why;
    ek = ensure_ols_exclude(L, why);
    if (!ek.ok())
      return ek;
  }
  // Both branches must stand before a record is written for them: a pull
  // against a branch that does not exist is a lie on paper.
  gc::Repository repo(L.gitdir);
  for (const std::string* name : {&head, &base}) {
    gc::ObjectId oid;
    if (repo.resolveRef("refs/heads/" + *name, oid) != gc::RefStatus::Ok) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the branch " + *name + " stands as no ref of project " + id,
                                 "create the branch first — POST /api/project/branch with "
                                 "{verb:\"create\", name:\"...\"}");
    }
  }
  std::error_code ec;
  fs::create_directories(home, ec);
  if (ec) {
    return fleet::Result::fail(Code::StoreRejected,
                               std::string("cannot create ") + home.string() + ": " + ec.message(),
                               kHintReadDoor);
  }
  std::vector<std::string> corrupt;
  std::string lwhy;
  const std::vector<Pull> existing = load_pulls(home, corrupt, lwhy);
  for (const Pull& p : existing) {
    if (p.state == "open" && p.head == head && p.base == base) {
      return fleet::Result::fail(
          Code::BadArgs,
          "pull " + std::to_string(p.number) + " is already open from " + head + " into " + base,
          "comment on or merge the pull that stands, or open a different pair of branches");
    }
  }
  const int number = mint_pull_number(existing, home);
  const std::string at = iso_at(now_epoch());
  Pull p;
  p.number = number;
  p.title = title;
  p.state = "open";
  p.head = head;
  p.base = base;
  p.body = body_text;
  p.author = who;
  p.created_at = at;
  p.updated_at = at;
  const fs::path file = home / std::to_string(number) / "record.json";
  std::string why;
  const fleet::Result w = write_pull(file, p, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message =
      "opened pull " + std::to_string(number) + ": " + title + " (" + head + " into " + base + ")";
  ok.detail = file.string() + "\n";
  return ok;
}

fleet::Result Store::pull_comment(const std::string& id, std::int32_t pull_no, const Json& body) {
  for (const Json::Pair& kv : body.members()) {
    if (kv.key != "body" && kv.key != "who") {
      return fleet::Result::fail(Code::BadArgs,
                                 "the comment ask carries a key (" + kv.key +
                                     ") this door does not read; it reads body and who",
                                 "POST /api/project/pulls/comment?id=<id>&pull=<n> with {body}");
    }
  }
  const Json* jb = body.find("body");
  if (jb == nullptr || !jb->is_string()) {
    return fleet::Result::fail(Code::BadArgs, "the comment ask carries no body string",
                               "carry {body: \"...\"} in the ask");
  }
  const std::string text = jb->as_string();
  if (text.empty()) {
    return fleet::Result::fail(Code::BadArgs, "the comment body is empty; a comment says something",
                               "carry a non-empty body");
  }
  if (text.size() > 16384) {
    return fleet::Result::fail(Code::BadArgs,
                               "the comment is " + std::to_string(text.size()) +
                                   " chars; the ceiling is 16384",
                               "carry a comment of at most 16384 chars");
  }
  std::string who = "studio";
  if (const Json* jw = body.find("who")) {
    if (!jw->is_string() || jw->as_string().empty()) {
      return fleet::Result::fail(Code::BadArgs, "the who, when carried, must be a non-empty string",
                                 "carry who as a string or leave it out");
    }
    who = jw->as_string();
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return op;
  if (is.state != "open") {
    return fleet::Result::fail(
        Code::BadArgs,
        "pull " + std::to_string(pull_no) + " is " + is.state +
            "; a closed conversation takes no "
            "new word",
        "reopen the conversation, or carry the word where the work stands now");
  }
  PullComment c;
  c.who = who;
  c.at = iso_at(now_epoch());
  c.body = text;
  is.comments.push_back(c);
  is.updated_at = c.at;
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = "comment added to pull " + std::to_string(pull_no) + " (" +
               std::to_string(is.comments.size()) + " total)";
  return ok;
}

fleet::Result Store::pull_approve(const std::string& id, std::int32_t pull_no, const Json& body,
                                  bool approving) {
  for (const Json::Pair& kv : body.members()) {
    if (kv.key != "body" && kv.key != "who") {
      return fleet::Result::fail(
          Code::BadArgs,
          "the ask carries a key (" + kv.key +
              ") this door does not read; it reads body and who — the verdict is the door",
          "POST /api/project/pulls/approve?id=<id>&pull=<n> or /pulls/request-changes with "
          "{body?, who?}");
    }
  }
  std::string who = "studio";
  if (const Json* jw = body.find("who")) {
    if (!jw->is_string() || jw->as_string().empty()) {
      return fleet::Result::fail(Code::BadArgs, "the who, when carried, must be a non-empty string",
                                 "carry who as a string or leave it out");
    }
    who = jw->as_string();
  }
  std::string text;
  if (const Json* jb = body.find("body")) {
    if (!jb->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the body, when carried, must be a string",
                                 "carry body as a string or leave it out");
    }
    text = jb->as_string();
    if (text.size() > 16384) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the body is " + std::to_string(text.size()) +
                                     " chars; the ceiling is 16384",
                                 "carry a body of at most 16384 chars");
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return op;
  if (is.state != "open") {
    return fleet::Result::fail(Code::BadArgs,
                               "pull " + std::to_string(pull_no) + " is " + is.state +
                                   "; an approval signs work that can still move",
                               "the verdict stands on an open pull request");
  }
  PullApproval a;
  a.who = who;
  a.verdict = approving ? "approve" : "request-changes";
  a.at = iso_at(now_epoch());
  a.body = text;
  is.approvals.push_back(a);
  is.updated_at = a.at;
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = std::string(approving ? "approved" : "asked for changes on") + " pull " +
               std::to_string(pull_no) + " as " + who + " (" + std::to_string(is.approvals.size()) +
               " verdicts on record)";
  return ok;
}

fleet::Result Store::pull_close(const std::string& id, std::int32_t pull_no) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return op;
  if (is.state == "closed") {
    return fleet::Result::fail(Code::BadArgs,
                               "pull " + std::to_string(pull_no) +
                                   " is already closed; closing what is closed says nothing new",
                               "list the project's open pull requests and carve one");
  }
  if (is.state == "merged") {
    return fleet::Result::fail(Code::BadArgs,
                               "pull " + std::to_string(pull_no) +
                                   " is merged; a merged pull is not closed, it is done",
                               "a merged pull keeps its record as the account of the merge");
  }
  // The refusal with words: a head branch carrying commits the base has not
  // seen would lose them if the pull closed around them.
  gc::Repository repo(L.gitdir);
  gc::ObjectId head_oid, base_oid;
  const bool head_ok = repo.resolveRef("refs/heads/" + is.head, head_oid) == gc::RefStatus::Ok;
  const bool base_ok = repo.resolveRef("refs/heads/" + is.base, base_oid) == gc::RefStatus::Ok;
  if (head_ok && base_ok) {
    std::set<std::string> head_anc, base_anc;
    std::string w1, w2;
    if (collect_ancestors(L.gitdir, head_oid, head_anc, w1) &&
        collect_ancestors(L.gitdir, base_oid, base_anc, w2)) {
      std::size_t unseen = 0;
      for (const std::string& h : head_anc) {
        if (base_anc.find(h) == base_anc.end())
          ++unseen;
      }
      if (unseen > 0) {
        return fleet::Result::fail(
            Code::BadArgs,
            "pull " + std::to_string(pull_no) + " cannot close: the branch " + is.head +
                " carries " + std::to_string(unseen) + " commit(s) the branch " + is.base +
                " has not seen, and closing would leave them with no open door",
            "merge the pull, or move the commits onto a branch that stands, then close");
      }
    } else {
      // The counts could not be walked; the close is not promised a clean bill.
      return fleet::Result::fail(
          Code::StoreRejected,
          "pull " + std::to_string(pull_no) +
              " cannot be checked for unmerged commits: " + (w1.empty() ? w2 : w1),
          "the walk that would answer it did not finish; the close is not taken on trust");
    }
  }
  is.state = "closed";
  is.updated_at = iso_at(now_epoch());
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = "closed pull " + std::to_string(pull_no) + ": " + is.title;
  return ok;
}

// Reopen is close's other half. It answers the same way and refuses for the same
// kind of reason: a pull is a record of work in flight, and a record whose head or
// base branch no longer stands is not a record of work in flight — it is a record
// that can never merge. So the branches are re-read here rather than left to fail
// later at the merge door, where the operator would learn it one ask at a time.
fleet::Result Store::pull_reopen(const std::string& id, std::int32_t pull_no) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return op;
  if (is.state == "open") {
    return fleet::Result::fail(Code::BadArgs,
                               "pull " + std::to_string(pull_no) +
                                   " is already open; reopening what is open says nothing new",
                               "list the project's open pull requests and find one that is closed");
  }
  if (is.state == "merged") {
    return fleet::Result::fail(
        Code::BadArgs,
        "pull " + std::to_string(pull_no) +
            " is merged; a merge is not undone by a word, and this pull's work stands in " +
            is.merge.merge_commit,
        "open a new pull request for the work that follows the merge");
  }
  gc::Repository repo(L.gitdir);
  for (const std::string* name : {&is.head, &is.base}) {
    gc::ObjectId oid;
    if (repo.resolveRef("refs/heads/" + *name, oid) != gc::RefStatus::Ok) {
      return fleet::Result::fail(Code::BadArgs,
                                 "the branch " + *name + " of pull " + std::to_string(pull_no) +
                                     " stands as no ref of project " + id + " any more",
                                 "restore the branch, or leave the pull closed — a pull whose "
                                 "branch is gone cannot merge");
    }
  }
  is.state = "open";
  is.updated_at = iso_at(now_epoch());
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message = "reopened pull " + std::to_string(pull_no) + ": " + is.title + " (" + is.head +
               " into " + is.base + ")";
  return ok;
}

// Settle one path the merge could not settle (spec §3.4: the conflict answer
// asks for this). {file, content} stands the bytes; {file, delete:true} says
// the path does not stand. The settle lands on the pull's record, and the
// merge's next ask carries it into gitcore's resolution overload: a path the
// merge never stumbled on is answered in unused, not swallowed. Only an open
// pull settles; a re-settle of the same path replaces, it does not stack.
fleet::Result Store::pull_resolve(const std::string& id, std::int32_t pull_no, const Json& body) {
  static const char* kAllowed[] = {"file", "content", "delete", "who"};
  for (const Json::Pair& kv : body.members()) {
    bool known = false;
    for (const char* a : kAllowed) {
      if (kv.key == a)
        known = true;
    }
    if (!known) {
      return fleet::Result::fail(
          Code::BadArgs,
          "the settle ask carries a key (" + kv.key +
              ") this door does not read; it reads file, content, delete and who",
          "POST /api/project/pulls/resolve?id=<id>&pull=<n> with {file, content} or "
          "{file, delete:true}");
    }
  }
  const Json* jf = body.find("file");
  if (jf == nullptr || !jf->is_string() || jf->as_string().empty()) {
    return fleet::Result::fail(Code::BadArgs, "the settle ask carries no file path",
                               "POST /api/project/pulls/resolve?id=<id>&pull=<n> with {file, ...}");
  }
  const std::string file = jf->as_string();
  if (file.front() == '/' || file.find('\\') != std::string::npos) {
    return fleet::Result::fail(
        Code::BadArgs, "the settled path must be repo-relative, '/'-joined — not \"" + file + "\"",
        "carry the path as the conflict answer named it");
  }
  bool del = false;
  if (const Json* jd = body.find("delete")) {
    if (!jd->is_bool()) {
      return fleet::Result::fail(Code::BadArgs, "the delete, when carried, must be true or false",
                                 "carry delete as a bool or leave it out");
    }
    del = jd->as_bool();
  }
  std::string content;
  const Json* jc = body.find("content");
  if (jc != nullptr) {
    if (!jc->is_string()) {
      return fleet::Result::fail(Code::BadArgs, "the content, when carried, must be a string",
                                 "carry the settled bytes as a string, or delete:true");
    }
    content = jc->as_string();
  }
  if (!del && jc == nullptr) {
    return fleet::Result::fail(
        Code::BadArgs, "a settle carries content or says delete:true; this one carries neither",
        "POST /api/project/pulls/resolve?id=<id>&pull=<n> with {file, content} or "
        "{file, delete:true}");
  }
  std::string who = "studio";
  if (const Json* jw = body.find("who")) {
    if (!jw->is_string() || jw->as_string().empty()) {
      return fleet::Result::fail(Code::BadArgs, "the who, when carried, must be a non-empty string",
                                 "carry who as a string or leave it out");
    }
    who = jw->as_string();
    if (who.size() > 120) {
      return fleet::Result::fail(
          Code::BadArgs, "the who is " + std::to_string(who.size()) + " chars; the ceiling is 120",
          "carry a who of at most 120 chars");
    }
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return hk;
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return op;
  if (is.state != "open") {
    return fleet::Result::fail(Code::BadArgs,
                               "pull " + std::to_string(pull_no) + " is " + is.state +
                                   "; only an open pull settles",
                               "the settle stands on a pull the merge can still ride");
  }
  PullResolution x;
  x.path = file;
  x.content = del ? "" : content;
  x.delete_file = del;
  x.who = who;
  x.at = iso_at(now_epoch());
  bool replaced = false;
  for (PullResolution& e : is.resolutions) {
    if (e.path == x.path) {
      e = x;
      replaced = true;
      break;
    }
  }
  if (!replaced)
    is.resolutions.push_back(x);
  is.updated_at = x.at;
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return w;
  fleet::Result ok = fleet::Result::success();
  ok.message =
      "settled " + file + " for pull " + std::to_string(pull_no) +
      (del ? " (the path does not stand)" : " (" + std::to_string(content.size()) + " bytes)") +
      "; ask for the merge again";
  return ok;
}

// The merge door answers a payload, not a plain quartet: a conflict is an
// answered state with files in it (spec §3.4), and the payload carries them.
// `err` is the refusal channel — empty when the door answered.
Json Store::pull_merge_json(const std::string& id, std::int32_t pull_no, const Json& body,
                            std::string& err) {
  for (const Json::Pair& kv : body.members()) {
    if (kv.key != "style") {
      return refused(
          fleet::Result::fail(Code::BadArgs,
                              "the merge ask carries a key (" + kv.key +
                                  ") this door does not read; it reads style",
                              "POST /api/project/pulls/merge?id=<id>&pull=<n> with {style}"),
          err);
    }
  }
  const Json* js = body.find("style");
  if (js == nullptr || !js->is_string()) {
    return refused(fleet::Result::fail(Code::BadArgs, "the merge ask carries no style string",
                                       "POST /api/project/pulls/merge?id=<id>&pull=<n> with "
                                       "{style: \"ff\"|\"merge-commit\"|\"squash\"}"),
                   err);
  }
  const std::string style = js->as_string();
  gc::MergeStyle mstyle;
  if (style == "ff") {
    mstyle = gc::MergeStyle::FastForward;
  } else if (style == "merge-commit") {
    mstyle = gc::MergeStyle::MergeCommit;
  } else if (style == "squash") {
    mstyle = gc::MergeStyle::Squash;
  } else {
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "the merge style \"" + style + "\" is not ff, merge-commit or squash",
                            "carry ff, merge-commit or squash"),
        err);
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  fs::path home;
  fleet::Result hk = pulls_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  Pull is;
  const fleet::Result op = open_pull(home, pull_no, is);
  if (!op.ok())
    return refused(op, err);
  if (is.state != "open") {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       "pull " + std::to_string(pull_no) + " is " + is.state +
                                           "; only an open pull merges",
                                       "the merge stands on an open pull request"),
                   err);
  }
  // The studio's own policy, read from ols/studio.json (spec §5.8). A
  // settings file that does not read refuses the merge rather than guessing
  // a threshold it cannot verify.
  StudioSettings st;
  std::string swhy;
  if (!read_studio(L, st, swhy)) {
    return refused(fleet::Result::fail(Code::StoreRejected,
                                       "the merge of pull " + std::to_string(pull_no) +
                                           " stopped: the project's settings do not read: " + swhy,
                                       "fix or remove ols/studio.json, then merge again"),
                   err);
  }
  bool style_allowed = false;
  for (const std::string& s : st.merge_styles) {
    if (s == style)
      style_allowed = true;
  }
  if (!style_allowed) {
    return refused(fleet::Result::fail(
                       Code::BadArgs,
                       "the project's settings admit " +
                           [&] {
                             std::string j;
                             for (const std::string& s : st.merge_styles) {
                               if (!j.empty())
                                 j += ", ";
                               j += s;
                             }
                             return j;
                           }() +
                           "; \"" + style + "\" is not among them",
                       "carry a style the project admits, or change its merge-style policy"),
                   err);
  }
  const int approvals = approve_count(is);
  const bool changes = changes_requested(is);
  if (approvals < st.approval_threshold || changes) {
    std::string why = "the project asks for " + std::to_string(st.approval_threshold) +
                      " approval(s) and this pull holds " + std::to_string(approvals);
    if (changes)
      why += ", and a reviewer asked for changes that no later approval has answered";
    return refused(fleet::Result::fail(Code::BadArgs, "pull " + std::to_string(pull_no) + " " + why,
                                       "collect the approvals the project asks for, then merge"),
                   err);
  }
  gc::Repository repo(L.gitdir);
  gc::ObjectId head_oid, base_oid;
  if (repo.resolveRef("refs/heads/" + is.head, head_oid) != gc::RefStatus::Ok) {
    return refused(fleet::Result::fail(
                       Code::BadArgs,
                       "the branch " + is.head + " of pull " + std::to_string(pull_no) +
                           " stands as no ref any more",
                       "the head branch went away; close the pull or point it at a branch that "
                       "stands"),
                   err);
  }
  if (repo.resolveRef("refs/heads/" + is.base, base_oid) != gc::RefStatus::Ok) {
    return refused(fleet::Result::fail(Code::BadArgs,
                                       "the base branch " + is.base + " of pull " +
                                           std::to_string(pull_no) + " stands as no ref any more",
                                       "the base branch went away; the merge has nowhere to land"),
                   err);
  }
  // The merge itself — gitcore's, not this TU's (merge.h:152-163). The port is
  // the repository's own git dir, the same road the fetch and receive roads walk.
  DirRepo port(L.gitdir);
  // The settles that stand on the record ride into the engine (merge.h:155-163):
  // a settled path takes its answer instead of being noted as a conflict.
  std::vector<gc::MergeResolution> mres;
  for (const PullResolution& x : is.resolutions) {
    gc::MergeResolution m;
    m.path = x.path;
    m.content = x.content;
    m.deleteFile = x.delete_file;
    mres.push_back(m);
  }
  gc::MergeOutcome out;
  std::string mwhy;
  if (!gc::mergePull(port, base_oid.to_hex(), head_oid.to_hex(), mstyle, mres, out, mwhy)) {
    return refused(fleet::Result::fail(
                       Code::BadArgs,
                       "the merge of " + is.head + " into " + is.base + " did not run: " + mwhy,
                       "the merge engine answered no; its words are in the detail, and the "
                       "branches stand as they were"),
                   err);
  }
  if (!out.clean) {
    // The conflict answer: nothing moved, nothing stored, and every path the
    // merge could not settle carries its three sides.
    std::vector<Json> files;
    for (const gc::MergeConflict& c : out.conflicts) {
      std::string base_text = c.baseText;
      std::string ours_text = c.oursText;
      std::string theirs_text = c.theirsText;
      // A side over the engine's text budget arrives without its bytes; the
      // object still stands, so read it rather than answer a blank.
      auto fill = [&port](const std::string& oid, std::string& text) {
        if (!text.empty() || oid.empty())
          return;
        std::string kind, content;
        if (port.readObject(oid, kind, content) && kind == "blob")
          text = content;
      };
      fill(c.baseOid, base_text);
      fill(c.oursOid, ours_text);
      fill(c.theirsOid, theirs_text);
      files.push_back(Json::make_object(
          std::vector<Json::Pair>{{"path", Json::make_string(c.path)},
                                  {"kind", Json::make_string(c.kind)},
                                  {"base", Json::make_string(c.baseOid)},
                                  {"ours", Json::make_string(c.oursOid)},
                                  {"theirs", Json::make_string(c.theirsOid)},
                                  {"baseText", Json::make_string(base_text)},
                                  {"oursText", Json::make_string(ours_text)},
                                  {"theirsText", Json::make_string(theirs_text)}}));
    }
    std::string named;
    for (const gc::MergeConflict& c : out.conflicts) {
      if (!named.empty())
        named += ", ";
      named += c.path;
    }
    if (out.truncated)
      named += " (and more: the answer carries only the first " +
               std::to_string(out.conflicts.size()) + ")";
    std::vector<Json::Pair> m;
    m.push_back({"code", Json::make_string(fleet::to_string(Code::Ok))});
    m.push_back(
        {"message", Json::make_string("the merge of " + is.head + " into " + is.base +
                                      " stopped at " + std::to_string(out.conflicts.size()) +
                                      " path(s) that both sides changed; nothing moved")});
    m.push_back({"detail", Json::make_string(named + "\n")});
    m.push_back(
        {"hint", Json::make_string("settle the paths the studio cannot settle, then ask for the "
                                   "merge again — the pull stands exactly where it was")});
    m.push_back({"pull", Json::make_int(pull_no)});
    m.push_back({"conflict", Json::make_bool(true)});
    m.push_back({"files", Json::make_array(std::move(files))});
    err.clear();
    return Json::make_object(std::move(m));
  }
  // Move the base ref through a CAS on the oid the merge read: forward-only,
  // and a branch that moved under the ask refuses instead of being overwritten.
  gc::RefUpdate u;
  u.name = "refs/heads/" + is.base;
  u.newOid = gc::ObjectId(out.mergedCommitOid);
  u.expectedOldOid = base_oid;
  if (!repo.commitRefs({u})) {
    return refused(fleet::Result::fail(
                       Code::StoreRejected,
                       "the merge wrote its objects but the move of " + is.base + " to " +
                           out.mergedCommitOid + " was refused: the branch moved under the ask",
                       "read the branch again and merge once more; nothing was lost"),
                   err);
  }
  {
    gc::ReflogEntry le;
    le.oldOid = base_oid.to_hex();
    le.newOid = out.mergedCommitOid;
    le.who = "Fleet Studio <studio@fleet.local>";
    le.when = now_reflog_when();
    le.msg = "pull " + std::to_string(pull_no) + ": " + style;
    repo.reflogAppend(u.name, le);
  }
  is.state = "merged";
  is.merge.style = style;
  is.merge.merged_at = iso_at(now_epoch());
  is.merge.merge_commit = out.mergedCommitOid;
  is.merge.base_oid_before = base_oid.to_hex();
  is.merge.head_oid = head_oid.to_hex();
  is.updated_at = is.merge.merged_at;
  std::string why;
  const fleet::Result w = write_pull(home / std::to_string(pull_no) / "record.json", is, id, why);
  if (!w.ok())
    return refused(w, err);
  std::vector<Json::Pair> m;
  m.push_back({"code", Json::make_string(fleet::to_string(Code::Ok))});
  m.push_back({"message", Json::make_string("merged pull " + std::to_string(pull_no) + ": " +
                                            is.head + " into " + is.base + " (" + style + ") at " +
                                            out.mergedCommitOid)});
  m.push_back({"detail",
               Json::make_string(out.mergedCommitOid +
                                 "\nthe worktree was not rewritten: the "
                                 "branch " +
                                 is.base + " now stands at " + out.mergedCommitOid +
                                 " and the files on disk read dirty against it until the operator "
                                 "checks the branch out")});
  m.push_back({"hint", Json::make_string("the merge is on the branch; the record of it stands in "
                                         "ols/pulls/" +
                                         std::to_string(pull_no) + "/record.json")});
  m.push_back({"pull", Json::make_int(pull_no)});
  m.push_back({"merged", Json::make_bool(true)});
  m.push_back({"style", Json::make_string(style)});
  m.push_back({"merge_commit", Json::make_string(out.mergedCommitOid)});
  {
    std::vector<Json> took_v;
    for (const std::string& s : out.took)
      took_v.push_back(Json::make_string(s));
    std::vector<Json> unused_v;
    for (const std::string& s : out.unused)
      unused_v.push_back(Json::make_string(s));
    m.push_back({"took", Json::make_array(std::move(took_v))});
    m.push_back({"unused", Json::make_array(std::move(unused_v))});
  }
  err.clear();
  return Json::make_object(std::move(m));
}

// ---------------------------------------------------------------------------
// Phase H — the builds subsystem (spec §5.6 + §7). Storage law on the Store
// declarations in the hpp: <repo>/ols/builds.json holds the definitions and
// the run records (newest first, capped at 200); <repo>/ols/builds-logs/
// holds the transcripts; <repo>/ols/worktrees/ holds the materialized trees
// (fresh runs build-<runid>/, reuse runs build-<name>/); and
// <repo>/ols/builds-artifacts/<runid>/ holds fresh runs' files, copied out
// before the worktree is deleted. All of it rides the single `ols/` exclude
// rider issues and pulls wrote. The run door answers the house job shape —
// 202 + job_id (spec §5.6) — and the log ring is a POLLABLE read
// (?since=<byte offset>): this transport carries no SSE (named gap on the
// hpp), so the page polls, the way imagesvc's jobs page does.
// ---------------------------------------------------------------------------
namespace {

constexpr std::int64_t kBuildsRunsCap = 200;
constexpr int kBuildsWalkCap = 4000; // files one worktree materialization writes
constexpr std::int64_t kBuildsArtifactFiles = 200;
constexpr std::int64_t kBuildsArtifactBytes = 32LL * 1024 * 1024;
constexpr std::int64_t kBuildsTimeoutDefault = 900;
constexpr std::int64_t kBuildsTimeoutCeil = 86400;
constexpr std::size_t kBuildsCommandMax = 8192;

const char kHintBuildsDoor[] =
    "POST /api/project/builds?id=<id> with {verb, name, command, ...}; runs ride "
    "/api/project/builds/run";

// The builds home: <repo>/ols, standing beside the repo itself. Bare projects
// STAND here where pulls refuse: a run materializes its own worktree under
// ols/worktrees/ through gitcore, so the pulls' "no worktree to stand beside"
// reason does not reach the builds doors (spec D-4 — the studio's repos are
// bare by design, and the pulls doors proved the ols home reads on them).
fleet::Result builds_home_for(const RepoLayout& L, fs::path& dir) {
  if (!L.readable)
    return fleet::Result::fail(fleet::Code::StoreRejected, L.why, kHintBuildsDoor);
  dir = (L.bare ? fs::path(L.gitdir) : fs::path(L.worktree)) / "ols";
  return fleet::Result::success();
}

// The name law (spec §7): 1..64 of A-Z a-z 0-9 . _ -, no "..", no leading
// dash — the dash would let a definition name masquerade as a flag.
bool builds_name_ok(const std::string& n) {
  if (n.empty() || n.size() > 64)
    return false;
  if (n.find("..") != std::string::npos)
    return false;
  if (n.front() == '-')
    return false;
  for (const char c : n) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
    if (!ok)
      return false;
  }
  return true;
}

// The env-name law: identifier shape, because the value rides setenv on POSIX
// and `set "K=V"` on Windows, and neither forgives a space or a dot.
bool builds_env_name_ok(const std::string& n) {
  if (n.empty())
    return false;
  const char f = n.front();
  if (!((f >= 'A' && f <= 'Z') || (f >= 'a' && f <= 'z') || f == '_'))
    return false;
  for (const char c : n) {
    const bool ok =
        (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok)
      return false;
  }
  return true;
}

struct BuildDef {
  std::string name;
  std::string command;
  std::string worktree = "fresh"; // fresh | reuse (spec §7)
  bool parallel = false;
  std::int64_t timeout_s = kBuildsTimeoutDefault;
  std::vector<std::pair<std::string, std::string>> env; // child var -> .env key
  std::string run;                                      // the toolchain lane; §5.9 rides it later
  std::string lang;                                     // ditto
};

struct BuildRun {
  std::string id;
  std::string def;
  std::string head_oid;
  std::string ref;
  std::string state = "queued"; // queued|running|done|failed|killed|timeout
  std::int64_t exit_code = -1;
  std::int64_t duration_ms = 0;
  std::string started_at;
  std::string finished_at;
  std::string log; // transcript path, recorded at run time
  std::vector<std::pair<std::string, std::int64_t>> artifacts; // path -> bytes
  std::string worktree; // reuse runs keep theirs; fresh runs alone copy out
  bool truncated = false;
  std::string words; // a cleanup or cap word, surfaced not swallowed
};

Json builds_def_to_json(const BuildDef& d) {
  std::vector<Json> env;
  for (const auto& kv : d.env)
    env.push_back(Json::make_object(std::vector<Json::Pair>{
        {"var", Json::make_string(kv.first)}, {"envKey", Json::make_string(kv.second)}}));
  std::vector<Json::Pair> m{
      {"name", Json::make_string(d.name)},         {"command", Json::make_string(d.command)},
      {"worktree", Json::make_string(d.worktree)}, {"parallel", Json::make_bool(d.parallel)},
      {"timeout_s", Json::make_int(d.timeout_s)},  {"env", Json::make_array(std::move(env))},
  };
  if (!d.run.empty())
    m.push_back({"run", Json::make_string(d.run)});
  if (!d.lang.empty())
    m.push_back({"lang", Json::make_string(d.lang)});
  return Json::make_object(std::move(m));
}

Json builds_run_to_json(const BuildRun& r) {
  std::vector<Json> arts;
  arts.reserve(r.artifacts.size());
  for (const auto& a : r.artifacts)
    arts.push_back(Json::make_object(std::vector<Json::Pair>{{"path", Json::make_string(a.first)},
                                                             {"bytes", Json::make_int(a.second)}}));
  std::vector<Json::Pair> m{
      {"id", Json::make_string(r.id)},
      {"def", Json::make_string(r.def)},
      {"head_oid", Json::make_string(r.head_oid)},
      {"ref", Json::make_string(r.ref)},
      {"state", Json::make_string(r.state)},
      {"exit", Json::make_int(r.exit_code)},
      {"duration_ms", Json::make_int(r.duration_ms)},
      {"started_at", Json::make_string(r.started_at)},
      {"finished_at", Json::make_string(r.finished_at)},
      {"log", Json::make_string(r.log)},
      {"artifacts", Json::make_array(std::move(arts))},
      {"truncated", Json::make_bool(r.truncated)},
  };
  if (!r.worktree.empty())
    m.push_back({"worktree", Json::make_string(r.worktree)});
  if (!r.words.empty())
    m.push_back({"words", Json::make_string(r.words)});
  return Json::make_object(std::move(m));
}

bool builds_def_from_json(const Json& j, BuildDef& out, std::string& why) {
  if (!j.is_object()) {
    why = "a stored definition is not an object";
    return false;
  }
  BuildDef d;
  const Json* jn = j.find("name");
  if (jn == nullptr || !jn->is_string() || jn->as_string().empty()) {
    why = "a stored definition carries no name";
    return false;
  }
  d.name = jn->as_string();
  const Json* jc = j.find("command");
  if (jc != nullptr && jc->is_string())
    d.command = jc->as_string();
  const Json* jw = j.find("worktree");
  if (jw != nullptr && jw->is_string())
    d.worktree = jw->as_string();
  const Json* jp = j.find("parallel");
  if (jp != nullptr && jp->is_bool())
    d.parallel = jp->as_bool();
  const Json* jt = j.find("timeout_s");
  if (jt != nullptr && jt->is_number())
    d.timeout_s = jt->as_int64();
  const Json* je = j.find("env");
  if (je != nullptr && je->is_array())
    for (const Json& e : je->as_array()) {
      if (!e.is_object()) {
        why = "a stored env entry is not an object";
        return false;
      }
      const Json* ev = e.find("var");
      const Json* ek = e.find("envKey");
      if (ev == nullptr || !ev->is_string() || ek == nullptr || !ek->is_string()) {
        why = "a stored env entry lacks var or envKey";
        return false;
      }
      d.env.emplace_back(ev->as_string(), ek->as_string());
    }
  const Json* jrun = j.find("run");
  if (jrun != nullptr && jrun->is_string())
    d.run = jrun->as_string();
  const Json* jlang = j.find("lang");
  if (jlang != nullptr && jlang->is_string())
    d.lang = jlang->as_string();
  out = std::move(d);
  return true;
}

bool builds_run_from_json(const Json& j, BuildRun& out, std::string& why) {
  if (!j.is_object()) {
    why = "a stored run is not an object";
    return false;
  }
  BuildRun r;
  const Json* ji = j.find("id");
  if (ji == nullptr || !ji->is_string() || ji->as_string().empty()) {
    why = "a stored run carries no id";
    return false;
  }
  r.id = ji->as_string();
  const Json* fields[7] = {j.find("def"),   j.find("head_oid"),   j.find("ref"),
                           j.find("state"), j.find("started_at"), j.find("finished_at"),
                           j.find("log")};
  std::string* dsts[7] = {&r.def,        &r.head_oid,    &r.ref, &r.state,
                          &r.started_at, &r.finished_at, &r.log};
  for (int i = 0; i < 7; ++i)
    if (fields[i] != nullptr && fields[i]->is_string())
      *dsts[i] = fields[i]->as_string();
  const Json* jex = j.find("exit");
  if (jex != nullptr && jex->is_number())
    r.exit_code = jex->as_int64();
  const Json* jdur = j.find("duration_ms");
  if (jdur != nullptr && jdur->is_number())
    r.duration_ms = jdur->as_int64();
  const Json* ja = j.find("artifacts");
  if (ja != nullptr && ja->is_array())
    for (const Json& e : ja->as_array()) {
      if (!e.is_object())
        continue;
      const Json* jp = e.find("path");
      const Json* jb = e.find("bytes");
      if (jp == nullptr || !jp->is_string() || jb == nullptr || !jb->is_number())
        continue;
      r.artifacts.emplace_back(jp->as_string(), jb->as_int64());
    }
  const Json* jw = j.find("worktree");
  if (jw != nullptr && jw->is_string())
    r.worktree = jw->as_string();
  const Json* jt = j.find("truncated");
  if (jt != nullptr && jt->is_bool())
    r.truncated = jt->as_bool();
  const Json* jwords = j.find("words");
  if (jwords != nullptr && jwords->is_string())
    r.words = jwords->as_string();
  out = std::move(r);
  return true;
}

struct BuildsFile {
  std::vector<BuildDef> defs;
  std::vector<BuildRun> runs; // newest first
};

bool builds_load(const fs::path& path, BuildsFile& out, std::string& why) {
  out = BuildsFile{};
  std::error_code ec;
  if (!fs::exists(path, ec))
    return true; // no file yet: an empty board, not an error
  std::string bytes;
  if (!read_file_bytes(path, bytes, why))
    return false;
  const std::optional<Json> parsed = Json::parse(bytes);
  if (!parsed.has_value()) {
    why = "the builds file is not JSON";
    return false;
  }
  const Json* jd = parsed->find("definitions");
  if (jd != nullptr && jd->is_array())
    for (const Json& e : jd->as_array()) {
      BuildDef d;
      std::string dwhy;
      if (!builds_def_from_json(e, d, dwhy)) {
        why = dwhy;
        return false;
      }
      out.defs.push_back(std::move(d));
    }
  const Json* jr = parsed->find("runs");
  if (jr != nullptr && jr->is_array())
    for (const Json& e : jr->as_array()) {
      BuildRun r;
      std::string rwhy;
      if (!builds_run_from_json(e, r, rwhy)) {
        why = rwhy;
        return false;
      }
      out.runs.push_back(std::move(r));
    }
  return true;
}

bool builds_save(const fs::path& path, const BuildsFile& f, std::string& why) {
  std::error_code ec;
  fs::create_directories(path.parent_path(),
                         ec); // the ols/ home stands before the first save
  std::vector<Json> defs;
  defs.reserve(f.defs.size());
  for (const BuildDef& d : f.defs)
    defs.push_back(builds_def_to_json(d));
  std::vector<Json> runs;
  runs.reserve(f.runs.size());
  for (const BuildRun& r : f.runs)
    runs.push_back(builds_run_to_json(r));
  const Json root =
      Json::make_object(std::vector<Json::Pair>{{"definitions", Json::make_array(std::move(defs))},
                                                {"runs", Json::make_array(std::move(runs))}});
  return atomic_write_bytes(path, root.dump(), why);
}

// One writer for builds.json across doors and runner threads: the file is
// small, the write is atomic, and a race here would lose a record.
std::mutex builds_file_mu;

// Fills one def from the ask. `adding` makes command required. The word it
// returns is empty when the ask stood up. (spec §7: parallel stands on a
// fresh worktree only — reuse keeps one tree and one serializer.)
std::string builds_fill_def(BuildDef& d, const Json& body, bool adding) {
  const Json* jc = body.find("command");
  if (jc != nullptr) {
    if (!jc->is_string())
      return "the command ask is not a string";
    d.command = jc->as_string();
  } else if (adding) {
    return "the definition carries no command";
  }
  if (d.command.size() > kBuildsCommandMax)
    return "the command is longer than " + std::to_string(kBuildsCommandMax) + " bytes";
  if (d.command.find('\0') != std::string::npos)
    return "the command carries a NUL byte";
  const Json* jw = body.find("worktree");
  if (jw != nullptr) {
    if (!jw->is_string())
      return "the worktree ask is not a string";
    const std::string w = jw->as_string();
    if (w != "fresh" && w != "reuse")
      return "the worktree is \"" + w + "\"; it reads fresh or reuse";
    d.worktree = w;
  }
  const Json* jp = body.find("parallel");
  if (jp != nullptr) {
    if (!jp->is_bool())
      return "the parallel ask is not a boolean";
    d.parallel = jp->as_bool();
  }
  const Json* jt = body.find("timeout_s");
  if (jt != nullptr) {
    if (!jt->is_number())
      return "the timeout_s ask is not a number";
    d.timeout_s = jt->as_int64();
    if (d.timeout_s < 1 || d.timeout_s > kBuildsTimeoutCeil)
      return "the timeout_s is " + std::to_string(d.timeout_s) + "; it stands between 1 and " +
             std::to_string(kBuildsTimeoutCeil);
  }
  const Json* je = body.find("env");
  if (je != nullptr) {
    if (!je->is_array())
      return "the env ask is not an array";
    std::vector<std::pair<std::string, std::string>> env;
    for (const Json& e : je->as_array()) {
      if (!e.is_object())
        return "an env entry is not an object";
      const Json* ev = e.find("var");
      const Json* ek = e.find("envKey");
      if (ev == nullptr || !ev->is_string() || ek == nullptr || !ek->is_string())
        return "an env entry lacks var or envKey";
      const std::string var = ev->as_string();
      const std::string key = ek->as_string();
      if (!builds_env_name_ok(var))
        return "the env var \"" + var +
               "\" is not an identifier: A-Z a-z 0-9 _, not starting with a digit";
      if (!builds_env_name_ok(key))
        return "the env key \"" + key +
               "\" is not an identifier: A-Z a-z 0-9 _, not starting with a digit";
      for (const auto& kv : env)
        if (kv.first == var)
          return "the env var \"" + var + "\" is asked twice";
      env.emplace_back(var, key);
    }
    d.env = std::move(env);
  }
  const Json* jrun = body.find("run");
  if (jrun != nullptr) {
    if (!jrun->is_string())
      return "the run ask is not a string";
    d.run = jrun->as_string();
  }
  const Json* jlang = body.find("lang");
  if (jlang != nullptr) {
    if (!jlang->is_string())
      return "the lang ask is not a string";
    d.lang = jlang->as_string();
  }
  if (d.parallel && d.worktree == "reuse")
    return "parallel stands on a fresh worktree only (spec §7): reuse keeps one "
           "tree and one serializer";
  if (d.command.empty())
    return "the definition carries no command";
  return {};
}

// Materializes `tree` under `dest`, file by file, through gitcore — the same
// walk the file doors do, never a git subprocess. The cap is a word, not a
// failure: the run proceeds on what landed and says so (truncated).
bool builds_materialize(const std::string& objects_dir, const gc::ObjectId& tree,
                        const fs::path& dest, std::int64_t& written, bool& truncated,
                        std::string& why) {
  gc::LooseObject lo;
  if (!read_object_any(objects_dir, tree, lo, why))
    return false;
  if (lo.kind != gc::ObjectKind::Tree) {
    why = "the rev does not stand over a tree";
    return false;
  }
  gc::TreeObject t;
  if (!gc::treeParse(lo.content, t, why))
    return false;
  std::error_code ec;
  fs::create_directories(dest, ec);
  if (ec) {
    why = ec.message();
    return false;
  }
  for (const gc::TreeEntry& e : t.entries) {
    if (e.name == "." || e.name == "..")
      continue;
    if (written >= kBuildsWalkCap) {
      truncated = true;
      return true;
    }
    const fs::path target = dest / fs::path(e.name);
    if (e.mode == "40000" || e.mode == "040000") {
      if (!builds_materialize(objects_dir, e.id, target, written, truncated, why))
        return false;
      continue;
    }
    // A symlink stands in as the file its target string names: git's link
    // content is the path, and bytes keep the tree readable without links.
    gc::LooseObject blob;
    if (!read_object_any(objects_dir, e.id, blob, why))
      return false;
    std::string bwhy;
    if (!atomic_write_bytes(target, blob.content, bwhy)) {
      why = bwhy;
      return false;
    }
    ++written;
  }
  return true;
}

void builds_collect_artifacts(const fs::path& worktree, const fs::path& out_dir, bool copy_out,
                              std::vector<std::pair<std::string, std::int64_t>>& arts,
                              bool& truncated) {
  std::error_code ec;
  std::int64_t total = 0;
  for (fs::recursive_directory_iterator it(worktree, ec); it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (ec)
      break;
    if (!it->is_regular_file())
      continue;
    if (arts.size() >= kBuildsArtifactFiles) {
      truncated = true;
      break;
    }
    const std::string rel = fs::relative(it->path(), worktree, ec).generic_string();
    if (ec)
      continue;
    const std::int64_t sz = static_cast<std::int64_t>(it->file_size(ec));
    if (ec)
      continue; // size unreadable: skip the byte math, keep the file
    if (total + sz > kBuildsArtifactBytes) {
      truncated = true;
      break;
    }
    arts.emplace_back(rel, sz);
    total += sz;
    if (copy_out) {
      const fs::path dest = out_dir / fs::path(rel);
      std::error_code cec;
      fs::create_directories(dest.parent_path(), cec);
      fs::copy_file(it->path(), dest, fs::copy_options::overwrite_existing, cec);
    }
  }
}

struct ChildOutcome {
  std::string state = "failed"; // done | failed | killed | timeout
  std::int64_t exit_code = -1;
};

// The one place in the fleet that spawns the operator's own command line
// (never git — hpp:164-167 stands). POSIX: fork + setsid + sh -c, the whole
// tree ends with kill(-pgid). Windows: CreateProcessA + TerminateProcess,
// env as a child environment block because the value rides the process
// table and never the log, never the command line.
ChildOutcome builds_run_child(const std::string& command, const std::string& cwd,
                              const std::string& log_path,
                              const std::vector<std::pair<std::string, std::string>>& env,
                              std::int64_t timeout_s, const std::atomic<bool>& kill_requested) {
  std::fprintf(stderr, "[d17-child] cmd=[%s] timeout=%lld cwd=%s\n", command.c_str(),
               (long long)timeout_s, cwd.c_str());
#ifdef _WIN32
  // CreateProcessA runs an executable, not a command line: a bare builtin
  // like `echo` has no image behind it and the spawn dies before a byte of
  // output lands, so the line rides cmd.exe and the shell parses it. The env
  // rows ride a child environment block — a copy of this process's block with
  // the rows appended — handed to CreateProcessA as lpEnvironment: the exact
  // Windows shape of the POSIX branch's setenv before execl. Folding the rows
  // into the command line instead (the shape this code wore first) put the
  // value where any auditor sees it in the process table, and left cmd
  // expanding %TOKEN% at parse time, before the same line's `set` ran — the
  // carrier never rode.
  std::vector<char> envblock;
  {
    LPCH cur = GetEnvironmentStringsA();
    if (cur != nullptr) {
      for (LPCH p = cur; *p != '\0'; p += std::strlen(p) + 1)
        envblock.insert(envblock.end(), p, p + std::strlen(p) + 1);
      FreeEnvironmentStringsA(cur);
    }
    for (const auto& kv : env) {
      const std::string row = kv.first + "=" + kv.second;
      envblock.insert(envblock.end(), row.begin(), row.end());
      envblock.push_back('\0');
    }
    envblock.push_back('\0');
  }
  // CreateProcessA spawns an executable, not a shell: a bare "echo ..." line
  // dies before one byte reaches the log, because echo is a cmd builtin and
  // no echo.exe stands anywhere. The line rides cmd.exe so builtins and
  // operators work the way the POSIX branch's sh -c already gives them.
  const std::string line = "cmd.exe /d /c " + command;
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE log_file = CreateFileA(log_path.c_str(), GENERIC_WRITE, 0, &sa, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
  if (log_file == INVALID_HANDLE_VALUE)
    return {"failed", -1};
  STARTUPINFOA si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = log_file;
  si.hStdError = log_file;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION pi{};
  std::vector<char> cmdline(line.begin(), line.end());
  cmdline.push_back('\0');
  if (!CreateProcessA(nullptr, cmdline.data(), nullptr, nullptr, TRUE, 0, envblock.data(),
                      cwd.c_str(), &si, &pi)) {
    CloseHandle(log_file);
    return {"failed", -1};
  }
  CloseHandle(pi.hThread);
  const auto start = std::chrono::steady_clock::now();
  while (true) {
    if (kill_requested.load()) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 5000);
      CloseHandle(pi.hProcess);
      CloseHandle(log_file);
      return {"killed", -1};
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    if (elapsed >= timeout_s * 1000) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 5000);
      CloseHandle(pi.hProcess);
      CloseHandle(log_file);
      return {"timeout", -1};
    }
    if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
      DWORD code = 1;
      GetExitCodeProcess(pi.hProcess, &code);
      CloseHandle(pi.hProcess);
      CloseHandle(log_file);
      return {code == 0 ? "done" : "failed", static_cast<std::int64_t>(code)};
    }
  }
#else
  const int pid = fork();
  if (pid < 0)
    return {"failed", -1};
  if (pid == 0) {
    setsid(); // the child leads its own process group: kill(-pid) ends the tree
    if (chdir(cwd.c_str()) != 0)
      _exit(127);
    const int fd = open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
      dup2(fd, STDOUT_FILENO);
      dup2(fd, STDERR_FILENO);
      close(fd);
    }
    for (const auto& kv : env)
      setenv(kv.first.c_str(), kv.second.c_str(), 1);
    execl("/bin/sh", "sh", "-c", command.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  const auto start = std::chrono::steady_clock::now();
  int status = 0;
  while (true) {
    if (kill_requested.load()) {
      kill(-pid, SIGKILL);
      waitpid(pid, &status, 0);
      return {"killed", -1};
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    if (elapsed >= timeout_s * 1000) {
      kill(-pid, SIGKILL);
      waitpid(pid, &status, 0);
      return {"timeout", -1};
    }
    const pid_t w = waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      if (WIFEXITED(status))
        return {WEXITSTATUS(status) == 0 ? "done" : "failed", WEXITSTATUS(status)};
      return {"failed", -1};
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
#endif
}

void builds_patch_run(const fs::path& home, const std::string& run_id,
                      const std::function<void(BuildRun&)>& patch) {
  std::lock_guard<std::mutex> g(builds_file_mu);
  BuildsFile f;
  std::string why;
  if (!builds_load(home / "builds.json", f, why)) {
    std::fprintf(stderr, "projectsvc: builds patch lost its file: %s\n", why.c_str());
    return;
  }
  for (BuildRun& r : f.runs) {
    if (r.id == run_id) {
      patch(r);
      break;
    }
  }
  std::string swhy;
  builds_save(home / "builds.json", f, swhy);
}

} // namespace

// ---------------------------------------------------------------------------
// The tree door (SPEC.md#branch-trees): materialize / refresh / remove a
// branch's persistent tree. Birth is idempotent; remove refuses a dirty tree
// in words naming what stands unless the ask names the discard (tree-discard).
// ---------------------------------------------------------------------------

fleet::Result tree_materialize(const RepoLayout& L, const std::string& branch,
                               const fs::path& tree_dir) {
  std::error_code ec;
  if (fs::exists(tree_dir, ec) && fs::is_directory(tree_dir, ec)) {
    // Birth is idempotent (tree-birth): a tree that already stands answers
    // what stands, never a second materialization.
    if (tree_is_ours(L, branch, tree_dir)) {
      const TreeAnswer A = tree_state_of(L, branch, tree_dir);
      fleet::Result ok;
      ok.message = "the tree of branch " + branch + " already stands at " + tree_dir.string() +
                   "; its state is " + A.state;
      if (!A.words.empty())
        ok.detail = A.words;
      ok.hint = "a tree that stands answers what stands; refresh re-syncs a clean tree, remove "
                "takes it down";
      return ok;
    }
    return fleet::Result::fail(
        Code::StoreRejected,
        "the path " + tree_dir.string() +
            " stands but is not the tree of branch " + branch + "; nothing is written over it",
        kHintTreeDoor);
  }
  // The branch's HEAD, through the same object road the build trees walk.
  gc::Repository r(L.gitdir);
  gc::ObjectId oid;
  if (r.resolveRef("refs/heads/" + branch, oid) != gc::RefStatus::Ok)
    return fleet::Result::fail(Code::BadArgs,
                               "the branch " + branch + " stands as no ref of this project",
                               kHintTreeDoor);
  gc::LooseObject commit;
  std::string why;
  if (!read_object_any(L.gitdir + "/objects", oid, commit, why) ||
      commit.kind != gc::ObjectKind::Commit)
    return fleet::Result::fail(Code::StoreRejected,
                               "the branch's commit object does not read: " + why, kHintTreeDoor);
  gc::CommitObject c;
  if (!gc::commitParse(commit.content, c, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the branch's commit does not parse: " + why, kHintTreeDoor);
  std::int64_t written = 0;
  bool truncated = false;
  if (!builds_materialize(L.gitdir + "/objects", c.tree, tree_dir, written, truncated, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree could not be materialized: " + why, kHintTreeDoor);
  if (truncated) {
    // A half-materialized tree is no tree: the half comes down, named, not left.
    std::error_code rec;
    fs::remove_all(tree_dir, rec);
    return fleet::Result::fail(
        Code::StoreRejected,
        "the materialization stopped at the bound and the half-tree was taken down; the tree "
        "stands absent",
        kHintTreeDoor);
  }
  if (!write_tree_administration(L.gitdir, branch, tree_dir, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree's files stand but its administration does not: " + why,
                               kHintTreeDoor);
  fleet::Result ok;
  ok.message = "the tree of branch " + branch + " stands at " + tree_dir.string() + ": " +
               std::to_string(written) + " file(s) materialized from " + oid.to_hex() +
               "; its administration stands at " +
               (fs::path(L.gitdir) / "worktrees" / fs::path(branch)).string();
  ok.hint = "the tree's .git file points there; refresh re-syncs it, remove takes it down";
  return ok;
}

// The branch's tree, standing or materialized on demand (tree-birth): the
// save road's road. Refuses in the tree door's words when the tree can not
// stand — the refusal names the tree that could not stand.
fleet::Result branch_tree_dir(const RepoLayout& L, const std::string& branch,
                              const std::string& head_branch, fs::path& out) {
  std::string why;
  if (!tree_dir_of(L, branch, head_branch, out, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the project stands as a legacy non-bare shape: " + why +
                                   " (SPEC.md#branch-trees, tree-legacy)",
                               kHintTreeDoor);
  std::error_code ec;
  if (fs::is_directory(out, ec))
    return fleet::Result::success();
  fleet::Result m = tree_materialize(L, branch, out);
  if (!m.ok())
    return m;
  return fleet::Result::success();
}

fleet::Result tree_refresh(const RepoLayout& L, const std::string& branch,
                           const fs::path& tree_dir) {
  std::error_code ec;
  if (!fs::exists(tree_dir, ec))
    return fleet::Result::fail(Code::StoreRejected,
                               "no tree of branch " + branch + " stands; materialize one first",
                               kHintTreeDoor);
  const TreeAnswer A = tree_state_of(L, branch, tree_dir);
  if (A.state == "partial")
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree's state could not be read: " + A.words, kHintTreeDoor);
  if (A.state == "dirty")
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree of branch " + branch + " is dirty: " + stands_words(A.stands) +
                                   " stand; refresh re-syncs a clean tree only — commit the dirt "
                                   "or take the tree down",
                               kHintTreeDoor);
  // Clean: re-sync to the branch's moved HEAD. The moved HEAD must not leave
  // anything standing — a file the new HEAD does not carry would be stranded —
  // so the ask refuses in words rather than strand it.
  gc::Repository r(L.gitdir);
  gc::ObjectId oid;
  if (r.resolveRef("refs/heads/" + branch, oid) != gc::RefStatus::Ok)
    return fleet::Result::fail(Code::BadArgs,
                               "the branch " + branch + " stands as no ref of this project",
                               kHintTreeDoor);
  gc::LooseObject commit;
  std::string why;
  if (!read_object_any(L.gitdir + "/objects", oid, commit, why) ||
      commit.kind != gc::ObjectKind::Commit)
    return fleet::Result::fail(Code::StoreRejected,
                               "the branch's commit object does not read: " + why, kHintTreeDoor);
  gc::CommitObject c;
  if (!gc::commitParse(commit.content, c, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the branch's commit does not parse: " + why, kHintTreeDoor);
  std::map<std::string, std::string> head_files;
  bool trunc = false;
  if (!flatten_tree(L.gitdir, c.tree, "", head_files, trunc, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the branch's tree does not read: " + why, kHintTreeDoor);
  std::map<std::string, std::string> work;
  WalkState st;
  if (!list_worktree(tree_dir, L.gitdir, work, st, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree walk did not finish: " + why, kHintTreeDoor);
  std::vector<std::string> stranded;
  for (const auto& kv : work)
    if (head_files.find(kv.first) == head_files.end())
      stranded.push_back(kv.first);
  if (!stranded.empty())
    return fleet::Result::fail(
        Code::StoreRejected,
        "the branch's moved HEAD drops " + stands_words(stranded) +
            "; refresh would strand them — settle them first (commit, or take the tree down)",
        kHintTreeDoor);
  std::int64_t written = 0;
  bool truncated = false;
  if (!builds_materialize(L.gitdir + "/objects", c.tree, tree_dir, written, truncated, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree could not be re-synced: " + why, kHintTreeDoor);
  if (truncated)
    return fleet::Result::fail(
        Code::StoreRejected,
        "the re-sync stopped at the bound; the tree stands as it stood, named here not silently",
        kHintTreeDoor);
  fleet::Result ok;
  ok.message =
      "the tree of branch " + branch + " is re-synced to " + oid.to_hex() + ": " +
      std::to_string(written) + " file(s) written";
  ok.hint = "a clean tree re-syncs to its branch's moved HEAD; a dirty one refuses by name";
  return ok;
}

fleet::Result tree_remove(const RepoLayout& L, const std::string& branch,
                          const fs::path& tree_dir, bool discard) {
  std::error_code ec;
  if (!fs::exists(tree_dir, ec))
    return fleet::Result::fail(Code::StoreRejected,
                               "no tree of branch " + branch +
                                   " stands; there is nothing to take down",
                               kHintTreeDoor);
  const TreeAnswer A = tree_state_of(L, branch, tree_dir);
  if ((A.state == "dirty" || A.state == "partial") && !discard)
    return fleet::Result::fail(
        Code::StoreRejected,
        "the tree of branch " + branch + " is " + A.state +
            (A.words.empty() ? std::string() : ": " + A.words) +
            (A.stands.empty() ? std::string() : "; what stands: " + stands_words(A.stands)) +
            "; a removal that names the discard — {\"discard\": true} — is the only hand that "
            "takes it down",
        kHintTreeDoor);
  fs::remove_all(tree_dir, ec);
  if (ec)
    return fleet::Result::fail(Code::StoreRejected,
                               "the tree did not come down: " + ec.message(), kHintTreeDoor);
  const fs::path admin = fs::path(L.gitdir) / "worktrees" / fs::path(branch);
  std::error_code ec2;
  fs::remove_all(admin, ec2); // a missing administration is not a failure
  fleet::Result ok;
  ok.message = "the tree of branch " + branch + " is taken down" +
               (discard && (A.state == "dirty" || A.state == "partial")
                    ? "; the discard was named; what stood is gone"
                    : std::string()) +
               "; its administration at " + admin.string() + " stands no more";
  ok.hint = "materialize stands it again from the branch's HEAD";
  return ok;
}

fleet::Result Store::tree_op(const std::string& id, const Json& body) {
  const Json* ja = body.find("ask");
  if (ja == nullptr || !ja->is_string())
    return fleet::Result::fail(Code::BadArgs,
                               "the tree door needs an ask: the body carries none", kHintTreeDoor);
  const std::string ask = trim(ja->as_string());
  if (ask != "materialize" && ask != "refresh" && ask != "remove")
    return fleet::Result::fail(
        Code::BadArgs,
        "the tree door answers materialize, refresh and remove; the ask \"" + ask +
            "\" is not one",
        kHintTreeDoor);
  const Json* jb = body.find("branch");
  if (jb == nullptr || !jb->is_string())
    return fleet::Result::fail(Code::BadArgs,
                               "the tree door needs a branch: the body carries none", kHintTreeDoor);
  const std::string branch = trim(jb->as_string());
  if (branch.empty())
    return fleet::Result::fail(Code::BadArgs, "the tree door's branch is empty", kHintTreeDoor);
  std::string bwhy;
  if (!tree_branch_name_ok(branch, bwhy))
    return fleet::Result::fail(Code::BadArgs, bwhy, kHintTreeDoor);
  bool discard = false;
  const Json* jd = body.find("discard");
  if (jd != nullptr) {
    if (!jd->is_bool())
      return fleet::Result::fail(Code::BadArgs, "the discard ask is not a boolean", kHintTreeDoor);
    discard = jd->as_bool();
  }

  // The per-tree lock: one tree, one hand at a time (tree-many).
  const std::unique_lock<std::mutex> lock = g_tree_locks.acquire(id, branch);

  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);
  if (ask == "remove" && !L.bare)
    return fleet::Result::fail(
        Code::StoreRejected,
        "the project stands as a legacy non-bare shape: its root IS the project, not a tree of "
        "it; the tree door takes no project down",
        kHintTreeDoor);

  const HeadFacts H = head_facts(L.gitdir);
  fs::path tree_dir;
  std::string why;
  if (!tree_dir_of(L, branch, H.branch, tree_dir, why))
    return fleet::Result::fail(Code::StoreRejected,
                               "project " + id + " stands as a legacy non-bare shape: " + why +
                                   " (SPEC.md#branch-trees, tree-legacy)",
                               kHintTreeDoor);

  if (ask == "materialize")
    return tree_materialize(L, branch, tree_dir);
  if (ask == "refresh")
    return tree_refresh(L, branch, tree_dir);
  return tree_remove(L, branch, tree_dir, discard);
}

// One git internal's travel (SPEC.md#branch-trees, the migrate door): a
// directory rides whole, a file copies as bytes. Absent stands as absent — a
// repo need not carry every internal, and a missing one is not a failure.
bool copy_git_entry(const fs::path& from, const fs::path& to, std::string& why) {
  std::error_code ec;
  if (fs::is_directory(from, ec)) {
    fs::create_directories(to, ec);
    if (ec) {
      why = "making " + to.string() + ": " + ec.message();
      return false;
    }
    fs::recursive_directory_iterator it(from, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
      why = "opening " + from.string() + ": " + ec.message();
      return false;
    }
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
      if (ec) {
        why = "walking " + from.string() + ": " + ec.message();
        return false;
      }
      if (!it->is_regular_file())
        continue;
      const fs::path rel = fs::relative(it->path(), from, ec);
      if (ec) {
        why = "relativizing " + it->path().string() + ": " + ec.message();
        return false;
      }
      const fs::path dest = to / rel;
      fs::create_directories(dest.parent_path(), ec);
      if (ec) {
        why = "making " + dest.parent_path().string() + ": " + ec.message();
        return false;
      }
      fs::copy_file(it->path(), dest, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        why = "copying " + it->path().string() + ": " + ec.message();
        return false;
      }
    }
    return true;
  }
  if (fs::is_regular_file(from, ec)) {
    fs::create_directories(to.parent_path(), ec);
    if (ec) {
      why = "making " + to.parent_path().string() + ": " + ec.message();
      return false;
    }
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      why = "copying " + from.string() + ": " + ec.message();
      return false;
    }
    return true;
  }
  return true; // absent: nothing to copy
}

fleet::Result Store::migrate(const std::string& id) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return layout_checked(*p);

  // Already canonical: the migration is idempotent — it answers what stands and
  // refuses nothing (the fixture migrated twice stands canonical).
  if (L.canonical) {
    fleet::Result ok;
    ok.message = "project " + id +
                 " already stands canonical: repo/ is the source of truth and the branch trees stand beside it";
    ok.hint = "the migration is idempotent; nothing moved";
    return ok;
  }

  const fs::path repo = L.root / "repo";
  std::error_code ec;
  if (fs::exists(repo, ec))
    return fleet::Result::fail(
        Code::StoreRejected,
        "the path " + repo.string() + " stands but is not a canonical repo/ — the migration will not write over it",
        kHintMigrateDoor);

  // The git internals travel from the legacy shape into repo/: a non-bare
  // project's live in .git/, a legacy bare project's stand as the root itself.
  const fs::path src = L.bare ? L.root : (L.root / ".git");
  static const char* const kInternals[] = {"objects", "refs",   "HEAD",  "config",
                                           "hooks",   "info",   "logs",  "packed-refs",
                                           "index",   "COMMIT_EDITMSG", "description",
                                           "branches", "rr-cache"};
  fs::create_directories(repo, ec);
  if (ec)
    return fleet::Result::fail(Code::StoreRejected,
                               "repo/ would not make: " + ec.message(), kHintMigrateDoor);
  for (const char* name : kInternals) {
    std::string why;
    if (!copy_git_entry(src / fs::path(name), repo / fs::path(name), why))
      return fleet::Result::fail(Code::StoreRejected,
                                 "the migration stopped copying " + std::string(name) + ": " + why,
                                 kHintMigrateDoor);
  }

  // Every branch's tree materializes from the new repo, and verifies against
  // its HEAD — a tree that does not read clean stops the migration with the
  // old shape untouched.
  RepoLayout C;
  C.readable = true;
  C.bare = true;
  C.canonical = true;
  C.root = L.root;
  C.gitdir = repo.string();
  gc::Repository r(repo.string());
  std::vector<gc::RefInfo> refs;
  if (!r.allRefs(refs))
    return fleet::Result::fail(Code::StoreRejected,
                               "the migrated repo's refs do not read", kHintMigrateDoor);
  std::vector<std::string> stood;
  for (const gc::RefInfo& ri : refs) {
    if (ri.name.rfind("refs/heads/", 0) != 0)
      continue;
    const std::string branch = short_branch(ri.name);
    const fs::path tree_dir = L.root / branch;
    fleet::Result m = tree_materialize(C, branch, tree_dir);
    if (!m.ok())
      return fleet::Result::fail(
          Code::StoreRejected,
          "the tree of branch " + branch + " could not stand: " + m.message, kHintMigrateDoor);
    const TreeAnswer A = tree_state_of(C, branch, tree_dir);
    if (A.state != "clean")
      return fleet::Result::fail(
          Code::StoreRejected,
          "the tree of branch " + branch + " does not verify against its HEAD (" + A.state +
              (A.words.empty() ? std::string() : ": " + A.words) +
              "); the migration stops with the old shape untouched",
          kHintMigrateDoor);
    stood.push_back(branch);
  }

  // The old shape is renamed aside — never deleted.
  if (!L.bare) {
    fs::rename(L.root / ".git", L.root / ".git.pre-migrate", ec);
    if (ec)
      return fleet::Result::fail(
          Code::StoreRejected,
          "the old .git could not be renamed aside: " + ec.message(), kHintMigrateDoor);
  } else {
    const fs::path hold = L.root / ".pre-migrate";
    fs::create_directories(hold, ec);
    if (ec)
      return fleet::Result::fail(
          Code::StoreRejected,
          "the holding directory would not make: " + ec.message(), kHintMigrateDoor);
    for (const char* name : kInternals) {
      const fs::path from = L.root / fs::path(name);
      std::error_code ec2;
      if (fs::exists(from, ec2)) {
        fs::rename(from, hold / fs::path(name), ec2);
        if (ec2)
          return fleet::Result::fail(
              Code::StoreRejected,
              "the old " + std::string(name) + " could not be renamed aside: " + ec2.message(),
              kHintMigrateDoor);
      }
    }
  }

  fleet::Result ok;
  ok.message = "project " + id + " migrated into the canonical shape: repo/ carries the objects and refs, " +
               std::to_string(stood.size()) + " branch tree(s) stand verified against their HEADs, and the old shape stands renamed aside";
  ok.hint = "the branch trees stand at <project>/<branch>; the old shape stands renamed, never deleted";
  return ok;
}

struct Store::LiveRun {
  std::atomic<bool> kill_requested{false};
  std::string def; // the definition this run stands for; remove checks it
};

struct Store::ProjRuns {
  std::mutex run_mu; // one run at a time per project unless parallel+fresh (spec §7)
  std::unordered_map<std::string, std::shared_ptr<LiveRun>> live;
};

Store::~Store() {
  {
    std::lock_guard<std::mutex> g(builds_root_mu_);
    builds_stopping_ = true;
  }
  bool settled = false;
  {
    std::unique_lock<std::mutex> g(builds_done_mu_);
    builds_done_cv_.wait_for(g, std::chrono::seconds(5), [this] { return builds_live_ == 0; });
    settled = (builds_live_ == 0);
  }
  // B3-U3: the runners were tracked, not detached. Once the bounded wait above
  // has them settled, every runner body has run to completion, so join each; if
  // the wait timed out with runs still in flight, detach the remainder
  // deliberately rather than block the destructor on an unbounded join. (The
  // timed-out detach carries the same in-flight-runner lifetime caveat the
  // detach-everywhere code always had; fully closing it is a larger change.)
  std::lock_guard<std::mutex> gt(builds_threads_mu_);
  for (RunningBuild& rb : builds_threads_) {
    if (!rb.t.joinable())
      continue;
    if (settled)
      rb.t.join();
    else
      rb.t.detach();
  }
  builds_threads_.clear();
}

// --- the Store surface the hpp declares ------------------------------------

Json Store::builds_json(const std::string& id, bool compact, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor), err);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return refused(fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor), err);
  }
  std::vector<Json> rows;
  for (const BuildDef& d : f.defs) {
    const BuildRun* last = nullptr;
    std::int64_t count = 0;
    for (const BuildRun& r : f.runs) { // newest first
      if (r.def != d.name)
        continue;
      ++count;
      if (last == nullptr)
        last = &r;
    }
    if (compact) {
      rows.push_back(Json::make_object(std::vector<Json::Pair>{
          {"name", Json::make_string(d.name)},
          {"last_state", Json::make_string(last != nullptr ? last->state : "never")}}));
      continue;
    }
    std::vector<Json> env;
    for (const auto& kv : d.env)
      env.push_back(Json::make_object(std::vector<Json::Pair>{
          {"var", Json::make_string(kv.first)}, {"envKey", Json::make_string(kv.second)}}));
    std::vector<Json::Pair> m{
        {"name", Json::make_string(d.name)},
        {"command", Json::make_string(d.command)},
        {"worktree", Json::make_string(d.worktree)},
        {"parallel", Json::make_bool(d.parallel)},
        {"timeout_s", Json::make_int(d.timeout_s)},
        {"env", Json::make_array(std::move(env))},
        {"runs", Json::make_int(count)},
    };
    if (last != nullptr)
      m.push_back({"last_run", builds_run_to_json(*last)});
    if (!d.run.empty())
      m.push_back({"run", Json::make_string(d.run)});
    if (!d.lang.empty())
      m.push_back({"lang", Json::make_string(d.lang)});
    rows.push_back(Json::make_object(std::move(m)));
  }
  return Json::make_object(std::vector<Json::Pair>{
      {"definitions", Json::make_array(std::move(rows))},
      {"runs_total", Json::make_int(static_cast<std::int64_t>(f.runs.size()))}});
}

Json Store::build_get_json(const std::string& id, const std::string& name, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  if (name.empty())
    return refused(fleet::Result::fail(Code::BadArgs, "the get ask carries no name",
                                       "GET /api/project/builds/get?id=<id>&name=<name>"),
                   err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor), err);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return refused(fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor), err);
  }
  const BuildDef* def = nullptr;
  for (const BuildDef& d : f.defs)
    if (d.name == name)
      def = &d;
  if (def == nullptr)
    return refused(
        fleet::Result::fail(Code::BadArgs,
                            "no build definition named " + name + " stands in this project",
                            "GET /api/project/builds?id=<id> lists them"),
        err);
  std::vector<Json> runs;
  std::int64_t count = 0;
  for (const BuildRun& r : f.runs) {
    if (r.def != name)
      continue;
    ++count;
    if (runs.size() < 20)
      runs.push_back(builds_run_to_json(r));
  }
  return Json::make_object(std::vector<Json::Pair>{{"definition", builds_def_to_json(*def)},
                                                   {"runs", Json::make_array(std::move(runs))},
                                                   {"runs_total", Json::make_int(count)}});
}

fleet::Result Store::builds_op(const std::string& id, const std::string& verb, const Json& body) {
  if (verb != "add" && verb != "update" && verb != "remove")
    return fleet::Result::fail(Code::BadArgs,
                               "the build ask's verb is \"" + verb +
                                   "\"; this door reads add, update and remove",
                               kHintBuildsDoor);
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return hk;
  {
    std::string exwhy;
    fleet::Result ek = ensure_ols_exclude(L, exwhy);
    if (!ek.ok())
      return ek;
  }
  // Unknown fields are named, never swallowed (projects/new's shape law).
  for (const Json::Pair& kv : body.members()) {
    const std::string& k = kv.key;
    if (k == "verb" || k == "name" || k == "command" || k == "env" || k == "timeout_s" ||
        k == "worktree" || k == "parallel" || k == "run" || k == "lang")
      continue;
    return fleet::Result::fail(
        Code::BadArgs, "the build ask carries a key (" + k + ") this door does not read",
        "the keys are verb, name, command, env, timeout_s, worktree, parallel, run, lang");
  }
  const Json* jn = body.find("name");
  if (jn == nullptr || !jn->is_string() || jn->as_string().empty())
    return fleet::Result::fail(Code::BadArgs, "the build ask carries no name", kHintBuildsDoor);
  const std::string name = jn->as_string();
  if (!builds_name_ok(name))
    return fleet::Result::fail(
        Code::BadArgs,
        "the name \"" + name +
            "\" is not a build name: 1..64 of A-Z a-z 0-9 . _ -, no \"..\", not starting with -",
        kHintBuildsDoor);
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor);
  }
  BuildDef* target = nullptr;
  for (BuildDef& d : f.defs)
    if (d.name == name)
      target = &d;
  if (verb == "add") {
    if (target != nullptr)
      return fleet::Result::fail(
          Code::BadArgs, "a build definition named " + name + " already stands in this project",
          "update it, or pick another name");
    BuildDef d;
    d.name = name;
    const std::string why = builds_fill_def(d, body, true);
    if (!why.empty())
      return fleet::Result::fail(Code::BadArgs, why, kHintBuildsDoor);
    f.defs.push_back(std::move(d));
  } else if (verb == "update") {
    if (target == nullptr)
      return fleet::Result::fail(Code::BadArgs,
                                 "no build definition named " + name + " stands in this project",
                                 "add one with {verb:\"add\", name, command, ...}");
    BuildDef fresh = *target;
    const std::string why = builds_fill_def(fresh, body, false);
    if (!why.empty())
      return fleet::Result::fail(Code::BadArgs, why, kHintBuildsDoor);
    *target = std::move(fresh);
  } else { // remove
    if (target == nullptr)
      return fleet::Result::fail(Code::BadArgs,
                                 "no build definition named " + name + " stands in this project",
                                 "the list is GET /api/project/builds?id=<id>");
    {
      std::lock_guard<std::mutex> g(builds_root_mu_);
      const auto it = builds_proj_.find(id);
      if (it != builds_proj_.end())
        for (const auto& kv : it->second->live)
          if (kv.second->def == name)
            return fleet::Result::fail(
                Code::BadArgs,
                "the definition " + name + " has a run in flight; end it before removing",
                "GET /api/project/builds/runs?id=<id>&def=" + name + " lists it");
    }
    f.defs.erase(std::remove_if(f.defs.begin(), f.defs.end(),
                                [&name](const BuildDef& d) { return d.name == name; }),
                 f.defs.end());
  }
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_save(home / "builds.json", f, lwhy))
      return fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor);
  }
  return fleet::Result::success();
}

fleet::Result Store::build_run(const std::string& id, const Json& body, Json& out_payload,
                               std::string& err) {
  {
    std::lock_guard<std::mutex> g(builds_done_mu_);
    if (builds_stopping_)
      return fleet::Result::fail(Code::Internal, "the store is stopping; no new run starts",
                                 "wait for the restart, then ask again");
    // B3-U3: the cross-project ceiling. builds_live_ is guarded by this mutex;
    // this is a soft check — the slot is reserved atomically further down, just
    // before the runner spawns — so concurrent asks that all pass here before any
    // reserves can overshoot the ceiling by that many in-flight askers, the
    // accepted trade for not reserving across the many failure paths below.
    if (builds_live_ >= kBuildsLiveCap)
      return fleet::Result::fail(Code::QueueFull,
                                 "the build fleet already carries " + std::to_string(builds_live_) +
                                     " live runs; the cross-project ceiling is " +
                                     std::to_string(kBuildsLiveCap),
                                 "let a live run finish, or kill it, then ask again");
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return hk;
  {
    std::string exwhy;
    fleet::Result ek = ensure_ols_exclude(L, exwhy);
    if (!ek.ok())
      return ek;
  }
  for (const Json::Pair& kv : body.members()) {
    if (kv.key == "name" || kv.key == "ref")
      continue;
    return fleet::Result::fail(Code::BadArgs,
                               "the run ask carries a key (" + kv.key + ") this door does not read",
                               "POST /api/project/builds/run?id=<id> with {name, ref?}");
  }
  const Json* jn = body.find("name");
  if (jn == nullptr || !jn->is_string() || jn->as_string().empty())
    return fleet::Result::fail(Code::BadArgs, "the run ask carries no definition name",
                               "POST /api/project/builds/run?id=<id> with {name, ref?}");
  const std::string def_name = jn->as_string();
  std::string ref_ask;
  const Json* jref = body.find("ref");
  if (jref != nullptr) {
    if (!jref->is_string())
      return fleet::Result::fail(Code::BadArgs, "the ref ask is not a string",
                                 "POST /api/project/builds/run?id=<id> with {name, ref?}");
    ref_ask = jref->as_string();
  }
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor);
  }
  const BuildDef* def = nullptr;
  for (const BuildDef& d : f.defs)
    if (d.name == def_name)
      def = &d;
  if (def == nullptr)
    return fleet::Result::fail(Code::BadArgs,
                               "no build definition named " + def_name + " stands in this project",
                               "add one with POST /api/project/builds?id=<id> {verb:\"add\", ...}");
  // The reload below rewrites builds.json into the same BuildsFile, which
  // destroys f.defs and with it any pointer into it: the spawn ask takes its
  // words from this copy, never from a pointer into the reloaded table.
  const BuildDef stood = *def;
  gc::Repository repo(L.gitdir);
  gc::ObjectId tip;
  if (ref_ask.empty()) {
    if (!repo.readHead(tip))
      return fleet::Result::fail(Code::BadArgs, "HEAD does not answer for project " + id,
                                 "name a ref in the run ask: {name, ref}");
  } else {
    gc::ObjectId o;
    if (repo.resolveRef(ref_ask, o) == gc::RefStatus::Ok) {
      tip = o;
    } else if (gc::ObjectId::parse(ref_ask, o)) {
      tip = o;
    } else if (repo.resolveRef("refs/heads/" + ref_ask, tip) != gc::RefStatus::Ok) {
      return fleet::Result::fail(
          Code::BadArgs, "the ref " + ref_ask + " answers no ref and no id of project " + id,
          "name a branch or a commit oid");
    }
  }
  // Peel the rev down to its tree: a run materializes the TREE the rev stands
  // over (the tree door's own idiom), while the record names the rev itself.
  gc::ObjectId tree_id = tip;
  {
    gc::LooseObject lo;
    std::string pwhy;
    if (!read_object_any(L.gitdir + "/objects", tip, lo, pwhy))
      return fleet::Result::fail(Code::StoreRejected, "the rev does not read: " + pwhy,
                                 kHintBuildsDoor);
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      std::string cwhy;
      if (!gc::commitParse(lo.content, c, cwhy))
        return fleet::Result::fail(Code::StoreRejected, "the commit at the rev does not parse",
                                   kHintBuildsDoor);
      tree_id = c.tree;
    } else if (lo.kind != gc::ObjectKind::Tree) {
      return fleet::Result::fail(Code::BadArgs, "the rev does not stand over a tree",
                                 kHintBuildsDoor);
    }
  }
  static std::atomic<std::uint64_t> s_runs_seq{0};
  const std::string hex =
      fleet::store::sha256_hex(id + "|" + def_name + "|" + std::to_string(now_epoch()) + "|" +
                               std::to_string(s_runs_seq.fetch_add(1)));
  const std::string run_id = "build-" + hex.substr(0, 12) + "-" + hex.substr(12, 8);
  const bool fresh = def->worktree != "reuse";
  const fs::path wt_root = home / "worktrees";
  const fs::path wt = fresh ? (wt_root / run_id) : (wt_root / ("build-" + def_name));
  std::error_code ec;
  fs::remove_all(wt, ec); // fresh is disposable; reuse re-materializes at the ask's ref
  fs::create_directories(wt_root, ec);
  std::int64_t written = 0;
  bool mat_trunc = false;
  std::string mwhy;
  if (!builds_materialize(L.gitdir + "/objects", tree_id, wt, written, mat_trunc, mwhy))
    return fleet::Result::fail(Code::StoreRejected,
                               "the worktree could not be materialized: " + mwhy,
                               "repair the repository's objects, then run again");
  std::error_code ec2;
  fs::create_directories(home / "builds-logs", ec2);
  if (fresh)
    fs::create_directories(home / "builds-artifacts" / run_id, ec2);
  std::vector<std::pair<std::string, std::string>> env_values;
  if (!def->env.empty()) {
    std::map<std::string, std::string> table;
    for (const fs::path& cand : {fs::path(p->dir) / ".env", home / ".env"}) {
      std::string bytes;
      std::string rwhy;
      if (!read_file_bytes(cand, bytes, rwhy))
        continue;
      std::istringstream in(bytes);
      std::string line;
      while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos)
          continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        const auto not_space = [](unsigned char c) { return !std::isspace(c); };
        k.erase(k.begin(), std::find_if(k.begin(), k.end(), not_space));
        k.erase(std::find_if(k.rbegin(), k.rend(), not_space).base(), k.end());
        v.erase(v.begin(), std::find_if(v.begin(), v.end(), not_space));
        v.erase(std::find_if(v.rbegin(), v.rend(), not_space).base(), v.end());
        if (!k.empty())
          table[k] = v;
      }
      break; // the .env that stands is THE .env; do not merge two
    }
    for (const auto& kv : def->env) {
      const auto it = table.find(kv.second);
      if (it == table.end())
        return fleet::Result::fail(
            Code::BadArgs,
            "the definition names env key " + kv.second + " and no .env of this project carries it",
            "add KEY=VALUE to the project's .env, or drop the env entry from the definition");
      env_values.emplace_back(kv.first, it->second);
    }
  }
  BuildRun rec;
  rec.id = run_id;
  rec.def = def_name;
  rec.head_oid = tip.to_hex();
  rec.ref = ref_ask.empty() ? "HEAD" : ref_ask;
  rec.state = "queued";
  if (mat_trunc)
    rec.words =
        "the worktree hit the " + std::to_string(kBuildsWalkCap) + "-file cap while materializing";
  rec.started_at = iso_at(now_epoch());
  rec.log = (home / "builds-logs" / (run_id + ".log")).string();
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor);
    f.runs.insert(f.runs.begin(), rec);
    if (f.runs.size() > kBuildsRunsCap)
      f.runs.resize(kBuildsRunsCap);
    if (!builds_save(home / "builds.json", f, lwhy))
      return fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor);
  }
  auto live = std::make_shared<Store::LiveRun>();
  live->def = def_name;
  std::shared_ptr<Store::ProjRuns> runs;
  {
    std::lock_guard<std::mutex> g(builds_root_mu_);
    auto it = builds_proj_.find(id);
    if (it == builds_proj_.end())
      it = builds_proj_.emplace(id, std::make_shared<Store::ProjRuns>()).first;
    runs = it->second;
    runs->live[run_id] = live;
  }
  {
    std::lock_guard<std::mutex> g(builds_done_mu_);
    // B7f (D2): re-check the stopping flag in the SAME acquisition as the count
    // increment, closing the window where an ask that passed the early check at
    // the top of build_run could increment-and-spawn after ~Store had settled.
    // PRECONDITION (measured, control_server.cpp:892): srv.stop() joins every
    // HTTP worker before main's locals unwind, and the studio Stores are declared
    // before srv and destroyed after it, so in production no build_run is in
    // flight when ~Store runs — this window is latent-only. The re-check plus the
    // atomic flag close it regardless of who upholds that order. (This refusal is
    // reachable only during teardown; the worktree/record above are reclaimed with
    // the Store, so no cleanup is owed here.)
    if (builds_stopping_)
      return fleet::Result::fail(Code::Internal, "the store is stopping; no new run starts",
                                 "wait for the restart, then ask again");
    ++builds_live_;
  }
  // B3-U3: the runner is tracked, not detached. The done flag lets finished
  // runners be reaped (joined + erased) as new ones spawn, so the vector cannot
  // grow once per build for the life of the process.
  const auto done = std::make_shared<std::atomic<bool>>(false);
  {
    std::lock_guard<std::mutex> g(builds_threads_mu_);
    for (auto it = builds_threads_.begin(); it != builds_threads_.end();) {
      if (it->done->load(std::memory_order_acquire)) {
        if (it->t.joinable())
          it->t.join();
        it = builds_threads_.erase(it);
      } else {
        ++it;
      }
    }
  }
  std::thread runner([this, runs, live, proj_id = id, run_id, def_name, command = stood.command,
                      parallel = stood.parallel, fresh, timeout_s = stood.timeout_s,
                      wt_s = wt.string(), log = rec.log, home_s = home.string(), envv = env_values,
                      done]() {
    std::unique_lock<std::mutex> serial(runs->run_mu, std::defer_lock);
    if (!(parallel && fresh))
      serial.lock(); // spec §7: one run at a time per project unless
                     // parallel on a fresh worktree
    builds_patch_run(fs::path(home_s), run_id, [](BuildRun& r) { r.state = "running"; });
    const auto t0 = std::chrono::steady_clock::now();
    const ChildOutcome co =
        builds_run_child(command, wt_s, log, envv, timeout_s, live->kill_requested);
    const auto dur =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    std::vector<std::pair<std::string, std::int64_t>> arts;
    bool trunc = false;
    const fs::path wt_path(wt_s);
    std::error_code ec3;
    if (fs::is_directory(wt_path, ec3)) {
      if (fresh) {
        builds_collect_artifacts(wt_path, fs::path(home_s) / "builds-artifacts" / run_id, true,
                                 arts, trunc);
      } else {
        builds_collect_artifacts(wt_path, wt_path, false, arts, trunc);
      }
    }
    builds_patch_run(fs::path(home_s), run_id, [&](BuildRun& r) {
      r.state = co.state;
      r.exit_code = co.exit_code;
      r.duration_ms = dur;
      r.finished_at = iso_at(now_epoch());
      r.artifacts = std::move(arts);
      r.truncated = trunc;
      if (!fresh)
        r.worktree = wt_s;
    });
    if (fresh) {
      std::error_code rec_ec;
      fs::remove_all(wt_path, rec_ec);
      if (rec_ec) {
        const std::string msg = rec_ec.message();
        builds_patch_run(fs::path(home_s), run_id, [msg](BuildRun& r) {
          r.words = "the disposable worktree could not be removed: " + msg;
        });
      }
    }
    if (serial.owns_lock())
      serial.unlock();
    {
      std::lock_guard<std::mutex> g(builds_root_mu_);
      const auto it = builds_proj_.find(proj_id);
      if (it != builds_proj_.end())
        it->second->live.erase(run_id);
    }
    {
      std::lock_guard<std::mutex> g(builds_done_mu_);
      if (builds_live_ > 0)
        --builds_live_;
    }
    builds_done_cv_.notify_all();
    done->store(true, std::memory_order_release);
  });
  {
    std::lock_guard<std::mutex> g(builds_threads_mu_);
    builds_threads_.push_back(RunningBuild{std::move(runner), done});
  }
  out_payload =
      Json::make_object(std::vector<Json::Pair>{{"job_id", Json::make_string(run_id)},
                                                {"head_oid", Json::make_string(rec.head_oid)},
                                                {"state", Json::make_string("queued")},
                                                {"def", Json::make_string(def_name)},
                                                {"log", Json::make_string(rec.log)}});
  err.clear();
  return fleet::Result::success();
}

Json Store::builds_runs_json(const std::string& id, const std::string& def,
                             const std::string& head_oid, const std::string& state,
                             std::int32_t limit, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor), err);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return refused(fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor), err);
  }
  std::int32_t cap = limit;
  if (cap <= 0)
    cap = 50;
  if (cap > 200)
    cap = 200;
  std::vector<Json> rows;
  std::int64_t matched = 0;
  for (const BuildRun& r : f.runs) { // newest first
    if (!def.empty() && r.def != def)
      continue;
    if (!head_oid.empty() && r.head_oid != head_oid)
      continue;
    if (!state.empty() && r.state != state)
      continue;
    ++matched;
    if (static_cast<std::int32_t>(rows.size()) < cap)
      rows.push_back(builds_run_to_json(r));
  }
  return Json::make_object(std::vector<Json::Pair>{{"runs", Json::make_array(std::move(rows))},
                                                   {"matched", Json::make_int(matched)}});
}

Json Store::build_run_get_json(const std::string& id, const std::string& run_id, std::int64_t since,
                               std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable)
    return refused(fleet::Result::fail(Code::BadArgs, L.why, kHintBuildsDoor), err);
  fs::path home;
  fleet::Result hk = builds_home_for(L, home);
  if (!hk.ok())
    return refused(hk, err);
  BuildsFile f;
  std::string lwhy;
  {
    std::lock_guard<std::mutex> g(builds_file_mu);
    if (!builds_load(home / "builds.json", f, lwhy))
      return refused(fleet::Result::fail(Code::StoreRejected, lwhy, kHintBuildsDoor), err);
  }
  const BuildRun* hit = nullptr;
  for (const BuildRun& r : f.runs)
    if (r.id == run_id) {
      hit = &r;
      break;
    }
  if (hit == nullptr)
    return refused(fleet::Result::fail(Code::BadArgs, "no run carries the id " + run_id,
                                       "GET /api/project/builds/runs?id=<id> lists them"),
                   err);
  std::string log_bytes;
  std::string rwhy;
  bool have_log = false;
  if (!hit->log.empty())
    have_log = read_file_bytes(fs::path(hit->log), log_bytes, rwhy);
  std::size_t off = 0;
  if (since > 0)
    off = static_cast<std::size_t>(since) < log_bytes.size() ? static_cast<std::size_t>(since)
                                                             : log_bytes.size();
  const std::string tail = log_bytes.substr(off);
  return Json::make_object(std::vector<Json::Pair>{
      {"run", builds_run_to_json(*hit)},
      {"log", Json::make_string(tail)},
      {"log_bytes", Json::make_int(static_cast<std::int64_t>(log_bytes.size()))},
      {"log_offset", Json::make_int(static_cast<std::int64_t>(off))},
      {"log_readable", Json::make_bool(have_log)}});
}

fleet::Result Store::build_run_kill(const std::string& id, const std::string& run_id) {
  if (run_id.empty())
    return fleet::Result::fail(Code::BadArgs, "the kill ask carries no run id",
                               "POST /api/project/builds/run/kill?id=<id> with "
                               "?run=<run id> or {\"run\": \"...\"}");
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value())
    return refusal;
  std::shared_ptr<Store::LiveRun> target;
  {
    std::lock_guard<std::mutex> g(builds_root_mu_);
    const auto it = builds_proj_.find(id);
    if (it != builds_proj_.end()) {
      const auto lit = it->second->live.find(run_id);
      if (lit != it->second->live.end())
        target = lit->second;
    }
  }
  if (target == nullptr)
    return fleet::Result::fail(
        Code::BadArgs, "the run " + run_id + " is not in flight; ended runs do not take a kill",
        "list them with GET /api/project/builds/runs?id=<id>");
  target->kill_requested = true;
  return fleet::Result::success();
}

const std::vector<DoorSpec>& doors() {
  static const std::vector<DoorSpec> kDoors = {
      // The table answers for itself: GET /api/project/doors returns these rows
      // as the server holds them. It stands first because it is the mirror the
      // other rows are seen in.
      {"/api/project/doors", "GET", false,
       "the door table itself: every path, method, and purpose this server stands"},
      {"/api/project/list", "GET", false, "the registered projects, each with its state"},
      {"/api/project/status", "GET", false,
       "one project: branch, ahead/behind if known, dirty, in flight"},
      {"/api/project/diff", "GET", false,
       "unified diff: worktree vs HEAD, or base..head revs, path-scoped"},
      {"/api/project/log", "GET", false, "commits, newest first"},
      {"/api/project/history", "GET", false, "per-file log: the commits that touched one path"},
      {"/api/project/blame", "GET", false,
       "per-line attribution: each line of one path and the commit that last touched it"},
      {"/api/project/meta", "GET", false,
       "the project's studio meta: its planned-feature checklist"},
      {"/api/project/meta", "POST", false,
       "write the planned-feature checklist; every item is validated"},
      {"/api/project/branches", "GET", false, "local branches and what HEAD is"},
      {"/api/project/branch", "POST", false, "create/rename/delete a LOCAL branch"},
      {"/api/project/tags", "GET", false, "the tags that stand: name and oid"},
      {"/api/project/tags", "POST", false, "stand a light tag: {name, rev?}"},
      {"/api/project/tags/delete", "POST", false, "take a light tag down: {name}"},
      {"/api/project/stash", "POST", false, "push/pop/list a local stash"},
      {"/api/project/file", "GET", false, "one file's content at a rev, for the diff view"},
      {"/api/project/file/set", "POST", false,
        "write one file's content into the worktree: the editor's save road, "
       "then /api/project/commit records it"},
      {"/api/project/tree", "GET", false,
       "the lazy directory listing at a rev: names, kinds, oids"},
      {"/api/project/tree", "POST", false,
       "the branch's persistent tree: materialize / refresh / remove (SPEC.md#branch-trees)"},
      {"/api/project/migrate", "POST", false,
       "restructure a legacy shape into the canonical one (SPEC.md#branch-trees)"},
      {"/api/project/file-outline", "GET", false, "server-side symbol index of a file at a rev"},
      {"/api/project/patch", "POST", false, "apply a UNIFIED DIFF, optionally check-only"},
      {"/api/project/remotes", "GET", false, "the remotes of a project (a local table read)"},
      {"/api/project/remotes/probe", "GET", false,
       "the probe: an http remote is asked for real (ls-remote, nothing lands); "
       "https and ssh name R-15 as the waiting transport; the credential ref is "
       "answered with the secret's presence, never the secret"},
      {"/api/project/remote", "POST", false, "add/rename/remove a remote"},
      {"/api/project/fetch", "POST", true,
       "lands the advertisement: objects into the store, refs onto the remote-tracking landing "
       "zone; no branch moves"},
      {"/api/project/pull", "POST", true,
       "lands a proven fast-forward: objects into the store, the branch forward; parity answers "
       "both oids, the unproved move refuses, no force"},
      {"/api/project/push", "POST", true,
       "push the branch HEAD stands on, no force; the remote's report is the answer"},
      // The registry lifecycle (phases D1a + D1d). adopt/delete/rename write the
      // table; new builds directory, first commit and entry in one ask (spec
      // §5.2, "create new").
      {"/api/project/projects/adopt", "POST", false,
       "register a directory that already stands on disk as a project"},
      {"/api/project/projects/delete", "POST", false,
       "drop the registry entry; the repo on disk is never touched"},
      {"/api/project/projects/new", "POST", false,
       "create a project: directory, first commit, registry entry"},
      {"/api/project/projects/rename", "POST", false,
       "change a project's display name; its id never changes"},
      {"/api/project/commit", "POST", false, "record the worktree as one commit on HEAD's branch"},
      // Phase E: the issues subsystem (spec §5.4, §6, §11). Storage law and the
      // exclude rider live on the Store declarations in the hpp.
      {"/api/project/issues", "GET", false,
       "the project's issues: state and file filters, compact=1 machine rows"},
      {"/api/project/issues", "POST", false, "file an issue: title, body, severity, files, labels"},
      {"/api/project/issues/get", "GET", false,
       "one issue in full: body, files, labels, comments, links"},
      {"/api/project/issues/edit", "POST", false,
       "edit title, body, severity, files or labels; state moves only via close/reopen"},
      {"/api/project/issues/comment", "POST", false, "append a comment to an issue"},
      {"/api/project/issues/close", "POST", false,
       "close an issue; closing what is closed refuses by name"},
      {"/api/project/issues/reopen", "POST", false,
       "reopen a closed issue; reopening what is open refuses by name"},
      {"/api/project/issues/link", "POST", false,
       "link PR numbers or commit shas to an issue, deduped"},
      // Phase F: the pull-request subsystem (spec §5.5, §3.4). Storage law
      // (<repo>/ols/pulls/<n>/record.json), the numbering scheme and the exclude
      // rider live on the Store declarations in the hpp.
      {"/api/project/pulls", "GET", false,
       "the project's pull requests: state filter, compact=1 machine rows"},
      {"/api/project/pulls", "POST", false, "open a pull request: head branch into base branch"},
      {"/api/project/pulls/get", "GET", false,
       "one pull request in full: body, approvals, comments, merge state"},
      {"/api/project/pulls/comment", "POST", false, "append a comment to a pull request"},
      {"/api/project/pulls/approve", "POST", false,
       "record an approval: {who?, body?}, verdict approve"},
      {"/api/project/pulls/request-changes", "POST", false,
       "record a request for changes: {who?, body?}, verdict request-changes"},
      {"/api/project/pulls/merge", "POST", false,
       "merge the head into the base: ff, merge-commit or squash; a conflict answers files"},
      {"/api/project/pulls/close", "POST", false,
       "close a pull request; an unmerged head branch refuses with its counts"},
      {"/api/project/pulls/reopen", "POST", false,
       "reopen a closed pull request; an open or merged one refuses with words"},
      {"/api/project/pulls/resolve", "POST", false,
       "settle one conflicted path on the record: {file, content} or {file, delete:true}; "
       "the merge ask again carries it"},
      // Phase H: the builds subsystem (spec §5.6, §7). Storage law and the
      // runner live with the Store declarations in the hpp: ols/builds.json
      // (definitions + run records, newest first, capped), ols/builds-logs/
      // <runid>.log transcripts, ols/worktrees/build-* materialized trees,
      // ols/builds-artifacts/<runid>/ fresh runs' files — all riding the one
      // `ols/` exclude rider.
      {"/api/project/builds", "GET", false,
       "the project's build definitions, newest state per def; compact=1 machine rows"},
      {"/api/project/builds/get", "GET", false, "one definition in full plus its recent runs"},
      {"/api/project/builds", "POST", false,
       "add/update/remove a definition; unknown fields refused by name"},
      {"/api/project/builds/run", "POST", false,
       "run a definition: 202 + job_id, head_oid, state, log"},
      {"/api/project/builds/runs", "GET", false,
       "run history, newest first; filters def, head_oid, state, limit"},
      {"/api/project/builds/run/get", "GET", false,
       "one run: record, log tail from ?since=<byte offset>, artifacts"},
      {"/api/project/builds/run/kill", "POST", false,
       "kill a queued or running run; ended runs refuse by name"},
      // Phase I-pre: the studio settings tab (spec §5.8). The reader half of
      // these settings already answered pulls, merge and the branch list; the
      // two rows below are its writer, <worktree>/ols/studio.json.
      {"/api/project/settings", "GET", false,
       "the project's studio settings: default branch, protected branches, merge styles, "
       "approval threshold, issue-label vocabulary"},
      {"/api/project/settings", "POST", false,
       "write the studio settings; unknown keys and bad values refused by name"},
      // The settings tab's facts and its one action (SPEC.md#project-studio,
      // settings-fields): repo size stats, and the packfile housekeeping door.
      {"/api/project/stats", "GET", false,
       "repo size stats: loose and packed object counts and bytes, as the objects "
       "directory stands"},
      {"/api/project/gc", "POST", false,
       "packfile housekeeping: packs the project's loose objects into one verified "
       "pack; unreachable-object pruning and reflog expiry are the door's named distance"},
      // The bundle road (SPEC.md#project-studio, studio-bundles): the project
      // out as one git bundle, one bundle into the project it names. The ols/
      // sidecar half of the requirement is not here — no zip unit stands in
      // the tree — and the register row names the distance.
      {"/api/project/bundle/export", "GET", false,
       "the project's repo as one git bundle: every ref it carries, base64 in the answer"},
      {"/api/project/bundle/import", "POST", false,
       "land a bundle's objects and refs into the project it names: a ref already standing "
       "refuses its own row"},
      // The search door (register §A row "search (paths+issues)"): one query,
      // two ranked answers — paths over HEAD's text and issues over their title
      // and body — on fleet::bm25, the engine memoryd rides. The studio page is
      // not wired to it in this unit: the door and its pins are the deliverable.
      {"/api/project/search", "GET", false,
       "ranked paths and issues for a query: bm25 over the repo's text at HEAD and the "
       "project's issues; an empty query or an unknown id refuses"},
      // The ssh identity family (register §A row "keys GET / new / trust-host"):
      // the RECORD half only — the public half of a key for a named remote, and
      // a known-hosts entry, under <worktree>/ols/ssh/ riding the `ols/` rider.
      // No generation, no probe, no dialing, and nothing in the tree reads a
      // recorded entry yet: the row names the distance.
      {"/api/project/keys", "GET", false,
       "the stored ssh identity records: redacted rows — name, remote, algorithm, fingerprint — "
       "never the key bytes"},
      {"/api/project/keys", "POST", false,
       "store the public half of a key for a named remote {verb: store|remove, remote, name, "
       "public_key}; a private-key block refuses by name"},
      {"/api/project/trust-host", "GET", false,
       "the recorded known-hosts entries: host, key type and fingerprint; nothing in the tree "
       "reads a recorded entry yet"},
      {"/api/project/trust-host", "POST", false,
       "record or remove a known-hosts entry {verb: record|remove, host, key_type, key_b64}; a "
       "changed key for a recorded host refuses, naming the fingerprint recorded"}};
  return kDoors;
}

// ---------------------------------------------------------------------------
// Wiring. Every path in doors(), exact-match, allow built from the table; no
// auth here (the caller owns the token gate — hpp:76-79, :213-215).
// ---------------------------------------------------------------------------
namespace {

// A read door's answer: Ok carries the body, a refusal is the quartet the door
// built (err = message; code read from the quartet the door set).
void answer_read(fleet::http::Response& res, const Json& body, const std::string& err) {
  if (err.empty()) {
    answer_json(res, body);
    return;
  }
  Code c = Code::Internal;
  bool code_read = false;
  std::string message = err, detail, hint;
  const Json* jc = body.find("code");
  const Json* jm = body.find("message");
  const Json* jd = body.find("detail");
  const Json* jh = body.find("hint");
  if (jc != nullptr && jc->is_string())
    code_read = code_from_string(jc->as_string(), c);
  if (jm != nullptr && jm->is_string())
    message = jm->as_string();
  if (jd != nullptr && jd->is_string())
    detail = jd->as_string();
  if (jh != nullptr && jh->is_string())
    hint = jh->as_string();
  if (!code_read) {
    // Unreachable by construction — every refusal is built through honesty_json, which
    // always carries a code string. Landing here means the door refused without one:
    // that is drift, and drift gets a drift word, not a borrowed BadArgs.
    message = "the read door refused without a code string: " + err;
    detail.clear();
    hint = "this is drift between the door and its answer; report it, do not retry it";
    c = Code::Internal;
  }
  answer_refusal(res, fleet::Result{c, message, detail, hint});
}

void serve_get(Store& store, const std::string& path, const fleet::http::Request& req,
               fleet::http::Response& res) {
  if (path == "/api/project/list") {
    answer_json(res, store.list_json());
    return;
  }
  if (path == "/api/project/doors") {
    // The table answers for itself: no id, no store read - the census is the
    // answer, and the rows are exactly what doors() stands.
    std::vector<Json> rows;
    for (const DoorSpec& d : doors()) {
      std::vector<Json::Pair> row;
      row.push_back({"path", Json::make_string(d.path)});
      row.push_back({"method", Json::make_string(d.method)});
      row.push_back({"remote", Json::make_bool(d.remote)});
      row.push_back({"purpose", Json::make_string(d.purpose)});
      rows.push_back(Json::make_object(std::move(row)));
    }
    answer_json(res, Json::make_array(std::move(rows)));
    return;
  }
  const std::string id = query_value(req, "id");
  if (path == "/api/project/status") {
    std::string err;
    answer_read(res, store.status_json(id, err), err);
    return;
  }
  if (path == "/api/project/diff") {
    const std::string staged = query_value(req, "staged");
    const std::string base = query_value(req, "base");
    const std::string head = query_value(req, "head");
    std::string err;
    std::optional<std::string> p;
    const std::string ps = query_value(req, "path");
    if (!ps.empty())
      p = ps;
    if (base.empty() && head.empty()) {
      answer_read(res, store.diff_json(id, staged == "1" || staged == "true", p, err), err);
    } else if (base.empty() || head.empty()) {
      answer_refusal(
          res, fleet::Result::fail(Code::BadArgs,
                                   "the diff ask carries only one of base and head; a comparison "
                                   "between two revs names both",
                                   "GET /api/project/diff?id=<id>&base=<rev>&head=<rev>"));
    } else {
      answer_read(res, store.rev_diff_json(id, base, head, p, err), err);
    }
    return;
  }
  if (path == "/api/project/log") {
    std::int32_t limit = 0;
    const std::string l = query_value(req, "limit");
    if (!l.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(l));
      } catch (...) {
        answer_refusal(res,
                       fleet::Result::fail(Code::BadArgs, "the limit " + l + " is not a number",
                                           kHintReadDoor));
        return;
      }
    }
    std::string err;
    std::optional<std::string> b;
    const std::string bs = query_value(req, "branch");
    if (!bs.empty())
      b = bs;
    answer_read(res, store.log_json(id, limit, b, err), err);
    return;
  }
  if (path == "/api/project/history") {
    std::int32_t limit = 0;
    const std::string ls = query_value(req, "limit");
    if (!ls.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(ls));
      } catch (...) {
        answer_refusal(res,
                       fleet::Result::fail(Code::BadArgs, "the limit " + ls + " is not a number",
                                           kHintReadDoor));
        return;
      }
    }
    std::string err;
    answer_read(
        res, store.history_json(id, query_value(req, "path"), query_value(req, "rev"), limit, err),
        err);
    return;
  }
  if (path == "/api/project/blame") {
    std::string err;
    answer_read(res, store.blame_json(id, query_value(req, "path"), query_value(req, "rev"), err),
                err);
    return;
  }
  if (path == "/api/project/meta") {
    std::string err;
    answer_read(res, store.meta_json(id, err), err);
    return;
  }
  if (path == "/api/project/settings") {
    std::string err;
    answer_read(res, store.settings_json(id, err), err);
    return;
  }
  if (path == "/api/project/stats") {
    std::string err;
    answer_read(res, store.stats_json(id, err), err);
    return;
  }
  if (path == "/api/project/bundle/export") {
    std::string err;
    answer_read(res, store.bundle_export_json(id, query_value(req, "format"), err), err);
    return;
  }
  if (path == "/api/project/search") {
    std::int32_t limit = 0;
    const std::string ls = query_value(req, "limit");
    if (!ls.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(ls));
      } catch (...) {
        answer_refusal(res,
                       fleet::Result::fail(Code::BadArgs, "the limit " + ls + " is not a number",
                                           kHintReadDoor));
        return;
      }
    }
    std::string err;
    answer_read(res, store.search_json(id, query_value(req, "q"), limit, err), err);
    return;
  }
  if (path == "/api/project/issues") {
    const std::string cp = query_value(req, "compact");
    std::int32_t limit = 0;
    const std::string ls = query_value(req, "limit");
    if (!ls.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(ls));
      } catch (...) {
        answer_refusal(res,
                       fleet::Result::fail(Code::BadArgs, "the limit " + ls + " is not a number",
                                           kHintReadDoor));
        return;
      }
    }
    std::string err;
    answer_read(res,
                store.issues_json(id, query_value(req, "state"), query_value(req, "file"),
                                  cp == "1" || cp == "true", limit, err),
                err);
    return;
  }
  if (path == "/api/project/issues/get") {
    std::string err;
    answer_read(res, store.issue_json(id, query_value(req, "issue"), err), err);
    return;
  }
  if (path == "/api/project/pulls") {
    std::int32_t limit = 0;
    const std::string ls = query_value(req, "limit");
    if (!ls.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(ls));
      } catch (...) {
        answer_refusal(res,
                       fleet::Result::fail(Code::BadArgs, "the limit " + ls + " is not a number",
                                           kHintReadDoor));
        return;
      }
    }
    const std::string cp = query_value(req, "compact");
    std::string err;
    answer_read(
        res, store.pulls_json(id, query_value(req, "state"), cp == "1" || cp == "true", limit, err),
        err);
    return;
  }
  if (path == "/api/project/pulls/get") {
    const int pull_no = pull_number_of(req, Json::make_object({}));
    if (pull_no <= 0) {
      answer_refusal(res,
                     pull_number_refusal(pull_no, "GET /api/project/pulls/get?id=<id>&pull=<n>"));
      return;
    }
    std::string err;
    answer_read(res, store.pull_json(id, pull_no, err), err);
    return;
  }
  if (path == "/api/project/branches") {
    std::string err;
    answer_read(res, store.branches_json(id, err), err);
    return;
  }
  if (path == "/api/project/tags") {
    std::string err;
    answer_read(res, store.tags_json(id, err), err);
    return;
  }
  if (path == "/api/project/remotes") {
    std::string err;
    answer_read(res, store.remotes_json(id, err), err);
    return;
  }
  if (path == "/api/project/remotes/probe") {
    std::string err;
    answer_read(res, store.remotes_probe_json(id, query_value(req, "name"), err), err);
    return;
  }
  if (path == "/api/project/file") {
    std::string err;
    answer_read(res, store.file_json(id, query_value(req, "rel"), query_value(req, "rev"), err),
                err);
    return;
  }
  if (path == "/api/project/tree") {
    std::string err;
    answer_read(res, store.tree_json(id, query_value(req, "rev"), query_value(req, "dir"), err),
                err);
    return;
  }
  if (path == "/api/project/file-outline") {
    std::string err;
    answer_read(res, store.outline_json(id, query_value(req, "rel"), query_value(req, "rev"), err),
                err);
    return;
  }
  if (path == "/api/project/builds") {
    const std::string cp = query_value(req, "compact");
    std::string err;
    answer_read(res, store.builds_json(id, cp == "1" || cp == "true", err), err);
    return;
  }
  if (path == "/api/project/builds/get") {
    std::string err;
    answer_read(res, store.build_get_json(id, query_value(req, "name"), err), err);
    return;
  }
  if (path == "/api/project/builds/runs") {
    std::int32_t limit = 0;
    const std::string ls = query_value(req, "limit");
    if (!ls.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stoi(ls));
      } catch (const std::exception&) {
        limit = 0;
      }
    }
    std::string err;
    answer_read(res,
                store.builds_runs_json(id, query_value(req, "def"), query_value(req, "head_oid"),
                                       query_value(req, "state"), limit, err),
                err);
    return;
  }
  if (path == "/api/project/builds/run/get") {
    std::int64_t since = 0;
    const std::string ss = query_value(req, "since");
    if (!ss.empty()) {
      try {
        since = std::stoll(ss);
      } catch (const std::exception&) {
        since = 0;
      }
    }
    std::string err;
    answer_read(res, store.build_run_get_json(id, query_value(req, "run"), since, err), err);
    return;
  }
  if (path == "/api/project/keys") {
    std::string err;
    answer_read(res, store.keys_json(id, err), err);
    return;
  }
  if (path == "/api/project/trust-host") {
    std::string err;
    answer_read(res, store.trust_hosts_json(id, err), err);
    return;
  }
  // A GET path named in doors() but not above is table-vs-wiring drift: answered
  // honestly (the quartet), never silently (the imagesvc C2 rule).
  answer_refusal(res, fleet::Result::fail(
                          Code::Internal,
                          "the door " + path + " stands in the table but no GET body answers it",
                          "this is drift between the table and the wiring; the machine says so"));
}

void serve_post(Store& store, const std::string& path, const fleet::http::Request& req,
                fleet::http::Response& res) {
  std::string id = query_value(req, "id");
  Json body;
  if (req.body.empty()) {
    body = Json::make_object({});
  } else {
    std::string why;
    if (!read_body_json(req, body, why)) {
      answer_refusal(res,
                     fleet::Result::fail(Code::BadArgs, why, "the body must be one JSON object"));
      return;
    }
  }
  // The adopt door names a directory standing on this machine, not a registered
  // project: it is the one POST that carries no id, and the gate below would
  // refuse it before its branches ever ran (the D1a live smoke proved it).
  const bool needs_id =
      path != "/api/project/projects/adopt" && path != "/api/project/projects/new";
  if (needs_id) {
    if (id.empty()) {
      const Json* ji = body.find("id");
      if (ji != nullptr && ji->is_string())
        id = ji->as_string();
    }
    if (id.empty()) {
      answer_refusal(res,
                     fleet::Result::fail(Code::BadArgs,
                                         "the door needs the project id, in the query or the body",
                                         kHintUnknownId));
      return;
    }
  }
  fleet::Result r = fleet::Result::fail(
      Code::Internal, "the door " + path + " stands in the table but no POST body answers it",
      "this is drift between the table and the wiring; the machine says so");
  if (path == "/api/project/file/set") {
    r = store.file_set(id, body);
  } else if (path == "/api/project/tree") {
    r = store.tree_op(id, body);
  } else if (path == "/api/project/migrate") {
    r = store.migrate(id);
  } else if (path == "/api/project/tags") {
    r = store.tag_create(id, body);
  } else if (path == "/api/project/tags/delete") {
    r = store.tag_delete(id, body);
  } else if (path == "/api/project/branch") {
    r = store.branch_op(id, body);
  } else if (path == "/api/project/stash") {
    r = store.stash_op(id, body);
  } else if (path == "/api/project/patch") {
    std::string patch;
    const Json* jp = body.find("patch");
    if (jp != nullptr && jp->is_string())
      patch = jp->as_string();
    bool check_only = false;
    const std::string cq = query_value(req, "check");
    const Json* jchk = body.find("check");
    if (cq == "1" || cq == "true" ||
        (jchk != nullptr && (jchk->as_bool() || (jchk->is_string() && jchk->as_string() == "1")))) {
      check_only = true;
    }
    r = store.apply_patch(id, patch, check_only);
  } else if (path == "/api/project/remote") {
    const Json* jv = body.find("verb");
    const std::string verb = (jv != nullptr && jv->is_string()) ? trim(jv->as_string()) : "";
    if (verb == "fetch" || verb == "pull" || verb == "push") {
      r = fleet::Result::fail(
          Code::BadArgs,
          "the remote door answers add, rename and remove; the fetch/pull/push ask at \"" + verb +
              "\" has its own door: POST /api/project/" + verb,
          kHintRemoteDoor);
    } else {
      r = store.remote_op(id, verb, body);
    }
  } else if (path == "/api/project/fetch") {
    r = store.remote_op(id, "fetch", body);
  } else if (path == "/api/project/pull") {
    r = store.remote_op(id, "pull", body);
  } else if (path == "/api/project/push") {
    r = store.remote_op(id, "push", body);
  } else if (path == "/api/project/keys") {
    const Json* jv = body.find("verb");
    const std::string verb = (jv != nullptr && jv->is_string()) ? trim(jv->as_string()) : "";
    r = store.keys_op(id, verb, body);
  } else if (path == "/api/project/trust-host") {
    const Json* jv = body.find("verb");
    const std::string verb = (jv != nullptr && jv->is_string()) ? trim(jv->as_string()) : "";
    r = store.trust_host_op(id, verb, body);
  } else if (path == "/api/project/projects/adopt") {
    const Json* jn = body.find("name");
    const Json* jd = body.find("dir");
    const std::string name = (jn != nullptr && jn->is_string()) ? jn->as_string() : "";
    const std::string dir = (jd != nullptr && jd->is_string()) ? jd->as_string() : "";
    if (name.empty() || dir.empty()) {
      r = fleet::Result::fail(
          Code::BadArgs,
          "the adopt ask needs both a name and a dir; it carried " +
              std::string(name.empty() ? "no name" : "a name") + " and " +
              std::string(dir.empty() ? "no dir" : "a dir"),
          "POST /api/project/projects/adopt with {name: \"...\", dir: \"/path/on/this/machine\"}");
    } else {
      r = store.add(name, fs::path(dir));
    }
  } else if (path == "/api/project/projects/delete") {
    r = store.forget(id);
  } else if (path == "/api/project/projects/new") {
    // The ask reads exactly four keys; anything else is named, not swallowed —
    // a typo'd license key must not vanish in silence.
    bool shape_ok = true;
    std::string shape_why;
    for (const Json::Pair& kv : body.members()) {
      if (kv.key == "name" || kv.key == "dir" || kv.key == "readme" || kv.key == "license") {
        continue;
      }
      shape_ok = false;
      shape_why = "the new ask carries a key (" + kv.key +
                  ") this door does not read; it reads name, dir, readme and license";
      break;
    }
    std::optional<std::string> dir;
    bool readme = false;
    std::string license = "none";
    if (shape_ok) {
      if (const Json* jd = body.find("dir"); jd != nullptr) {
        if (jd->is_string() && !jd->as_string().empty()) {
          dir = jd->as_string();
        } else {
          shape_ok = false;
          shape_why = "the new ask's dir must be a non-empty string path on this machine";
        }
      }
    }
    if (shape_ok) {
      if (const Json* jr = body.find("readme"); jr != nullptr) {
        if (jr->is_bool()) {
          readme = jr->as_bool();
        } else {
          shape_ok = false;
          shape_why = "the new ask's readme must be true or false when it is carried";
        }
      }
    }
    if (shape_ok) {
      if (const Json* jl = body.find("license"); jl != nullptr) {
        if (jl->is_string()) {
          license = jl->as_string();
        } else {
          shape_ok = false;
          shape_why = "the new ask's license must be a string name when it is carried";
        }
      }
    }
    if (!shape_ok) {
      r = fleet::Result::fail(
          Code::BadArgs, shape_why,
          "POST /api/project/projects/new with {name, dir?, readme?, license?}");
    } else {
      const Json* jn = body.find("name");
      const std::string name = (jn != nullptr && jn->is_string()) ? jn->as_string() : std::string();
      r = store.create(name, dir, readme, license);
    }
  } else if (path == "/api/project/projects/rename") {
    const Json* jn = body.find("name");
    const std::string name = (jn != nullptr && jn->is_string()) ? jn->as_string() : "";
    r = store.rename(id, name);
  } else if (path == "/api/project/commit") {
    // the ask reads message and the optional branch; anything else is named
    bool shape_ok = true;
    std::string shape_why;
    for (const Json::Pair& kv : body.members()) {
      if (kv.key == "message" || kv.key == "branch")
        continue;
      shape_ok = false;
      shape_why = "the commit ask carries a key (" + kv.key +
                  ") this door does not read; it reads message and branch";
      break;
    }
    if (!shape_ok) {
      r = fleet::Result::fail(Code::BadArgs, shape_why,
                              "POST /api/project/commit?id=<id> with {\"message\": \"...\", "
                              "\"branch\": \"...\"}");
    } else {
      const Json* jm = body.find("message");
      const std::string message =
          (jm != nullptr && jm->is_string()) ? jm->as_string() : std::string();
      const Json* jb = body.find("branch");
      const std::string branch =
          (jb != nullptr && jb->is_string()) ? trim(jb->as_string()) : std::string();
      if (!branch.empty())
        r = store.commit_branch(id, message, branch);
      else
        r = store.commit(id, message);
    }
  } else if (path == "/api/project/meta") {
    r = store.meta_write(id, body);
  } else if (path == "/api/project/settings") {
    r = store.settings_write(id, body);
  } else if (path == "/api/project/gc") {
    r = store.gc_run(id);
  } else if (path == "/api/project/bundle/import") {
    std::string berr;
    answer_read(res, store.bundle_import_json(id, body, berr), berr);
    return;
  } else if (path == "/api/project/issues") {
    r = store.issue_new(id, body);
  } else if (path == "/api/project/issues/edit") {
    r = store.issue_edit(id, query_value(req, "issue"), body);
  } else if (path == "/api/project/issues/comment") {
    r = store.issue_comment(id, query_value(req, "issue"), body);
  } else if (path == "/api/project/issues/close") {
    r = store.issue_state(id, query_value(req, "issue"), false);
  } else if (path == "/api/project/issues/reopen") {
    r = store.issue_state(id, query_value(req, "issue"), true);
  } else if (path == "/api/project/issues/link") {
    r = store.issue_link(id, query_value(req, "issue"), body);
  } else if (path == "/api/project/pulls") {
    r = store.pull_new(id, body);
  } else if (path == "/api/project/pulls/comment") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(pull_no,
                              "POST /api/project/pulls/comment?id=<id>&pull=<n> with {body}");
    } else {
      r = store.pull_comment(id, pull_no, body);
    }
  } else if (path == "/api/project/pulls/approve") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(
          pull_no, "POST /api/project/pulls/approve?id=<id>&pull=<n> with {body?, who?}");
    } else {
      r = store.pull_approve(id, pull_no, body, true);
    }
  } else if (path == "/api/project/pulls/request-changes") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(pull_no,
                              "POST /api/project/pulls/request-changes?id=<id>&pull=<n> with "
                              "{body?, who?}");
    } else {
      r = store.pull_approve(id, pull_no, body, false);
    }
  } else if (path == "/api/project/pulls/close") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(pull_no, "POST /api/project/pulls/close?id=<id>&pull=<n>");
    } else {
      r = store.pull_close(id, pull_no);
    }
  } else if (path == "/api/project/pulls/reopen") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(pull_no, "POST /api/project/pulls/reopen?id=<id>&pull=<n>");
    } else {
      r = store.pull_reopen(id, pull_no);
    }
  } else if (path == "/api/project/pulls/resolve") {
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      r = pull_number_refusal(pull_no, "POST /api/project/pulls/resolve?id=<id>&pull=<n> with "
                                       "{file, content} or {file, delete:true}");
    } else {
      r = store.pull_resolve(id, pull_no, body);
    }
  } else if (path == "/api/project/builds") {
    // The verb rides the body; the door table keeps one POST row.
    std::string verb;
    const Json* jv = body.find("verb");
    if (jv != nullptr && jv->is_string())
      verb = jv->as_string();
    r = store.builds_op(id, verb, body);
  } else if (path == "/api/project/builds/run") {
    // The run door answers the house job shape (spec §5.6): 202 + job_id.
    Json payload;
    std::string rerr;
    const fleet::Result rr = store.build_run(id, body, payload, rerr);
    if (!rr.ok()) {
      r = rr;
    } else {
      res.set_status(202);
      answer_json(res, payload);
      return;
    }
  } else if (path == "/api/project/builds/run/kill") {
    std::string run_id = query_value(req, "run");
    if (run_id.empty()) {
      const Json* jk = body.find("run");
      if (jk != nullptr && jk->is_string())
        run_id = jk->as_string();
    }
    if (run_id.empty()) {
      r = fleet::Result::fail(Code::BadArgs, "the kill ask carries no run id",
                              "POST /api/project/builds/run/kill?id=<id> with "
                              "?run=<run id> or {\"run\": \"...\"}");
    } else {
      r = store.build_run_kill(id, run_id);
    }
  } else if (path == "/api/project/pulls/merge") {
    // The merge answers a payload, not a plain quartet: a conflict is an
    // answered state carrying the three sides of every unsettled path (spec
    // §3.4). answer_read carries both shapes — the body when it answered, the
    // quartet when it refused.
    const int pull_no = pull_number_of(req, body);
    if (pull_no <= 0) {
      answer_refusal(res, pull_number_refusal(pull_no,
                                              "POST /api/project/pulls/merge?id=<id>&pull=<n> with "
                                              "{style: \"ff\"|\"merge-commit\"|\"squash\"}"));
      return;
    }
    std::string merr;
    answer_read(res, store.pull_merge_json(id, pull_no, body, merr), merr);
    return;
  }
  if (r.ok()) {
    answer_json(res, honesty_json(r)); // success answers 200 with the same four words, code "OK"
  } else {
    // FIX (lead ruling 2026-12-04): a refusal must go through answer_refusal —
    // it is the only place ops::status_for(r.code) is applied, and http.hpp:52 leaves
    // the status at its 200 default. Before this line the POST doors shipped the right
    // quartet with a lying status: 11 of the 14 failures in that batch were this one road.
    answer_refusal(res, r);
  }
}

} // namespace

void register_doors(fleet::httpsrv::Server& srv, Store& store) {
  std::map<std::string, std::string> allow;
  for (const DoorSpec& d : doors()) {
    auto it = allow.find(d.path);
    if (it == allow.end()) {
      allow[d.path] = d.method;
    } else if (it->second.find(d.method) == std::string::npos) {
      it->second += ", " + std::string(d.method);
    }
  }
  for (const auto& kv : allow) {
    const std::string path = kv.first;
    const std::string verbs = kv.second;
    srv.route(path,
              [&store, path, verbs](const fleet::http::Request& req, fleet::http::Response& res) {
                if (!allows(verbs, std::string(req.method))) {
                  method_not_allowed(res, verbs);
                  return;
                }
                if (req.method == "GET") {
                  serve_get(store, path, req, res);
                } else {
                  serve_post(store, path, req, res);
                }
                // The change stamp rides the chokepoint so every door answer
                // carries it and every mutation bumps it (SPEC#cache-change-stamps).
                // The tag doors bump inside the Store themselves (pinned by the
                // suite), so the chokepoint skips them rather than double-count.
                const std::string stamp_id = query_value(req, "id");
                if (req.method == "POST" && res.status == 200 && !stamp_id.empty() &&
                    path.rfind("/api/project/tags", 0) != 0)
                  store.bump_rev(stamp_id);
                if (req.method == "GET" && res.status == 200 && !stamp_id.empty() &&
                    res.body.size() > 1 && res.body.front() == '{' &&
                    res.body.back() == '}')
                  res.body.insert(res.body.size() - 1, ",\"proj_rev\":" +
                                                           std::to_string(store.rev_of(stamp_id)));
              });
  }
}

} // namespace fleet::projsvc
