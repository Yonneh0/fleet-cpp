// src/servers/imagesvc.cpp — the ground imagesvc.hpp stands on.
//
// WHAT THIS FILE REACHES (the wall described here is GONE — 2026-12-04).
// imagesvc.hpp widened the public `Engine` surface (commit 794496d) to carry the
// whole handle-bearing ABI — can_open/device_count/device_at/quant_count/quant_at/
// load/unload/loaded_info/generate/cancel (imagesvc.hpp:194-218), mirroring
// engine_api.h one-for-one — precisely so this TU could make a model RESIDENT,
// run it, and let a card honestly read "in memory". The old text here claimed the
// handle-bearing calls lived behind a private `struct Impl;` a handler could not
// reach, so `load()` could only refuse and a queued job could only stay queued;
// that claim is false now and has been deleted. Every iea_ symbol the header names
// is looked up ONCE at open() (resolve_symbols below, filling Engine::Impl), and
// each Engine method calls its symbol, or answers false/zero with the not-standing
// sentence in `err` — never a crash, never a faked residency (imagesvc.hpp:186-189).
// The per-`Store` handle/LRU/run-param table is file-scope here on purpose
// (imagesvc.hpp:288-289: "the ... loaded-handle table live[s] in the .cpp").
//
// The G17 timestamp: this repo has NO shared ISO producer — the copies are file-
// local (memoryd_svc.cpp:97 now_utc, control_server.cpp:278 iso_utc; the collector
// only has the clock-only format_hms at collector.cpp:1040). The body below is the
// same gmtime_r + fixed-precision form as memoryd_svc.cpp:97-107 kept as a fourth
// copy so no other TU's behaviour moves; hoisting one into core/ is the follow-up.
//
// Filesystem work: every call that can fail takes the std::error_code overload and
// the failure is reported — a directory read that failed never yields an empty
// listing (imagesvc.hpp:229-235 is the same rule about illegal vs absent).

#include "imagesvc.hpp"

#include "core/honesty.hpp"
#include "core/http.hpp" // fleet::http::Request/Response, parse_query, percent_decode
#include "core/http_server.hpp"
#include "core/json.hpp"
// The one honesty-Code -> HTTP-status map (ops.hpp:19, map ops.cpp:7-37). The
// earlier note here claimed the map was "not reachable from this TU" — FALSE:
// ops.cpp is inside CORE_SRCS (Makefile) and memory_proxy.cpp already consumes it
// over the same link. This server uses it, so a refusal's status is the fleet's.
#include "core/compat/win_posix.hpp" // gmtime_r exists on Windows inside this guard, as in collector.cpp:26
#include "core/ops.hpp"

#include <algorithm>
#include <array>      // the ONE page-switch list (kPageSwitchKeys) every door walks
#include <chrono> // std::chrono::duration_cast/nanoseconds/system_clock (file_time_to_epoch)
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator> // std::istreambuf_iterator (the whole-file reads)
#include <map>      // the per-Store residency table (imagesvc.hpp:288-289)
#include <optional>   // the read-back of a recorded load-options object
#include <string>
#include <string_view> // the switch-key comparisons against the lists below
#include <thread> // the run() worker's poll interval (no SSE: progress is polled)
#include <vector>

#include "engine/engine_api.h"

#ifdef _WIN32
#include <windows.h> // LoadLibraryEx / GetProcAddress / FreeHandle — ONE guarded block
#else
#include <dlfcn.h> // dlopen / dlsym / dlinfo — the other half of that same block
#endif

namespace fleet::imgsvc {

// The C signatures looked up BY NAME (engine_api.h:41: "Symbols are looked up by
// name with the exact iea_ spellings below"). A typedef declared inside extern "C"
// gives the FUNCTION TYPE C language linkage, which is what a pointer obtained from
// dlsym/GetProcAddress has to be called through. One alias per signature in
// engine_api.h — a wrong alias is a wrong call, and this file calls nothing whose
// signature it does not name here.
extern "C" {
using AbiFn = std::int32_t(void);
using CanOpenFn = std::int32_t(const char*, char*, std::size_t);
using DeviceCountFn = std::int32_t(void);
using DeviceAtFn = std::int32_t(std::int32_t, iea_device*, char*, std::size_t);
using QuantCountFn = std::int32_t(const char*);
using QuantAtFn = std::int32_t(const char*, std::int32_t, iea_quant*, char*, std::size_t);
using LoadFn = void*(const char*, const char*, const char*, char*, std::size_t);
using UnloadFn = void(void*);
using LoadedInfoFn = std::int32_t(void*, char*, std::size_t, char*, std::size_t, std::int64_t*,
                                  char*, std::size_t);
using GenerateFn = std::int32_t(void*, iea_kind, const char*, const char*, const char*,
                                std::int32_t, std::int32_t, std::int32_t, float, std::int64_t,
                                const char*, iea_progress_fn, void*, char*, std::size_t);
using CancelFn = void(void*);
using LastErrFn = const char*(void);
}

namespace {

// The honesty quartet as JSON — the same four fields the board's tool answers
// carry (control_server.cpp:243-246). core/honesty.hpp has no serializer, so this
// TU keeps its own copy rather than reaching into another server's file.
Json honesty_json(const fleet::Result& r) {
  std::vector<Json::Pair> m;
  m.push_back({"code", Json::make_string(fleet::to_string(r.code))});
  m.push_back({"message", Json::make_string(r.message)});
  m.push_back({"detail", Json::make_string(r.detail)});
  m.push_back({"hint", Json::make_string(r.hint)});
  return Json::make_object(std::move(m));
}

// G17: full ISO-8601 UTC seconds — see the note at the head of this file.
std::string iso_at(std::int64_t epoch_seconds) {
  const std::time_t t = static_cast<std::time_t>(epoch_seconds);
  std::tm parts{};
  if (gmtime_r(&t, &parts) == nullptr)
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

// imagesvc.hpp:229-235: separator, parent step, drive letter, NUL, absolute path,
// and a name that is legal but absent are FIVE facts and must answer differently.
// The five checks below each name their own; the sixth answer — legal and absent —
// is produced by resolve_file below with a different Code, never with these words.
bool name_is_plain(const std::string& name, std::string& why) {
  if (name.empty()) {
    why = "the name is empty";
    return false;
  }
  if (name.find('\0') != std::string::npos) {
    why = "the name carries a NUL";
    return false;
  }
  // Most-specific facts FIRST. An absolute name ("/x") and a drive-letter name ("C:\x")
  // each also contain a separator ('/' or '\'), so if the separator check ran first it
  // would swallow them and those two facts could never answer in their OWN words — which
  // the header forbids (imagesvc.hpp:229-235: separator, parent step, drive letter, NUL,
  // absolute are five facts and must answer differently). Ordering absolute -> drive ->
  // separator is what keeps all five reachable.
  if (!name.empty() && name.front() == '/') {
    why = "the name is given as an absolute path";
    return false;
  }
  if (name.find(':') != std::string::npos) {
    why = "the name carries a drive letter";
    return false;
  }
  if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
    why = "the name carries a path separator";
    return false;
  }
  if (name.find("..") != std::string::npos) {
    why = "the name carries a parent step";
    return false;
  }
  return true;
}

// base64 -> bytes, the voicesvc.cpp:100-134 precedent under the same law:
// garbage in, no bytes out, and the door refuses in words rather than writing
// a half-decoded file. Padding, newlines and spaces are skipped; every other
// character that is not base64 fails the whole string. Returns false on any
// invalid character; true with an empty vector when the string was valid
// base64 and decoded to nothing — two facts, and the door answers them in
// two words (Store::ref_add_bytes).
bool b64_decode(const std::string& in, std::vector<unsigned char>& out) {
  out.clear();
  int acc = 0;
  int bits = 0;
  for (char ch : in) {
    if (ch == '=' || (ch >= '\n' && ch <= '\r') || ch == ' ')
      continue;
    int d = -1;
    if (ch >= 'A' && ch <= 'Z')
      d = ch - 'A';
    else if (ch >= 'a' && ch <= 'z')
      d = ch - 'a' + 26;
    else if (ch >= '0' && ch <= '9')
      d = ch - '0' + 52;
    else if (ch == '+')
      d = 62;
    else if (ch == '/')
      d = 63;
    if (d < 0)
      return false;
    acc = (acc << 6) | d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFF));
    }
  }
  return true;
}

struct DirEntry {
  std::string name;
  std::uintmax_t bytes = 0u;
  std::int64_t mtime_epoch = 0;
  // Honesty (core/honesty.hpp §7, the same law scan_dir states for the directory):
  // a fact the OS could not give is UNOBSERVED, never zero and never "absent". A
  // row is kept whenever the file appeared in the listing; these say which of its
  // facts the OS refused, and `why_unreadable` carries the OS's own sentence.
  bool bytes_known = true; // false -> `bytes` is not a real width; omit it
  bool mtime_known = true; // false -> `mtime_epoch` is not a real stamp; omit it
  bool unreadable = false; // true -> stat itself failed; existence known, facts not
  std::string why_unreadable;
};

// file_clock's epoch is this libc's own; the same rebasing session_push_svc.cpp
// uses (file_ns now -> system_clock now) turns a stamp into epoch seconds without
// assuming the two clocks share an origin. std::filesystem::file_clock does NOT
// exist — the real type is std::chrono::file_clock (C++20; -std=c++23 here).
std::int64_t file_time_to_epoch(const std::filesystem::path& p, bool& ok) {
  std::error_code ts;
  const auto stamp = std::filesystem::last_write_time(p, ts);
  if (ts) {
    ok = false;
    return 0;
  }
  const auto fn = std::chrono::duration_cast<std::chrono::nanoseconds>(stamp.time_since_epoch());
  const auto fnow = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::file_clock::now().time_since_epoch());
  const auto snow = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  ok = true;
  return std::chrono::duration_cast<std::chrono::seconds>(fn - fnow + snow).count();
}

// The one derivation of a file's change-token, shared by the /file/blob door AND the
// /file/stat door so the two can never disagree (the shared-derive pin). It is built from
// (mtime, size) — the two observable facts — and is stated as a cache VALIDATOR, not a
// content hash: identical mtime+size for differing content is the standard validator caveat,
// said here rather than hidden. When mtime is unreadable the token is EMPTY: an unknown token
// is never fabricated (no 0/epoch), and the caller must treat "no token" as "cannot validate".
struct FileStat {
  bool size_ok = false;
  std::uintmax_t bytes = 0;
  std::string size_why; // the OS's own sentence when size_ok is false
  bool mtime_ok = false;
  std::int64_t mtime_epoch = 0;
  std::string etag; // empty unless mtime_ok
};

FileStat derive_file_stat(const std::filesystem::path& file) {
  FileStat out;
  std::error_code ec;
  out.bytes = std::filesystem::file_size(file, ec);
  out.size_ok = !ec;
  if (ec)
    out.size_why = ec.message();
  out.mtime_epoch = file_time_to_epoch(file, out.mtime_ok);
  if (out.mtime_ok) {
    out.etag = "\"" + std::to_string(out.mtime_epoch) + "-" + std::to_string(out.bytes) + "\"";
  }
  return out;
}

// A failed directory read is a refusal, not an empty listing; a file the OS could
// not tell us about is a KEPT row with its unread facts marked, never a silent drop
// (the same law at the entry level: scan the directory, then record what was said).
bool scan_dir(const std::filesystem::path& dir, std::vector<DirEntry>& out, std::string& why) {
  out.clear();
  std::error_code ec;
  std::filesystem::directory_iterator it{dir, ec};
  if (ec) {
    why = "reading the directory \"" + dir.string() + "\": " + ec.message();
    return false;
  }
  const std::filesystem::directory_iterator end;
  for (; it != end; it.increment(ec)) {
    if (ec) {
      why = "advancing in the directory \"" + dir.string() + "\": " + ec.message();
      return false;
    }
    const std::filesystem::path p = it->path();
    const std::string name = p.filename().string();
    std::error_code sec;
    const bool regular = std::filesystem::is_regular_file(p, sec);
    if (sec) {
      // The OS could not answer whether this is a file. That is not "not a file" —
      // the name was listed, so it exists; keep the row and say what was not seen.
      out.push_back({name, 0u, 0, false, false, true,
                     "asking whether \"" + name + "\" is a file: " + sec.message()});
      continue;
    }
    if (!regular)
      continue; // genuinely not a regular file: no row, no claim
    DirEntry e;
    e.name = name;
    std::error_code siz;
    e.bytes = std::filesystem::file_size(p, siz);
    e.bytes_known = !siz; // a width we could not read is not a width of zero
    if (siz) {
      e.unreadable = true;
      e.why_unreadable = "sizing \"" + name + "\": " + siz.message();
    }
    bool ok = false;
    e.mtime_epoch = file_time_to_epoch(p, ok);
    e.mtime_known = ok;
    if (!ok) {
      e.unreadable = true;
      if (e.why_unreadable.empty())
        e.why_unreadable = "the last-write time of \"" + name + "\" could not be read";
    }
    out.push_back(std::move(e));
  }
  return true;
}

// Card/gallery listing order is user-visible truth, so it is byte order over the
// name (std::string's operator<), case-sensitive, no locale surprises.
void sort_by_name(std::vector<DirEntry>& rows) {
  std::sort(rows.begin(), rows.end(),
            [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
}

// THE one place `holds` is written (imagesvc.hpp:124-126: "the only three words").
// resident wins over everything (a file that went missing under a resident model is
// still held); otherwise presence on disk decides "on disk" vs "not fetched".
void recompute_holds(ModelCard& card, bool resident, bool file_present) {
  card.holds = resident ? "in memory" : (file_present ? "on disk" : "not fetched");
}

// The platform loader, ONCE. core/compat/win_posix.hpp has no library loader (it
// names popen/pclose, unlink, mkdir, getpid and friends — re-checked in this pass),
// so the platform calls live in this single guarded region and nowhere else in the
// file: open()/close() below call these three and carry no #ifdef of their own.
#ifdef _WIN32
#include <windows.h> // LoadLibraryEx/GetProcAddress/FreeHandle live here; the Linux road needs none
inline void* open_lib(const std::filesystem::path& p) {
  return ::LoadLibraryExW(p.c_str(), nullptr, 0);
}
inline void* find_sym(void* handle, const char* name) {
  return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(handle), name));
}
inline void close_lib(void* handle) { ::FreeLibrary(static_cast<HMODULE>(handle)); }
#else
inline void* open_lib(const std::filesystem::path& p) {
  return ::dlopen(p.string().c_str(), RTLD_NOW | RTLD_GLOBAL);
}
inline void* find_sym(void* handle, const char* name) { return ::dlsym(handle, name); }
inline void close_lib(void* handle) { ::dlclose(handle); }
#endif

