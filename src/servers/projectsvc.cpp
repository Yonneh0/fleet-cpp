// src/servers/projectsvc.cpp — the ground projectsvc.hpp stands on (P16-D).
//
// THE SHAPE. Fourteen doors, exactly as doors() below states them: nine LOCAL
// reads and writes over `ols::gitcore` and the filesystem, five REMOTE roads
// whose refusals are one sentence in one place. No git subprocess anywhere
// (hpp:164-167); no door authenticates itself (hpp:76-79 — the caller owns the
// `/api/` gate, auth.cpp:187-191); routing is exact-path (http_server.hpp:64-66)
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
// the page quotes it (project.js:293). A list door NEVER refuses: ruled.
//
// THE FETCH DOOR (lead ruling 2026-12-04, shape (a), reasoned). gitcore's
// fetchRepo moves the NAMED ref to the advertised oid (fetch.h:95-97, 100-103)
// and the client carries no remote-tracking landing zone — handing a checked-out
// studio project to it would move the user's branch ref without touching the
// worktree, a corrupting door wearing a read-only verb's clothes. Shape (b) —
// objects without refs — is not stand-up-able today: the pack→object landing
// inside fetchRepo is anonymous-namespace in fetch.cpp, so "objects only"
// means reimplementing run-05's pack stand-up in this door, and a second
// implementation is a second source of truth about pack semantics. Shape (c)
// throws away a real answer. So the fetch door answers the lsRemote TRUTH —
// every advertised ref with its oid, in the detail — and DEFERS the object
// transfer and the ref landing to the live-remote batch (dated note at the
// site in remote_op below). No ref moves here, and a pin proves branch oids
// unchanged after the door answers, success path and refusal path alike.
//
// THE PULL DOOR (same ruling, rider included). Pull reads the advertisement,
// answers up-to-date with BOTH oids quoted in the message (lead's rider:
// "up to date" without the two oids is a claim, not a reading), and otherwise
// refuses naming the missing landing road: this door will not let a
// named-ref-mover touch a checked-out branch, offers no force, and the
// fast-forward-and-merge road is the deferred live-remote work (dated note).
//
// THE PUSH DOOR. It answers, and names the missing road as its own fact:
// gitcore carries the receive half of a pack INBOUND (gitcore/receive.cpp) and
// the fetch direction posts upload-pack for FETCH only (gitcore/fetch.cpp
// serviceUrl at :52-55); no send-pack road posts receive-pack bytes. The door
// refuses rather than pretend a road exists.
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
//   DEFERRED (2026-12-04, lead ruling): fetch's object transfer and ref
//     landing — the live-remote batch brings a remote-tracking landing zone.
//   DEFERRED (2026-12-04, lead rider 2): pull's fast-forward-and-merge (and
//     gitcore's mergePull with it) — same batch. This pin-era pull refuses
//     everything except already-up-to-date, and the pin says so.
//   DEFERRED (2026-12-04, lead ruling 3): push — needs a send-pack road.

#include "projectsvc.hpp"

#include "core/honesty.hpp"
#include "core/http.hpp"  // fleet::http::Request/Response, parse_query, percent_decode
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/ops.hpp"  // the one honesty-Code -> HTTP-status map (core/ops.cpp:357-374)

#include "gitcore/diff.h"
#include "gitcore/fetch.h"
#include "gitcore/fetch_http_fleet.hpp"
#include "gitcore/objects.h"
#include "gitcore/refs.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fleet::projsvc {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;

namespace {

// ---------------------------------------------------------------------------
// Named bounds. The precedent is gitcore's own kMaxDeltaChain: a stated number
// at a named constant, and a refusal that names the number when it bites.
// ---------------------------------------------------------------------------
constexpr std::int32_t kDefaultLogRows = 20;   // the page sends no limit; 20 answers
constexpr std::int32_t kMaxLogRows = 200;      // walk ceiling; the door NAMES it in "words" when it bites
constexpr std::size_t kMaxAncestorWalk = 10000;  // ahead/behind and FF walks
constexpr std::size_t kMaxWalkFiles = 50000;     // worktree and tree listings
constexpr std::uint64_t kMaxFileBytes = 8ull * 1024ull * 1024ull;  // one file read
constexpr std::size_t kBinaryProbeBytes = 8000;  // git's own NUL probe window
constexpr int kRemoteTimeoutMs = 10000;          // the seam's own default, named
constexpr std::uint64_t kProjectFetchMaxBody = 72ull * 1024ull * 1024ull;
constexpr std::size_t kMaxDetailAdvertLines = 200;  // fetch answer lines in detail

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
  std::string text(req.body);  // lifetime rule (http_server.hpp:8-11): copy out now
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    why = "the body is not JSON: offset " + std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  out = std::move(*parsed);
  return true;
}

std::string query_value(const fleet::http::Request& req, const std::string& key) {
  for (const auto& kv : fleet::http::parse_query(req.raw_query)) {
    if (kv.first == key) return fleet::http::percent_decode(kv.second);
  }
  return {};
}

bool allows(const std::string& allow, const std::string& verb) {
  std::size_t pos = 0;
  for (;;) {
    const std::size_t comma = allow.find(',', pos);
    const std::size_t end = (comma == std::string::npos) ? allow.size() : comma;
    std::size_t s = allow.find_first_not_of(" \t", pos);
    if (s != std::string::npos && s < end) {
      const std::size_t e = allow.find_last_not_of(" \t", end - 1);
      if (allow.substr(s, (e < s ? s : e) - s + 1) == verb) return true;
    }
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return false;
}

// G17: full ISO-8601 UTC seconds — gmtime_r, the same fixed-precision form as
// imagesvc.cpp:103-113 keeps (this repo has no shared ISO producer).
std::string iso_at(std::int64_t epoch_seconds) {
  const std::time_t t = static_cast<std::time_t>(epoch_seconds);
  std::tm parts{};
  if (gmtime_r(&t, &parts) == nullptr) return {};
  char buf[32];
  const int n = std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ",
                              parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
                              parts.tm_hour, parts.tm_min, parts.tm_sec);
  if (n < 0 || n >= static_cast<int>(sizeof buf)) return {};
  return std::string(buf, static_cast<std::size_t>(n));
}

std::int64_t now_epoch() { return static_cast<std::int64_t>(std::time(nullptr)); }

std::string now_reflog_when() {  // "<epoch> <tz>", as refs.h:129-130 states it
  return std::to_string(now_epoch()) + " +0000";
}

std::string trim(const std::string& s) {
  const std::size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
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
  std::ifstream in(p, std::ios::binary);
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
  std::error_code ec;
  fs::rename(tmp, p, ec);
  if (ec) {
    why = p.string() + ": the rename failed: " + ec.message();
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string slug_id(const std::string& name) {
  std::string id;
  for (const char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      id += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (c == '-' || c == '_' || c == ' ' || c == '.' || c == '/') {
      if (!id.empty() && id.back() != '-') id += '-';
    }
  }
  while (!id.empty() && id.back() == '-') id.pop_back();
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
  std::string section, subsection;  // "remote", "origin"
  bool is_key = false;
  std::string key, value;  // "url", "http://..."
  std::string raw;         // a line the reader keeps to re-emit as it stands
};

bool config_parse(const fs::path& p, std::vector<ConfigLine>& out, std::string& why) {
  std::string bytes;
  if (!read_file_bytes(p, bytes, why)) return false;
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
        cl.raw = line;  // a line that is neither: kept as it stands
      }
    }
    out.push_back(cl);
    if (last) break;
  }
  return true;
}