// Look up every ABI symbol this file calls, in one pass over the name table.
struct Resolved {
  void* abi = nullptr;
  void* can_open = nullptr;
  void* device_count = nullptr;
  void* device_at = nullptr;
  void* quant_count = nullptr;
  void* quant_at = nullptr;
  void* load = nullptr;
  void* unload = nullptr;
  void* loaded_info = nullptr;
  void* generate = nullptr;
  void* cancel = nullptr;
  void* last_error = nullptr;
};
Resolved resolve_symbols(void* lib) {
  Resolved r;
  r.abi = find_sym(lib, "iea_abi");
  r.can_open = find_sym(lib, "iea_can_open");
  r.device_count = find_sym(lib, "iea_device_count");
  r.device_at = find_sym(lib, "iea_device_at");
  r.quant_count = find_sym(lib, "iea_quant_count");
  r.quant_at = find_sym(lib, "iea_quant_at");
  r.load = find_sym(lib, "iea_load");
  r.unload = find_sym(lib, "iea_unload");
  r.loaded_info = find_sym(lib, "iea_loaded_info");
  r.generate = find_sym(lib, "iea_generate");
  r.cancel = find_sym(lib, "iea_cancel");
  r.last_error = find_sym(lib, "iea_last_error");
  return r;
}
} // anonymous namespace

// ---------------------------------------------------------------------------
// The engine: load the library, ask iea_abi FIRST (engine_api.h:42 — "iea_abi MUST
// be the first lookup"). Absence is a normal state (imagesvc.hpp:165-167), so it
// is reported through why_not() and a standing flag, not as a failure of the call.
// ---------------------------------------------------------------------------
// (No `Engine::Engine() = default;` here: imagesvc.hpp:160 already carries
// `Engine() = default;`, and a special member cannot be defaulted twice —
// gcc rejects the second one. Nothing in this TU defines the default
// constructor.)
struct Engine::Impl {
  void* lib = nullptr;
  std::int32_t abi = 0;
  // Every symbol is looked up ONCE, at open(); a call whose symbol is absent is
  // refused in words, never attempted (engine_api.h:41-43, and only iea_abi's
  // absence is fatal there).
  void* can_open = nullptr;
  void* device_count = nullptr;
  void* device_at = nullptr;
  void* quant_count = nullptr;
  void* quant_at = nullptr;
  void* load = nullptr;
  void* unload = nullptr;
  void* loaded_info = nullptr;
  void* generate = nullptr;
  void* cancel = nullptr;
  void* last_error = nullptr;
  // Every handle iea_load handed back and not yet iea_unload'd. close()/~Engine()
  // drain this before freeing the library, so the library is never freed under a
  // resident model (the rule: a handle is valid until its matching iea_unload).
  std::vector<void*> handles;
};

namespace {

// The engine's own last sentence for this thread (iea_last_error, engine_api.h:168-171),
// for the case a call returned nonzero but the err buffer was left untouched. Null or
// empty when no engine stands or it exports no iea_last_error.
std::string engine_last_words(Engine::Impl* impl) {
  if (impl == nullptr || impl->last_error == nullptr)
    return {};
  return std::string(reinterpret_cast<LastErrFn*>(impl->last_error)());
}

// The failure sentence after an ABI call: the buffer the engine wrote if it wrote one,
// else iea_last_error, else a bare admission that the engine refused without a word.
std::string err_from(Engine::Impl* impl, const char* buf) {
  if (buf != nullptr && buf[0] != '\0')
    return std::string(buf);
  std::string w = engine_last_words(impl);
  if (!w.empty())
    return w;
  return "the image engine returned a failure without a sentence";
}

// Sizes for the caller-owned out-buffers passed to iea_loaded_info. Roomier than an
// error sentence (a path), and named so the number is not a mystery at the call.
constexpr std::size_t kFileOutBytes = 4096;
constexpr std::size_t kQuantOutBytes = 64;

// A queued run, remembered beside its job until the worker takes it. The Job struct
// (imagesvc.hpp:138-149) carries none of these — they are the run's engine arguments,
// not a public fact — so they live in the residency table and die with the job.
struct RunParams {
  std::string prompt;
  std::string negative;
  iea_kind kind = IEA_KIND_STILL;
  std::int32_t width = 512;
  std::int32_t height = 512;
  std::int32_t steps = 20;
  float guidance = 7.0f;
  std::int64_t seed = 0;
  std::string reference_path; // empty = text-to-X (reference_path == nullptr)
  std::string out_name;       // server-chosen name under paths_.outputs
  std::string out_path;       // full path handed to iea_generate
};

// The running job's live progress, published for /api/image/jobs. It cannot live in
// the Job struct touched by the callback: iea_progress_fn is a C function pointer with
// no path to Store's private mu_/jobs_ (imagesvc.hpp), so the engine's word lands here,
// under this record's OWN mutex, and Store::jobs_json() merges it onto the running job.
struct ActiveProgress {
  std::mutex prog_mu;
  std::string job_id;
  std::int32_t percent = 0;
  std::string stage;    // the engine's word, relayed VERBATIM
  std::int64_t seq = 0; // bumps per tick: the page's dedupe key for this run
  bool on = false;      // false between runs; percent/stage/seq must not move then
};

// One Store's residency, file-scope by the header's own law (imagesvc.hpp:297-298:
// "the ... loaded-handle table live[s] in the .cpp"). Keyed on the Store so two Stores
// in one test binary never see each other's handles. Its CONTENTS are guarded by that
// Store's own mutex (its run() worker and its door handlers are the two racers); the
// map STRUCTURE is guarded by the registry mutex below; the live-progress record has a
// mutex of its own because the engine's C callback can only reach file-scope names.
struct StoreResidency {
  std::map<std::string, void*> handles;          // card id -> live engine handle
  // card id -> the opts_json its resident handle was loaded with, so the run-build
  // path (enqueue) can refuse in words a run whose resident context was made under a
  // different LOAD-TIME switch than the page now leaves standing (SPEC.md:431-436).
  // "Load-time" is the whole point and it is not uniform across the three switches:
  // see kContextSwitchKeys below for the vendored scopes. Recording the WHOLE object
  // and comparing only its load-scope projection keeps one stored fact and no second
  // table to drift.
  std::map<std::string, std::string> load_opts;
  std::vector<std::string> lru;                  // least-recently-released-to-resident order first
  std::map<std::string, RunParams> params;       // job id -> run params, until taken
  std::string busy_card;                         // card a job is drawing on now (never evict)
  std::map<std::string, std::string> unreadable; // card id -> the OS's unread-fact sentence
  ActiveProgress active;                         // the one job the worker is drawing now
};

// Bound a fixed ABI char array to a std::string at its NUL (engine_api.h:39-40 says the
// engine NUL-terminates; bounded anyway so a non-terminated buffer cannot run past).
std::string cstr(const char* buf, std::size_t cap) {
  std::size_t n = 0;
  while (n < cap && buf[n] != '\0')
    ++n;
  return std::string(buf, n);
}

std::mutex g_reg_mu;
std::map<const Store*, StoreResidency>& registry() {
  static std::map<const Store*, StoreResidency> r;
  return r;
}

// Fresh residency for a just-constructed Store. Runs single-threaded in the ctor; it
// REPLACES any row left at this address by an earlier Store (address reuse) so a new
// Store can never inherit a dead one's handles. The old row's handles are dropped, not
// released: they belong to an Engine the old Store already outlived (the header's
// ~Store law, imagesvc.hpp:247-251, releases residency BEFORE this can recur).
StoreResidency& store_residency(Store* s) {
  std::lock_guard<std::mutex> lk(g_reg_mu);
  // Erase then re-place, NEVER `slot = StoreResidency{}`: the row transitively holds a
  // std::mutex, so copy- and move-ASSIGNMENT are both deleted (gcc 15.3 confirms it).
  // erase() destroys the old row (a mutex destructs fine); try_emplace() constructs the
  // fresh one in place with its default ctor — no assignment of a mutex anywhere.
  registry().erase(s);
  return registry().try_emplace(s).first->second;
}

// The residency row, without replacing it. Inserted if absent (a Store that never
// loads simply owns an empty row). operator[] default-CONSTRUCTS a missing row in place
// — it does not assign one — so the mutex inside it is never copied or moved.
StoreResidency& store_residency_ref(Store* s) {
  std::lock_guard<std::mutex> lk(g_reg_mu);
  return registry()[s];
}

// Erase this Store's row (used by ~Store after it has released every handle).
void store_erase_residency(Store* s) {
  std::lock_guard<std::mutex> lk(g_reg_mu);
  registry().erase(s);
}

// The engine's progress callback. iea_progress_fn is a C function pointer (engine_api.h:148)
// that can reach only file-scope names, so `user` is the Store's own ActiveProgress record
// and this writes percent/stage/seq under that record's mutex — never under Store::mu_,
// and never once `on` is false (the engine promises no call after generate returns or
// cancel is observed, and `on` is that promise's local guard). The stage word is stored
// VERBATIM: relaying the engine's own word is the law; rewording it is not.
void progress_thunk(void* user, std::int32_t percent, const char* stage) {
  if (user == nullptr)
    return;
  ActiveProgress* a = static_cast<ActiveProgress*>(user);
  std::lock_guard<std::mutex> lk(a->prog_mu);
  if (!a->on)
    return;
  a->percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
  a->stage = (stage == nullptr) ? std::string() : std::string(stage);
  ++a->seq;
}

// Most-recently-used goes to the back of `lru` (least-recently-used stays at the front,
// the release order imagesvc.hpp:128 states).
void touch_lru(StoreResidency& res, const std::string& id) {
  const auto it = std::find(res.lru.begin(), res.lru.end(), id);
  if (it != res.lru.end())
    res.lru.erase(it);
  res.lru.push_back(id);
}

// The page's three switches — THE list. Every place that keeps, persists, restores or
// hands them over walks this array (set_prefs validates through it, persists through it,
// the store's prefs read restores through it, prefs_doc answers through it, and
// switches_opts_json composes through it), so the lists cannot drift apart in silence.
// web/app.js:72-74 and :139-142 are the page's own copy of the same three names.
// The pin that catches a drift is test_imagesvc.cpp's
// every_page_switch_survives_the_prefs_write_persist_and_restore.
inline constexpr std::array<const char*, 3> kPageSwitchKeys = {"tiling", "sage_attn", "cpu"};

// Which of the page's switches a RESIDENT CONTEXT cannot change after the fact. The
// scopes are the VENDORED LIBRARY's own — this server did not choose them, and
// third_party/ is read-only, so it certainly did not change them. (Every vendored cite
// below is the full root-relative path: the cite walker resolves a path against the
// filesystem but builds its basename pool from the scanned set, which excludes
// third_party, so a bare vendored basename resolves to nothing — see test_cite_lint.cpp
// resolve()).
//   `tiling` is GENERATION scope.
//     third_party/stable-diffusion.cpp/src/api/options.cpp:470 binds the tiling group to
//     `Image | Video` and :472 names the key `vae_tiling.enabled`. It rides the run, so
//     moving it needs no context change — and refusing a run for it was a refusal this
//     server invented.
//   `sage_attn` is CONTEXT scope:
//     third_party/stable-diffusion.cpp/src/api/options.cpp:325
//     (`ctx.boolean("sage_attn", ...)`). The library can re-make an IDLE context's model
//     options (third_party/stable-diffusion.cpp/src/api/api.cpp:132, whose :115
//     try_locks engine.mutex and answers SD_STATUS_BUSY at :117 while a job runs), but
//     the iea_* seam this server stands behind exposes no such door: engine_api.h's only
//     options channel is iea_load's opts_json (engine_api.h:137), read at context
//     creation. Here, therefore, it is fixed at open and a flip is refused in words.
//   `cpu` is placement, CONTEXT scope. The library has no literal `cpu` key at all:
//     placement is `backend` (third_party/stable-diffusion.cpp/src/api/options.cpp:346),
//     `params_backend` (:360) and `n_threads` (:358) — all Context scope — and a
//     placement/threading change invalidates what the context already cached. Fixed at
//     open, like sage_attn.
inline constexpr std::array<const char*, 2> kContextSwitchKeys = {"sage_attn", "cpu"};

bool switch_is_context_scoped(std::string_view key) {
  for (const char* k : kContextSwitchKeys) {
    if (key == k)
      return true;
  }
  return false;
}

// The standing value of one switch. A switch the page never set stands false — the same
// default every prefs door answers with — so what a run inherits and what the page is
// told are one fact.
inline bool switch_stands(const std::map<std::string, bool>& switches, const char* key) {
  const auto it = switches.find(key);
  return it != switches.end() && it->second;
}

// The LOAD-scope switches a resident context was made under that differ from what the
// page leaves standing now, as words naming the value the context WAS made with
// ("sage_attn down"). An EMPTY vector means the resident context can honour the standing
// set — which includes every case where only `tiling` moved, because tiling is not in the
// projection at all. std::nullopt means the record beside the handle is not the object
// this file composes: a record this server cannot read is treated as "cannot honour",
// never as "matches" (core/honesty.hpp — an unobserved fact is not a passing one).
std::optional<std::vector<std::string>> context_switch_conflicts(
    const std::string& recorded_opts, const std::map<std::string, bool>& standing) {
  fleet::Json::ParseErr pe;
  const std::optional<Json> recorded = Json::parse(recorded_opts, &pe);
  if (!recorded.has_value() || !recorded->is_object())
    return std::nullopt;
  std::vector<std::string> differs;
  for (const char* key : kPageSwitchKeys) {
    if (!switch_is_context_scoped(key))
      continue;
    const Json* v = recorded->find(key);
    const bool made = v != nullptr && v->is_bool() && v->as_bool();
    if (made != switch_stands(standing, key))
      differs.push_back(std::string(key) + (made ? " up" : " down"));
  }
  return differs;
}

// The three switches the page left standing, composed as the engine's load
// options (SPEC.md:431-436, run-inherits-page-switch; the channel is iea_load's
// opts_json, engine_api.h:134-138). The WHOLE set is handed over even though the
// scopes differ (kContextSwitchKeys above): the run's inheritance is one fact, and an
// engine that reads generation scope from the same object is the point.
// The caller holds the Store mutex: switches_ is read here, never written.
std::string switches_opts_json(const std::map<std::string, bool>& switches) {
  std::vector<Json::Pair> members;
  for (const char* key : kPageSwitchKeys) {
    members.push_back({key, Json::make_bool(switch_stands(switches, key))});
  }
  return Json::make_object(std::move(members)).dump();
}

// Release one resident model back to the engine and re-derive its card. The caller holds
// the Store's mutex. It is a free function rather than a Store member because the header
// is the contract and this bookkeeping is the .cpp's own (imagesvc.hpp:297-298); the
// handle is dropped from the table first so a second release of the same id is a no-op.
void release_locked(Engine& engine, const Store::Paths& paths, std::vector<ModelCard>& cards,
                    StoreResidency& res, const std::string& id) {
  const auto hit = res.handles.find(id);
  if (hit == res.handles.end())
    return;
  void* h = hit->second;
  res.handles.erase(hit);
  res.load_opts.erase(id);
  res.lru.erase(std::find(res.lru.begin(), res.lru.end(), id));
  engine.unload(h);
  for (ModelCard& c : cards) {
    if (c.id != id)
      continue;
    std::error_code ec;
    const bool present = std::filesystem::is_regular_file(paths.weights / c.file, ec);
    recompute_holds(c, /*resident=*/false, present);
    c.vram_mib = 0;
    c.since = iso_at(now_epoch());
    break;
  }
}

} // anonymous namespace