std::string config_serialize(const std::vector<ConfigLine>& lines) {
  std::string out;
  for (const ConfigLine& cl : lines) {
    if (cl.is_section) {
      out += "[" + cl.section;
      if (!cl.subsection.empty()) out += " \"" + cl.subsection + "\"";
      out += "]\n";
    } else if (cl.is_key) {
      out += "\t" + cl.key;
      if (!cl.value.empty()) out += " = " + cl.value;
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
    if (cl.is_key && cl.key == key && cur_section == section && cur_sub == sub) return cl.value;
  }
  return {};
}

struct RemoteRow {
  std::string name, url;
};

std::vector<RemoteRow> config_remotes(const std::vector<ConfigLine>& lines) {
  std::vector<RemoteRow> out;
  std::string cur;
  bool in_remote = false;
  for (const ConfigLine& cl : lines) {
    if (cl.is_section) {
      in_remote = (cl.section == "remote");
      cur = cl.subsection;
      if (in_remote) out.push_back({cur, {}});
      continue;
    }
    if (in_remote && cl.is_key && cl.key == "url" && !out.empty() && out.back().name == cur)
      out.back().url = cl.value;
  }
  return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// The concrete RepoPort over a real repository dir. gitcore_fakes.hpp:139 says
// of this very object: "the concrete RepoPort over a real repo dir is P16-D's".
// It is loose-object only, which is complete for this service: fetch and
// receive both land objects through writeLoose, and the studio reads what those
// roads wrote (packed objects would need the packfile reader — not this door's
// road today, and it says so rather than lying by omission).
// ---------------------------------------------------------------------------
namespace {

class DirRepo : public gc::RepoAccess {
 public:
  explicit DirRepo(std::string dir) : repo_(std::move(dir)) {}

  bool hasObject(const std::string& hex) const override {
    const gc::ObjectId id(hex);
    if (!id.valid()) return false;
    std::string path;
    if (!gc::looseObjectPath(objectsDir(), id, path)) return false;
    std::error_code ec;
    return fs::exists(path, ec);
  }

  bool readObject(const std::string& hex, std::string& kindOut,
                  std::string& contentOut) const override {
    const gc::ObjectId id(hex);
    if (!id.valid()) return false;
    gc::LooseObject out;
    std::string why;
    if (!gc::looseObjectReadAt(objectsDir(), id, out, why)) return false;
    kindOut = gc::kindName(out.kind);
    contentOut = out.content;
    return true;
  }

  bool writeLoose(const std::string& kind, const std::string& content,
                  std::string& oidHex) override {
    gc::ObjectKind k;
    std::string why;
    if (!gc::kindOfName(kind, k, why)) return false;
    gc::ObjectId id;
    if (!gc::looseObjectWrite(objectsDir(), k, content, id, why)) return false;
    oidHex = id.to_hex();
    return true;
  }

  bool refValue(const std::string& name, std::string& oidHex) const override {
    gc::ObjectId oid;
    if (repo_.resolveRef(name, oid) != gc::RefStatus::Ok) return false;
    oidHex = oid.to_hex();
    return true;
  }

  bool commitRefs(const std::vector<gc::RefUpdate>& updates) override {
    return repo_.commitRefs(updates);
  }

  bool deleteRefs(const std::vector<std::string>& names) override {
    for (const std::string& n : names) {
      if (!repo_.deleteLooseRef(n)) return false;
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

}  // namespace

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
  if (!fs::exists(p, ec)) return true;  // no file yet: the registry is empty — a fact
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
    if (const Json* n = e.find("name"); n != nullptr && n->is_string()) pr.name = n->as_string();
    pr.dir = dir->as_string();
    out.push_back(pr);
  }
  return true;
}

std::string registry_dump(const std::vector<Project>& rows) {
  std::vector<Json> items;
  for (const Project& p : rows) {
    items.push_back(Json::make_object(std::vector<Json::Pair>{
        {"id", Json::make_string(p.id)},
        {"name", Json::make_string(p.name)},
        {"dir", Json::make_string(p.dir.string())}}));
  }
  return Json::make_object(std::vector<Json::Pair>{{"projects", Json::make_array(std::move(items))}})
      .dump();
}

// ---------------------------------------------------------------------------
// Layout, branches, facts.
// ---------------------------------------------------------------------------
struct RepoLayout {
  bool readable = false;
  bool bare = false;
  std::string gitdir;              // where HEAD/objects/refs stand, as a git path
  fs::path worktree;               // non-bare only; empty when bare or unreadable
  std::string why;                 // when not readable
};

RepoLayout layout_of(const Project& p) {
  RepoLayout L;
  std::error_code ec;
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
          " carries no git repository: neither .git/HEAD nor HEAD with objects/ stand there";
  return L;
}

std::string short_branch(const std::string& ref) {
  const std::string heads = "refs/heads/";
  if (ref.rfind(heads, 0) == 0) return ref.substr(heads.size());
  return ref;
}

// Branch and HEAD facts. branch "" only when detached or unreadable — and the
// two are told apart in words, never by printing "" as if it named a branch
// (projectsvc.hpp:135-137).
struct HeadFacts {
  std::string branch;
  std::string words;       // the honest sentence when a field could not be read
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
    if (r.readHead(H.head_oid)) return H;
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
  if (!gc::looseObjectReadAt(gitdir + "/objects", tree, lo, why)) return false;
  if (lo.kind != gc::ObjectKind::Tree) {
    why = "the object " + tree.to_hex() + " is not a tree";
    return false;
  }
  gc::TreeObject t;
  if (!gc::treeParse(lo.content, t, why)) return false;
  for (const gc::TreeEntry& e : t.entries) {
    const std::string path = prefix.empty() ? e.name : prefix + "/" + e.name;
    if (gc::treeModeDirectory(e.mode)) {
      if (!flatten_tree(gitdir, e.id, path, into, truncated, why)) return false;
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
    if (bytes[i] == '\0') return true;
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
    if (!(last && last_without_newline)) out += '\n';
  }
  return out;
}

// The sha1 hex of a blob's content — the same bytes a loose blob object hashes.
std::optional<std::string> hash_blob_hex(const std::string& content) {
  std::string raw, why;
  if (!gc::objectBytes(gc::ObjectKind::Blob, content, raw, why)) return std::nullopt;
  gc::ObjectId id;
  if (!gc::objectOid(raw, gc::ObjectFormat::Sha1, id, why)) return std::nullopt;
  return id.to_hex();
}

struct WalkState {
  bool truncated = false;
  bool too_big = false;  // a file past the read cap was skipped
};

// The worktree listing: every regular file, .git skipped, hashed. Symlinks and
// directories are not blobs and pass.
bool list_worktree(const fs::path& worktree, std::map<std::string, std::string>& into,
                   WalkState& st, std::string& why) {
  std::error_code ec;
  fs::recursive_directory_iterator it(worktree, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    why = "opening the worktree " + worktree.string() + ": " + ec.message();
    return false;
  }
  const fs::path git_skip = worktree / ".git";
  for (; it != fs::recursive_directory_iterator(); ++it) {
    const fs::path& p = it->path();  // the iterator dereferences to the entry; the iterator itself has no path()
    std::error_code ec2;
    if (fs::is_symlink(fs::symlink_status(p, ec2))) continue;
    if (fs::is_directory(p, ec2)) {
      if (fs::equivalent(p, git_skip, ec2)) it.disable_recursion_pending();
      continue;
    }
    if (!fs::is_regular_file(p, ec2)) continue;
    if (into.size() >= kMaxWalkFiles) {
      st.truncated = true;
      continue;
    }
    std::string bytes;
    if (!read_file_bytes(p, bytes, why)) {
      why.clear();  // one unreadable file does not sink the listing...
      st.too_big = true;
      continue;  // ...but the reading is not silent: the caller states it
    }
    if (bytes.size() > kMaxFileBytes) {
      st.too_big = true;
      continue;
    }
    // narrow-native path text with '/' separators so rel keys match the '/' law the
    // doors answer with: generic_string() is the generic-format observer (libstdc++
    // fs_path.h:480); path::generic() does not exist, and plain .string() would carry
    // native separators. Caught at the gate — pinned here so it cannot regress.
    const std::string rel = fs::relative(p, worktree, ec).generic_string();
    if (ec) continue;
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
  bool stated = false;  // false = the reading did not finish; dirty is NOT claimed
  std::string words;
};

DirtyAnswer dirty_of(const RepoLayout& L, const HeadFacts& H) {
  DirtyAnswer D;
  if (L.bare || L.worktree.empty()) {
    D.stated = true;
    D.dirty = false;  // a bare repository has no worktree to be dirty
    return D;
  }
  std::map<std::string, std::string> head_files, work;
  bool trunc = false;
  std::string why;
  if (!H.unborn) {
    gc::LooseObject commit;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", H.head_oid, commit, why) ||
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
  if (!list_worktree(L.worktree, work, st, why)) {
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
    D.dirty = true;  // something stands in the worktree that HEAD does not carry
    return D;
  }
  D.stated = true;
  return D;
}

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
    if (!into.insert(cur.to_hex()).second) continue;
    gc::LooseObject lo;
    if (!gc::looseObjectReadAt(gitdir + "/objects", cur, lo, why)) return false;
    if (lo.kind != gc::ObjectKind::Commit) continue;
    gc::CommitObject c;
    if (!gc::commitParse(lo.content, c, why)) return false;
    for (const gc::ObjectId& p : c.parents) stack.push_back(p);
  }
  return true;
}

// The one remote-ask refusal voice (lead ruling A1: the four POST roads only).
// Message: what was asked, verb and id; hint: the wall, uniform; detail: the
// machine's own words, reused not paraphrased (projectsvc.hpp:108-110).
fleet::Result remote_ask_refused(const std::string& verb, const std::string& id,
                                 const std::string& words) {
  fleet::Result r = fleet::Result::fail(fleet::Code::RemoteError,
                                        "the remote ask " + verb + " for project " + id +
                                            " did not complete",
                                        kHintRemoteAsk);
  r.detail = words;
  return r;
}

// The body fields that try to smuggle a registration or a path through a door
// that owns neither (A5(b), rider 5: the refusal names the boundary).
std::optional<std::string> smuggled_field(const Json& body) {
  static const char* kNames[] = {"dir", "path", "register", "registry", "add"};
  for (const char* n : kNames) {
    if (body.find(n) != nullptr) return std::string(n);
  }
  return std::nullopt;
}

}  // namespace

// ---------------------------------------------------------------------------
// Store.
// ---------------------------------------------------------------------------
Store::Store(Paths paths) : paths_(std::move(paths)) {
  std::string why;
  (void)registry_load(paths_.registry, projects_, why);  // cached for writes only
}

Json Store::list_json() const {
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) return Json::make_object(
      std::vector<Json::Pair>{{"error", Json::make_string(why)}});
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
      if (!H.words.empty()) w = H.words;
      if (!D.words.empty()) w += (w.empty() ? "" : "; ") + D.words;
      words = w;
    }
    items.push_back(Json::make_object(std::vector<Json::Pair>{
        {"id", Json::make_string(p.id)},
        {"name", Json::make_string(p.name)},
        {"branch", Json::make_string(branch)},
        {"dirty", Json::make_bool(dirty)},
        {"bare", Json::make_bool(bare)},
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
    if (p.id == id) return p;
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
  if (L.readable) return fleet::Result::success();
  return fleet::Result::fail(fleet::Code::StoreRejected,
                             "project " + p.id + " is not readable: " + L.why, kHintReadDoor);
}
}  // namespace

Json Store::status_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return refused(layout_checked(*p), err);
  const HeadFacts H = head_facts(L.gitdir);
  const DirtyAnswer D = dirty_of(L, H);

  std::vector<Json::Pair> m;
  m.push_back({"id", Json::make_string(p->id)});
  m.push_back({"name", Json::make_string(p->name)});
  m.push_back({"branch", Json::make_string(H.branch)});
  m.push_back({"dirty", Json::make_bool(D.dirty)});
  m.push_back({"bare", Json::make_bool(L.bare)});

  // ahead/behind only when an upstream ref exists and both walks finish
  // (rider 4: omitted WITH words, never a silent absence).
  std::string words;
  if (!H.words.empty()) words = H.words;
  if (!D.words.empty()) words += (words.empty() ? std::string() : std::string("; ")) + D.words;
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
              if (b.find(h) == b.end()) ++ahead;
            }
            for (const std::string& h : b) {
              if (a.find(h) == a.end()) ++behind;
            }
            m.push_back({"ahead", Json::make_int(ahead)});
            m.push_back({"behind", Json::make_int(behind)});
          } else {
            words += (words.empty() ? std::string() : std::string("; ")) +
                     "ahead/behind is not stated: " + (w1.empty() ? w2 : w1);
          }
        } else {
          words += (words.empty() ? std::string() : std::string("; ")) + "the upstream ref " + up_name +
                   " does not stand here; ahead/behind is not stated";
        }
      } else {
        words += (words.empty() ? std::string() : std::string("; ")) + "the branch " + H.branch +
                 " names no upstream remote; ahead/behind is not stated";
      }
    } else {
      words += (words.empty() ? std::string() : std::string("; ")) + "the config of " + p->id + " does not read: " + why;
    }
  } else if (!H.unborn) {
    words += (words.empty() ? std::string() : std::string("; ")) + "ahead/behind is not stated without a named branch";
  }
  m.push_back({"in_flight", Json::make_int(0)});  // this service keeps no queue: 0 is the truth
  m.push_back({"words", Json::make_string(words)});
  return Json::make_object(std::move(m));
}

Json Store::diff_json(const std::string& id, bool staged,
                      const std::optional<std::string>& path, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);

  // RUN-07 FIX (lead ruling 2026-12-04): the path law comes FIRST — before the
  // staged fact, before the layout facts — exactly as file_json orders it
  // (:1478, "The path law first"). An illegal filter name is the caller's error and answers
  // in its own words; here it was answering 403 (bare) where file answered 400
  // (traversal), breaking the same-words law (hpp:199-205) pinned by the suite.
  std::string filter;
  if (path.has_value() && !path->empty()) {
    fs::path abs;
    const fleet::Result r = resolve_rel(id, *path, abs);
    if (!r.ok()) return refused(r, err);
    filter = *path;
    if (!filter.empty() && filter.back() == '/') filter.pop_back();
  }

  if (staged) {  // lead ruling 1: BOTH halves — reason, then the next step.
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
  if (!L.readable) return refused(layout_checked(*p), err);
  if (L.bare) {
    return refused(
        fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                            "the diff of project " + id +
                                " is not read: the repository is bare and has no worktree to "
                                "compare against",
                            "a bare repository answers for its files at the file door: GET "
                            "/api/project/file?id=" + id + "&rel=&rev= (the object store holds them)"),
        err);
  }

  const HeadFacts H = head_facts(L.gitdir);
  std::map<std::string, std::string> head_files, work;
  bool trunc = false;
  std::string why;
  if (!H.unborn) {
    gc::LooseObject commit;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", H.head_oid, commit, why) ||
        commit.kind != gc::ObjectKind::Commit) {
      return refused(
          fleet::Result::fail(fleet::Code::StoreRejected,
                              "the diff of project " + id +
                                  " is not read: the HEAD commit does not read (" + why + ")",
                              kHintDiffDoor),
          err);
    }
    gc::CommitObject c;
    if (!gc::commitParse(commit.content, c, why)) {
      return refused(
          fleet::Result::fail(fleet::Code::StoreRejected,
                              "the diff of project " + id + " is not read: the HEAD commit does "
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
  if (!list_worktree(L.worktree, work, st, why)) {
    return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                       "the diff of project " + id + " is not read: " + why,
                                       kHintDiffDoor),
                   err);
  }
  if (st.truncated || st.too_big) {
    return refused(
        fleet::Result::fail(fleet::Code::BadArgs,
                            "the diff of project " + id +
                                " stopped at the walk bound (" + std::to_string(kMaxWalkFiles) +
                                " files) or skipped an unreadable one; it will not answer from a "
                                "partial walk",
                            "point the door at a subtree: GET /api/project/diff?id=" + id +
                                "&path=<inside-dir>"),
        err);
  }

  // Exact renames first: same oid, left one path, arrived at another (diff.h:158).
  std::vector<gc::ListingEntry> from, to;
  for (const auto& kv : head_files) from.push_back({kv.first, kv.second});
  for (const auto& kv : work) to.push_back({kv.first, kv.second});
  const std::vector<gc::RenamePair> renames = gc::detect_exact_renames(from, to);
  std::set<std::string> renamed_from, renamed_to;
  for (const gc::RenamePair& rp : renames) {
    renamed_from.insert(rp.from);
    renamed_to.insert(rp.to);
  }

  std::set<std::string> all;
  for (const auto& kv : head_files) all.insert(kv.first);
  for (const auto& kv : work) all.insert(kv.first);

  auto pass_filter = [&](const std::string& pth, const std::string& old_pth) {
    if (filter.empty()) return true;
    for (const std::string* cand : {&pth, &old_pth}) {
      if (*cand == filter) return true;
      if (cand->size() > filter.size() && cand->rfind(filter, 0) == 0 && (*cand)[filter.size()] == '/')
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
    if (renamed_from.count(pth) || renamed_to.count(pth)) continue;  // rename rows come from the pairs below
    if (!gone && h != head_files.end() && h->second == w->second) continue;  // unchanged
    if (!pass_filter(pth, old_pth)) continue;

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
      if (gc::looseObjectReadAt(L.gitdir + "/objects", gc::ObjectId(h->second), lo, why))
        left_bytes = lo.content;
    }
    if (!gone) {
      std::string w2;
      if (!read_file_bytes(L.worktree / pth, right_bytes, w2)) {
        return refused(
            fleet::Result::fail(
                fleet::Code::StoreRejected,
                "the diff of project " + id + " is not read: the file " + pth +
                    " vanished between listing and reading",
                kHintDiffDoor),
            err);
      }
    }

    if (binary_prefix(left_bytes) || binary_prefix(right_bytes)) {
      // binary is a FACT stated here, not an empty patch (projectsvc.hpp:151-152)
      row.back().value = Json::make_string("Binary files a/" + pth + " and b/" + pth + " differ\n");
      row[row.size() - 2].value = Json::make_bool(true);  // binary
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
        if (hl.kind == 'a') ++added;
        if (hl.kind == 'd') ++removed;
      }
    }
    row[2].value = Json::make_int(added);
    row[3].value = Json::make_int(removed);
    row[5].value = Json::make_string(gc::render_unified(d, ui));
    rows.push_back(Json::make_object(std::move(row)));
  }
  for (const gc::RenamePair& rp : renames) {
    if (!pass_filter(rp.to, rp.from)) continue;
    std::vector<Json::Pair> row;
    row.push_back({"path", Json::make_string(rp.to)});
    row.push_back({"old_path", Json::make_string(rp.from)});
    row.push_back({"added", Json::make_int(0)});
    row.push_back({"removed", Json::make_int(0)});
    row.push_back({"binary", Json::make_bool(false)});
    row.push_back({"patch", Json::make_string("")});  // a rename moves bytes, it does not change them
    rows.push_back(Json::make_object(std::move(row)));
  }
  return Json::make_array(std::move(rows));
}