Engine::~Engine() { close(); }

void Engine::close() {
  if (impl_ == nullptr)
    return;
  // Free no library that still carries a model. Drain every outstanding handle
  // first (engine_api.h:44 "a handle is valid until the matching iea_unload"), then
  // close the library through the one guarded loader block.
  if (impl_->unload != nullptr) {
    UnloadFn* fn = reinterpret_cast<UnloadFn*>(impl_->unload);
    for (void* h : impl_->handles)
      fn(h);
  }
  impl_->handles.clear();
  if (impl_->lib != nullptr)
    close_lib(impl_->lib);
  delete impl_;
  impl_ = nullptr;
  ok_ = false;
  why_ = "the image engine library was closed on request";
}

fleet::Result Engine::open(const std::filesystem::path& library, std::string& why) {
  // Release any previous engine before standing a new one, so reopening never
  // frees the first library without unloading its models.
  if (impl_ != nullptr)
    close();
  // Absence is a normal state, not a failure of the server's start
  // (imagesvc.hpp:165-167): why_not() carries the sentence the page needs. The
  // platform calls are the single guarded loader region (open_lib/find_sym above),
  // so this body carries no #ifdef of its own.
  void* lib = open_lib(library);
  if (lib == nullptr) {
    why_ = "no image engine library stands beside this server (asked for \"" + library.string() +
           "\")";
    impl_ = nullptr;
    ok_ = false;
    why = why_;
    return fleet::Result::success();
  }
  // iea_abi is the FIRST lookup (engine_api.h:42); the rest are resolved in the
  // same one pass over the name table (resolve_symbols above).
  const Resolved syms = resolve_symbols(lib);
  if (syms.abi == nullptr) {
    why_ = "the image engine library at \"" + library.string() +
           "\" answers no iea_abi, so nothing in it is called";
    impl_ = new Impl{};
    impl_->lib = lib;
    ok_ = false;
    why = why_;
    return fleet::Result::success();
  }
  impl_ = new Impl{};
  impl_->lib = lib;
  impl_->can_open = syms.can_open;
  impl_->device_count = syms.device_count;
  impl_->device_at = syms.device_at;
  impl_->quant_count = syms.quant_count;
  impl_->quant_at = syms.quant_at;
  impl_->load = syms.load;
  impl_->unload = syms.unload;
  impl_->loaded_info = syms.loaded_info;
  impl_->generate = syms.generate;
  impl_->cancel = syms.cancel;
  impl_->last_error = syms.last_error;
  const AbiFn* ask = reinterpret_cast<const AbiFn*>(syms.abi);
  const std::int32_t got = ask();
  impl_->abi = got;
  if (got != IMAGE_ENGINE_ABI) {
    // Both numbers are said out loud (engine_api.h:58-61), never a silent mismatch.
    why_ = "the image engine library answers iea_abi = " + std::to_string(got) +
           "; this server was built for " + std::to_string(IMAGE_ENGINE_ABI);
    ok_ = false;
    why = why_;
    return fleet::Result::success();
  }
  ok_ = true;
  why_.clear();
  return fleet::Result::success();
}

// --- the ABI-bearing calls --------------------------------------------------
// Each mirrors engine_api.h one-for-one. Every one is SAFE with no engine
// standing (imagesvc.hpp:186-189): the answer is false/zero and, where the method
// carries an err, that err is the not-standing sentence — no handler has to branch
// on stands() first. Where an engine stands but was built without a particular
// symbol, that too is refused in words and never attempted.

bool Engine::can_open(const std::string& gguf_path, std::string& err) const {
  if (!stands()) {
    err = why_not();
    return false;
  }
  if (impl_->can_open == nullptr) {
    err = "the standing image engine exports no iea_can_open, so its word on \"" + gguf_path +
          "\" cannot be asked";
    return false;
  }
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  const std::int32_t rc =
      reinterpret_cast<CanOpenFn*>(impl_->can_open)(gguf_path.c_str(), ebuf, sizeof ebuf);
  if (rc != 0) {
    err = err_from(impl_, ebuf);
    return false;
  }
  return true;
}

int Engine::device_count() const {
  if (!stands() || impl_->device_count == nullptr)
    return 0;
  return static_cast<int>(reinterpret_cast<DeviceCountFn*>(impl_->device_count)());
}

bool Engine::device_at(std::int32_t index, iea_device& out, std::string& err) const {
  if (!stands()) {
    err = why_not();
    return false;
  }
  if (impl_->device_at == nullptr) {
    err = "the standing image engine exports no iea_device_at";
    return false;
  }
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  const std::int32_t rc =
      reinterpret_cast<DeviceAtFn*>(impl_->device_at)(index, &out, ebuf, sizeof ebuf);
  if (rc != 0) {
    err = err_from(impl_, ebuf);
    return false;
  }
  return true;
}

int Engine::quant_count(const std::string& gguf_path) const {
  if (!stands() || impl_->quant_count == nullptr)
    return 0;
  return static_cast<int>(reinterpret_cast<QuantCountFn*>(impl_->quant_count)(gguf_path.c_str()));
}

bool Engine::quant_at(const std::string& gguf_path, std::int32_t index, iea_quant& out,
                      std::string& err) const {
  if (!stands()) {
    err = why_not();
    return false;
  }
  if (impl_->quant_at == nullptr) {
    err = "the standing image engine exports no iea_quant_at";
    return false;
  }
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  const std::int32_t rc = reinterpret_cast<QuantAtFn*>(impl_->quant_at)(gguf_path.c_str(), index,
                                                                        &out, ebuf, sizeof ebuf);
  if (rc != 0) {
    err = err_from(impl_, ebuf);
    return false;
  }
  return true;
}

bool Engine::load(const std::string& gguf_path, const char* quant, const std::string& opts_json,
                  void** handle_out, std::string& err) {
  if (!stands()) {
    err = why_not();
    if (handle_out)
      *handle_out = nullptr;
    return false;
  }
  if (impl_->load == nullptr) {
    err = "the standing image engine exports no iea_load, so no model can be made resident";
    if (handle_out)
      *handle_out = nullptr;
    return false;
  }
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  void* h = reinterpret_cast<LoadFn*>(impl_->load)(gguf_path.c_str(), quant, opts_json.c_str(),
                                                   ebuf, sizeof ebuf);
  if (h == nullptr) {
    err = err_from(impl_, ebuf);
    if (handle_out)
      *handle_out = nullptr;
    return false;
  }
  impl_->handles.push_back(h);
  if (handle_out)
    *handle_out = h;
  return true;
}

void Engine::unload(void* handle) {
  // Safe with no engine standing (imagesvc.hpp:186-189): with nothing standing there is
  // nothing of ours resident to release, so a no-op is the whole answer — the same law
  // cancel() above honours. This is the guard unload was missing; without it the
  // impl_->handles dereference below is a wild read after close() sets impl_ to nullptr
  // (close() drains through the raw symbol, not through here, so nothing calls unload on
  // a null impl_ legitimately — but a door, or ~Store after a close, must never crash).
  // Like cancel(), unload returns void with no err out-param, so its not-standing answer
  // is a safe return, not a sentence in words: there is no failure to name, nothing to do.
  if (!stands())
    return;
  if (handle == nullptr)
    return;
  // Only free what this engine handed out and still tracks — so a double unload,
  // or one against an engine that already closed, is a no-op, never a wild iea_unload.
  const auto it = std::find(impl_->handles.begin(), impl_->handles.end(), handle);
  if (it == impl_->handles.end())
    return;
  impl_->handles.erase(it);
  if (impl_->unload != nullptr)
    reinterpret_cast<UnloadFn*>(impl_->unload)(handle);
}

bool Engine::loaded_info(void* handle, std::string& file_out, std::string& quant_out,
                         std::int64_t& resident_mib, std::string& err) const {
  if (!stands()) {
    err = why_not();
    return false;
  }
  if (impl_->loaded_info == nullptr) {
    err = "the standing image engine exports no iea_loaded_info";
    return false;
  }
  char file[kFileOutBytes] = {0};
  char quant[kQuantOutBytes] = {0};
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  std::int64_t mib = 0;
  const std::int32_t rc = reinterpret_cast<LoadedInfoFn*>(impl_->loaded_info)(
      handle, file, sizeof file, quant, sizeof quant, &mib, ebuf, sizeof ebuf);
  if (rc != 0) {
    err = err_from(impl_, ebuf);
    return false;
  }
  file_out.assign(file);
  quant_out.assign(quant);
  resident_mib = mib;
  return true;
}

bool Engine::generate(void* handle, iea_kind kind, const std::string& prompt,
                      const std::string& negative, const char* reference_path, std::int32_t width,
                      std::int32_t height, std::int32_t steps, float guidance, std::int64_t seed,
                      const std::string& out_path, iea_progress_fn progress, void* user,
                      std::string& err) {
  if (!stands()) {
    err = why_not();
    return false;
  }
  if (impl_->generate == nullptr) {
    err = "the standing image engine exports no iea_generate, so nothing can be drawn";
    return false;
  }
  char ebuf[IMAGE_ENGINE_ERR_BYTES] = {0};
  const std::int32_t rc = reinterpret_cast<GenerateFn*>(impl_->generate)(
      handle, kind, prompt.c_str(), negative.c_str(), reference_path, width, height, steps,
      guidance, seed, out_path.c_str(), progress, user, ebuf, sizeof ebuf);
  if (rc != 0) {
    err = err_from(impl_, ebuf);
    return false;
  }
  return true;
}

void Engine::cancel(void* handle) {
  // Cooperative (engine_api.h:164-166): returns at once; the in-flight iea_generate
  // unwinds and its own nonzero return is what will decide the job's final state.
  if (!stands() || handle == nullptr || impl_->cancel == nullptr)
    return;
  reinterpret_cast<CancelFn*>(impl_->cancel)(handle);
}

// ---------------------------------------------------------------------------
// The doors. The table IS the surface: imagesvc.hpp:93-94 says adding a door means
// adding it here, to register_doors(), and to the door test — all three.
// ---------------------------------------------------------------------------
static const std::vector<DoorSpec> k_doors = {
    {"/api/image/models", "GET", "the card table"},
    {"/api/image/model/select", "POST", "mark a card in use"},
    {"/api/image/model/load", "POST", "bring one card into memory"},
    {"/api/image/model/unload", "POST", "return one card's memory"},
    {"/api/image/generate", "POST", "start a run"},
    {"/api/image/jobs", "GET", "the queue, newest first"},
    {"/api/image/job/cancel", "POST", "cancel a run at its next step boundary"},
    {"/api/image/gallery", "GET", "kept renders, newest first"},
    {"/api/image/gallery/delete", "POST", "remove records and files"},
    {"/api/image/refs", "GET", "uploaded references"},
    {"/api/image/ref/delete", "POST", "remove one reference"},
    {"/api/image/prefs", "GET", "the machine-local choices"},
    {"/api/image/prefs", "POST", "keep the machine-local choices"},
    {"/api/image/file", "GET", "the bytes of one file, under the traversal law"},
    {"/api/image/file/stat", "GET", "one file's size and change-token, no bytes"},
    {"/api/image/residency", "GET", "what is resident and the release order"},
    // The same trade under the names the pages ask for (web/app.js, web/voice.js):
    // the doors the restored UI calls, answering the documents it reads.
    {"/api/models", "GET", "the card table under the page's own name"},
    {"/api/gallery", "GET", "kept renders, paged, under the page's own name"},
    {"/api/refs", "GET", "kept references under the page's own name"},
    {"/api/refs", "POST", "promote one kept render into a reference"},
    {"/api/prefs", "GET", "the machine's choices under the page's own name"},
    {"/api/prefs", "POST", "keep the machine's choices under the page's own name"},
    {"/api/timings", "GET", "the measured costs this machine has"},
    {"/api/unload", "POST", "free one card's memory under the page's own name"},
    {"/api/generate", "POST", "start one run under the page's own name"},
    {"/api/jobs/", "GET", "one job record, its cancel and its events, under the page's own name"},
    {"/api/gallery/", "GET", "one kept record under the page's own name"},
    {"/api/gallery/", "DELETE", "remove one kept record under the page's own name"},
    {"/api/refs/", "DELETE", "remove one reference under the page's own name"},
};