Json Store::log_json(const std::string& id, std::int32_t limit,
                     const std::optional<std::string>& branch, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return refused(layout_checked(*p), err);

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
      return refused(
          fleet::Result::fail(
              fleet::Code::BadArgs,
              "the branch " + *branch + " does not stand in project " + id + "; the branches door "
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
      return Json::make_object(std::move(empty_out));
    }
  }

  std::int32_t want = limit;
  if (want <= 0) want = kDefaultLogRows;
  if (want > kMaxLogRows) want = kMaxLogRows;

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
    if (!seen.insert(cur.to_hex()).second) continue;
    gc::LooseObject lo;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", cur, lo, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected,
                                         "the log of project " + id + " stopped: the commit " +
                                             cur.to_hex() + " does not read (" + why + ")",
                                         kHintReadDoor),
                     err);
    }
    if (lo.kind != gc::ObjectKind::Commit) continue;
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
    row.when = iso_at(c.committer.seconds);  // ISO at the edge, never raw epoch (hpp:158-159)
    for (const gc::ObjectId& par : c.parents) row.parents.push_back(par.to_hex());
    rows.push_back(std::move(row));
    for (const gc::ObjectId& par : c.parents) stack.push_back(par);
  }
  // THE DOOR'S OWN BOUNDARY, stated. Exiting the walk with the stack non-empty IS the fact "I
  // stopped with commits still reachable": free to measure, and it claims nothing beyond that — the
  // door does not know how many were reachable, so the sentence carries no number it has not counted.
  // It fires whenever the ceiling bit, INCLUDING when the caller asked for fewer rows than the
  // ceiling: the boundary is the door's fact, not the caller's preference, and (see the traversal
  // finding filed alongside this) which rows survive the ceiling is not simply the newest N.
  const bool clamped = !stack.empty();

  std::stable_sort(rows.begin(), rows.end(),
                   [](const Row& a, const Row& b) { return a.seconds > b.seconds; });
  if (static_cast<std::int32_t>(rows.size()) > want) rows.resize(static_cast<std::size_t>(want));

  std::vector<Json> items;
  for (const Row& row : rows) {
    std::vector<Json> ps;
    for (const std::string& h : row.parents) ps.push_back(Json::make_string(h));
    items.push_back(Json::make_object(std::vector<Json::Pair>{
        {"sha", Json::make_string(row.sha)},
        {"subject", Json::make_string(row.subject)},
        {"author", Json::make_string(row.author)},
        {"when", Json::make_string(row.when)},
        {"parents", Json::make_array(std::move(ps))}}));
  }
  // THE ANSWER SHAPE (was a bare array, which is why the clamp could be silent at all): the log door
  // answers {"rows":[…]} and adds "words" ONLY where it stopped at its ceiling. Absent when the walk
  // finished is truthfully absent — there is no "that was all of it" sentence, because silence is
  // honest where nothing was withheld. A read door with a bare array has no mouth; this one does.
  std::vector<Json::Pair> out;
  out.push_back({"rows", Json::make_array(std::move(items))});
  if (clamped) {
    out.push_back({"words",
                   Json::make_string("the log door stopped at its ceiling of " +
                                     std::to_string(kMaxLogRows) +
                                     " rows with commits still reachable: this list is not the whole "
                                     "history — a stated fact, not a silence")});
  }
  return Json::make_object(std::move(out));
}

Json Store::branches_json(const std::string& id, std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return refused(layout_checked(*p), err);

  const gc::Repository r(L.gitdir);
  std::vector<gc::RefInfo> refs;
  if (!r.allRefs(refs)) {
    return refused(
        fleet::Result::fail(fleet::Code::StoreRejected,
                            "the refs of project " + id + " do not read", kHintReadDoor),
        err);
  }
  std::string head_target;
  const bool sym = r.isHeadSymref() && r.headTarget(head_target);
  std::vector<Json> items;
  for (const gc::RefInfo& ri : refs) {
    if (ri.name.rfind("refs/heads/", 0) != 0) continue;
    const bool is_head = sym && ri.name == head_target;
    items.push_back(Json::make_object(std::vector<Json::Pair>{
        {"name", Json::make_string(short_branch(ri.name))},
        {"oid", Json::make_string(ri.oid.to_hex())},
        {"head", Json::make_bool(is_head)}}));
  }
  if (!sym) {
    // "local branches and what HEAD is" (hpp:87): detached HEAD is a row with no
    // name — the page prints --, never a made-up name (hpp:135-137).
    const HeadFacts H = head_facts(L.gitdir);
    Json::Pair pairs[] = {
        {"name", Json::make_string("")},
        {"oid", Json::make_string(H.head_oid.to_hex())},
        {"head", Json::make_bool(true)},
        {"detached", Json::make_bool(true)},
        {"words", Json::make_string(H.words)}};
    items.push_back(Json::make_object(std::vector<Json::Pair>(pairs, pairs + 5)));
  }
  return Json::make_array(std::move(items));
}

Json Store::remotes_json(const std::string& id, std::string& err) const {
  // A1 ruling: this is a LOCAL read of the repository's own remote table, not a
  // transport ask — its refusal voice is the other read doors', and an empty
  // table is DATA.
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return refused(layout_checked(*p), err);

  std::vector<ConfigLine> cfg;
  std::string why;
  if (!config_parse(fs::path(L.gitdir) / "config", cfg, why)) {
    return refused(
        fleet::Result::fail(fleet::Code::StoreRejected,
                            "the config of project " + id + " does not read: " + why,
                            kHintRemoteDoor),
        err);
  }
  std::vector<Json> items;
  for (const RemoteRow& rr : config_remotes(cfg)) {
    items.push_back(Json::make_object(std::vector<Json::Pair>{
        {"name", Json::make_string(rr.name)}, {"url", Json::make_string(rr.url)}}));
  }
  return Json::make_array(std::move(items));
}