const std::vector<DoorSpec>& doors() { return k_doors; }

// ---------------------------------------------------------------------------
// Store.
// ---------------------------------------------------------------------------
Store::Store(Paths paths, Engine& engine) : paths_(std::move(paths)), engine_(engine) {
  // Fresh residency for this Store at this address. Single-threaded during
  // construction; it REPLACES any row an earlier Store left here (address reuse),
  // so a new Store can never inherit a dead one's live handles.
  StoreResidency& res = store_residency(this);
  // The cards ARE the weights directory (imagesvc.hpp:106-118: id, name, file, and
  // `holds` from the file check plus what the engine says is resident). A just-built
  // Store has loaded nothing, so no card is resident: every listed file holds "on
  // disk". "not fetched" appears at load when a named card's file is gone; "in
  // memory" only after a successful iea_load. holds is set ONLY via recompute_holds.
  std::vector<DirEntry> rows;
  std::string why;
  if (!scan_dir(paths_.weights, rows, why)) {
    // A failed read is said out loud; an empty table alone would be the other claim
    // ("tracked, and nothing is resident"), and the two must not be confused. The
    // repo's logging law is stderr only.
    std::fprintf(stderr, "imagesvc: the weights directory read failed: %s\n", why.c_str());
  }
  sort_by_name(rows);
  for (const DirEntry& e : rows) {
    ModelCard c;
    c.id = e.name;   // a stable, machine-chosen id; the file name is all this machine knows
    c.name = e.name; // no GGUF metadata reader exists here, so the card wears the file name
    c.file = e.name;
    c.quant = "as shipped"; // the file's own form; no requantisation
    recompute_holds(c, /*resident=*/false, /*file_present=*/true); // listed -> on disk
    // `since` is the last-write time only when the OS gave one. Omitted, never a
    // 1970 default nor an empty-but-typed stamp, when the stat refused (G17,
    // imagesvc.hpp:118). An unreadable entry is still listed (still a card) but its
    // unread fact is recorded so /models can say so rather than imply a clean stat.
    if (e.mtime_known)
      c.since = iso_at(e.mtime_epoch);
    if (e.unreadable)
      res.unreadable[c.id] = e.why_unreadable;
    cards_.push_back(std::move(c));
  }
  // The prefs are machine-local and persisted (imagesvc.hpp:77-78), so the in-use
  // card is re-applied when the store is built again.
  std::ifstream in(paths_.prefs.string(), std::ios::binary);
  if (in) {
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    fleet::Json::ParseErr pe;
    const std::optional<Json> parsed = Json::parse(text, &pe);
    if (parsed.has_value() && parsed->is_object()) {
      if (const Json* id = parsed->find("in_use"); id != nullptr && id->is_string()) {
        for (ModelCard& c : cards_)
          c.in_use = (c.id == id->as_string());
      }
      for (const char* key : kPageSwitchKeys) {
        if (const Json* v = parsed->find(key); v != nullptr && v->is_bool()) {
          switches_[key] = v->as_bool();
        }
      }
    }
  }
  if (paths_.timings.empty()) {
    paths_.timings = paths_.prefs.parent_path() / "timings.json";
  }
}

Store::~Store() {
  // Release residency before the Engine& can outlive this Store (imagesvc.hpp:247-251).
  // engine_.unload is self-guarding (only frees handles it still tracks), so this is
  // safe whether or not each model was already unloaded by an explicit door.
  std::lock_guard<std::mutex> lk(mu_);
  StoreResidency& res = store_residency_ref(this);
  for (auto& kv : res.handles)
    engine_.unload(kv.second);
  res.handles.clear();
  res.lru.clear();
  res.params.clear();
  res.busy_card.clear();
  // The residency boundary, stated once so it is never re-litigated: erase-during-
  // generate is UB for the WHOLE Store, not only for res.active.prog_mu — the engine's
  // C callback reaches this row by reference, and ~Store clears prog_mu with it. The
  // guard is the pre-existing join-before-destroy line the whole Store already rests on:
  // run() is the sole generate caller, and the register_doors owner calls stop() (sets
  // stop_, seen at the top of every run() pass) and JOINS the worker thread BEFORE this
  // destructor can run — exactly the ordering mu_, jobs_ and cards_ depend on. So no
  // generate is in flight here, progress_thunk cannot be mid-call on a dead mutex, and
  // this erase is safe for the same reason ~Store is safe at all. (imagesvc.hpp:247-251.)
  store_erase_residency(this);
}

namespace {

// `since` (a full ISO-8601 stamp, imagesvc.hpp:130) is OMITTED when the OS never
// gave a mtime — an empty string here would be a G17-break dressed as a timestamp.
// `unreadable`, when set, carries the OS's own sentence for the fact it refused, so
// the card shows the entry with its unread fact unobserved rather than as a clean stat.
Json card_json(const ModelCard& c, const std::string& why_not, const std::string& unreadable) {
  std::vector<Json::Pair> m;
  m.push_back({"id", Json::make_string(c.id)});
  m.push_back({"name", Json::make_string(c.name)});
  m.push_back({"file", Json::make_string(c.file)});
  m.push_back({"quant", Json::make_string(c.quant)});
  std::vector<Json> qs;
  for (const std::string& q : c.quants)
    qs.push_back(Json::make_string(q));
  m.push_back({"quants", Json::make_array(std::move(qs))});
  m.push_back({"holds", Json::make_string(c.holds)});
  m.push_back({"in_use", Json::make_bool(c.in_use)});
  m.push_back({"vram_mib", Json::make_int(c.vram_mib)});
  if (!c.since.empty())
    m.push_back({"since", Json::make_string(c.since)});
  if (!why_not.empty()) {
    m.push_back({"why_not", Json::make_string(why_not)});
  }
  if (!unreadable.empty()) {
    m.push_back({"unreadable", Json::make_string(unreadable)});
  }
  return Json::make_object(std::move(m));
}

} // anonymous namespace

Json Store::cards() {
  std::lock_guard<std::mutex> lk(mu_);
  const std::string why_not = engine_.stands() ? std::string() : engine_.why_not();
  const StoreResidency& res = store_residency_ref(this);
  std::vector<ModelCard> out = cards_;
  std::stable_sort(out.begin(), out.end(), [](const ModelCard& a, const ModelCard& b) {
    if (a.in_use != b.in_use)
      return a.in_use;
    return a.name < b.name;
  });
  std::vector<Json> rows;
  for (const ModelCard& c : out) {
    const auto it = res.unreadable.find(c.id);
    rows.push_back(card_json(c, why_not, it == res.unreadable.end() ? std::string() : it->second));
  }
  return Json::make_array(std::move(rows));
}

Json Store::residency_json() {
  std::lock_guard<std::mutex> lk(mu_);
  // resident and the release order come from the residency table — the single truth
  // of what stands (imagesvc.hpp:128-130: LRU-first, a LAW not a hint). Emitting an
  // empty lru_order while counting a resident model is the false claim the audit named.
  const StoreResidency& res = store_residency_ref(this);
  std::vector<Json> lru;
  for (const std::string& id : res.lru)
    lru.push_back(Json::make_string(id));
  // The window the engine states cannot be asked through the header's Engine
  // surface, so 0 is stated and means exactly what imagesvc.hpp:121-124 says it
  // means: the engine stated none, and this server holds one model at a time.
  std::vector<Json::Pair> m;
  m.push_back({"window_max", Json::make_int(0)});
  // window_stated:false is the honesty-as-schema upgrade. Without it, {window_max:0, resident:N}
  // invites a reader to compute "N/0 slots" — a claim this server never made. This boolean says
  // plainly that 0 is "the engine stated none," not a capacity of zero. If a future engine DOES
  // state a window, this flips true and window_max becomes real: a decision, not a silent read.
  m.push_back({"window_stated", Json::make_bool(false)});
  m.push_back({"resident", Json::make_int(static_cast<std::int64_t>(res.handles.size()))});
  m.push_back({"lru_order", Json::make_array(std::move(lru))});
  return Json::make_object(std::move(m));
}

Json Store::jobs_json() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<Job> out = jobs_;
  std::stable_sort(out.begin(), out.end(),
                   [](const Job& a, const Job& b) { return a.seq > b.seq; });
  // The engine's live word for the ONE running job is merged in from the residency
  // table (percent/stage/seq live there, not in Job, because iea_progress_fn can only
  // reach file-scope names). Read once, under the record's own mutex (a leaf: it is
  // never held while acquiring mu_, so no ordering cycle). A job that is not running
  // matches no active id, so its percent/stage/seq never move (the standing law).
  // The const here was the whole bug (build-05 :889): `res` arrived as `const
  // StoreResidency&`, so `res.active.prog_mu` was a const mutex and lock_guard refused
  // to bind it ("discards qualifiers"). The offending const lived on this BINDING, not
  // on the member or the method — so the honest repair is to drop it HERE (a lock
  // reached by a const path is the trap: a lock is never logically const).
  StoreResidency& res = store_residency_ref(this);
  bool aon = false;
  std::string aid;
  std::int32_t apct = 0;
  std::string astage;
  std::int64_t aseq = 0;
  {
    std::lock_guard<std::mutex> pl(res.active.prog_mu);
    aon = res.active.on;
    aid = res.active.job_id;
    apct = res.active.percent;
    astage = res.active.stage;
    aseq = res.active.seq;
  }
  std::vector<Json> rows;
  for (const Job& j : out) {
    std::int32_t pct = j.percent;
    std::string stage = j.stage;
    std::int64_t seq = j.seq; // signed: the seq counter is int64 and read via as_int64
    if (aon && aid == j.id) {
      pct = apct;
      stage = astage;
      seq = aseq;
    }
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(j.id)});
    m.push_back({"model_id", Json::make_string(j.model_id)});
    m.push_back({"kind", Json::make_string(j.kind)});
    m.push_back({"state", Json::make_string(j.state)});
    m.push_back({"percent", Json::make_int(pct)});
    m.push_back({"stage", Json::make_string(stage)});
    m.push_back({"output", Json::make_string(j.output)});
    m.push_back({"error", Json::make_string(j.error)});
    m.push_back({"seq", Json::make_int(seq)}); // int64-kind: matches as_int64 readers
    m.push_back({"created", Json::make_string(j.created)});
    rows.push_back(Json::make_object(std::move(m)));
  }
  return Json::make_array(std::move(rows));
}

std::string Store::queued_negative(const std::string& job_id) {
  std::lock_guard<std::mutex> lk(mu_);
  // The run's params stand beside the job until the worker takes them
  // (enqueue stores them in the residency row; run() erases the row when it
  // takes the job); the queue's answer to "what did this run ask to leave
  // out" is that row's negative, or empty when no row stands under the id.
  const StoreResidency& res = store_residency_ref(this);
  const auto it = res.params.find(job_id);
  return it == res.params.end() ? std::string() : it->second.negative;
}

Json Store::gallery_json(std::int64_t before, std::int32_t page) {
  std::vector<Json> items;
  std::int64_t total = 0;
  std::string why;
  gallery_rows(before, page, 0, &items, &total, &why);
  if (!why.empty()) {
    std::vector<Json::Pair> m;
    m.push_back({"error", Json::make_string(why)});
    return Json::make_object(std::move(m));
  }
  return Json::make_array(std::move(items));
}

void Store::gallery_rows(std::int64_t before, std::int32_t page, std::int32_t offset,
                         std::vector<Json>* items, std::int64_t* total, std::string* why) {
  std::vector<DirEntry> rows;
  if (!scan_dir(paths_.outputs, rows, *why))
    return;
  std::stable_sort(rows.begin(), rows.end(), [](const DirEntry& a, const DirEntry& b) {
    return a.mtime_epoch > b.mtime_epoch;
  });
  *total = static_cast<std::int64_t>(rows.size());
  const std::int32_t want = page <= 0 ? 20 : page;
  std::int32_t taken = 0;
  std::int32_t skipped = 0;
  for (const DirEntry& e : rows) {
    if (before != 0 && e.mtime_epoch >= before)
      continue;
    if (skipped < offset) {
      ++skipped;
      continue;
    }
    if (taken >= want)
      break;
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(e.name)});
    m.push_back({"file", Json::make_string(e.name)});
    if (e.bytes_known)
      m.push_back({"bytes", Json::make_uint(static_cast<std::uint64_t>(e.bytes))});
    if (e.mtime_known)
      m.push_back({"created", Json::make_string(iso_at(e.mtime_epoch))});
    if (e.unreadable)
      m.push_back({"unreadable", Json::make_string(e.why_unreadable)});
    items->push_back(Json::make_object(std::move(m)));
    ++taken;
  }
}

Json Store::refs_json() {
  std::vector<DirEntry> rows;
  std::string why;
  // An absent room is an empty room, not a failed read: nothing has been kept
  // yet, and the page's refs pane states emptiness, never an error object.
  // A directory that stands but cannot be read is still the scan_dir refusal.
  std::error_code ec;
  const bool stands = std::filesystem::exists(paths_.refs, ec);
  if (!ec && !stands)
    return Json::make_array(std::vector<Json>{});
  if (!scan_dir(paths_.refs, rows, why)) {
    std::vector<Json::Pair> m;
    m.push_back({"error", Json::make_string(why)});
    return Json::make_object(std::move(m));
  }
  std::vector<Json> items;
  for (const DirEntry& e : rows) {
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(e.name)});
    m.push_back({"file", Json::make_string(e.name)});
    if (e.bytes_known)
      m.push_back({"bytes", Json::make_uint(static_cast<std::uint64_t>(e.bytes))});
    if (e.mtime_known)
      m.push_back({"since", Json::make_string(iso_at(e.mtime_epoch))});
    if (e.unreadable)
      m.push_back({"unreadable", Json::make_string(e.why_unreadable)});
    items.push_back(Json::make_object(std::move(m)));
  }
  return Json::make_array(std::move(items));
}