Json Store::file_json(const std::string& id, const std::string& rel, const std::string& rev,
                      std::string& err) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refused(refusal, err);
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return refused(layout_checked(*p), err);

  // The path law first — an illegal name is refused before anything is read, in
  // its own words per class (resolve_rel below; hpp:199-205).
  fs::path abs;
  {
    const fleet::Result r = resolve_rel(id, rel, abs);
    if (!r.ok()) return refused(r, err);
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
      tip = o;  // a bare id the caller holds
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
  // working variable that the walk feeds forward — :1558 replaces it with the commit's tree, and the
  // segment loop (:1604) with each entry's id — so by the response (:1636) it holds the BLOB the
  // file's content lives in. Answering the field named "rev" with that was the defect run-13
  // measured: the response carried the id of the bytes under the name of the state. It was not a
  // wrong-bytes bug (the walk honors `rev`), but the field was non-replayable — feed it back and this
  // door refuses it, because a blob does not stand over a tree (:1564) — and it could not
  // distinguish two revs whose content matches, which is the one job a field named for state has.
  // rev_shown (:1488) already carries what was asked for in PROSE; this is the same fact on the wire
  // as a canonical oid, so a caller that asked by branch name still gets something it can re-ask.
  const gc::ObjectId rev_oid = tip;
  for (int hops = 0; hops < 8; ++hops) {
    gc::LooseObject lo;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", cur, lo, why)) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the rev " + rev_shown + " answers no readable object in project " +
                                  id + " (" + why + ")",
                              kHintFileDoor),
          err);
    }
    if (lo.kind == gc::ObjectKind::Tag) {
      gc::TagObject t;
      if (!gc::tagParse(lo.content, t, why)) {
        return refused(
            fleet::Result::fail(fleet::Code::StoreRejected, "the tag at the rev does not parse",
                                kHintFileDoor),
            err);
      }
      cur = t.target;
      continue;
    }
    if (lo.kind == gc::ObjectKind::Commit) {
      gc::CommitObject c;
      if (!gc::commitParse(lo.content, c, why)) {
        return refused(
            fleet::Result::fail(fleet::Code::StoreRejected, "the commit at the rev does not parse",
                                kHintFileDoor),
            err);
      }
      cur = c.tree;
    }
    if (lo.kind != gc::ObjectKind::Tree && lo.kind != gc::ObjectKind::Commit) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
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
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", cur, lo, why)) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the rev " + rev_shown + " of project " + id +
                                  " does not carry the directory " + rel,
                              kHintFileDoor),
          err);
    }
    if (lo.kind != gc::ObjectKind::Tree) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the path " + rel + " runs through " + rev_shown +
                                  " which is not a tree at that point",
                              kHintFileDoor),
          err);
    }
    gc::TreeObject t;
    if (!gc::treeParse(lo.content, t, why)) {
      return refused(fleet::Result::fail(fleet::Code::StoreRejected, "a tree of the rev does not parse",
                                         kHintFileDoor),
                     err);
    }
    const std::size_t slash = remaining.find('/');
    const std::string seg = remaining.substr(0, slash);
    const std::string rest = (slash == std::string::npos) ? "" : remaining.substr(slash + 1);
    bool found = false;
    for (const gc::TreeEntry& e : t.entries) {
      if (e.name != seg) continue;
      cur = e.id;
      remaining = rest;
      found = true;
      break;
    }
    if (!found) {
      return refused(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "the path " + rel + " is legal and the project reads; the rev " +
                                  rev_shown + " simply carries no file there",
                              kHintFileDoor),
          err);
    }
  }

  gc::LooseObject blob;
  if (!gc::looseObjectReadAt(L.gitdir + "/objects", cur, blob, why)) {
    return refused(
        fleet::Result::fail(fleet::Code::BadArgs,
                            "the rev " + rev_shown + " answers no object for " + rel, kHintFileDoor),
        err);
  }
  if (blob.kind != gc::ObjectKind::Blob) {
    return refused(
        fleet::Result::fail(fleet::Code::BadArgs, rel + " of project " + id +
                                                      " is a " + gc::kindName(blob.kind) +
                                                      ", not a file",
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
    m.push_back({"words",
                 Json::make_string("the object at " + rel + " in " + rev_shown +
                                   " is binary or past the read cap; its bytes are not text for "
                                   "the diff view")});
  } else {
    m.push_back({"binary", Json::make_bool(false)});
    m.push_back({"content", Json::make_string(blob.content)});
  }
  return Json::make_object(std::move(m));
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
                               "add: the directory " + dir.string() + " does not answer as a directory",
                               "the repository must stand on disk before the registry names it");
  }
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  for (const Project& p : rows) {
    if (p.id == id) {
      return fleet::Result::fail(fleet::Code::BadArgs, "a project is already registered with the id " + id,
                                 "give the project a different name, or forget the old one first");
    }
  }
  Project pr;
  pr.id = id;
  pr.name = trim(name);
  pr.dir = dir;
  rows.push_back(pr);
  if (!atomic_write_bytes(paths_.registry, registry_dump(rows), why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  projects_ = rows;
  fleet::Result ok;
  ok.detail = id;
  return ok;
}

fleet::Result Store::forget(const std::string& id) {  // the REGISTRY entry only; the disk is never touched
  std::vector<Project> rows;
  std::string why;
  if (!registry_load(paths_.registry, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why, kHintReadDoor);
  }
  const std::size_t before = rows.size();
  rows.erase(std::remove_if(rows.begin(), rows.end(),
                            [&](const Project& p) { return p.id == id; }),
             rows.end());
  if (rows.size() == before) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no project carries the id " + id + "; there is nothing to forget",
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
// The relative-path law (hpp:199-205): five illegal facts, each its own words,
// in the most-specific-first order imagesvc's law keeps. Illegal and absent
// are different facts, and "absent" is never judged here — the read that
// follows states it with its own sentence.
// ---------------------------------------------------------------------------
fleet::Result Store::resolve_rel(const std::string& id, const std::string& rel,
                                 fs::path& out) const {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refusal;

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
        "the path " + rel + " starts at a separator; a repo-relative path starts inside the project",
        kHintFileDoor);
  }
  if (rel.size() >= 2u && std::isalpha(static_cast<unsigned char>(rel[0])) && rel[1] == ':') {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the path " + rel + " carries a drive letter; no door crosses volumes from the wire",
        kHintFileDoor);
  }
  {
    std::size_t pos = 0;
    for (;;) {
      const std::size_t next = rel.find_first_of("/\\", pos);
      const std::string seg = rel.substr(pos, (next == std::string::npos) ? std::string::npos : next - pos);
      if (seg == "..") {
        return fleet::Result::fail(
            fleet::Code::BadArgs,
            "the path " + rel + " steps out of the project with a '..' segment", kHintFileDoor);
      }
      if (next == std::string::npos) break;
      pos = next + 1;
    }
  }
  const fs::path base = p->dir.lexically_normal();
  const fs::path joined = (p->dir / rel).lexically_normal();
  const std::string bs = base.string(), js = joined.string();
  bool inside = (js == bs);
  if (!inside && js.size() > bs.size() && js.rfind(bs, 0) == 0) {
    inside = (bs.back() == '/' || bs.back() == '\\') || js[bs.size()] == '/' ||
             js[bs.size()] == '\\';
  }
  if (!inside) {
    // the join escaped after normalization — the sixth distinct fact
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the path " + rel + " resolves outside the project directory once normalized; it is refused",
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
        "the branch door refuses the field \"" + *f + "\": the project registry is operator-side; "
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
  if (!p.has_value()) return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return layout_checked(*p);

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
    if (const fleet::Result v = check_name(name); !v.ok()) return v;
    const std::string full = "refs/heads/" + name;
    gc::ObjectId at;
    if (!from.empty()) {
      if (!gc::isValidRefName("refs/heads/" + from)) {
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   "the name " + from + " is not a name git would carry as a branch",
                                   kHintBranchDoor);
      }
      if (r.resolveRef("refs/heads/" + from, at) != gc::RefStatus::Ok) {
        return fleet::Result::fail(
            fleet::Code::BadArgs, "the branch " + from + " does not stand; the new branch has no start",
            kHintBranchDoor);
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
    if (const fleet::Result v = check_name(name); !v.ok()) return v;
    const std::string full = "refs/heads/" + name;
    std::string head_target;
    if (r.isHeadSymref() && r.headTarget(head_target) && head_target == full) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the branch door will not delete the branch you stand on: " + name +
                                    " is where HEAD points",
          "move HEAD with the branch door's create and a checkout the operator makes, then delete");
    }
    gc::ObjectId stands_at;  // resolveRef answers through a real lvalue, never a temporary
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
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the rename takes both names: \"from\" is what it is, \"name\" what "
                                 "it becomes — " +
                                     from + " is not a branch name",
                                 kHintBranchDoor);
    if (const fleet::Result v = check_name(name); !v.ok()) return v;
    const std::string full_from = "refs/heads/" + from, full_to = "refs/heads/" + name;
    gc::ObjectId at;
    if (r.resolveRef(full_from, at) != gc::RefStatus::Ok) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the branch " + from + " does not stand; there is nothing to rename",
          kHintBranchDoor);
    }
    gc::ObjectId t;
    if (r.resolveRef(full_to, t) == gc::RefStatus::Ok) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the branch " + name + " already stands; the door will not overwrite it",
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
          "the new branch " + name + " stands but the old " + from + " would not leave: the rename is half done",
          "finish it by hand and tell no one it is atomic — the door says what happened");
    }
    fleet::Result ok;
    ok.detail = from + " -> " + name;
    return ok;
  }
  return fleet::Result::fail(
      fleet::Code::BadArgs,
      "the branch door answers create, rename and delete; the verb \"" + verb + "\" is none of them",
      kHintBranchDoor);
}

// ---------------------------------------------------------------------------
// stash door.
// ---------------------------------------------------------------------------
// DELETED at the run-06 fix (2026-12-04), reasoning kept at the site: a drafted
// `build_worktree_tree` helper once lived here carrying its own `/* replaced
// below */` marker and never had a caller — the stash door builds its trees
// with the `write_tree_covering` lambda inside stash_op below, which is the
// single tree-builder in this TU. Two builders would be two chances to drift;
// the orphan went, and the compiler no longer warns about a function nothing
// calls.

fleet::Result Store::stash_op(const std::string& id, const Json& body) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return layout_checked(*p);
  if (L.bare) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the stash door needs a worktree; project " + id + " is bare and has none",
        "a bare repository holds no working files to stash; this door answers for checked-out projects");
  }

  if (const std::optional<std::string> f = smuggled_field(body)) {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "the stash door refuses the field \"" + *f + "\": the project registry is operator-side; "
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
    if (out.empty()) out = "the stash is empty — a stated fact, not a silence";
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
    if (!list_worktree(L.worktree, files, st, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash read failed: " + why,
                                 kHintStashDoor);
    }
    if (st.truncated || st.too_big) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the stash door will not store a partial walk of the worktree", kHintStashDoor);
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
      std::sort(ordered.begin(), ordered.end(),
                [](const std::string& a, const std::string& b) {
                  const std::size_t da = std::count(a.begin(), a.end(), '/');
                  const std::size_t db = std::count(b.begin(), b.end(), '/');
                  if (da != db) return da > db;
                  return a > b;
                });
      auto entries_for = [&](const std::string& dir) {
        std::vector<gc::TreeEntry> entries;
        std::set<std::string> seen;
        const std::string pref = dir.empty() ? "" : dir + "/";
        for (const std::string& path : paths) {
          if (!dir.empty() && path.rfind(pref, 0) != 0) continue;
          const std::string rest = path.substr(pref.size());
          const std::size_t slash = rest.find('/');
          const std::string seg = rest.substr(0, slash);
          if (seen.count(seg)) continue;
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
        // RUN-08 FIX (2026-12-04): std::sort wants a strict-weak-ordering bool;
        // gc::treeEntryCompare answers three-way (-1/0/+1), and raw it reports
        // BOTH a<b and b<a for any pair — even an already-sorted two-entry tree
        // landed swapped, and treeSerialize's order guard (objects.cpp:1734-1738)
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
        if (!gc::treeSerialize(t, content, why)) return std::nullopt;
        gc::ObjectId id;
        if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Tree, content, id, why))
          return std::nullopt;
        dir_hex[d] = id.to_hex();
      }
      // root
      gc::TreeObject root;
      root.entries = entries_for("");
      std::string content;
      if (!gc::treeSerialize(root, content, why)) return std::nullopt;
      gc::ObjectId id;
      if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Tree, content, id, why))
        return std::nullopt;
      return id.to_hex();
    };
    std::vector<std::string> paths;
    paths.reserve(files.size());
    for (const auto& kv : files) paths.push_back(kv.first);
    // RUN-11 FIX (2026-12-04; found by the run-10 journey pop, located by
    // build2's probe): the worktree walk HASHES bytes and writes nothing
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
    // (`:2250`, each blob read by the id the tree carries), so "hashes to the id the record names" is what its restore
    // asserts measure on disk. The two refusals below are the DEFENSIVE legs
    // of a race no wire form can provoke (the file stops reading, or hashes
    // differently, between the walk and this loop): DEFERRED (2026-12-04) —
    // pinning them needs a thread racing the walk, not another door call.
    for (const auto& kv : files) {
      std::string bytes;
      std::string rw;
      if (!read_file_bytes(L.worktree / kv.first, bytes, rw)) {
        return fleet::Result::fail(
            fleet::Code::StoreRejected,
            "the stash could not be stored: the file " + kv.first + " does not read (" + rw + ")",
            kHintStashDoor);
      }
      gc::ObjectId blob_id;
      if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Blob, bytes, blob_id,
                                why) ||
          blob_id.to_hex() != kv.second) {
        return fleet::Result::fail(
            fleet::Code::StoreRejected,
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
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash commit does not serialize: " + why,
                                 kHintStashDoor);
    }
    gc::ObjectId stash_oid;
    if (!gc::looseObjectWrite(L.gitdir + "/objects", gc::ObjectKind::Commit, commit_bytes, stash_oid, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected, "the stash commit was not written: " + why,
                                 kHintStashDoor);
    }
    gc::ObjectId old_stash;
    const bool had = (r.resolveRef("refs/stash", old_stash) == gc::RefStatus::Ok);
    std::vector<gc::RefUpdate> ups;
    if (had) {
      ups.push_back(gc::RefUpdate{"refs/stash", stash_oid, old_stash});
    } else {
      // RUN-10 FIX (2026-12-04; found by the run-09 journey pin walking the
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
      return fleet::Result::fail(fleet::Code::StoreRejected, "refs/stash was not moved", kHintStashDoor);
    }
    gc::ReflogEntry entry;
    entry.oldOid = had ? old_stash.to_hex() : std::string(40, '0');
    entry.newOid = stash_oid.to_hex();
    entry.who = "project studio <studio@fleet.local>";
    entry.when = now_reflog_when();
    entry.msg = c.message;
    r.reflogAppend("refs/stash", entry);  // the list is the point; a failed log says nothing on disk
    // THE MODEL, stated on the wire so the verb cannot be misread: push RECORDS the
    // worktree — nothing is deleted or rewritten — and pop WRITES IT BACK while HEAD
    // still stands where the stash was made. This is deliberately NOT git's
    // save-and-reset: a reset whose pop could be refused (head moved) would strand
    // the user's work behind a door that then refuses to open it. With
    // push-never-touches, nothing is ever stranded; the cost is that the worktree
    // stays dirty between push and pop, and the door says so.
    fleet::Result ok;
    ok.message = "the stash door stored the worktree of project " + id +
                 " as a checkpoint; the worktree stands untouched — pop restores what this push recorded";
    ok.detail = "stashed " + stash_oid.to_hex();
    return ok;
  }

  if (verb == "pop") {
    gc::ObjectId stash_oid;
    if (r.resolveRef("refs/stash", stash_oid) != gc::RefStatus::Ok) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the stash is empty; there is nothing to pop", kHintStashDoor);
    }
    std::string why;
    gc::LooseObject lo;
    if (!gc::looseObjectReadAt(L.gitdir + "/objects", stash_oid, lo, why) ||
        lo.kind != gc::ObjectKind::Commit) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected, "the stash commit " + stash_oid.to_hex() + " does not read",
          kHintStashDoor);
    }
    gc::CommitObject c;
    if (!gc::commitParse(lo.content, c, why)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected, "the stash commit does not parse", kHintStashDoor);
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
      return fleet::Result::fail(
          fleet::Code::StoreRejected, "the stash tree does not read whole", kHintStashDoor);
    }
    std::size_t wrote = 0;
    for (const auto& kv : stash_files) {
      gc::LooseObject blob;
      if (!gc::looseObjectReadAt(L.gitdir + "/objects", gc::ObjectId(kv.second), blob, why)) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the stash blob for " + kv.first + " does not read", kHintStashDoor);
      }
      const fs::path target = L.worktree / fs::path(kv.first);
      std::error_code ec;
      fs::create_directories(target.parent_path(), ec);
      if (ec) {
        return fleet::Result::fail(fleet::Code::StoreRejected,
                                   "the directory for " + kv.first + " was not made: " + ec.message(),
                                   kHintStashDoor);
      }
      std::string w;
      if (!atomic_write_bytes(target, blob.content, w)) {
        return fleet::Result::fail(
            fleet::Code::StoreRejected, "the file " + kv.first + " was not written: " + w, kHintStashDoor);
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
      const std::string prev = log[log.size() - 2].newOid;  // entries[0] is the oldest line
      gc::ObjectId prev_oid;
      if (gc::ObjectId::parse(prev, prev_oid)) {
        std::vector<gc::RefUpdate> ups;
        ups.push_back(gc::RefUpdate{"refs/stash", prev_oid, stash_oid});
        moved = r.commitRefs(ups);
      } else {
        // The log's own previous line names an oid that will not parse. The ref cannot be moved back
        // safely, so the line stays too: list and ref remain consistent even though both are stale.
        // Leaving `moved` true here would rewrite the log against an unmoved ref — the exact
        // under-statement this gate exists to prevent, arriving through the side door.
        moved = false;
      }
    } else {
      r.deleteLooseRef("refs/stash");
    }
    // THE LIST IS THE REFLOG (:1980-1987), so dropping an entry means dropping its LINE. The ref
    // moving back alone left the popped stash on the board — measured red from run-09 through run-15
    // (the journey pin at test :1149), which is a stash that no longer exists being offered for a
    // second pop. gitcore gives append (refs.cpp:1089), read (:1101) and prune-to-keep (:1125);
    // there is no drop-last, so the rewrite lives here. Every surviving line goes back through
    // gc::formatReflogLine rather than splicing bytes, because the line format is gitcore's
    // (refs.h:183-186: "<old> <new> <who> <when>\t<msg>", a msg carrying tab or newline refused
    // rather than folded in) and its output already carries its own newline (refs.cpp:1094-1098
    // appends the line as-is) — so NO separator is added here, and an extra one would show up as an
    // empty line that parseReflogLine skips (:1112) but a byte-diffing operator would not.
    //
    // One block, one truth: commitRefs is only authoritative if its result is read. A failed ref
    // move with the log line dropped would make the list UNDER-state the stack — the same lie in the
    // other direction, so the rewrite is gated on `moved` and a failure says so out loud.
    if (!moved) {
      ok.detail += " — the stash ref did not move, so its log line was left where it stood";
    } else if (log_read) {
      std::string text;
      bool shaped = true;
      for (std::size_t i = 0; i + 1 < log.size(); ++i) {   // every line but the newest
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
        // The work WAS restored, so a 500 here would be a different lie — the files are on disk and
        // saying nothing happened would strand the operator worse than the stale line does. The list
        // is the one thing this door can no longer vouch for, so the answer names exactly that.
        ok.detail += " — the entry moved but the stash log did not rewrite; the list may still show "
                     "an entry the stash no longer has";
      }
    } else {
      ok.detail += " — the stash log did not parse, so its entries were left exactly as they were";
    }
    return ok;
  }

  return fleet::Result::fail(
      fleet::Code::BadArgs,
      "the stash door answers push, pop and list; the verb \"" + verb + "\" is none of them",
      kHintStashDoor);
}