Json Store::prefs_json() {
  std::lock_guard<std::mutex> lk(mu_);
  std::string in_use;
  for (const ModelCard& c : cards_) {
    if (c.in_use)
      in_use = c.id;
  }
  std::vector<Json::Pair> m;
  m.push_back({"in_use", Json::make_string(in_use)});
  // window_max is an engine fact, always present and always 0 (imagesvc.hpp:125-126: 0 when
  // the engine states none; this server holds one at a time). It is never a stored preference —
  // set_prefs refuses a POST that names it. The key stays present so the page's "engine states
  // none" branch has something stable to read.
  m.push_back({"window_max", Json::make_int(0)});
  return Json::make_object(std::move(m));
}

fleet::Result Store::select(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  for (ModelCard& c : cards_) {
    if (c.id != id)
      continue;
    // The law the header keeps verbatim (imagesvc.hpp:60-63): a click marks a card
    // and reads no weights, starts no download, asks for no memory.
    for (ModelCard& other : cards_)
      other.in_use = false;
    c.in_use = true;
    return fleet::Result::success();
  }
  return fleet::Result::fail(fleet::Code::BadArgs, "no card is named \"" + id + "\"",
                             "read /api/image/models and pick one of the ids there");
}

fleet::Result Store::load(const std::string& id, const std::optional<std::string>& quant) {
  std::lock_guard<std::mutex> lk(mu_);
  const auto t_load0 = std::chrono::steady_clock::now();
  ModelCard* found = nullptr;
  for (ModelCard& c : cards_) {
    if (c.id == id) {
      found = &c;
      break;
    }
  }
  if (found == nullptr) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no card is named \"" + id + "\"",
                               "read /api/image/models first");
  }
  StoreResidency& res = store_residency_ref(this);
  // run-inherits-page-switch (SPEC.md:431-436): the load options are composed from
  // the switches the page left standing — never "{}". The run-build path (enqueue)
  // reads the same standing set and refuses a run the resident context cannot
  // honour, so a load and a run built under one standing always answer with one
  // option set.
  const std::string opts = switches_opts_json(switches_);
  // The file's presence is the server's own fact, checked before the engine is asked
  // anything (imagesvc.hpp:112-118). Its native path is what the engine speaks
  // (engine_api.h:118 "paths are the NATIVE form the server already uses").
  std::error_code ex;
  const std::filesystem::path file = paths_.weights / found->file;
  const std::string gguf = file.string();
  if (!std::filesystem::is_regular_file(file, ex)) {
    recompute_holds(*found, /*resident=*/false, /*file_present=*/false);
    return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                               "the weights file \"" + found->file + "\" is not on disk here",
                               "fetch it into the weights directory, then load again");
  }
  // Already resident? Re-affirm it (refresh vram/quant, move to most-recently-used)
  // rather than loading a second copy — the engine runs one instance per handle.
  // Whether the resident context was made under the switches standing NOW is not
  // this door's question: the load options are recorded beside the handle
  // (res.load_opts), and the run-build path (enqueue) refuses a run the resident
  // context cannot honour (SPEC.md:431-436) — honourably, only for the LOAD-scope
  // ones (kContextSwitchKeys): a generation-scope switch such as `tiling` rides the
  // run and needs no reload. Re-making a context here would be the reload the
  // standing switches do not need — for the load-scope ones the cure is this door's
  // own unload+load, never a steer after the fact.
  if (res.handles.count(id) != 0) {
    touch_lru(res, id);
    std::string file_out, quant_out, e2;
    std::int64_t mib = 0;
    if (engine_.loaded_info(res.handles[id], file_out, quant_out, mib, e2)) {
      found->vram_mib = mib;
      found->quant = quant_out.empty() ? "as shipped" : quant_out;
    }
    recompute_holds(*found, /*resident=*/true, /*file_present=*/true);
    return fleet::Result::success();
  }

  // can_open FIRST: safetensors, gguf and ckpt open by name; any other container
  // is refused by name (engine_api.h:107-111), before anything is resident. With
  // no engine standing, can_open answers false and its err is the not-standing
  // sentence — so this is the refusal a caller sees, and it is never BadArgs.
  std::string cerr;
  if (!engine_.can_open(gguf, cerr)) {
    recompute_holds(*found, /*resident=*/false, /*file_present=*/true);
    return fleet::Result::fail(fleet::Code::CapabilityUnavailable, cerr,
                               "a path the engine cannot honour is refused before anything is "
                               "resident; the doors all answer without an engine");
  }

  // Rebuild the card's quant dropdown FROM THE ENGINE for this exact file, keeping
  // only what it can run right now (engine_api.h:96-97: supported == 0 is a name it
  // recognises but will not run here). This is the list the /load caller must pick from.
  found->quants.clear();
  const int qn = engine_.quant_count(gguf);
  for (int i = 0; i < qn; ++i) {
    iea_quant q{};
    std::string e3;
    if (!engine_.quant_at(gguf, i, q, e3))
      break;
    if (q.supported != 0)
      found->quants.push_back(cstr(q.name, sizeof q.name));
  }

  // The quant asked for must be one the engine just said it can run, or "as shipped"
  // / absent = native (the null the header names). NULL stays NULL — no word invented.
  const bool native = !quant.has_value() || *quant == "as shipped";
  std::string qword;
  if (!native) {
    bool allowed = false;
    for (const std::string& q : found->quants) {
      if (q == *quant) {
        allowed = true;
        break;
      }
    }
    if (!allowed) {
      recompute_holds(*found, /*resident=*/false, /*file_present=*/true);
      return fleet::Result::fail(
          fleet::Code::BadArgs,
          "the quant \"" + *quant + "\" is not one the engine can run for this file",
          "use one of the names in the card's quants, or omit quant for the file's own form");
    }
    qword = *quant;
  }

  // The residency window. The engine states none, so this server holds ONE model at a
  // time (imagesvc.hpp:121-124). Full window releases the LEAST-RECENTLY-USED IDLE
  // model — never the in-use card, never one with a job drawing on it. If nothing idle
  // can leave, the refusal names the window rather than dropping a model the page is using.
  if (!res.handles.empty()) {
    std::string victim;
    for (const std::string& rid : res.lru) {
      if (rid == id)
        continue;
      bool in_use = false;
      for (const ModelCard& c : cards_) {
        if (c.id == rid && c.in_use) {
          in_use = true;
          break;
        }
      }
      if (in_use || rid == res.busy_card)
        continue;
      victim = rid;
      break;
    }
    if (victim.empty()) {
      recompute_holds(*found, /*resident=*/false, /*file_present=*/true);
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "the residency window (this server holds one model at a time; the engine states no wider "
          "window) is full, and every resident model is either in use or has a job drawing on it",
          "unload the model in use, or wait for the running job to end, then load again");
    }
    release_locked(engine_, paths_, cards_, res, victim);
  }

  // Make it resident. quant is NULL for native, never the words "as shipped".
  void* handle = nullptr;
  std::string lerr;
  if (!engine_.load(gguf, native ? nullptr : qword.c_str(), opts, &handle, lerr)) {
    recompute_holds(*found, /*resident=*/false, /*file_present=*/true);
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable, lerr,
        "the engine refused the load; the card stays \"on disk\" and nothing else changed");
  }
  res.handles[id] = handle;
  res.load_opts[id] = opts; // the options this context was made under: part of its identity
  res.lru.push_back(id); // most-recently-used at the back

  // What stands, as the engine says it (vram from resident_mib; the quant IN USE).
  std::string file_out, quant_out, ierr;
  std::int64_t mib = 0;
  if (engine_.loaded_info(handle, file_out, quant_out, mib, ierr)) {
    found->vram_mib = mib;
    found->quant = quant_out.empty() ? "as shipped" : quant_out;
  }
  recompute_holds(*found, /*resident=*/true, /*file_present=*/true);
  found->since = iso_at(now_epoch()); // the moment the state became evidenced
  const std::int64_t load_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t_load0)
                                   .count();
  std::vector<Json::Pair> load_row;
  load_row.push_back({"model", Json::make_string(id)});
  load_row.push_back({"ms", Json::make_int(load_ms)});
  load_row.push_back({"at", Json::make_string(iso_at(now_epoch()))});
  append_timings_row("loads", Json::make_object(std::move(load_row)));
  return fleet::Result::success();
}

fleet::Result Store::unload(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  ModelCard* found = nullptr;
  for (ModelCard& c : cards_) {
    if (c.id == id) {
      found = &c;
      break;
    }
  }
  if (found == nullptr) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no card is named \"" + id + "\"",
                               "read /api/image/models first");
  }
  StoreResidency& res = store_residency_ref(this);
  if (res.handles.count(id) == 0) {
    // Nothing of ours stands for it. Re-derive holds from the file check anyway, so
    // the card is honest to whatever the door now sees — and say there is no memory.
    std::error_code ec;
    const bool present = std::filesystem::is_regular_file(paths_.weights / found->file, ec);
    recompute_holds(*found, /*resident=*/false, present);
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "nothing is resident for \"" + id +
                                   "\", so there is no memory to return",
                               "the files stay either way; check the card's holds first");
  }
  // A model a job is drawing on now cannot be released out from under it — that is the
  // same "never the one with a job running" law the eviction honours.
  if (res.busy_card == id) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "\"" + id + "\" has a job drawing on it now, so its memory cannot be returned yet",
        "cancel the job, or wait for it to end, then unload");
  }
  release_locked(engine_, paths_, cards_, res, id);
  return fleet::Result::success();
}

fleet::Result Store::enqueue(Json request, std::string& out_job_id) {
  std::lock_guard<std::mutex> lk(mu_);
  if (!request.is_object()) {
    return fleet::Result::fail(
        fleet::Code::BadArgs, "the run body is not an object",
        "send the run as a JSON object: prompt, negative, kind, size, steps, guidance, seed");
  }
  const Json* prompt = request.find("prompt");
  if (prompt == nullptr || !prompt->is_string() || prompt->as_string().empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the run names no prompt",
                               "a run without a prompt is not a run");
  }
  const Json* kind = request.find("kind");
  const std::string k = kind != nullptr && kind->is_string() ? kind->as_string() : "still";
  if (k != "still" && k != "clip") {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the run's kind \"" + k + "\" is neither still nor clip",
                               "kind is one of the two words the surface draws");
  }
  const Json* model = request.find("model");
  if (model == nullptr || !model->is_string()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the run names no model card",
                               "name the card the run should draw with");
  }
  const std::string mid = model->as_string();
  bool known = false;
  for (const ModelCard& c : cards_) {
    if (c.id == mid) {
      known = true;
      break;
    }
  }
  if (!known) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no card is named \"" + mid + "\"",
                               "read /api/image/models first");
  }
  // run-inherits-page-switch (SPEC.md:431-436): the run takes the switches the
  // page left standing. They are read HERE — when the run is built.
  //
  // What invalidates a resident card is the LOAD-scope subset only, and the scopes are
  // the vendored library's, not this server's opinion: see kContextSwitchKeys above with
  // third_party/stable-diffusion.cpp/src/api/options.cpp:325, :346, :360, :470, :472
  // named there. Comparing the WHOLE composed object — which is what this gate did —
  // refused a run for a `tiling`-only flip, and `tiling` is generation scope:
  // third_party/stable-diffusion.cpp/src/api/options.cpp:470 binds the group to
  // `Image | Video` and :472 names `vae_tiling.enabled`. The resident context honours the
  // new value with nothing reloaded, so the refusal was a door turning away work that
  // could have drawn, with words telling the caller to unload a model that needed no
  // unloading.
  // A card that is not resident queues as before — the load door composes from the same
  // standing switches when it is asked.
  StoreResidency& res = store_residency_ref(this);
  if (res.handles.count(mid) != 0) {
    const auto oit = res.load_opts.find(mid);
    const std::optional<std::vector<std::string>> conflicts =
        oit == res.load_opts.end() ? std::nullopt
                                   : context_switch_conflicts(oit->second, switches_);
    if (!conflicts.has_value() || !conflicts->empty()) {
      std::string words = "options this server cannot read back";
      if (conflicts.has_value() && !conflicts->empty()) {
        for (std::size_t i = 0; i < conflicts->size(); ++i) {
          if (i != 0)
            words += i + 1 == conflicts->size() ? " and " : ", ";
          words += (*conflicts)[i];
        }
      }
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "the resident context for \"" + mid + "\" stands with " + words +
              ", which is not the set the page leaves standing, and a load-time switch is "
              "fixed when the context is made",
          "unload the card, load it again under the standing switches, then ask for this run");
    }
  }
  Job j;
  j.seq = next_seq_++; // monotonic per boot (Job::seq, imagesvc.hpp:147)
  j.id = "j" + std::to_string(j.seq);
  j.model_id = mid;
  j.kind = k;
  j.state = "queued";
  j.created = iso_at(now_epoch()); // G17, same producer as every other ts here
  j.request = request.dump();      // kept verbatim for the measured-cost row

  // The engine arguments are NOT fields of Job (imagesvc.hpp:138-149) — they live in
  // the residency table beside the queued job until run() takes them. Absent numbers
  // keep their defaults; the reference, if named, must be a plain name that is on disk.
  RunParams rp;
  rp.prompt = prompt->as_string();
  if (const Json* neg = request.find("negative"); neg != nullptr && neg->is_string()) {
    rp.negative = neg->as_string();
  }
  rp.kind = (k == "clip") ? IEA_KIND_CLIP : IEA_KIND_STILL;
  if (const Json* w = request.find("width"); w != nullptr && w->is_number())
    rp.width = static_cast<std::int32_t>(w->as_int64());
  if (const Json* h = request.find("height"); h != nullptr && h->is_number())
    rp.height = static_cast<std::int32_t>(h->as_int64());
  if (const Json* sz = request.find("size"); sz != nullptr && sz->is_string()) {
    const std::string& s = sz->as_string();
    const std::size_t x = s.find('x');
    if (x != std::string::npos) {
      try {
        rp.width = static_cast<std::int32_t>(std::stoll(s.substr(0, x)));
        rp.height = static_cast<std::int32_t>(std::stoll(s.substr(x + 1)));
      } catch (const std::exception&) { /* leave the defaults; an unparsable size is not a crash */
      }
    }
  }
  if (const Json* st = request.find("steps"); st != nullptr && st->is_number())
    rp.steps = static_cast<std::int32_t>(st->as_int64());
  if (const Json* g = request.find("guidance"); g != nullptr && g->is_number())
    rp.guidance = static_cast<float>(g->as_double());
  if (const Json* sd = request.find("seed"); sd != nullptr && sd->is_number())
    rp.seed = sd->as_int64();

  if (const Json* ref = request.find("reference"); ref != nullptr && ref->is_string()) {
    const std::string rname = ref->as_string();
    std::string why;
    if (!name_is_plain(rname, why)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the reference name \"" + rname + "\" is " + why,
                                 "a reference names one file under /api/image/refs, not a path");
    }
    std::error_code ec;
    const std::filesystem::path rp_path = paths_.refs / rname;
    if (!std::filesystem::is_regular_file(rp_path, ec)) {
      return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                                 "the reference \"" + rname +
                                     "\" is not on disk in the references directory",
                                 "upload it first, or omit reference to draw text-only");
    }
    rp.reference_path = rp_path.string();
  }

  // The server owns the output directory and passes the full target path (engine_api.h:131).
  rp.out_name = j.id + (rp.kind == IEA_KIND_CLIP ? ".mp4" : ".png");
  rp.out_path = (paths_.outputs / rp.out_name).string();

  store_residency_ref(this).params[j.id] = std::move(rp);
  out_job_id = j.id; // capture BEFORE the move: j is moved-from below
  jobs_.push_back(std::move(j));
  return fleet::Result::success();
}

fleet::Result Store::cancel(const std::string& job_id) {
  std::lock_guard<std::mutex> lk(mu_);
  for (Job& j : jobs_) {
    if (j.id != job_id)
      continue;
    if (j.state == "done" || j.state == "failed" || j.state == "cancelled") {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the run \"" + job_id + "\" already ended as " + j.state,
                                 "only a queued or running job can be cancelled");
    }
    if (j.state == "cancelling")
      return fleet::Result::success(); // already asked; idempotent
    StoreResidency& res = store_residency_ref(this);
    if (j.state == "queued") {
      // Never started: no iea_generate is in flight, so there is nothing for the
      // engine to unwind — it lands cancelled now, engine untouched (test e), and its
      // stashed run params (which no worker will ever take) are dropped with it.
      j.state = "cancelled";
      res.params.erase(job_id);
      return fleet::Result::success();
    }
    // Running: cooperative cancel (engine_api.h:164-166). iea_cancel returns at once;
    // the state becomes "cancelling", NOT "cancelled" — the in-flight generate's own
    // nonzero return, seen by run(), is what will finally mark it cancelled.
    const auto hit = res.handles.find(j.model_id);
    engine_.cancel(hit == res.handles.end() ? nullptr : hit->second);
    j.state = "cancelling";
    return fleet::Result::success();
  }
  return fleet::Result::fail(fleet::Code::BadArgs, "no job is named \"" + job_id + "\"",
                             "read /api/image/jobs for the ids this boot issued");
}

fleet::Result Store::delete_outputs(const std::vector<std::string>& ids) {
  for (const std::string& id : ids) {
    std::string why;
    if (!name_is_plain(id, why)) {
      return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + id + "\" is " + why,
                                 "a gallery record names one file, not a path");
    }
    std::error_code ec;
    const std::filesystem::path p = paths_.outputs / id;
    if (!std::filesystem::is_regular_file(p, ec)) {
      if (ec) {
        return fleet::Result::fail(
            fleet::Code::Internal,
            "asking for \"" + id + "\" in the outputs directory: " + ec.message(),
            "the record may still be there; try again after the directory is readable");
      }
      return fleet::Result::fail(
          fleet::Code::CapabilityUnavailable,
          "the name \"" + id + "\" is legal and no such render is on disk here",
          "a legal name with no file is a different fact from an illegal name");
    }
    std::error_code rm;
    std::filesystem::remove(p, rm);
    if (rm) {
      return fleet::Result::fail(fleet::Code::Internal, "removing \"" + id + "\": " + rm.message(),
                                 "the record still names a file the page can show");
    }
  }
  return fleet::Result::success();
}

fleet::Result Store::delete_ref(const std::string& id) {
  std::string why;
  if (!name_is_plain(id, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + id + "\" is " + why,
                               "a reference names one file, not a path");
  }
  std::error_code ec;
  const std::filesystem::path p = paths_.refs / id;
  if (!std::filesystem::is_regular_file(p, ec)) {
    if (ec) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "asking for \"" + id +
                                     "\" in the references directory: " + ec.message(),
                                 "try once the directory is readable");
    }
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "the name \"" + id + "\" is legal and no such reference is on disk here",
        "a legal name with no file is a different fact from an illegal name");
  }
  std::error_code rm;
  std::filesystem::remove(p, rm);
  if (rm) {
    return fleet::Result::fail(fleet::Code::Internal, "removing \"" + id + "\": " + rm.message(),
                               "the reference is still listed by /api/image/refs");
  }
  return fleet::Result::success();
}

fleet::Result Store::set_prefs(const Json& body) {
  if (!body.is_object()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the prefs body is not an object",
                               "send the same shape /api/image/prefs answers");
  }
  std::lock_guard<std::mutex> lk(mu_);
  // window_max is an engine fact, not a preference (imagesvc.hpp:125-126): this server holds
  // one model at a time, so GET always answers it 0 and it is not a user choice. REFUSE a
  // POST that names it — in words — BEFORE applying any other field: a refusal that set
  // in_use first and then silently dropped window_max would be the pretend door reborn.
  if (body.find("window_max") != nullptr) {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "window_max is not a choice this server can keep: it holds one model at a time and "
        "the engine states none",
        "read /api/image/residency for what actually stands; this door keeps only in_use");
  }
  if (const Json* in = body.find("in_use"); in != nullptr) {
    if (!in->is_string()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "in_use is not a card id",
                                 "omit in_use to leave the in-use card alone");
    }
    bool known = false;
    for (const ModelCard& c : cards_) {
      if (c.id == in->as_string()) {
        known = true;
        break;
      }
    }
    if (!known) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "in_use names no card: \"" + in->as_string() + "\"",
                                 "read /api/image/models for the ids this machine knows");
    }
    for (ModelCard& c : cards_)
      c.in_use = (c.id == in->as_string());
  }
  // The page's own switches and its remembered model ride the same door: the page
  // saves them together, so the door keeps them together. A switch that is not a
  // boolean is refused in words, never guessed into true.
  for (const char* key : kPageSwitchKeys) {
    if (const Json* v = body.find(key); v != nullptr) {
      if (!v->is_bool()) {
        return fleet::Result::fail(fleet::Code::BadArgs,
                                   std::string(key) +
                                       " is not a switch: the page sends true or false",
                                   "send the switch as a boolean, or omit it");
      }
      switches_[key] = v->as_bool();
    }
  }
  if (const Json* mdl = body.find("model"); mdl != nullptr) {
    if (!mdl->is_string()) {
      return fleet::Result::fail(fleet::Code::BadArgs, "model is not a card id",
                                 "send the card id the page drew with");
    }
    bool known = false;
    for (const ModelCard& c : cards_) {
      if (c.id == mdl->as_string())
        known = true;
    }
    if (!known) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "model names no card: \"" + mdl->as_string() + "\"",
                                 "read /api/image/models for the ids this machine knows");
    }
    for (ModelCard& c : cards_)
      c.in_use = (c.id == mdl->as_string());
  }
  // Persisted so the page comes back (imagesvc.hpp:81-82): ONLY in_use is kept, because it
  // is the one machine-local choice this server honours. window_max is refused above and is
  // never written — storing a number nothing reads is exactly the pretend door this closes.
  std::string in_use;
  for (const ModelCard& c : cards_) {
    if (c.in_use)
      in_use = c.id;
  }
  std::vector<Json::Pair> want_members;
  want_members.push_back({"in_use", Json::make_string(in_use)});
  for (const char* key : kPageSwitchKeys) {
    want_members.push_back({key, Json::make_bool(switch_stands(switches_, key))});
  }
  const Json want = Json::make_object(std::move(want_members));
  std::error_code ec;
  std::filesystem::create_directories(paths_.prefs.parent_path(), ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "making the directory for \"" + paths_.prefs.string() +
                                   "\": " + ec.message(),
                               "the choices stay in memory for this boot");
  }
  {
    std::ofstream out(paths_.prefs.string(), std::ios::binary);
    if (!out) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "opening the prefs file \"" + paths_.prefs.string() + "\"",
                                 "the choices stay in memory for this boot");
    }
    out << want.dump();
  }
  return fleet::Result::success();
}

void Store::run() {
  // One worker, one job at a time (engine_api.h:44-46: concurrent iea_generate on one
  // handle is not required of an engine, so the server serialises them). A queued job
  // whose model is not resident STAYS queued rather than being marked done by a server
  // that did no work — an unobserved result is never reported (core/honesty.hpp:26-27).
  // The engine call runs with the Store lock RELEASED (imagesvc.hpp:235-236); progress
  // and the final state are written back under it. No SSE: the page polls /api/image/jobs.
  StoreResidency& res = store_residency_ref(this);
  for (;;) {
    std::string jid;
    std::string model;
    void* handle = nullptr;
    RunParams rp;
    bool have = false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (stop_)
        return;
      Job* job = nullptr;
      for (Job& jj : jobs_) {
        if (jj.state != "queued")
          continue;
        if (res.handles.count(jj.model_id) == 0)
          continue; // model not resident: wait
        job = &jj;
        break;
      }
      if (job != nullptr) {
        jid = job->id;
        model = job->model_id;
        handle = res.handles[model];
        // TOCTOU: the standing switches may have moved between enqueue and pickup. The
        // resident context's load-scope switches are part of its identity; if they no
        // longer match what the page leaves standing, drawing now would render under a
        // context the page did not ask for. Refuse in words, exactly as enqueue does, and
        // never reach generate — the job ends failed rather than silently honouring a
        // switch set that is no longer standing (SPEC.md run-inherits-page-switch).
        const auto loit = res.load_opts.find(model);
        const std::optional<std::vector<std::string>> conflict_set =
            loit == res.load_opts.end() ? std::nullopt
                                        : context_switch_conflicts(loit->second, switches_);
        if (!conflict_set.has_value() || !conflict_set->empty()) {
          std::string words = "options this server cannot read back";
          if (conflict_set.has_value() && !conflict_set->empty()) {
            for (std::size_t i = 0; i < conflict_set->size(); ++i) {
              if (i != 0)
                words += i + 1 == conflict_set->size() ? " and " : ", ";
              words += (*conflict_set)[i];
            }
          }
          job->state = "failed";
          job->error = "the resident context for \"" + model + "\" stands with " + words +
                       ", which is not the set the page leaves standing, and a load-time "
                       "switch is fixed when the context is made";
          continue;
        }
        const auto pit = res.params.find(jid);
        if (pit != res.params.end()) {
          rp = pit->second;
          res.params.erase(pit);
        }
        // Move to running; the FINAL state is the generate return's, decided below.
        job->state = "running";
        job->started = std::chrono::steady_clock::now();
        job->percent = 0;
        job->stage.clear();
        res.busy_card = model;
        touch_lru(res, model);
        // Open the live-progress window; percent/stage/seq land via progress_thunk.
        std::lock_guard<std::mutex> pl(res.active.prog_mu);
        res.active.job_id = jid;
        res.active.percent = 0;
        res.active.stage.clear();
        res.active.seq = static_cast<std::int64_t>(job->seq);
        res.active.on = true;
        have = true;
      }
    }
    if (!have) {
      // Nothing runnable this tick (empty queue, or nothing resident). Poll; stop() is
      // seen at the top of the next pass. A held-open connection is not this server's
      // model (imagesvc.hpp:31-31: progress is POLLED), so a short sleep is the wait.
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      continue;
    }

    // Draw, with NO lock held. progress_thunk writes into res.active under its own mutex.
    std::string gerr;
    const bool ok = engine_.generate(
        handle, rp.kind, rp.prompt, rp.negative,
        rp.reference_path.empty() ? nullptr : rp.reference_path.c_str(), rp.width, rp.height,
        rp.steps, rp.guidance, rp.seed, rp.out_path, &progress_thunk, &res.active, gerr);

    // The generate return is what decides the final state (engine_api.h:164-166).
    {
      std::lock_guard<std::mutex> lk(mu_);
      {
        std::lock_guard<std::mutex> pl(res.active.prog_mu);
        res.active.on = false;
      }
      for (Job& j : jobs_) {
        if (j.id != jid)
          continue;
        if (ok) {
          // An output is claimed only if the file is actually on disk (engine_api.h:131:
          // the server owns the directory — it verifies, it does not take the engine's word).
          std::error_code ec;
          if (std::filesystem::is_regular_file(paths_.outputs / rp.out_name, ec)) {
            j.state = "done";
            j.output = rp.out_name;
            j.percent = 100;
            if (rp.steps > 0 && j.started.time_since_epoch().count() != 0) {
              const std::int64_t run_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now() - j.started)
                                              .count();
              std::vector<Json::Pair> row;
              row.push_back({"model", Json::make_string(j.model_id)});
              row.push_back({"steps", Json::make_int(rp.steps)});
              row.push_back({"width", Json::make_int(rp.width)});
              row.push_back({"height", Json::make_int(rp.height)});
              row.push_back({"ms_per_step", Json::make_int(run_ms / rp.steps)});
              row.push_back({"at", Json::make_string(iso_at(now_epoch()))});
              append_timings_row("generations", Json::make_object(std::move(row)));
            }
          } else {
            j.state = "failed";
            j.error = "the engine returned success but no file \"" + rp.out_name +
                      "\" is on disk in the outputs directory";
          }
        } else {
          // Nonzero return: the engine's own sentence, verbatim. A job the cancel door
          // had moved to "cancelling" is exactly the cooperative unwind — it ends
          // cancelled, not failed. One that was merely "running" ends failed.
          j.error = gerr;
          j.state = (j.state == "cancelling") ? "cancelled" : "failed";
        }
        break;
      }
      res.busy_card.clear();
    }
  }
}