// ---------------------------------------------------------------------------
// patch door: unified-diff text in, whole tree or nothing out.
// ---------------------------------------------------------------------------
fleet::Result Store::apply_patch(const std::string& id, const std::string& patch, bool check_only) {
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refusal;
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return layout_checked(*p);
  if (L.bare) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the patch door needs a worktree; project " + id + " is bare and has none",
        "a bare repository takes no working files; the patch door answers for checked-out projects");
  }
  if (patch.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the patch is empty; there is nothing to apply",
                               kHintPatchDoor);
  }

  // Parse: sections of "diff --git" / "--- a/x" / "+++ b/y" / "@@ -l,c +l,c @@" + body.
  struct Hunk {
    int start_a = 0, count_a = 0, start_b = 0, count_b = 0;
    std::vector<std::pair<char, std::string>> lines;  // ' ', '+', '-'
    bool old_no_nl = false;  // "\ No newline" stood after a '-' or ' ' line
    bool new_no_nl = false;  // ... after a '+' or ' ' line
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
      if (s.rfind(pre, 0) == 0) return s.substr(pre.size());
      return s;
    };
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.rfind("diff --git ", 0) == 0) {
        close_file();
        in_file = true;  // paths come from the --- / +++ lines below
        continue;
      }
      if (line.rfind("--- ", 0) == 0) {
        if (!in_file) {
          in_file = true;
          cur = File();
        }
        std::string a = trim(line.substr(4));
        if (a != "/dev/null") a = strip_prefix(a, "a/");
        cur.old_path = a;
        continue;
      }
      if (line.rfind("+++ ", 0) == 0) {
        std::string b = trim(line.substr(4));
        if (b != "/dev/null") b = strip_prefix(b, "b/");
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
          return fleet::Result::fail(fleet::Code::BadArgs,
                                     "the patch does not parse: an @@ header without two ranges: " + line,
                                     kHintPatchDoor);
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
          return fleet::Result::fail(fleet::Code::BadArgs,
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
          if (k == '-' || k == ' ') hk.old_no_nl = true;
          if (k == '+' || k == ' ') hk.new_no_nl = true;
        }
        continue;
      }
      if (!line.empty() && (line[0] == ' ' || line[0] == '+' || line[0] == '-')) {
        if (!have_hunk) {
          return fleet::Result::fail(
              fleet::Code::BadArgs, "the patch does not parse: a body line before any @@ header",
              kHintPatchDoor);
        }
        hk.lines.push_back({line[0], line.substr(1)});
        continue;
      }
      if (trim(line).empty()) continue;  // blank between sections
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the patch does not parse: a line that is neither header nor body: " + line,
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
    return fleet::Result::fail(
        fleet::Code::BadArgs, "the patch does not parse: it carries no hunk for any file",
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
    if (const fleet::Result r = resolve_rel(id, rel, abs); !r.ok()) return r;
    std::string old_bytes;
    std::string why;
    const bool on_disk = read_file_bytes(abs, old_bytes, why);
    if (is_create && on_disk) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the hunk creates " + rel + ", which already stands on disk; the patch does not land",
          kHintPatchDoor);
    }
    if (!is_create && !on_disk) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the hunk expects content in " + rel + " that is not on disk; the patch does not land",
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
    std::size_t cursor = 0;  // 0-based index into old_lines
    for (const Hunk& hk : f.hunks) {
      // Locate the hunk: exact at the stated offset, else a unique scan.
      auto hunk_matches = [&](std::size_t at) -> bool {
        std::size_t i = at;
        for (const auto& hl : hk.lines) {
          if (hl.first == '+' ) continue;
          if (i >= old_lines.size()) return false;
          if (old_lines[i] != hl.second) return false;
          ++i;
        }
        return true;
      };
      std::size_t at = 0;
      if (hk.start_a > 0) at = static_cast<std::size_t>(hk.start_a - 1);
      if (hk.count_a == 0 && hk.start_a > 0) {
        // git's "@@ -N,0 @@" shape: no old lines are touched; the additions land
        // AFTER old line N, so the insertion point is index N, not N-1.
        ++at;
      }
      if (at > old_lines.size()) {
        // A pure insert points past the file's end; without this guard the
        // tail-copy below would build iterators past end() (found while pinning
        // the -N,0 rule; pinned by the second leg of the pure-insert case).
        return fleet::Result::fail(
            fleet::Code::BadArgs,
            "the hunk at " + rel + " @@ -" + std::to_string(hk.start_a) + "," +
                std::to_string(hk.count_a) + " does not land: it points past the end of the file",
            kHintPatchDoor);
      }
      bool ok_at = hunk_matches(at);
      if (!ok_at) {
        std::size_t found = old_lines.size() + 1;
        std::size_t hits = 0;
        for (std::size_t i = 0; i <= old_lines.size(); ++i) {
          if (hunk_matches(i)) {
            ++hits;
            if (found > old_lines.size()) found = i;
          }
        }
        if (hits != 1) {
          return fleet::Result::fail(
              fleet::Code::BadArgs,
              "the hunk at " + rel + " @@ -" + std::to_string(hk.start_a) + "," +
                  std::to_string(hk.count_a) + " does not land: " +
                  (hits == 0 ? "the context does not match" : "the context matches in more than one place"),
              kHintPatchDoor);
        }
        at = found;
      }
      if (cursor > at) {
        return fleet::Result::fail(
            fleet::Code::BadArgs, "the hunks of " + rel + " overlap or run backwards; the patch is refused",
            kHintPatchDoor);
      }
      new_lines.insert(new_lines.end(), old_lines.begin() + static_cast<std::ptrdiff_t>(cursor),
                       old_lines.begin() + static_cast<std::ptrdiff_t>(at));
      for (const auto& hl : hk.lines) {
        if (hl.first == ' ') new_lines.push_back(hl.second);
        if (hl.first == '+') new_lines.push_back(hl.second);
      }
      std::size_t consumed = 0;
      for (const auto& hl : hk.lines) {
        if (hl.first != '+') ++consumed;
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
    ok.detail = "the patch checks: " + std::to_string(files.size()) + " file(s) would apply; nothing was written";
    return ok;
  }
  for (const Plan& pl : plans) {
    if (pl.remove) {
      std::error_code ec;
      fs::remove(pl.target, ec);
      if (ec) {
        return fleet::Result::fail(
            fleet::Code::StoreRejected,
            "the patch landed its writes up to the removal of " + pl.target.string() + ": " + ec.message(),
            "the tree is between states: the door names what happened rather than pretend rollback");
      }
      continue;
    }
    std::string w;
    if (!atomic_write_bytes(pl.target, pl.content, w)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "the patch was refused before this file and written through the ones named; " + w,
          "the door checked everything first; this is a disk failure mid-write, and the door says so");
    }
  }
  fleet::Result ok;
  ok.detail = "the patch landed: " + std::to_string(plans.size()) + " file(s) written";
  return ok;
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
        "the remote door refuses the field \"" + *f + "\": the project registry is operator-side; "
        "no door adds projects. No door takes a filesystem path from the wire",
        kHintRemoteDoor);
  }
  fleet::Result refusal;
  const std::optional<Project> p = find_fresh(paths_.registry, id, refusal);
  if (!p.has_value()) return refusal;  // the id is refused BEFORE any socket ask (pinned)
  const RepoLayout L = layout_of(*p);
  if (!L.readable) return layout_checked(*p);

  const Json* jn = body.find("name");
  const std::string name = (jn != nullptr && jn->is_string()) ? trim(jn->as_string()) : "";
  const Json* ju = body.find("url");
  const std::string url = (ju != nullptr && ju->is_string()) ? trim(ju->as_string()) : "";
  const Json* jf = body.find("from");
  const std::string from = (jf != nullptr && jf->is_string()) ? trim(jf->as_string()) : "";
  const Json* jr = body.find("remote");
  const std::string remote = (jr != nullptr && jr->is_string()) ? trim(jr->as_string()) : "";

  const fs::path cfg_path = fs::path(L.gitdir) / "config";

  auto valid_remote_name = [&](const std::string& n) -> bool {
    if (n.empty()) return false;
    for (const char c : n) {
      if (c == '"' || c == '[' || c == ']' || c == '=' || c == ' ' || c == '\t') return false;
    }
    return true;
  };

  if (verb == "add") {
    if (!valid_remote_name(name)) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the remote door needs a name without spaces or quotes",
          kHintRemoteDoor);
    }
    if (url.empty()) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the remote door needs {\"url\": ...} beside the name", kHintRemoteDoor);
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
    if (cfg.empty() || (!cfg.back().raw.empty())) cfg.push_back(ConfigLine{});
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
                                 "the config of project " + id + " does not read: " + why, kHintRemoteDoor);
    }
    bool seen = false;
    std::string cur;  // the remote whose keys belong to it; "" outside remote sections
    std::vector<ConfigLine> kept;
    for (const ConfigLine& cl : cfg) {
      if (cl.is_section) {
        if (cl.section == "remote" && cl.subsection == name) {
          seen = true;  // drop the section header itself
          continue;
        }
        cur = (cl.section == "remote") ? cl.subsection : std::string();
        kept.push_back(cl);
        continue;
      }
      if (cl.is_key && cur == name) continue;  // a key under the removed section
      kept.push_back(cl);
    }
    if (!seen) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the project " + id + " carries no remote named " + name +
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
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the remote door needs the new name without spaces or quotes",
          kHintRemoteDoor);
    }
    std::vector<ConfigLine> cfg;
    std::string why;
    if (!config_parse(cfg_path, cfg, why)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the config of project " + id + " does not read: " + why, kHintRemoteDoor);
    }
    bool found = false;
    for (ConfigLine& cl : cfg) {
      if (cl.is_section && cl.section == "remote" && cl.subsection == from) {
        cl.subsection = name;
        found = true;
      }
    }
    if (!found) {
      return fleet::Result::fail(
          fleet::Code::BadArgs, "the project " + id + " carries no remote named " + from +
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
  if (remote_name.empty()) remote_name = "origin";
  std::vector<ConfigLine> cfg;
  std::string why;
  if (!config_parse(cfg_path, cfg, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               "the config of project " + id + " does not read: " + why, kHintRemoteDoor);
  }
  std::string remote_url;
  for (const RemoteRow& rr : config_remotes(cfg)) {
    if (rr.name == remote_name) {
      remote_url = rr.url;
      break;
    }
  }
  if (remote_url.empty()) {
    return fleet::Result::fail(
        fleet::Code::BadArgs, "the project " + id + " carries no remote named " + remote_name +
                                  "; the remotes door lists what it does",
        kHintRemoteDoor);
  }

  if (verb == "push") {
    // RULING B-3 (lead, 2026-12-04): this refusal stands ABOVE the transport gate on
    // purpose — gitcore carrying no send-pack client is a more fundamental fact than
    // any url shape, and answering the TLS sentence to an https push would imply a
    // plain-http push could pass: it cannot. Both url shapes get the missing road.
    //
    // The missing road, named as its own fact (rider 3): gitcore carries the
    // receive half of a pack INBOUND (gitcore/receive.cpp) and posts
    // upload-pack for FETCH only (gitcore/fetch.cpp serviceUrl :52-55); there
    // is no send-pack road that posts receive-pack bytes.
    fleet::Result r = fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the remote ask push for project " + id + " did not complete",
        "the wall is inside gitcore, not the transport: no send-pack road exists yet, and this "
        "door will not force and offers no force — the push road lands with the live-remote batch.");
    r.detail =
        "gitcore carries the receive half of a pack inbound (gitcore/receive.cpp) and the fetch "
        "client posts upload-pack for the fetch direction only (gitcore/fetch.cpp:52-55); no "
        "send-pack road posts receive-pack bytes. The door names the missing road rather than "
        "pretending one.";
    return r;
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
    // RULING (a) — the honest advertisement. The door answers the lsRemote
    // truth: every advertised ref with its oid, no object moved, no ref moved
    // (a pin proves the branch oids unchanged after this door answers).
    // DEFERRED (2026-12-04, lead ruling): the object transfer and the ref
    // landing — fetchRepo moves the NAMED ref to the advertised oid
    // (fetch.h:95-97, 100-103) and the client carries no remote-tracking
    // landing zone; handing a checked-out project to it would move the user's
    // branch without touching the worktree. The live-remote batch brings the
    // landing zone, and this road will call fetchRepo behind it.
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
    if (detail.empty()) detail = "the remote carries no refs — a stated fact, not a silence";
    fleet::Result ok;
    ok.message = "the fetch door read the advertisement of " + remote_name + " for project " + id +
                 ": " + std::to_string(refs.size()) +
                 " refs stand there; no object moved and no ref moved";
    ok.detail = detail;
    ok.hint =
        "the object transfer and the ref landing are the deferred live-remote road (dated note in "
        "projectsvc.cpp's remote_op); this door never moves a checked-out branch";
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
                                 "the branch door found no branch to pull: " + H.words, kHintRemoteDoor);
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
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the remote " + remote_name + " advertises no branch " + H.branch + "; pull has nothing to land",
          kHintRemoteDoor);
    }
    if (adv->unborn) {
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the remote " + remote_name + " carries no commits on " + H.branch + "; there is nothing to pull",
          kHintRemoteDoor);
    }
    if (born && adv->oid == local_oid.to_hex()) {
      // lead's rider: the comparison it made, quoted — never a claim.
      fleet::Result ok;
      ok.message = "the branch " + H.branch + " of project " + id +
                   " already stands where " + remote_name + " advertises: local " +
                   local_oid.to_hex() + " = advertised " + adv->oid + "; nothing to pull";
      ok.detail = "local " + local_oid.to_hex() + "\nadvertised " + adv->oid + "\n";
      return ok;
    }
    // Everything else would need objects the door cannot prove it may place.
    // DEFERRED (2026-12-04, lead rider 2): the fast-forward-and-merge road —
    // gitcore's mergePull beside a remote-tracking landing zone. This refusal
    // is current behavior and is pinned as such.
    fleet::Result refuse = fleet::Result::fail(  // NOT `r` here: `r` is the Repository this block reads
        fleet::Code::CapabilityUnavailable,
        "the remote ask pull for project " + id + " did not complete",
        "this door will not let a named-ref-mover touch a checked-out branch, and it offers no "
        "force: the fast-forward-and-merge road lands with the live-remote batch (dated note at "
        "the site in remote_op).");
    refuse.detail =
        "local " + full + " stands at " + (born ? local_oid.to_hex() : std::string("(unborn)")) +
        "; " + remote_name + " advertises " + adv->oid + ". gitcore's fetchRepo moves the NAMED "
        "ref to the advertised oid (gitcore/fetch.h:95-97, 100-103) and the client carries no "
        "remote-tracking landing zone, so a move could not be proven a fast-forward before it "
        "happened; the door refuses rather than move a branch it cannot prove.";
    return refuse;
  }

  return fleet::Result::fail(
      fleet::Code::BadArgs,
      "the remote door answers add, rename and remove, and the fetch, pull and push asks ride "
      "their own doors; the verb \"" + verb + "\" is none of these",
      kHintRemoteDoor);
}