void Store::stop() {
  std::lock_guard<std::mutex> lk(mu_);
  stop_ = true;
}

Json Store::models_doc() {
  std::vector<Json::Pair> m;
  m.push_back({"models", cards()});
  return Json::make_object(std::move(m));
}

Json Store::gallery_doc(std::int32_t page, std::int32_t offset) {
  std::vector<Json> items;
  std::int64_t total = 0;
  std::string why;
  gallery_rows(0, page, offset, &items, &total, &why);
  if (!why.empty()) {
    std::vector<Json::Pair> m;
    m.push_back({"error", Json::make_string(why)});
    return Json::make_object(std::move(m));
  }
  std::vector<Json::Pair> m;
  m.push_back({"items", Json::make_array(std::move(items))});
  m.push_back({"total", Json::make_int(total)});
  return Json::make_object(std::move(m));
}

Json Store::gallery_named(const std::string& name) {
  std::vector<DirEntry> rows;
  std::string why;
  if (!scan_dir(paths_.outputs, rows, why)) {
    std::vector<Json::Pair> m;
    m.push_back({"error", Json::make_string(why)});
    return Json::make_object(std::move(m));
  }
  for (const DirEntry& e : rows) {
    if (e.name != name)
      continue;
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(e.name)});
    m.push_back({"file", Json::make_string(e.name)});
    if (e.bytes_known)
      m.push_back({"bytes", Json::make_uint(static_cast<std::uint64_t>(e.bytes))});
    if (e.mtime_known)
      m.push_back({"created", Json::make_string(iso_at(e.mtime_epoch))});
    return Json::make_object(std::move(m));
  }
  return Json::make_object(std::vector<Json::Pair>{});
}

Json Store::refs_doc() {
  std::vector<Json::Pair> m;
  m.push_back({"items", refs_json()});
  return Json::make_object(std::move(m));
}

fleet::Result Store::ref_add(const std::string& source) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!name_is_plain(source, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + source + "\" is " + why,
                               "a reference names one plain file under /api/image/refs");
  }
  const std::filesystem::path src = paths_.outputs / source;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(src, ec)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no kept render is named \"" + source + "\"",
                               "read /api/gallery for the names this machine keeps");
  }
  std::filesystem::create_directories(paths_.refs, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "making the directory for \"" + paths_.refs.string() +
                                   "\": " + ec.message(),
                               "the copy stays unwritten until the directory can be made");
  }
  std::filesystem::copy_file(src, paths_.refs / source,
                             std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "copying \"" + source + "\" into the references: " + ec.message(),
                               "the original render stays untouched");
  }
  return fleet::Result::success();
}

fleet::Result Store::ref_add_bytes(const std::string& name, const std::string& image_b64) {
  // The browser hand of the refs door: the bytes the page's import carries,
  // kept under the name the page gave them. The name law is the room's own —
  // the promote hand answers under the same law — and an existing name is
  // overwritten, the promote hand's copy law. The decode is this file's
  // b64_decode, and its two failures are two facts: not base64, and base64
  // that decoded to no bytes. A kept picture is a picture.
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!name_is_plain(name, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + name + "\" is " + why,
                               "a reference names one plain file under /api/image/refs");
  }
  std::vector<unsigned char> bytes;
  if (!b64_decode(image_b64, bytes)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the picture is not base64 this door can decode",
                               "send the picture's bytes base64-encoded in image_b64");
  }
  if (bytes.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the picture decoded to no bytes: a kept picture is a picture",
                               "send the picture's bytes base64-encoded in image_b64");
  }
  std::error_code ec;
  std::filesystem::create_directories(paths_.refs, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "making the directory for \"" + paths_.refs.string() +
                                   "\": " + ec.message(),
                               "the picture stays unwritten until the directory can be made");
  }
  const std::filesystem::path dst = paths_.refs / name;
  std::ofstream out(dst, std::ios::binary | std::ios::trunc);
  if (!out) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "opening \"" + dst.string() + "\" for the kept picture",
                               "the room's one file takes what the browser sent");
  }
  out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
  out.close();
  if (!out) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "writing the kept picture to \"" + dst.string() + "\"",
                               "a half-written picture is not kept; send the picture again");
  }
  return fleet::Result::success();
}

Json Store::prefs_doc() {
  std::lock_guard<std::mutex> lk(mu_);
  std::string in_use;
  for (const ModelCard& c : cards_) {
    if (c.in_use)
      in_use = c.id;
  }
  std::vector<Json::Pair> m;
  m.push_back({"model", Json::make_string(in_use)});
  for (const char* key : kPageSwitchKeys) {
    m.push_back({key, Json::make_bool(switch_stands(switches_, key))});
  }
  return Json::make_object(std::move(m));
}

Json Store::timings_doc() {
  std::vector<Json> gens;
  std::vector<Json> loads;
  std::ifstream in(paths_.timings, std::ios::binary);
  if (in) {
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    fleet::Json::ParseErr pe;
    const std::optional<Json> parsed = Json::parse(text, &pe);
    if (parsed.has_value() && parsed->is_object()) {
      if (const Json* g = parsed->find("generations"); g != nullptr && g->is_array()) {
        for (const Json& row : g->as_array())
          gens.push_back(row);
      }
      if (const Json* l = parsed->find("loads"); l != nullptr && l->is_array()) {
        for (const Json& row : l->as_array())
          loads.push_back(row);
      }
    }
  }
  std::vector<Json::Pair> m;
  m.push_back({"generations", Json::make_array(std::move(gens))});
  m.push_back({"loads", Json::make_array(std::move(loads))});
  return Json::make_object(std::move(m));
}

void Store::append_timings_row(const std::string& page, const Json& row) {
  // The caller holds mu_: the file is this Store's own ledger and its writes are
  // serialized by the same lock that guards the jobs it describes.
  std::ifstream in(paths_.timings, std::ios::binary);
  std::vector<Json> gens;
  std::vector<Json> loads;
  if (in) {
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    fleet::Json::ParseErr pe;
    const std::optional<Json> parsed = Json::parse(text, &pe);
    if (parsed.has_value() && parsed->is_object()) {
      if (const Json* g = parsed->find("generations"); g != nullptr && g->is_array()) {
        for (const Json& r : g->as_array())
          gens.push_back(r);
      }
      if (const Json* l = parsed->find("loads"); l != nullptr && l->is_array()) {
        for (const Json& r : l->as_array())
          loads.push_back(r);
      }
    }
  }
  if (page == "generations") {
    gens.push_back(row);
  } else {
    loads.push_back(row);
  }
  std::error_code ec;
  std::filesystem::create_directories(paths_.timings.parent_path(), ec);
  std::vector<Json::Pair> m;
  m.push_back({"generations", Json::make_array(std::move(gens))});
  m.push_back({"loads", Json::make_array(std::move(loads))});
  std::ofstream out(paths_.timings.string(), std::ios::binary);
  if (!out)
    return;
  out << Json::make_object(std::move(m)).dump();
}

std::optional<Json> Store::job_doc(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  for (const Job& j : jobs_) {
    if (j.id != id)
      continue;
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(j.id)});
    m.push_back({"model_id", Json::make_string(j.model_id)});
    m.push_back({"kind", Json::make_string(j.kind)});
    m.push_back({"state", Json::make_string(j.state)});
    m.push_back({"percent", Json::make_int(j.percent)});
    m.push_back({"stage", Json::make_string(j.stage)});
    m.push_back({"output", Json::make_string(j.output)});
    m.push_back({"error", Json::make_string(j.error)});
    m.push_back({"seq", Json::make_int(j.seq)});
    m.push_back({"created", Json::make_string(j.created)});
    return Json::make_object(std::move(m));
  }
  return std::nullopt;
}

fleet::Result Store::resolve_file(const std::string& kind, const std::string& name,
                                  std::filesystem::path& out) const {
  out.clear();
  std::filesystem::path dir;
  if (kind == "outputs")
    dir = paths_.outputs;
  else if (kind == "refs")
    dir = paths_.refs;
  else if (kind == "weights")
    dir = paths_.weights;
  else {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "kind \"" + kind + "\" is none of outputs/refs/weights",
                               "the file door reads one of the three directories this server owns");
  }
  std::string why;
  if (!name_is_plain(name, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + name + "\" is " + why,
                               "a file door names one component under one of the three kinds");
  }
  const std::filesystem::path p = dir / name;
  std::error_code ec;
  if (std::filesystem::is_regular_file(p, ec)) {
    out = p;
    return fleet::Result::success();
  }
  if (ec && ec != std::errc::no_such_file_or_directory) {
    // A real read failure (permission, I/O): report the operating system's reason. But
    // ENOENT is NOT a failure here — it is the definite fact that the name is not there,
    // which belongs to the absent branch below (imagesvc.hpp:229-235: legal-and-absent is
    // its own fact). is_regular_file reports ENOENT in ec on this libstdc++, so excluding
    // it is what keeps the absent fact reachable rather than masking it as Internal.
    return fleet::Result::fail(fleet::Code::Internal,
                               "asking for \"" + name + "\" under \"" + dir.string() +
                                   "\": " + ec.message(),
                               "the file may be there; try again once the directory is readable");
  }
  // The sixth fact: legal, and not there — a different Code and different words from
  // every answer above (imagesvc.hpp:229-235: "illegal and absent are different
  // facts and must not collapse into one answer").
  return fleet::Result::fail(
      fleet::Code::CapabilityUnavailable,
      "the name \"" + name + "\" is legal and no such file is under the " + kind +
          " directory here",
      "list /api/image/gallery or /api/image/refs for the names this machine has");
}

// ---------------------------------------------------------------------------
// The wiring. imagesvc.hpp:249-252: register every door in doors(), attach no
// auth of this function's own — the caller owns the token gate and the static
// root, and a door that authenticated itself would be a door the gate cannot see.
// ---------------------------------------------------------------------------
namespace {

void answer_json(fleet::http::Response& res, const Json& body) {
  res.set_header("Content-Type", "application/json");
  res.set_header("Cache-Control", "no-store");
  res.body = body.dump();
}

// A refusal is the quartet, and the status is the FLEET's own: ops::status_for is the
// one Code-to-status map (ops.hpp:19, map ops.cpp:7-37). The earlier note here
// claimed that map was "not reachable from this TU" — FALSE: ops.cpp is in CORE_SRCS
// and memory_proxy.cpp already consumes it over the same link. So a load with no engine
// standing answers 403 (CapabilityUnavailable), NOT a blanket 400 — the code, not the
// door, decides.
void answer_refusal(fleet::http::Response& res, const fleet::Result& r) {
  res.set_status(fleet::ops::status_for(r.code));
  answer_json(res, honesty_json(r));
}

// A verb the path does not answer: 405 carrying the verbs it DOES take (Allow), so the
// page learns the right one instead of guessing. JSON body like every refusal here.
// (Shape copied from memoryd.cpp:198-203 so the two servers answer a wrong verb alike.)
void method_not_allowed(fleet::http::Response& res, const std::string& allow) {
  res.set_status(405);
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body =
      Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string("method not allowed")}})
          .dump();
}

bool read_body_json(const fleet::http::Request& req, Json& out, std::string& why) {
  std::string text(req.body); // lifetime rule (http_server.hpp:35): copy out now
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
    if (kv.first == key)
      return fleet::http::percent_decode(kv.second);
  }
  return {};
}

// Is `verb` one token of the comma-separated `allow` list ("GET" / "POST" / "GET, POST")?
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

// One GET door; the verb was already admitted. Every GET path in doors() is here; a GET
// path named in the table but NOT below is drift between table and wiring — answered as
// an honest Internal (the quartet), never a silent "bug" body (lead ruling C2).
void serve_get(Store& store, const std::string& path, const fleet::http::Request& req,
               fleet::http::Response& res) {
  if (path == "/api/image/models") {
    answer_json(res, store.cards());
    return;
  }
  if (path == "/api/image/jobs") {
    answer_json(res, store.jobs_json());
    return;
  }
  if (path == "/api/image/refs") {
    answer_json(res, store.refs_json());
    return;
  }
  if (path == "/api/image/prefs") {
    answer_json(res, store.prefs_json());
    return;
  }
  if (path == "/api/image/residency") {
    answer_json(res, store.residency_json());
    return;
  }
  if (path == "/api/image/gallery") {
    std::int64_t before = 0;
    std::int32_t page = 0;
    const std::string b = query_value(req, "before");
    if (!b.empty())
      before = std::stoll(b); // a malformed window is the page's bug
    const std::string p = query_value(req, "page");
    if (!p.empty())
      page = std::stoi(p);
    answer_json(res, store.gallery_json(before, page));
    return;
  }
  if (path == "/api/image/file") {
    const std::string kind = query_value(req, "kind");
    const std::string name = query_value(req, "name");
    std::filesystem::path file;
    const fleet::Result r = store.resolve_file(kind, name, file);
    if (!r.ok()) {
      answer_refusal(res, r);
      return;
    }
    const FileStat st = derive_file_stat(file);
    if (!st.size_ok) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::Internal,
                                              "sizing \"" + name + "\": " + st.size_why,
                                              "the name was resolved; its width was not readable"));
      return;
    }
    const std::uintmax_t bytes = st.bytes;
    // The bytes are streamed as one buffered response (fleet::http::Response has no
    // streaming primitive — imagesvc.hpp:27-31), so the read is capped.
    constexpr std::uintmax_t kFileMaxBytes = 64ull * 1024ull * 1024ull;
    if (bytes > kFileMaxBytes) {
      answer_refusal(res,
                     fleet::Result::fail(
                         fleet::Code::CapabilityUnavailable,
                         "the file \"" + name + "\" is " + std::to_string(bytes) +
                             " bytes, over the one-answer cap of " + std::to_string(kFileMaxBytes),
                         "the doors keep the record; fetch the bytes beside this server"));
      return;
    }
    std::ifstream in(file.string(), std::ios::binary);
    if (!in) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::Internal,
                                              "opening the resolved file for \"" + name + "\"",
                                              "the name was resolved; the open was not"));
      return;
    }
    res.set_header("Content-Type", "application/octet-stream");
    // The same derive the stat door uses, so a client that validated via /file/stat sees the
    // identical token here. Omitted when mtime was unreadable — no token beats a fabricated one.
    if (!st.etag.empty())
      res.set_header("ETag", st.etag);
    res.body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (res.body.size() != static_cast<std::size_t>(bytes)) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::Internal,
                                              "reading \"" + name +
                                                  "\": " + std::to_string(res.body.size()) +
                                                  " of " + std::to_string(bytes) + " bytes",
                                              "a short read is not a smaller file"));
      return;
    }
    return;
  }
  if (path == "/api/image/file/stat") {
    // A tiny JSON answer that lets a client version-check a cached blob WITHOUT paying for the
    // bytes again. resolve_file runs VERBATIM (same illegal/absent/bad-kind words as /file) so
    // the two doors can never disagree about a name's legality.
    const std::string kind = query_value(req, "kind");
    const std::string name = query_value(req, "name");
    std::filesystem::path file;
    const fleet::Result r = store.resolve_file(kind, name, file);
    if (!r.ok()) {
      answer_refusal(res, r);
      return;
    }
    const FileStat st = derive_file_stat(file);
    if (!st.size_ok) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::Internal,
                                              "sizing \"" + name + "\": " + st.size_why,
                                              "the name was resolved; its width was not readable"));
      return;
    }
    std::vector<Json::Pair> m;
    m.push_back({"bytes", Json::make_uint(static_cast<std::uint64_t>(st.bytes))});
    if (st.mtime_ok) {
      m.push_back({"mtime", Json::make_int(st.mtime_epoch)});
      m.push_back({"etag", Json::make_string(st.etag)});
    } else {
      // mtime unreadable: the token is OMITTED, never a 0/epoch — an absent etag tells the
      // client "cannot validate, refetch", which is honest; a fake one would lie.
      m.push_back({"unreadable", Json::make_string("the file's write time could not be read")});
    }
    answer_json(res, Json::make_object(std::move(m)));
    return;
  }
  if (path == "/api/models") {
    answer_json(res, store.models_doc());
    return;
  }
  if (path == "/api/gallery") {
    std::int32_t page = 0;
    std::int32_t offset = 0;
    const std::string lim = query_value(req, "limit");
    if (!lim.empty())
      page = std::stoi(lim);
    const std::string off = query_value(req, "offset");
    if (!off.empty())
      offset = std::stoi(off);
    answer_json(res, store.gallery_doc(page, offset));
    return;
  }
  if (path == "/api/refs") {
    answer_json(res, store.refs_doc());
    return;
  }
  if (path == "/api/prefs") {
    answer_json(res, store.prefs_doc());
    return;
  }
  if (path == "/api/timings") {
    answer_json(res, store.timings_doc());
    return;
  }
  answer_refusal(res, fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                          "the door table and the wiring disagree"));
}

// One POST door; the verb was already admitted, prefs reaches here for its POST verb.
void serve_post(Store& store, const std::string& path, const fleet::http::Request& req,
                fleet::http::Response& res) {
  Json body;
  std::string why;
  if (!read_body_json(req, body, why)) {
    answer_refusal(res,
                   fleet::Result::fail(fleet::Code::BadArgs, why, "send the body the door names"));
    return;
  }
  fleet::Result r = fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                        "the door table and the wiring disagree");
  if (path == "/api/image/model/select") {
    const Json* id = body.find("id");
    r = id != nullptr && id->is_string()
            ? store.select(id->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the select body names no id",
                                  "send {\"id\": \"...\"}");
  } else if (path == "/api/image/model/load") {
    const Json* id = body.find("id");
    const Json* q = body.find("quant");
    std::optional<std::string> quant;
    if (q != nullptr && q->is_string())
      quant = q->as_string();
    r = id != nullptr && id->is_string()
            ? store.load(id->as_string(), quant)
            : fleet::Result::fail(fleet::Code::BadArgs, "the load body names no id",
                                  "send {\"id\":\"...\",\"quant\":null|name}");
  } else if (path == "/api/image/model/unload") {
    const Json* id = body.find("id");
    r = id != nullptr && id->is_string()
            ? store.unload(id->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the unload body names no id",
                                  "send {\"id\": \"...\"}");
  } else if (path == "/api/image/generate" || path == "/api/generate") {
    std::string job_id;
    r = store.enqueue(body, job_id);
    if (r.ok()) {
      std::vector<Json::Pair> m;
      m.push_back({"job_id", Json::make_string(job_id)});
      answer_json(res, Json::make_object(std::move(m)));
      return;
    }
  } else if (path == "/api/image/job/cancel") {
    const Json* id = body.find("id");
    r = id != nullptr && id->is_string()
            ? store.cancel(id->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the cancel body names no job id",
                                  "send {\"id\": \"...\"}");
  } else if (path == "/api/image/gallery/delete") {
    const Json* ids = body.find("ids");
    std::vector<std::string> names;
    if (ids != nullptr && ids->is_array()) {
      for (const Json& e : ids->as_array()) {
        if (e.is_string())
          names.push_back(e.as_string());
      }
    }
    r = !names.empty() ? store.delete_outputs(names)
                       : fleet::Result::fail(fleet::Code::BadArgs, "the delete body names no ids",
                                             "send {\"ids\": [\"...\"]}");
  } else if (path == "/api/image/ref/delete") {
    const Json* id = body.find("id");
    r = id != nullptr && id->is_string()
            ? store.delete_ref(id->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the delete body names no reference id",
                                  "send {\"id\": \"...\"}");
  } else if (path == "/api/image/prefs") {
    r = store.set_prefs(body);
  } else if (path == "/api/prefs") {
    r = store.set_prefs(body);
  } else if (path == "/api/unload") {
    const Json* id = body.find("model");
    if (id == nullptr)
      id = body.find("id");
    r = id != nullptr && id->is_string()
            ? store.unload(id->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the unload body names no model",
                                  "send {\"model\": \"...\"}");
  } else if (path == "/api/refs") {
    // One door, both keep-hands the page asks with: promote a kept render by
    // name, or keep the bytes the browser's import carries. The answer is the
    // refs document either way — the shape the page's two keep-readers take
    // (web/app.js:3692 and web/app.js:4149) — so the generic ok answer below
    // does not stand for this door.
    if (const Json* src = body.find("source"); src != nullptr && src->is_string()) {
      r = store.ref_add(src->as_string());
    } else if (body.find("image_b64") != nullptr) {
      const Json* name = body.find("name");
      const Json* b64 = body.find("image_b64");
      const Json* fmt = body.find("format");
      if (name == nullptr || !name->is_string()) {
        r = fleet::Result::fail(fleet::Code::BadArgs, "the refs body names no picture",
                                "send {\"name\": \"...\", \"image_b64\": \"...\", "
                                "\"format\": \"jpg\"}");
      } else if (!b64->is_string()) {
        r = fleet::Result::fail(fleet::Code::BadArgs, "image_b64 is not a string",
                                "send the picture's bytes base64-encoded as a string");
      } else if (fmt != nullptr && (!fmt->is_string() || fmt->as_string() != "jpg")) {
        r = fleet::Result::fail(fleet::Code::BadArgs,
                                "the refs body names a format this room does not keep",
                                "the browser hand keeps jpg, the shape the page's own "
                                "import writes");
      } else {
        r = store.ref_add_bytes(name->as_string(), b64->as_string());
      }
    } else {
      r = fleet::Result::fail(
          fleet::Code::BadArgs, "the refs body names no source",
          "send {\"source\": \"...\"} to promote a kept render, or {\"name\": \"...\", "
          "\"image_b64\": \"...\", \"format\": \"jpg\"} to keep imported bytes");
    }
    if (r.ok()) {
      answer_json(res, store.refs_doc());
      return;
    }
  }
  if (r.ok()) {
    answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
    return;
  }
  answer_refusal(res, r);
}

// The <segment>-shaped doors under the page's own names: the record doors the
// restored pages ask with an id in the path. Registered as prefixes because the
// exact route table answers same-path only (http_server.hpp:63-64); the prefix
// laws (match law, first-registration-wins) are pinned in test_http_server.cpp.
void register_page_names(fleet::httpsrv::Server& srv, Store& store) {
  srv.route_prefix("/api/jobs/", [&store](const fleet::http::Request& req,
                                          fleet::http::Response& res) {
    const std::string rest = req.path.substr(std::string("/api/jobs/").size());
    const std::size_t slash = rest.find('/');
    const std::string id = slash == std::string::npos ? rest : rest.substr(0, slash);
    const std::string action = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
    if (id.empty()) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::BadArgs, "the jobs door names no job",
                                              "the page asks /api/jobs/<id> for one record"));
      return;
    }
    if (req.method == "GET" && action.empty()) {
      const std::optional<Json> doc = store.job_doc(id);
      if (!doc.has_value()) {
        answer_refusal(res,
                       fleet::Result::fail(fleet::Code::BadArgs, "no job is named \"" + id + "\"",
                                           "read /api/monitor for the jobs that stand"));
        return;
      }
      answer_json(res, *doc);
      return;
    }
    if (req.method == "POST" && action == "cancel") {
      const fleet::Result r = store.cancel(id);
      if (!r.ok()) {
        answer_refusal(res, r);
        return;
      }
      answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
      return;
    }
    if (req.method == "GET" && action == "events") {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                                         "no event stream stands behind this server; the record "
                                         "door answers the job's state",
                                         "the page falls back to asking /api/jobs/<id> until the "
                                         "state ends"));
      return;
    }
    method_not_allowed(res, "GET, POST");
  });
  srv.route_prefix("/api/gallery/", [&store](const fleet::http::Request& req,
                                             fleet::http::Response& res) {
    const std::string name = req.path.substr(std::string("/api/gallery/").size());
    if (name.empty()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "the gallery door names no record",
                                         "the page asks /api/gallery/<name> for one "
                                         "record"));
      return;
    }
    if (req.method == "GET") {
      const Json row = store.gallery_named(name);
      if (row.find("id") == nullptr) {
        answer_refusal(res, fleet::Result::fail(
                                fleet::Code::BadArgs, "no kept record is named \"" + name + "\"",
                                "read /api/gallery for the names this machine keeps"));
        return;
      }
      answer_json(res, row);
      return;
    }
    if (req.method == "DELETE") {
      const fleet::Result r = store.delete_outputs({name});
      if (!r.ok()) {
        answer_refusal(res, r);
        return;
      }
      answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
      return;
    }
    if (req.method == "POST") {
      // The census loop POSTs every non-GET door; a POST here names no record, and
      // a refusal in words is the honest answer to a verb this door does not read.
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs,
                                         "the gallery door reads records and deletes them; a POST "
                                         "here names no record",
                                         "ask /api/gallery/<name> for one record, or DELETE it"));
      return;
    }
    method_not_allowed(res, "GET, DELETE");
  });
  srv.route_prefix("/api/refs/", [&store](const fleet::http::Request& req,
                                          fleet::http::Response& res) {
    const std::string name = req.path.substr(std::string("/api/refs/").size());
    if (name.empty()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "the refs door names no reference",
                                         "the door deletes as /api/refs/<name>"));
      return;
    }
    if (req.method == "DELETE") {
      const fleet::Result r = store.delete_ref(name);
      if (!r.ok()) {
        answer_refusal(res, r);
        return;
      }
      answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
      return;
    }
    if (req.method == "POST") {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs,
                                         "the refs door deletes references; a POST here names "
                                         "no reference of its own",
                                         "add one with POST /api/refs: {\"source\": ...} promotes "
                                         "a kept render, or {\"name\": ..., \"image_b64\": ..., "
                                         "\"format\": \"jpg\"} keeps imported bytes"));
      return;
    }
    method_not_allowed(res, "DELETE");
  });
}

} // anonymous namespace

void register_doors(fleet::httpsrv::Server& srv, Store& store) {
  // Routing is PATH-only, first-registration-wins (http_server.hpp:63-64): a second
  // srv.route on the same path is silently dropped. So a dual-verb path — /api/image/prefs
  // is the only one in doors(), registered for BOTH GET and POST — must be ONE handler
  // that branches on the verb; registering the GET entry then the POST entry would lose
  // the POST. Hence: one handler per UNIQUE path, and the method gate lives inside it.
  std::vector<std::string> seen;
  for (const DoorSpec& d : doors()) {
    // <segment>-shaped doors are not exact paths; register_page_names attaches them
    // as prefixes below, and an exact route for "/api/jobs/" would shadow the prefix.
    const std::string shaped = d.path;
    if (!shaped.empty() && shaped.back() == '/')
      continue;
    if (std::find(seen.begin(), seen.end(), d.path) != seen.end())
      continue;
    seen.push_back(d.path);
    const std::string path = d.path;
    std::string allow; // the verbs this path takes, straight from the table
    for (const DoorSpec& e : doors()) {
      if (e.path != path)
        continue;
      if (!allow.empty())
        allow += ", ";
      allow += e.method;
    }
    srv.route(path,
              [&store, path, allow](const fleet::http::Request& req, fleet::http::Response& res) {
                if (!allows(allow, req.method)) {
                  method_not_allowed(res, allow);
                  return;
                }
                if (req.method == "GET")
                  serve_get(store, path, req, res);
                else
                  serve_post(store, path, req, res);
              });
  }
  register_page_names(srv, store);
}

} // namespace fleet::imgsvc