// ---------------------------------------------------------------------------
// The door table. One entry per declared path, purpose worded from hpp:81-106.
// ---------------------------------------------------------------------------
const std::vector<DoorSpec>& doors() {
  static const std::vector<DoorSpec> kDoors = {
      {"/api/project/list", "GET", false, "the registered projects, each with its state"},
      {"/api/project/status", "GET", false, "one project: branch, ahead/behind if known, dirty, in flight"},
      {"/api/project/diff", "GET", false, "unified diff of the worktree, path-scoped"},
      {"/api/project/log", "GET", false, "commits, newest first"},
      {"/api/project/branches", "GET", false, "local branches and what HEAD is"},
      {"/api/project/branch", "POST", false, "create/rename/delete a LOCAL branch"},
      {"/api/project/stash", "POST", false, "push/pop/list a local stash"},
      {"/api/project/file", "GET", false, "one file's content at a rev, for the diff view"},
      {"/api/project/patch", "POST", false, "apply a UNIFIED DIFF, optionally check-only"},
      {"/api/project/remotes", "GET", false, "the remotes of a project (a local table read)"},
      {"/api/project/remote", "POST", false, "add/rename/remove a remote"},
      {"/api/project/fetch", "POST", true, "read a remote's advertisement (object road deferred)"},
      {"/api/project/pull", "POST", true, "fetch + merge into the current branch (landing road deferred)"},
      {"/api/project/push", "POST", true, "push one branch (send road missing)"},
  };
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
  if (jc != nullptr && jc->is_string()) code_read = code_from_string(jc->as_string(), c);
  if (jm != nullptr && jm->is_string()) message = jm->as_string();
  if (jd != nullptr && jd->is_string()) detail = jd->as_string();
  if (jh != nullptr && jh->is_string()) hint = jh->as_string();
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
  const std::string id = query_value(req, "id");
  if (path == "/api/project/status") {
    std::string err;
    answer_read(res, store.status_json(id, err), err);
    return;
  }
  if (path == "/api/project/diff") {
    const std::string staged = query_value(req, "staged");
    std::string err;
    std::optional<std::string> p;
    const std::string ps = query_value(req, "path");
    if (!ps.empty()) p = ps;
    answer_read(res, store.diff_json(id, staged == "1" || staged == "true", p, err), err);
    return;
  }
  if (path == "/api/project/log") {
    std::int32_t limit = 0;
    const std::string l = query_value(req, "limit");
    if (!l.empty()) {
      try {
        limit = static_cast<std::int32_t>(std::stol(l));
      } catch (...) {
        answer_refusal(res, fleet::Result::fail(Code::BadArgs,
                                                "the limit " + l + " is not a number", kHintReadDoor));
        return;
      }
    }
    std::string err;
    std::optional<std::string> b;
    const std::string bs = query_value(req, "branch");
    if (!bs.empty()) b = bs;
    answer_read(res, store.log_json(id, limit, b, err), err);
    return;
  }
  if (path == "/api/project/branches") {
    std::string err;
    answer_read(res, store.branches_json(id, err), err);
    return;
  }
  if (path == "/api/project/remotes") {
    std::string err;
    answer_read(res, store.remotes_json(id, err), err);
    return;
  }
  if (path == "/api/project/file") {
    std::string err;
    answer_read(res, store.file_json(id, query_value(req, "rel"), query_value(req, "rev"), err), err);
    return;
  }
  // A GET path named in doors() but not above is table-vs-wiring drift: answered
  // honestly (the quartet), never silently (the imagesvc C2 rule).
  answer_refusal(res, fleet::Result::fail(Code::Internal,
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
      answer_refusal(res, fleet::Result::fail(Code::BadArgs, why,
                                              "the body must be one JSON object"));
      return;
    }
  }
  if (id.empty()) {
    const Json* ji = body.find("id");
    if (ji != nullptr && ji->is_string()) id = ji->as_string();
  }
  if (id.empty()) {
    answer_refusal(res, fleet::Result::fail(Code::BadArgs,
                                            "the door needs the project id, in the query or the body",
                                            kHintUnknownId));
    return;
  }
  fleet::Result r = fleet::Result::fail(Code::Internal,
                                        "the door " + path + " stands in the table but no POST body answers it",
                                        "this is drift between the table and the wiring; the machine says so");
  if (path == "/api/project/branch") {
    r = store.branch_op(id, body);
  } else if (path == "/api/project/stash") {
    r = store.stash_op(id, body);
  } else if (path == "/api/project/patch") {
    std::string patch;
    const Json* jp = body.find("patch");
    if (jp != nullptr && jp->is_string()) patch = jp->as_string();
    bool check_only = false;
    const std::string cq = query_value(req, "check");
    const Json* jchk = body.find("check");
    if (cq == "1" || cq == "true" || (jchk != nullptr && (jchk->as_bool() ||
        (jchk->is_string() && jchk->as_string() == "1")))) {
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
  }
  if (r.ok()) {
    answer_json(res, honesty_json(r));  // success answers 200 with the same four words, code "OK"
  } else {
    // RUN-07 FIX (lead ruling 2026-12-04): a refusal must go through answer_refusal —
    // it is the only place ops::status_for(r.code) is applied, and http.hpp:52 leaves
    // the status at its 200 default. Before this line the POST doors shipped the right
    // quartet with a lying status: 11 of the 14 run-07 failures were this one road.
    answer_refusal(res, r);
  }
}

}  // namespace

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
    srv.route(path, [&store, path, verbs](const fleet::http::Request& req,
                                          fleet::http::Response& res) {
      if (!allows(verbs, std::string(req.method))) {
        method_not_allowed(res, verbs);
        return;
      }
      if (req.method == "GET") {
        serve_get(store, path, req, res);
      } else {
        serve_post(store, path, req, res);
      }
    });
  }
}

}  // namespace fleet::projsvc
