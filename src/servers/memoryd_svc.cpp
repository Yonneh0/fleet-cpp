// memoryd service layer — P3 implementation. The law and every flagged
// assumption live in servers/memoryd_svc.hpp. Same discipline as core/auth.*
// and core/store.*: nothing here prints, exits, or throws across the module
// boundary (Json::parse never throws, json.hpp:54; all filesystem work goes
// through non-throwing error_code overloads).

#include "servers/memoryd_svc.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <sstream>
#include <string_view>
#include <utility>

#if !defined(_WIN32)
#include <sys/wait.h> // WIFEXITED/WEXITSTATUS/WTERMSIG — git runner only (POSIX; the fleet
                      // already lives there: sshx, systemd units, the NUC-only fleet-test)
#endif

#include "core/http.hpp" // fleet::http::parse_query — the browse query strings (P14-2 §2a)
#include "core/jsonrpc.hpp"
// [ATT 2026-12-13] The attachment/manifest shapes are NOT restated here: the pusher
// and this door compile the same header (servers/session_wire.hpp), which is the
// only way the two ends can be proven to agree. The audit found the ends had never
// represented attachments at all — 517 referenced objects, zero held.
#include "servers/session_wire.hpp"
#include "core/toml.hpp"

namespace fsx = std::filesystem;

namespace fleet::memd {
namespace {

using fleet::Code;
using fleet::Json;
using fleet::Result;

Json obj(std::vector<Json::Pair> members) { return Json::make_object(std::move(members)); }
Json arr(std::vector<Json> items) { return Json::make_array(std::move(items)); }
Json str(std::string s) { return Json::make_string(std::move(s)); }

// The honesty quartet as structuredContent (control precedent
// control_server.cpp:205-210; §7 L191: "{code,message,detail,hint} mirrored
// into structuredContent"). code is to_string(Code) so a machine can key off
// it — same wording law, one implementation per server (the pattern, not the
// symbol, is what cross-links: this TU is not a fleetcore module).
Json honesty_json(const Result& r) {
  return obj({{"code", str(fleet::to_string(r.code))},
              {"message", str(r.message)},
              {"detail", str(r.detail)},
              {"hint", str(r.hint)}});
}

// A tools/call result carrying one text block, plus structuredContent when it
// adds something (MCP result shape {content:[{type:"text",text:…}],isError};
// control precedent :212-222 verbatim shape).
Json tool_text(const std::string& text, bool is_error, const Json& structured) {
  std::vector<Json::Pair> block{{"type", str("text")}, {"text", str(text)}};
  std::vector<Json::Pair> members{
      {"content", arr({obj(std::move(block))})},
      {"isError", Json::make_bool(is_error)},
  };
  if (!structured.is_null())
    members.push_back({"structuredContent", structured});
  return obj(std::move(members));
}

// The bracket token (§4 L105 names the literal "[STORE_REJECTED]"; the other
// memory codes §7 L193-194 ride the same shape so a machine keys off text OR
// structuredContent — both carry the truth). The name comes from to_string
// (honesty.cpp) — ONE vocabulary, no second list to drift.
std::string code_token(Code c) {
  switch (c) {
  case Code::StoreRejected:
  case Code::LintFail:
  case Code::QueueFull:
  case Code::BadArgs:
  case Code::CapabilityUnavailable:
  case Code::Internal:
    return std::string("[") + fleet::to_string(c) + "]";
  default:
    return "[REFUSAL]"; // a non-refusal code reached a refusal path: bug class
  }
}

// A refusal ships message + next step, never a fake result (honesty.hpp:26-27
// law; text layout per control precedent :359-361).
Json refusal_result(const Result& r) {
  std::string text = code_token(r.code) + " " + r.message;
  if (!r.detail.empty())
    text += "\ndetail: " + r.detail;
  if (!r.hint.empty())
    text += "\nhint: " + r.hint;
  return tool_text(text, true, honesty_json(r));
}

// UTC stamp for events and status ("the ts family = ISO-8601 UTC fixed-
// precision strings", store.cpp OQ-13 (a) law — same grammar the store
// machine-checks with ts_valid).
std::string now_utc() {
  const std::time_t t = std::time(nullptr);
  std::tm tmv{};
#if defined(_WIN32)
  if (gmtime_s(&tmv, &t) != 0)
#else
  if (gmtime_r(&t, &tmv) == nullptr)
#endif
    return {};
  char buf[32];
  const int n = std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", tmv.tm_year + 1900,
                              tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
  if (n < 0 || n >= static_cast<int>(sizeof buf))
    return {};
  return std::string(buf, static_cast<std::size_t>(n));
}

// Control chars flatten to spaces for the context block (the store's own
// context.md law, store.cpp:114-122: "control chars in text flatten to spaces
// here (the claims file keeps the true bytes)").
std::string flatten_text(std::string s) {
  for (char& c : s) {
    if (static_cast<unsigned char>(c) < 0x20)
      c = ' ';
  }
  return s;
}

// events-YYYY-MM-DD.jsonl exactly — OQ-09 RULED daily files. memoryd READS
// only this name law; lint enforces it, fold ignores nothing else.
bool is_daily_name(std::string_view name) {
  constexpr std::string_view pre = "events-";
  constexpr std::string_view suf = ".jsonl";
  if (name.size() != pre.size() + 10 + suf.size())
    return false;
  if (name.substr(0, pre.size()) != pre)
    return false;
  if (name.substr(name.size() - suf.size()) != suf)
    return false;
  for (std::size_t i = 0; i < 10; ++i) {
    const char c = name[pre.size() + i];
    if (i == 4 || i == 7) {
      if (c != '-')
        return false;
    } else if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

// Actor vocabulary [LEAD-RULED 2026-12-02 — P3-OQ-05]: model /
// consolidation-nightly / operator. memoryd STAMPS `model` — a model-supplied
// actor is never accepted (the honesty trap OQ-22 named: a model cannot
// self-sign operator confirmation). Tier census keys on them.
constexpr std::string_view kActorModel = "model";
constexpr std::string_view kActorConsolidation = "consolidation-nightly";
constexpr std::string_view kActorOperator = "operator";

// ---- queue envelope bytes (canonical, fixed key order) ---------------------
bool envelope_line(const QueueEntry& e, std::string& out) {
  if (e.kind.empty() || e.actor.empty() || e.ts.empty())
    return false;
  std::vector<Json::Pair> m;
  m.push_back({"kind", str(e.kind)});
  m.push_back({"claim_id", str(e.claim_id)});
  m.push_back({"actor", str(e.actor)});
  m.push_back({"ts", str(e.ts)});
  if (e.payload.empty()) {
    m.push_back({"payload", Json()}); // nulls not zeros
  } else {
    Json::ParseErr perr;
    const auto pv = Json::parse(e.payload, &perr);
    if (!pv || !pv->is_object())
      return false;
    m.push_back({"payload", *pv});
  }
  out = Json::make_object(std::move(m)).dump();
  return true;
}

} // namespace

// ---- config loader ----------------------------------------------------------

Result load_config(std::string_view toml_text, SvcConfig& out, std::string& human_err) {
  human_err.clear();
  TomlErr terr;
  const auto doc = Toml::parse(toml_text, &terr);
  if (!doc.has_value()) {
    human_err = "config: TOML parse error at line " + std::to_string(terr.line) + ", col " +
                std::to_string(terr.col) + ": " + terr.message;
    return Result::fail(Code::BadArgs, human_err,
                        "fix the config file; memoryd refuses to start on a parse error");
  }
  // Strict key set (the config.hpp:42-45 loader law: "unknown keys, wrong
  // types ... are all refusals — never silently ignored"). [LEAD-RULED
  // 2026-12-02 — P3-OQ-12]: mode (a) absolute fail-closed — one unknown key
  // refuses the whole config, before bind.
  static constexpr std::string_view kKeys[] = {
      "store_root",           "queue_dir",        "token_file",  "queue_max",
      "context_budget_bytes", "recall_default_k", "recall_max_k",
      "drain_batch",          "drain_interval_ms"};
  const TomlValue& root = doc->root();
  for (const auto& kv : root.entries()) {
    bool known = false;
    for (std::string_view k : kKeys) {
      if (kv.first == k) {
        known = true;
        break;
      }
    }
    if (!known) {
      human_err = "config: unknown key \"" + kv.first + "\"";
      return Result::fail(Code::BadArgs, human_err,
        "known keys: store_root, queue_dir, token_file, queue_max, "
        "context_budget_bytes, recall_default_k, recall_max_k, drain_batch, "
        "drain_interval_ms");
    }
  }
  SvcConfig cand; // strong guarantee: fill a candidate, commit on success only
  auto get_str = [&human_err, &root](std::string_view key, bool required,
                                     std::string& dst) -> bool {
    const TomlValue* v = root.find(key);
    if (v == nullptr) {
      if (required) {
        human_err = "config: required key \"" + std::string(key) + "\" is missing";
        return false;
      }
      return true;
    }
    if (!v->is_string()) {
      human_err = "config: key \"" + std::string(key) + "\" must be a string";
      return false;
    }
    dst = v->str;
    return true;
  };
  auto get_u64 = [&human_err, &root](std::string_view key, std::uint64_t& dst) -> bool {
    const TomlValue* v = root.find(key);
    if (v == nullptr)
      return true; // absent = default
    if (!v->is_int() || v->i < 1) {
      human_err = "config: key \"" + std::string(key) + "\" must be an integer >= 1";
      return false;
    }
    dst = static_cast<std::uint64_t>(v->i);
    return true;
  };
  if (!get_str("store_root", true, cand.store_root) ||
      !get_str("queue_dir", true, cand.queue_dir) ||
      !get_str("token_file", false, cand.token_file)) {
    return Result::fail(Code::BadArgs, human_err,
                        "memoryd needs store_root and queue_dir; see the fleet-cpp "
                        "memoryd.toml template");
  }
  if (cand.store_root.empty() || cand.queue_dir.empty()) {
    human_err = "config: store_root/queue_dir must not be empty";
    return Result::fail(Code::BadArgs, human_err,
                        "an empty path would point at the working directory — refused");
  }
  if (!get_u64("queue_max", cand.queue_max) ||
      !get_u64("context_budget_bytes", cand.context_budget_default) ||
      !get_u64("recall_default_k", cand.recall_default_k) ||
      !get_u64("recall_max_k", cand.recall_max_k) ||
      !get_u64("drain_batch", cand.drain_batch) ||
      !get_u64("drain_interval_ms", cand.drain_interval_ms)) {
    return Result::fail(Code::BadArgs, human_err, "integers >= 1 only");
  }
  // Both are bounded above deliberately: drain_batch sizes a full rewrite of the
  // queue file (Queue::drain_and_rewrite rewrites the WHOLE file per tick, so a
  // huge batch does not avoid the rewrite — it just lengthens the stall before the
  // next /ingest is answered), and an enormous interval is a queue with no consumer.
  if (cand.drain_batch > 200000) {
    human_err = "config: drain_batch " + std::to_string(cand.drain_batch) +
                " is above the 200000 ceiling";
    return Result::fail(Code::BadArgs, human_err,
                        "one drain rewrites the queue file; keep a tick inside a minute of work");
  }
  if (cand.drain_interval_ms > 3600000) {
    human_err = "config: drain_interval_ms " + std::to_string(cand.drain_interval_ms) +
                " is above the 3600000 ceiling";
    return Result::fail(Code::BadArgs, human_err, "an hour without a consumer is a stalled queue");
  }
  if (cand.recall_default_k > cand.recall_max_k) {
    human_err = "config: recall_default_k (" + std::to_string(cand.recall_default_k) +
                ") exceeds recall_max_k (" + std::to_string(cand.recall_max_k) + ")";
    return Result::fail(Code::BadArgs, human_err, "lower one of the two");
  }
  out = std::move(cand);
  return Result::success();
}

// ---- ingest queue -----------------------------------------------------------

Result Queue::load(const std::string& dir, std::uint64_t max_entries) {
  path_ = dir + "/pending.jsonl";
  max_ = max_entries;
  entries_.clear();
  std::error_code ec;
  if (!fsx::exists(path_, ec)) {
    if (ec) {
      return Result::fail(Code::Internal,
                          "cannot stat queue file \"" + path_ + "\": " + ec.message(),
                          "inspect the queue dir before retry");
    }
    return Result::success(); // an absent file is a healthy empty queue
  }
  std::vector<std::string> lines;
  Result rl = store::read_lines(path_, lines); // canonical reader: 16 MiB bound + LF law
  if (!rl.ok())
    return rl;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    Json::ParseErr perr;
    const auto v = Json::parse(lines[i], &perr);
    if (!v || !v->is_object()) {
      return Result::fail(Code::Internal,
                          "queue line " + std::to_string(i + 1) + " is not a JSON object",
                          "the queue file is corrupt; memoryd refuses to truncate it "
                          "silently — repair by hand or rotate the file");
    }
    QueueEntry e;
    const Json* kind = v->find("kind");
    const Json* cid = v->find("claim_id");
    const Json* actor = v->find("actor");
    const Json* ts = v->find("ts");
    const Json* payload = v->find("payload");
    if (!kind || !kind->is_string() || kind->as_string().empty() || !actor || !actor->is_string() ||
        !ts || !ts->is_string()) {
      return Result::fail(Code::Internal,
                          "queue line " + std::to_string(i + 1) +
                              " needs kind, actor and ts strings",
                          "envelope law: kind/actor/ts strings, payload object-or-null");
    }
    e.kind = kind->as_string();
    e.actor = actor->as_string();
    e.ts = ts->as_string();
    if (cid && cid->is_string())
      e.claim_id = cid->as_string();
    if (payload && !payload->is_null()) {
      if (!payload->is_object()) {
        return Result::fail(Code::Internal,
                            "queue line " + std::to_string(i + 1) +
                                " payload is neither object nor null",
                            "envelope law: payload object-or-null");
      }
      e.payload = payload->dump();
    }
    entries_.push_back(std::move(e));
  }
  return Result::success();
}

bool Queue::has_claim_id(std::string_view kind, const std::string& claim_id) const {
  if (claim_id.empty())
    return false;
  for (const QueueEntry& e : entries_) {
    if (e.kind == kind && e.claim_id == claim_id)
      return true;
  }
  return false;
}

bool Queue::has_payload_string(std::string_view kind, const std::string& key,
                               const std::string& value) const {
  if (key.empty() || value.empty())
    return false;
  for (const QueueEntry& e : entries_) {
    if (e.kind != kind || e.payload.empty())
      continue;
    // The payload text was accepted once (load law / push law) and is canonical
    // JSON object text; a parse failure here is a bug class, so it SKIPS rather
    // than trusts or refuses the request (no side effect on a read).
    Json::ParseErr perr;
    const auto pv = Json::parse(e.payload, &perr);
    if (!pv || !pv->is_object())
      continue;
    if (const Json* f = pv->find(key); f && f->is_string() && f->as_string() == value) {
      return true;
    }
  }
  return false;
}

Result Queue::push(const QueueEntry& e) {
  std::string line;
  if (!envelope_line(e, line)) {
    return Result::fail(Code::BadArgs,
                        "queue entry envelope is malformed (kind/actor/ts, payload "
                        "object-or-null)",
                        "the caller stamps ts; memoryd never queues a half-entry");
  }
  if (entries_.size() >= max_) {
    // validate-before-side-effect: the bound check happened before any open.
    return Result::fail(Code::QueueFull,
                        "ingest queue is at its bound (" + std::to_string(max_) + " entries)",
                        "drain the queue or raise queue_max in the config; nothing was queued");
  }
  std::error_code ec;
  fsx::create_directories(fsx::path(path_).parent_path(), ec);
  if (ec) {
    return Result::fail(Code::Internal, "cannot create queue dir: " + ec.message(),
                        "check the queue_dir config value before retry");
  }
  // binary: T0 fuel is JSONL that later re-enters the store path; a text-mode
  // append would write CRLF here on Windows and hand the fold a line its own
  // LF-only law refuses. Same defect as the store append.
  std::ofstream f(path_, std::ios::app | std::ios::binary);
  if (!f) {
    return Result::fail(Code::Internal,
                        "cannot open queue file for append: \"" + path_ +
                            "\": " + std::strerror(errno),
                        "inspect the queue dir before retry");
  }
  f << line << '\n';
  f.flush();
  if (!f) {
    return Result::fail(Code::Internal,
                        "queue append failed after open; the file may hold a partial line",
                        "inspect the queue file tail before retry");
  }
  entries_.push_back(e);
  Result ok;
  ok.detail =
      "queued (depth " + std::to_string(entries_.size()) + " of " + std::to_string(max_) + ")";
  return ok;
}

Result Queue::drain_and_rewrite(std::size_t take_from_front, std::vector<QueueEntry>& drained_out) {
  drained_out.clear();
  if (path_.empty()) {
    return Result::fail(Code::Internal, "queue not loaded", "call load() first");
  }
  const std::size_t take = take_from_front > entries_.size() ? entries_.size() : take_from_front;
  const auto mid = entries_.begin() + static_cast<std::ptrdiff_t>(take);
  drained_out.assign(entries_.begin(), mid);
  // The erase is now undoable, and it has to be: the code used to mutate entries_
  // BEFORE the temp+rename, so every path below that refuses - cannot open the temp,
  // an entry that no longer serializes, a write that fails after open, a rename that
  // will not replace the file - returned "the original file is untouched" while memory
  // had already dropped those entries. depth() and the on-disk line count then
  // disagreed, and the next drain re-removed from that false state and re-applied
  // claims the store had already taken. Nothing here commits anything until the
  // rename does, so the removal is put back on every path that is not the rename.
  std::vector<QueueEntry> removed(drained_out.begin(), drained_out.end());
  entries_.erase(entries_.begin(), mid);
  auto putBack = [&]() {
    drained_out.clear();
    entries_.insert(entries_.begin(), removed.begin(), removed.end());
  };
  // Full rewrite through a temp + rename: a torn queue file would fail closed
  // on the next load, so the rewrite itself must be all-or-nothing.
  const std::string tmp = path_ + ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc | std::ios::binary);
    if (!f) {
      putBack();
      return Result::fail(Code::Internal,
                          "cannot open queue temp for write: \"" + tmp +
                              "\": " + std::strerror(errno),
                          "inspect the queue dir before retry");
    }
    for (const QueueEntry& e : entries_) {
      std::string line;
      if (!envelope_line(e, line)) {
        putBack();
        return Result::fail(Code::Internal,
                            "a loaded queue entry no longer serializes — refusing to rewrite",
                            "inspect the queue file by hand");
      }
      f << line << '\n';
    }
    f.flush();
    if (!f) {
      putBack();
      return Result::fail(Code::Internal, "queue rewrite failed after open",
                          "the original file is untouched; inspect before retry");
    }
  }
  std::error_code ec;
  fsx::rename(tmp, path_, ec);
  if (ec) {
    // The one path where bytes were written (to the temp) and NOT committed: the
    // destination still holds the whole old queue, so entries_ must hold it too.
    putBack();
    return Result::fail(Code::Internal, "cannot replace queue file: " + ec.message(),
                        "the temp file remains for inspection");
  }
  Result ok;
  ok.detail = "drained " + std::to_string(drained_out.size()) + ", remaining " +
              std::to_string(entries_.size());
  return ok;
}

// ---- id mint, monotonic within a ts second ([P4-prep]; law in .hpp) --------
namespace {

// 10 lowercase hex, MSB-first over a 40-bit field — the same fixed-width form
// store.* writes and store::id_valid machine-checks. store.cpp's own hex10
// lives in ITS anonymous namespace (not reachable across TUs), so these six
// lines are the service-side mirror; the GRAMMAR
// authority stays store::id_valid and the RANDOMNESS authority stays
// store::next_unique_id (called below — one generator, never forked).
std::string hex10_of(std::uint64_t bits) {
  static constexpr char kDigits[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                       '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  std::string s(10, '0');
  for (int j = 9; j >= 0; --j)
    s[9 - j] = kDigits[(bits >> (4 * j)) & 0xFULL];
  return s;
}

bool hex10_parse(std::string_view h, std::uint64_t& out) {
  if (h.size() != 10)
    return false;
  std::uint64_t v = 0;
  for (const char c : h) {
    int d = -1;
    if (c >= '0' && c <= '9')
      d = c - '0';
    else if (c >= 'a' && c <= 'f')
      d = c - 'a' + 10;
    else
      return false; // uppercase is NOT this grammar (id_valid is lowercase)
    v = (v << 4) | static_cast<std::uint64_t>(d);
  }
  out = v;
  return true;
}

// The store's own bound (kMaxIdRetries = 64 at store.cpp's mint): the scan that
// dodges already-known ids gives up after this many candidates and REFUSES.
constexpr int kMintScanBound = 64;
constexpr std::uint64_t kIdSpace = 1ull << 40; // 40 random bits, per store.hpp

} // namespace

Result mint_monotonic(MintState& st, const std::set<std::string>& known, std::string_view ts,
                      std::string& out) {
  out.clear();
  // An id run is only verifiable against a stamp the store itself would
  // accept, so a malformed ts is refused rather than folded into a run key.
  if (!store::ts_valid(ts)) {
    return Result::fail(Code::BadArgs,
                        "cannot mint an id: ts \"" + std::string(ts) +
                            "\" is not a valid event stamp",
                        "memoryd stamps server-now (YYYY-MM-DDTHH:MM:SSZ); an unstampable run "
                        "cannot pin the fold order, so nothing was minted");
  }
  const std::string second(ts.substr(0, 19)); // the ts WITHOUT the trailing Z
  if (!st.seeded || st.second != second) {
    // Fresh run for this second. The BASE is drawn from the store's generator
    // (its own 64-retry bounded search, already uniqueness-checked against
    // `known`), then the run walks UP from it — order, not entropy, is what
    // this adds (store.hpp:117-122: "the boundary is uniqueness, not entropy
    // quality").
    std::string base_id;
    if (Result r = store::next_unique_id(known, base_id); !r.ok())
      return r;
    std::uint64_t base = 0;
    if (base_id.size() != 12 || base_id.rfind("c-", 0) != 0 ||
        !hex10_parse(std::string_view(base_id).substr(2), base)) {
      return Result::fail(Code::Internal,
                          "the id generator returned an id outside ^c-[0-9a-f]{10}$",
                          "store-code bug class: mint refuses rather than write an uncheckable id");
    }
    st.second = second;
    st.next = base;
    st.seeded = true;
  }
  for (int i = 0; i < kMintScanBound; ++i) {
    if (st.next >= kIdSpace) {
      // Wrapping would mint BELOW ids already written in this second and break
      // the fold-order law the run exists to guarantee: refuse, honestly.
      return Result::fail(Code::StoreRejected,
                          "id run exhausted the 40-bit space above ts second " + second,
                          "the event id space above this stamp is used up; nothing was minted");
    }
    const std::string cand = "c-" + hex10_of(st.next);
    ++st.next; // advance FIRST: the next mint in this second is strictly above
    if (!known.count(cand)) {
      out = cand;
      return Result::success();
    }
  }
  return Result::fail(
      Code::StoreRejected,
      "id generation refused: " + std::to_string(kMintScanBound) +
          " consecutive candidates in the ts-" + second + " run were already known",
      "retry the commit; a 2^40 space needs no clearing here (the store's own bound law)");
}

// ---- window manager ---------------------------------------------------------

Json WindowManager::status_json() const {
  // OQ-14 RULED: runner-dependent fields are honest nulls until P4 — "Null +
  // gray, never a story" (§6 L146). windows_run is the one number this
  // process can actually observe (and in P3 it is a measured zero: no runner
  // binary exists to run; nothing here pretends otherwise).
  return obj({{"windows_run", Json::make_uint(windows_run_)},
              {"compute_seconds_7nights", Json()},
              {"duty_cycle_7nights", Json()},
              {"remote_availability", Json()}});
}

// ---- service: init + state --------------------------------------------------

Result Service::init() {
  std::lock_guard<std::mutex> lk(mu_);
  if (cfg_.store_root.empty() || cfg_.queue_dir.empty()) {
    return Result::fail(Code::Internal, "service config has no store_root/queue_dir",
                        "the loader refuses those first — a wiring bug reached init()");
  }
  std::error_code ec;
  if (!fsx::is_directory(cfg_.store_root, ec)) {
    return Result::fail(Code::StoreRejected,
                        "store root \"" + cfg_.store_root + "\" is not a directory" +
                            (ec ? ": " + ec.message() : ""),
                        "memoryd is the only writer of an initialized store; run memoryctl init "
                        "on the store root first");
  }
  // meta/schema.json when present: the store's own document (OQ-12 (a) law —
  // "field/op/id/size limits, machine-checked"); absent = StoreSchema
  // defaults, which is exactly what memoryctl does with no schema file.
  const std::string schema_path = cfg_.store_root + "/meta/schema.json";
  if (fsx::exists(schema_path, ec) && !ec) {
    std::ifstream f(schema_path, std::ios::binary);
    if (!f) {
      return Result::fail(Code::StoreRejected,
                          "cannot open \"" + schema_path + "\": " + std::strerror(errno),
                          "inspect the store before retry");
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (f.bad()) {
      return Result::fail(Code::StoreRejected, "cannot read \"" + schema_path + "\"",
                          "inspect the store before retry");
    }
    if (Result sp = store::schema_parse(ss.str(), schema_); !sp.ok())
      return sp;
  }
  if (Result ql = queue_.load(cfg_.queue_dir, cfg_.queue_max); !ql.ok())
    return ql;
  // [SF-2] The sessions side-table loads here, fail-closed like the queue: a
  // corrupt index line refuses init rather than serving a half-truth.
  if (Result sl = load_sessions_locked(); !sl.ok())
    return sl;
  // [ATT 2026-12-13] The two attachment tables load the same way — a corrupt row
  // refuses init rather than reporting a coverage answer built on a half-read
  // table. Held-ness is re-measured inside the loader, never granted by a row.
  if (Result ol = load_objects_locked(); !ol.ok())
    return ol;
  if (Result ml = load_manifests_locked(); !ml.ok())
    return ml;
  if (Result rl = reload_locked(); !rl.ok())
    return rl;
  loaded_ = true;
  Result ok;
  ok.detail = "events=" + std::to_string(event_lines_.size()) +
              " live_claims=" + std::to_string(live_.size()) +
              " queue=" + std::to_string(queue_.depth()) +
              " sessions=" + std::to_string(sess_rows_.size()) +
              " manifests=" + std::to_string(manifest_rows_.size()) +
              " objects_held=" + std::to_string(obj_held_.size()) +
              " objects_recorded=" + std::to_string(obj_rows_.size());
  return ok;
}

Result Service::reload_locked() {
  // Strong guarantee, store-loader style (config.hpp:44-45 "parse happens
  // locally"): build everything in locals, commit to members only on success.
  std::vector<std::string> lines;
  std::set<std::string> ids;
  const std::string events_dir = cfg_.store_root + "/events";
  store::ScanReport rep;
  store::scan_dir(events_dir, false, rep);
  if (rep.no_directory) {
    // A store with no events/ yet is EMPTY, not broken (the fresh-init path;
    // fold over zero lines yields the views-empty set, like memoryctl).
  } else if (!rep.io_error.empty()) {
    return Result::fail(Code::StoreRejected, "cannot scan events/: " + rep.io_error,
                        "inspect the store before retry");
  } else {
    for (const std::string& rel : rep.files) {
      if (!is_daily_name(rel))
        continue; // the store's own name law (lint enforces)
      std::vector<std::string> file_lines;
      Result rl = store::read_lines(events_dir + "/" + rel, file_lines);
      if (!rl.ok())
        return rl;
      for (std::string& l : file_lines)
        lines.push_back(std::move(l));
    }
  }
  // The store's deterministic state machine (fold order (ts,id)) is the ONLY
  // live-claim law — no second implementation here (drift law §7 L191).
  std::vector<store::FoldFile> files;
  if (Result fc = store::fold_collect(lines, files); !fc.ok()) {
    return Result::fail(Code::StoreRejected, "fold refused over the event set: " + fc.message,
                        fc.hint.empty() ? "run memoryctl lint" : fc.hint);
  }
  std::vector<ClaimRow> live;
  std::vector<std::pair<std::string, std::string>> docs;
  for (const store::FoldFile& f : files) {
    if (f.path.rfind("views/claims/", 0) != 0)
      continue; // context.md is not corpus
    std::istringstream iss(f.bytes);
    std::string line;
    while (std::getline(iss, line)) {
      if (line.empty())
        continue;
      Json::ParseErr perr;
      const auto cv = Json::parse(line, &perr);
      if (!cv || !cv->is_object()) {
        return Result::fail(Code::StoreRejected, "fold emitted an unparseable claim line",
                            "store-code bug class: re-run memoryctl fold --check");
      }
      ClaimRow row;
      if (const Json* j = cv->find("claim_id"); j && j->is_string())
        row.claim_id = j->as_string();
      if (const Json* j = cv->find("scope"); j && j->is_string())
        row.scope = j->as_string();
      if (const Json* j = cv->find("actor"); j && j->is_string())
        row.actor = j->as_string();
      if (const Json* j = cv->find("text"); j && j->is_string())
        row.text = j->as_string();
      if (const Json* j = cv->find("ts"); j && j->is_string())
        row.ts = j->as_string();
      if (const Json* src = cv->find("source"); src && src->is_object()) {
        if (const Json* r = src->find("kind"); r && r->is_string())
          row.source_kind = r->as_string();
        if (const Json* r = src->find("ref"); r && r->is_string())
          row.source_ref = r->as_string();
      }
      live.push_back(std::move(row));
    }
  }
  for (const ClaimRow& r : live)
    docs.push_back({r.claim_id, r.text});
  // seen ids = every event id AND claim id the store holds (store.hpp
  // next_unique_id law). fold_collect above already validated every line, so
  // a parse failure here is unreachable; the guard skips rather than trusts.
  std::string seed_ts; // highest (ts, id) on disk — seeds mint_ below
  std::string seed_id;
  for (const std::string& l : lines) {
    Json::ParseErr perr;
    const auto ev = Json::parse(l, &perr);
    if (!ev || !ev->is_object())
      continue;
    const Json* jid = ev->find("id");
    const Json* jcid = ev->find("claim_id");
    if (jid && jid->is_string())
      ids.insert(jid->as_string());
    if (jcid && jcid->is_string())
      ids.insert(jcid->as_string());
    // Seed material for the id run: the HIGHEST (ts, id) on disk, counting both
    // id fields of an event (a claim id is minted in its event's second, and
    // views order claims by claim_id — seeding above both is the stronger,
    // cheaper rule). fold order is (ts,id), so a restart inside one second must
    // continue above what that second already holds (law in .hpp).
    const Json* jts = ev->find("ts");
    if (!jts || !jts->is_string())
      continue;
    const std::string ev_ts = jts->as_string();
    for (const Json* c : {jid, jcid}) {
      if (!c || !c->is_string())
        continue;
      const std::string cid = c->as_string();
      if (ev_ts > seed_ts || (ev_ts == seed_ts && cid > seed_id)) {
        seed_ts = ev_ts;
        seed_id = cid;
      }
    }
  }
  // P14-2 §1c — the DERIVED lifecycle projection (§1a: in-memory only; no new
  // views/ file, so fold byte-identity and fold --check stay untouched).
  // Walked from the events in the fold's own order (ts,id) with the fold's own
  // ruled transitions (P14-1, the lead's flags F1-F6 RULED). It never
  // re-decides anything the fold refused: fold_collect over THIS exact event
  // set succeeded above, so every transition below was legal when committed.
  // A claim with no lifecycle event simply lands on "enabled" — the
  // zero-migration reading (§1d).
  struct EvKey {
    std::string ts, id;
    Json ev;
  };
  std::vector<EvKey> lcevs;
  lcevs.reserve(lines.size());
  for (const std::string& l : lines) {
    Json::ParseErr perr;
    auto ev = Json::parse(l, &perr);
    if (!ev || !ev->is_object())
      continue; // unreachable: fold_collect parsed these
    EvKey k;
    if (const Json* j = ev->find("ts"); j && j->is_string())
      k.ts = j->as_string();
    if (const Json* j = ev->find("id"); j && j->is_string())
      k.id = j->as_string();
    k.ev = std::move(*ev);
    lcevs.push_back(std::move(k));
  }
  std::sort(lcevs.begin(), lcevs.end(), [](const EvKey& a, const EvKey& b) {
    if (a.ts != b.ts)
      return a.ts < b.ts;
    return a.id < b.id;
  });
  std::map<std::string, LifecycleRow> lc;
  auto stamp_lifecycle = [&lc](const Json& e, const char* state) {
    const Json* jc = e.find("claim_id");
    if (!jc || !jc->is_string())
      return;
    LifecycleRow& r = lc[jc->as_string()];
    r.claim_id = jc->as_string();
    r.state = state;
    if (const Json* j = e.find("actor"); j && j->is_string())
      r.actor = j->as_string();
    if (const Json* j = e.find("ts"); j && j->is_string())
      r.ts_lifecycle = j->as_string();
    if (const Json* j = e.find("text"); j && j->is_string())
      r.reason = j->as_string();
  };
  for (const EvKey& k : lcevs) {
    const Json& e = k.ev;
    const Json* jcid = e.find("claim_id");
    if (!jcid || !jcid->is_string())
      continue;
    const std::string cid = jcid->as_string();
    LifecycleRow& r = lc[cid];
    r.claim_id = cid;
    std::string op;
    if (const Json* j = e.find("op"); j && j->is_string())
      op = j->as_string();
    if (op == "assert" || op == "amend") {
      if (const Json* j = e.find("scope"); j && j->is_string())
        r.scope = j->as_string();
      if (const Json* j = e.find("text"); j && j->is_string())
        r.text = j->as_string();
      if (const Json* j = e.find("ts"); j && j->is_string())
        r.claim_ts = j->as_string();
      if (const Json* j = e.find("actor"); j && j->is_string())
        r.claim_actor = j->as_string();
      if (const Json* src = e.find("source"); src && src->is_object()) {
        if (const Json* j = src->find("kind"); j && j->is_string())
          r.source_kind = j->as_string();
        if (const Json* j = src->find("ref"); j && j->is_string())
          r.source_ref = j->as_string();
        if (const Json* j = src->find("quote"); j && j->is_string()) {
          r.source_quote = j->as_string();
        }
      }
      // assert births the claim ENABLED; amend changes content and never
      // clears a review mark — the store's branch mirrored, not re-derived.
      if (op == "assert" || r.state.empty())
        r.state = "enabled";
    } else if (op == "demote" || op == "retire") {
      stamp_lifecycle(e, "dropped"); // terminal: no un-drop op exists (§1b)
    } else if (op == "disable") {
      stamp_lifecycle(e, "disabled");
    } else if (op == "enable") {
      stamp_lifecycle(e, "enabled");
    } else if (op == "flag") {
      stamp_lifecycle(e, "review"); // live throughout (visible-but-inert, §5)
    } else if (op == "unflag") {
      stamp_lifecycle(e, "enabled");
    }
    // link/note change no state (edges and annotations; "history is never
    // edited" — the events keep them).
    if (const Json* sup = e.find("supersedes"); sup && sup->is_string()) {
      LifecycleRow& s = lc[sup->as_string()]; // map insert keeps other refs valid
      s.claim_id = sup->as_string();
      s.state = "dropped"; // §1c: superseded targets are DROPPED state
      if (const Json* j = e.find("ts"); j && j->is_string())
        s.ts_lifecycle = j->as_string();
      if (const Json* j = e.find("actor"); j && j->is_string())
        s.actor = j->as_string();
    }
  }
  // Tier is the SAME actor-keyed law the status census uses (P3-OQ-11), plus
  // the one P14 rule: a dropped claim reads t4 wherever its actor pointed.
  for (auto& kv : lc) {
    LifecycleRow& r = kv.second;
    if (r.state.empty())
      r.state = "enabled"; // §1d: pre-P14 rows read enabled
    if (r.state == "dropped")
      r.tier = "t4";
    else if (r.claim_actor == kActorConsolidation)
      r.tier = "t2";
    else if (r.claim_actor == kActorOperator)
      r.tier = "t3";
    else
      r.tier = "t1";
  }
  // The browse-only BM25 corpus (§2a/§8-3): EVERY claim, disabled and dropped
  // included. `index_` below is built from `live_` ONLY and is never widened —
  // recall and context keep their exclusion by construction.
  std::vector<std::pair<std::string, std::string>> docs_all;
  docs_all.reserve(lc.size());
  for (const auto& kv : lc) {
    if (kv.second.text.empty())
      continue; // an id with no assert has nothing to rank
    docs_all.push_back({kv.first, kv.second.text});
  }
  // Success: commit to members (this is the only write path to the state).
  event_lines_ = std::move(lines);
  seen_ids_ = std::move(ids);
  // Seed the run from disk truth. Anything unparseable leaves mint_ untouched:
  // the next mint then draws a FRESH base (still unique — the scan below
  // `known` — just not order-guaranteed for that one second), which is exactly
  // the pre-P4-prep behavior and never worse.
  if (seed_ts.size() == 20 && seed_id.size() == 12 && seed_id.rfind("c-", 0) == 0 &&
      store::ts_valid(seed_ts)) {
    std::uint64_t seed_bits = 0;
    if (hex10_parse(std::string_view(seed_id).substr(2), seed_bits)) {
      mint_.second = seed_ts.substr(0, 19);
      mint_.next = seed_bits + 1;
      mint_.seeded = true;
    }
  }
  live_ = std::move(live);
  commit_census_locked();
  index_.rebuild(std::move(docs));
  lc_ = std::move(lc);                     // P14-2: the projection is per-reload truth
  index_all_.rebuild(std::move(docs_all)); // P14-2: browse-only index, beside index_
  return Result::success();
}

void Service::commit_census_locked() {
  // T4 census (§3 L87: "T4 retired, superseded, or incorrect — audit-only,
  // excluded from every recall"): the claims that left the live set. Counted
  // from the events themselves — the events ARE the audit record (store.cpp
  // L1011 wording). A demote/retire QUEUE entry is not an event, so queued
  // model requests never count here (they were not applied — honest).
  std::set<std::string> dead;
  for (const std::string& l : event_lines_) {
    Json::ParseErr perr;
    const auto ev = Json::parse(l, &perr);
    if (!ev || !ev->is_object())
      continue;
    if (const Json* op = ev->find("op"); op && op->is_string()) {
      if (op->as_string() == "demote" || op->as_string() == "retire") {
        if (const Json* c = ev->find("claim_id"); c && c->is_string()) {
          dead.insert(c->as_string());
        }
      }
    }
    if (const Json* sup = ev->find("supersedes"); sup && sup->is_string()) {
      dead.insert(sup->as_string());
    }
  }
  t4_count_ = dead.size();
}

Result Service::ensure_loaded_locked() {
  if (loaded_)
    return Result::success();
  return reload_locked();
}

Result Service::regen_views_locked() {
  // memoryd is the only writer at runtime (§2 L43), so after each accepted op
  // it regenerates views/ with the STORE's own fold code — same bytes, no
  // fork. Writing is tmp+rename per file, and the claims set is replaced
  // wholesale (a fold with fewer scopes must not leave stale scope files).
  std::vector<store::FoldFile> files;
  if (Result fc = store::fold_collect(event_lines_, files); !fc.ok())
    return fc;
  const fsx::path root(cfg_.store_root);
  std::error_code ec;
  // Wholesale replace of views/claims: the canonical scan_dir names the stale
  // set (a fold with fewer scopes must not leave stale scope files behind —
  // that WOULD be view drift, and fold_check would catch it anyway).
  const std::string claims_dir = (root / "views" / "claims").string();
  store::ScanReport sr;
  store::scan_dir(claims_dir, false, sr);
  if (sr.no_directory) {
    // fresh store: nothing stale; the file writes below create the directory.
  } else if (!sr.io_error.empty()) {
    return Result::fail(Code::StoreRejected,
                        "cannot scan views/claims for stale files: " + sr.io_error,
                        "inspect the store before retry");
  } else {
    for (const std::string& rel : sr.files) {
      if (rel.size() < 6 || rel.compare(rel.size() - 6, 6, ".jsonl") != 0)
        continue;
      fsx::remove(claims_dir + "/" + rel, ec);
      if (ec) {
        return Result::fail(Code::StoreRejected,
                            "cannot remove stale view \"" + rel + "\": " + ec.message(),
                            "inspect the store before retry");
      }
    }
  }
  for (const store::FoldFile& f : files) {
    const fsx::path full = root / f.path; // store-relative identity
    fsx::create_directories(full.parent_path(), ec);
    if (ec) {
      return Result::fail(Code::StoreRejected, "cannot create views directory: " + ec.message(),
                          "check the store root before retry");
    }
    const std::string tmp = full.string() + ".tmp";
    {
      std::ofstream w(tmp, std::ios::trunc | std::ios::binary);
      if (!w) {
        return Result::fail(Code::StoreRejected,
                            "cannot open \"" + tmp + "\" for write: " + std::strerror(errno),
                            "inspect the store before retry");
      }
      w << f.bytes;
      w.flush();
      if (!w) {
        return Result::fail(Code::StoreRejected, "view write failed after open: \"" + tmp + "\"",
                            "the previous file is untouched; inspect before retry");
      }
    }
    fsx::rename(tmp, full, ec);
    if (ec) {
      return Result::fail(Code::StoreRejected, "cannot replace \"" + f.path + "\": " + ec.message(),
                          "the .tmp file remains for inspection");
    }
  }
  last_views_paths_ = files.size(); // measurement kept for a future views-only subject; the write
                                    // path (REVISED law) never emits subject-B
  Result ok;
  ok.detail = "views regenerated: " + std::to_string(files.size()) + " files";
  return ok;
}

// ---- tools/list -------------------------------------------------------------

Json Service::tool_list() {
  // Built inside-out with named locals — the flat style control_server.cpp:280-281
  // mandates after its brace-maze incident. Every schema carries
  // "additionalProperties": false (§3 wire precedent :104-105 of the brief).
  Json status_schema = obj({{"type", str("object")},
                            {"properties", obj({})},
                            {"additionalProperties", Json::make_bool(false)}});

  Json ctx_props = obj(
      {{"scope", obj({{"type", str("string")},
                      {"description", str("scope filter: fleet, <box>, project:<token>, prefs")}})},
       {"budget", obj({{"type", str("integer")},
                       {"description", str("max bytes of the block (whole stamped lines only); "
                                           "default is server-configured")}})}});
  Json ctx_schema = obj({{"type", str("object")},
                         {"properties", std::move(ctx_props)},
                         {"additionalProperties", Json::make_bool(false)}});

  Json rec_props = obj(
      {{"query", obj({{"type", str("string")}, {"description", str("BM25 query text")}})},
       {"scope", obj({{"type", str("string")}, {"description", str("scope filter")}})},
       {"k",
        obj({{"type", str("integer")},
             {"description", str("max results (1..server cap); default server-configured")}})}});
  Json rec_schema = obj({{"type", str("object")},
                         {"properties", std::move(rec_props)},
                         {"required", arr({str("query")})},
                         {"additionalProperties", Json::make_bool(false)}});

  Json src_props = obj(
      {{"kind", obj({{"type", str("string")},
                     {"description", str("doc | probe | session | web | operator")}})},
       {"ref",
        obj({{"type", str("string")}, {"description", str("evidence reference (path/url/id)")}})},
       {"quote",
        obj({{"type", str("string")},
             {"description", str("mandatory quote — summary-only is illegal (PLAN §3)")}})}});
  Json src_schema = obj({{"type", str("object")},
                         {"properties", std::move(src_props)},
                         {"required", arr({str("kind"), str("ref"), str("quote")})},
                         {"additionalProperties", Json::make_bool(false)}});
  Json refs_schema = obj({{"type", str("array")}, {"items", obj({{"type", str("string")}})}});
  Json wr_props = obj(
      {{"op", obj({{"type", str("string")},
                   {"description", str("assert | demote | retire | disable | flag "
                                       "(the last four are queued for rules, never "
                                       "applied here; amend/link/note pending the ruling "
                                       "SPEC#claim-op-matrix carries)")}})},
       {"claim_id", obj({{"type", str("string")},
                         {"description", str("target claim "
                                             "(demote/retire/disable/flag "
                                             "only); ids are machine-generated "
                                             "c-<10hex>")}})},
       {"text", obj({{"type", str("string")}, {"description", str("claim text (assert)")}})},
       {"scope", obj({{"type", str("string")}, {"description", str("claim scope (assert)")}})},
       {"source", std::move(src_schema)},
       {"refs", std::move(refs_schema)},
       {"valid_from",
        obj({{"type", str("string")}, {"description", str("ISO-8601 UTC YYYY-MM-DDTHH:MM:SSZ")}})},
       {"valid_to",
        obj({{"type", str("string")}, {"description", str("ISO-8601 UTC YYYY-MM-DDTHH:MM:SSZ")}})},
       {"confidence", obj({{"type", str("number")}, {"description", str("0..1")}})}});
  Json wr_schema = obj({{"type", str("object")},
                        {"properties", std::move(wr_props)},
                        {"required", arr({str("op")})},
                        {"additionalProperties", Json::make_bool(false)}});

  Json t_write = obj(
      {{"name", str("memory_write")},
       {"description", str("validate → commit → return claim_id, or [STORE_REJECTED] + hint. "
                           "Demote/retire/disable/flag are queued for rules, not applied by the "
                           "model — the operator path applies lifecycle actions.")},
       {"inputSchema", std::move(wr_schema)}});
  Json t_recall =
      obj({{"name", str("memory_recall")},
           {"description", str("BM25 over claims; returns claim text + source refs, never raw T0. "
                               "T4 excluded from every recall.")},
           {"inputSchema", std::move(rec_schema)}});
  Json t_context =
      obj({{"name", str("memory_context")},
           {"description", str("deterministic, budgeted session-start block from T1-T3, every line "
                               "stamped with its ts and ref")},
           {"inputSchema", std::move(ctx_schema)}});
  Json t_status =
      obj({{"name", str("memory_status")},
           {"description",
            str("board: counts by tier/scope, queue depth, last fold sha, compute-seconds "
                "and duty-cycle last 7 nights, remote availability")},
           {"inputSchema", std::move(status_schema)}});
  return obj({{"tools", arr({std::move(t_write), std::move(t_recall), std::move(t_context),
                             std::move(t_status)})}});
}

// ---- handle_rpc: the MCP envelope (landed control wire behavior) -----------

bool Service::handle_rpc(const std::string& body, std::string& out_body,
                         bool& out_is_notification) {
  out_is_notification = false;
  out_body.clear();
  // The request-encoding boundary (core/json.hpp: requestEncoding). A UTF-8 BOM is
  // a byte-order mark, not content, so it is dropped BEFORE the strict parse runs -
  // otherwise every client that files UTF-8 with a mark has to pre-strip it, and
  // the answer it gets is the decoder's "unexpected character" (measured live on
  // X1 2026-12-03). A UTF-16 mark is not transcoded here - that would be an
  // invention - so the refusal names the charset the wire expects. Every other
  // decoder refusal (lone surrogate, bad continuation, depth, duplicate keys) is
  // untouched and keeps its own message.
  std::string_view text = body;
  switch (requestEncoding(body)) {
  case RequestEncoding::kStripUtf8Bom:
    text = std::string_view(body.data() + kUtf8BomBytes, body.size() - kUtf8BomBytes);
    break;
  case RequestEncoding::kUtf16Mark:
    out_body = rpc::error(Json(), -32700,
                          "parse error: expected UTF-8 without BOM; the body opens "
                          "with a UTF-16 byte-order mark")
                   .dump();
    return true;
  case RequestEncoding::kNone:
    break;
  }
  Json::ParseErr perr;
  const auto doc = Json::parse(text, &perr);
  if (!doc.has_value()) {
    out_body = rpc::error(Json(), -32700, "parse error: " + perr.message).dump();
    return true;
  }
  Json err_response;
  const auto preq = rpc::parse_request(*doc, &err_response);
  if (!preq.has_value()) {
    if (!err_response.is_null()) {
      out_body = err_response.dump();
      return true;
    }
    out_body = rpc::error(Json(), -32600, "invalid request").dump();
    return true;
  }
  // A notification gets no payload: 204, dump() omits Content-Length for it
  // (control precedent :404-407; http.hpp 204 law).
  if (preq->is_notification()) {
    out_is_notification = true;
    return true;
  }
  const Json& id = preq->id;
  if (preq->method == "initialize") {
    // Result shape pinned by the wire precedent (§3 brief :102):
    // {protocolVersion, capabilities:{tools:{}}, serverInfo:{name,version}};
    // serverInfo.name = "memory" — OQ-16 RULED (kServerName memory).
    out_body = rpc::result(id, obj({{"protocolVersion", str("2024-11-05")},
                                    {"capabilities", obj({{"tools", obj({})}})},
                                    {"serverInfo", obj({{"name", str(kServerName)},
                                                        {"version", str(kServerVersion)}})}}))
                   .dump();
    return true;
  }
  if (preq->method == "tools/list") {
    out_body = rpc::result(id, tool_list()).dump();
    return true;
  }
  if (preq->method == "tools/call") {
    if (!preq->params.is_object()) {
      out_body = rpc::error(id, -32602, "tools/call params must be an object").dump();
      return true;
    }
    const Json* name = preq->params.find("name");
    if (name == nullptr || !name->is_string()) {
      Json missing = tool_text("tools/call needs a string \"name\"", true, Json());
      out_body = rpc::result(id, std::move(missing)).dump();
      return true;
    }
    const Json* args = preq->params.find("arguments");
    Json out;
    if (args == nullptr) {
      const Json empty = obj({});
      call_tool(name->as_string(), empty, out);
    } else {
      call_tool(name->as_string(), *args, out);
    }
    out_body = rpc::result(id, std::move(out)).dump();
    return true;
  }
  if (preq->method == "ping") {
    out_body = rpc::result(id, obj({{"pong", Json::make_bool(true)}})).dump();
    return true;
  }
  out_body = rpc::error(id, -32601, "method not found: " + preq->method).dump();
  return true;
}

// ---- call_tool dispatch -----------------------------------------------------

void Service::call_tool(const std::string& tool, const Json& args, Json& out) {
  const Json* a = &args;
  const Json empty = obj({});
  if (a->is_null())
    a = &empty; // absent arguments = {} (tolerant like board_get)
  if (tool == "memory_write") {
    tool_write(*a, out);
    return;
  }
  if (tool == "memory_recall") {
    tool_recall(*a, out);
    return;
  }
  if (tool == "memory_context") {
    tool_context(*a, out);
    return;
  }
  if (tool == "memory_status") {
    tool_status(out);
    return;
  }
  // Unknown tool = TOOL error with the live list, NOT -32602 (control
  // precedent :365-368: "a client that shows the operator 'invalid params'
  // learns nothing"). The live list comes from tool_list() itself — it can
  // never go stale against the registry.
  const Json tl = tool_list();
  std::string names;
  if (const Json* tools = tl.find("tools"); tools && tools->is_array()) {
    for (const Json& t : tools->as_array()) {
      if (const Json* n = t.find("name"); n && n->is_string()) {
        if (!names.empty())
          names += ", ";
        names += n->as_string();
      }
    }
  }
  out = tool_text("unknown tool \"" + tool + "\"; tools/list has the live set (" + names + ")",
                  true, Json());
}

// ---- memory_write -----------------------------------------------------------

namespace {

bool key_in(std::string_view key, std::initializer_list<std::string_view> set) {
  for (std::string_view k : set) {
    if (k == key)
      return true;
  }
  return false;
}

// ---- git runner ([LEAD-RULED 2026-12-02 — P3-OQ-06/07 + micro-rulings A/B/C])
// memoryd is the store's runtime committer, synchronously per accepted write:
// event commit (through the hooks gate) → fold → stage views → views commit.
// Capture follows the memoryctl precedent (popen + slurp, memoryctl.cpp:103-109)
// hardened by that lane's own QA notes: bounded slurp (M-6), WEXITSTATUS
// (M-8), merged 2>&1 so the git stderr rides the failure detail verbatim (C).
// Identity is EXPLICIT -c flags on every commit — never ambient, never
// store-config (A); subjects exactly per B. NEVER --no-verify anywhere;
// NEVER auto-retry: a failed commit is a half-state a human must see.
constexpr const char* kGitName = "memoryd";
constexpr const char* kGitEmail = "memoryd@nuc.local";
constexpr std::size_t kGitCaptureCeil = 64 * 1024; // excess truncated honestly

// POSIX sh single-quote; escaped inner quotes so no config/store path can
// split words (paths are lint-constrained, but the runner does not trust that).
//
// Windows has no such thing as a safe quoting dialect for a shell it does not
// control: popen runs cmd.exe, which ignores single quotes entirely (so a POSIX
// quoted path arrives verbatim, apostrophes included) and still expands %VAR%
// inside double quotes. Rather than guess, the Windows branch quotes the way
// cmd.exe understands AND refuses anything containing a character cmd.exe would
// reinterpret — see cmd_unsafe below. Refusing is this runner's existing law for
// git: a human sees it, nothing is half-committed.
std::string shq(const std::string& s) {
#if defined(_WIN32)
  std::string out = "\"";
  for (const char c : s) {
    out += c;
  }
  out += "\"";
  return out;
#else
  std::string out = "'";
  for (const char c : s) {
    if (c == '\'') {
      out += "'\\''";
    } else {
      out += c;
    }
  }
  out += "'";
  return out;
#endif
}

#if defined(_WIN32)
// In cmd.exe's DOUBLE-quoted context `& | < > ^` are literal, so the two things
// that still break are a stray `"` (ends the quote, and the argument that follows
// is shell text) and `%` (expanded before quoting is even considered). Anything
// carrying either is refused, not escaped harder.
bool cmd_unsafe(const std::string& s) {
  for (const char c : s) {
    if (c == '"' || c == '%')
      return true;
  }
  return false;
}
#endif

struct GitRun {
  bool spawned = false;
  int status = 0;     // exit code (signal death reported as 128+sig)
  std::string output; // stdout+stderr merged, bounded
};

GitRun git_run(const std::string& root, const std::string& args) {
  GitRun g;
#if defined(_WIN32)
  // Fail closed before a shell ever sees it. `args` is built here from values this
  // daemon quoted (pathspec, subject), so the raw root is what is still checkable
  // at this depth; the caller validates its own raw pathspec/subject.
  if (cmd_unsafe(root)) {
    g.spawned = false;
    g.status = -1;
    g.output = "refusing to run git through cmd.exe: the store root contains a \" or % "
               "that cmd.exe would reinterpret. Nothing was staged or committed.";
    return g;
  }
#endif
  // Pins (not `-C`): the duty talks to THE store repo and never walks up into
  // an enclosing one, so a non-repo store fails deterministically instead of
  // silently committing someone else's tree.
  const std::string cmd =
      "git --git-dir " + shq(root + "/.git") + " --work-tree " + shq(root) + " " + args + " 2>&1";
#if defined(_WIN32)
  FILE* p = ::_popen(cmd.c_str(), "r");
#else
  FILE* p = ::popen(cmd.c_str(), "r");
#endif
  if (!p) {
    g.output = "popen failed: " + std::string(std::strerror(errno));
    return g;
  }
  std::size_t total = 0;
  bool capped = false;
  int c = 0;
  while ((c = std::fgetc(p)) != EOF) {
    if (total < kGitCaptureCeil) {
      g.output.push_back(static_cast<char>(c));
      ++total;
    } else {
      capped = true;
    }
  }
  if (capped)
    g.output += "...[truncated at 64 KiB]";
#if defined(_WIN32)
  const int raw = ::_pclose(p);
#else
  const int raw = ::pclose(p);
#endif
  g.spawned = (raw != -1);
  if (g.spawned)
#if defined(_WIN32)
    // MSVC's pclose answers the child's exit code as-is; no wait-status encoding.
    g.status = raw;
#else
    g.status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
#endif
  return g;
}

// One failure shape for every git step: code Internal, message names the step,
// detail carries the command + exit + verbatim output.
Result git_step(const GitRun& g, const std::string& what) {
  if (!g.spawned)
    return Result::fail(Code::Internal, what + ": cannot run git (" + g.output + ")",
                        "the store commit is memoryd's runtime duty (P3-NEW-01); fix git "
                        "access on this host");
  if (g.status == 0)
    return Result::success();
  Result r;
  r.code = Code::Internal;
  r.message = what + " refused (exit " + std::to_string(g.status) + ")";
  r.detail = g.output;
  r.hint = "never auto-retried by law; operator reconciles the half-state by hand";
  return r;
}

Result git_stage(const std::string& root, const std::string& pathspec) {
  const std::string args = "add -- " + shq(pathspec);
  return git_step(git_run(root, args), "git " + args);
}

// The ONLY commit path; identity flags on every call (A), subject is law (B).
Result git_commit_identity(const std::string& root, const std::string& subject) {
  const std::string args = "-c user.name=" + shq(kGitName) + " -c user.email=" + shq(kGitEmail) +
                           " commit -m " + shq(subject);
  return git_step(git_run(root, args), "git " + args);
}

// The split truth (micro-ruling C, message verbatim): the event stands on disk;
// the commit failed; nothing is undone, nothing is retried here.
Result git_split_truth(const std::string& claim_id, const std::string& ev_id,
                       const std::string& target, const std::string& cause) {
  Result r;
  r.code = Code::Internal;
  r.message = "event committed to disk, git commit failed";
  r.detail = "file " + target + " (claim " + claim_id + ", event " + ev_id + ") | " + cause;
  r.hint = "operator-visible half-state by law: git -C <store> add/commit by hand or fix the "
           "gate; the appended event is truth until then (append-only, no auto-retry)";
  return r;
}

} // namespace

void Service::tool_write(const Json& args, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  // Validate-before-side-effect, law by law, unknown key = refusal.
  if (!args.is_object()) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_write arguments must be an object",
                                      "tools/call arguments: {op, …}"));
    return;
  }
  for (const Json::Pair& m : args.members()) {
    if (!key_in(m.key, {"op", "claim_id", "text", "scope", "source", "refs", "valid_from",
                        "valid_to", "confidence"})) {
      out = refusal_result(
          Result::fail(Code::BadArgs, "memory_write: unknown parameter \"" + m.key + "\"",
                       "accepted: op, claim_id, text, scope, source, refs, valid_from, "
                       "valid_to, confidence — event id, ts, actor are machine-stamped and "
                       "tier is fold-derived (§3 L77, L108: a model may assert T1; only "
                       "rules and the operator may promote to T3 or retire)"));
      return;
    }
  }
  const Json* jop = args.find("op");
  if (jop == nullptr || !jop->is_string()) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_write needs a string \"op\"",
                                      "op ∈ assert | demote | retire | disable | flag "
                                      "(see tools/list)"));
    return;
  }
  const std::string op = jop->as_string();
  // Op matrix OPEN (the question rides SPEC#claim-op-matrix). ASSUMPTION = fail-safe
  // toward refusal (§7 L191-192): only the ops §4 L105/L108 name literally
  // are accepted; the rest refuse with an actionable next step.
  if (op == "amend" || op == "link" || op == "note") {
    out = refusal_result(
        Result::fail(Code::BadArgs, "op=\"" + op + "\" is not open to the model yet",
                     "the model-submittable op matrix is plan-OPEN (SPEC#claim-op-matrix); "
                     "memory_write currently accepts assert (T1 propose) and demote/retire "
                     "(queued for rules). Ask the operator to rule it — the question is "
                     "carried as law at SPEC#claim-op-matrix."));
    return;
  }
  // P14-2 §2c [LEAD-RULED 2026-12-02 — §8-1/§8-2]: disable and flag join the
  // QUEUED set. A model may PROPOSE them; applying them is the operator path
  // (POST /api/lifecycle). enable/unflag stay out — restoring or clearing a
  // mark is not a model call, and the pair's undo halves ride the same
  // operator surface.
  if (op != "assert" && op != "demote" && op != "retire" && op != "disable" && op != "flag") {
    out = refusal_result(
        Result::fail(Code::BadArgs, "invalid op \"" + op + "\"",
                     "op ∈ assert | demote | retire | disable | flag | amend | link | note "
                     "(§3 L76); amend/link/note refused pending the ruling "
                     "SPEC#claim-op-matrix carries"));
    return;
  }
  for (const Json::Pair& m : args.members()) {
    const bool ok = (m.key == "op") ||
                    (op == "assert" && key_in(m.key, {"text", "scope", "source", "refs",
                                                      "valid_from", "valid_to", "confidence"})) ||
                    ((op == "demote" || op == "retire" || op == "disable" || op == "flag") &&
                     m.key == "claim_id");
    if (!ok) {
      out = refusal_result(
          Result::fail(Code::BadArgs, "op=\"" + op + "\" does not take parameter \"" + m.key + "\"",
                       "assert takes text, scope, source (refs/valid_from/valid_to/confidence "
                       "optional); demote/retire/disable/flag take claim_id only — ids are "
                       "machine-generated (§3 L77)"));
      return;
    }
  }
  const std::string ts = now_utc();
  if (ts.empty()) {
    out = refusal_result(
        Result::fail(Code::Internal, "cannot read the UTC clock for the event stamp",
                     "refusing to write an unstampable event (ts is mandatory, §3 L77)"));
    return;
  }

  // ---- demote / retire / disable / flag: queued, never applied ------------
  // (§4 L105 verbatim law for demote/retire; [P14-2 §2c] the two proposed
  // lifecycle actions ride the SAME path — a queue entry, no event, the claim
  // stays exactly as it was. "queued; rules apply it" is the whole answer.)
  if (op == "demote" || op == "retire" || op == "disable" || op == "flag") {
    const Json* jcid = args.find("claim_id");
    if (jcid == nullptr || !jcid->is_string() || !store::id_valid(jcid->as_string())) {
      out = refusal_result(
          Result::fail(Code::BadArgs, "op=\"" + op + "\" needs claim_id matching ^c-[0-9a-f]{10}$",
                       "memory_recall results carry claim_id; ids are machine-generated (§3 L77)"));
      return;
    }
    if (Result rl = ensure_loaded_locked(); !rl.ok()) {
      out = refusal_result(rl);
      return;
    }
    const std::string cid = jcid->as_string();
    bool live_found = false;
    for (const ClaimRow& r : live_) {
      if (r.claim_id == cid) {
        live_found = true;
        break;
      }
    }
    if (!live_found) {
      out = refusal_result(Result::fail(
          Code::BadArgs, "op=\"" + op + "\" names claim " + cid + " which is not a live claim",
          "the queued actions all target a live claim (retire/demote to T4, "
          "§3 L87; disable/flag to mark it); memory_recall lists the live ones"));
      return;
    }
    QueueEntry e;
    e.kind = op;
    e.claim_id = cid;
    e.actor = std::string(kActorModel);
    e.ts = ts;
    Result qp = queue_.push(e);
    if (!qp.ok()) {
      out = refusal_result(qp); // QUEUE_FULL rides through with its own token
      return;
    }
    out = tool_text("queued: " + op + " of claim " + cid +
                        "; rules apply it, not this process (a model may not "
                        "retire, demote, disable or flag directly — §4 L105, "
                        "P14 §8-2)",
                    false,
                    obj({{"op", str(op)},
                         {"claim_id", str(cid)},
                         {"queued", Json::make_bool(true)},
                         {"applies_by", str("rules (window drain), not memoryd")}}));
    return;
  }

  // ---- op=assert: validate → commit → claim_id ----
  if (args.find("claim_id") != nullptr) {
    out = refusal_result(Result::fail(
        Code::BadArgs, "op=assert does not take claim_id — claim ids are machine-generated",
        "^c-[0-9a-f]{10}$ ids mint by the store writer (§3 L77); memoryd returns "
        "the new claim_id on success"));
    return;
  }
  const Json* jtext = args.find("text");
  if (jtext == nullptr || !jtext->is_string() || jtext->as_string().empty()) {
    out = refusal_result(Result::fail(Code::BadArgs, "op=assert needs a non-empty string text",
                                      "the claim text — one atomic assertion"));
    return;
  }
  const Json* jscope = args.find("scope");
  if (jscope == nullptr || !jscope->is_string() || !store::scope_known(jscope->as_string())) {
    out = refusal_result(Result::fail(Code::BadArgs, "op=assert needs a known scope",
                                      "scopes: fleet, <box>, project:<token>, prefs (§4 L108)"));
    return;
  }
  const Json* jsrc = args.find("source");
  if (jsrc == nullptr || !jsrc->is_object()) {
    out = refusal_result(
        Result::fail(Code::BadArgs, "op=assert needs a source object {kind,ref,quote}",
                     "every claim carries evidence; source.quote is mandatory — summary-only "
                     "is illegal (§3 L89-90)"));
    return;
  }
  for (const Json::Pair& m : jsrc->members()) {
    if (!key_in(m.key, {"kind", "ref", "quote"})) {
      out = refusal_result(Result::fail(Code::BadArgs, "source has unknown field \"" + m.key + "\"",
                                        "source fields: kind, ref, quote (§3 L75-77)"));
      return;
    }
  }
  const Json* jkind = jsrc->find("kind");
  const Json* jref = jsrc->find("ref");
  const Json* jquote = jsrc->find("quote");
  if (jkind == nullptr || !jkind->is_string() ||
      !key_in(jkind->as_string(), {"doc", "probe", "session", "web", "operator"}) ||
      jref == nullptr || !jref->is_string() || jref->as_string().empty()) {
    // NOTE fix-loop: the QUOTE check deliberately lives in the store module
    // (validate_event: "source.quote missing or empty (summary-only is illegal)") —
    // one authority for the quote law, refusal code is the store's (STORE_REJECTED),
    // matching §4 L105's pinned "[STORE_REJECTED]" for a summary-only attempt.
    out = refusal_result(Result::fail(
        Code::BadArgs, "source needs kind ∈ doc|probe|session|web|operator and non-empty ref",
        "kind law §3 L89-90; the quote is the evidence"));
    return;
  }
  const Json* jrefs = args.find("refs");
  if (jrefs != nullptr && !jrefs->is_null()) {
    if (!jrefs->is_array()) {
      out = refusal_result(Result::fail(Code::BadArgs, "refs must be an array of strings",
                                        "refs elements: claim id or http(s) URL (store law)"));
      return;
    }
    for (const Json& el : jrefs->as_array()) {
      if (!el.is_string()) {
        out = refusal_result(Result::fail(Code::BadArgs, "refs elements must be strings",
                                          "refs: [\"c-…\"|\"https://…\"]"));
        return;
      }
    }
  }
  for (std::string_view k : {"valid_from", "valid_to"}) {
    const Json* f = args.find(k);
    if (f != nullptr && !f->is_null() && (!f->is_string() || !store::ts_valid(f->as_string()))) {
      out = refusal_result(
          Result::fail(Code::BadArgs, std::string(k) + " must be ISO-8601 UTC YYYY-MM-DDTHH:MM:SSZ",
                       "lexicographic == chronological (store OQ-13 (a) law)"));
      return;
    }
  }
  const Json* jconf = args.find("confidence");
  if (jconf != nullptr && !jconf->is_null()) {
    if (!jconf->is_number() || jconf->as_double() < 0.0 || jconf->as_double() > 1.0) {
      out = refusal_result(Result::fail(Code::BadArgs, "confidence must be a number in [0,1]",
                                        "or omit it (nulls not zeros)"));
      return;
    }
  }
  if (Result rl = ensure_loaded_locked(); !rl.ok()) {
    out = refusal_result(rl);
    return;
  }
  // Machine-generated ids — [P4-prep AUDIT FIX] through the store's generator
  // (40 random bits per base) but MONOTONIC WITHIN THE ts SECOND: fold order is
  // (ts,id) (store.cpp:1003-1007) and ts has second precision, so ids minted in
  // one second must ascend in mint order or a dependent pair folds before its
  // lineage and the whole fold refuses (law + measurements in memoryd_svc.hpp).
  std::string ev_id;
  if (Result r = mint_monotonic(mint_, seen_ids_, ts, ev_id); !r.ok()) {
    out = refusal_result(Result::fail(r.code == Code::Ok ? Code::Internal : r.code,
                                      "cannot mint an event id: " + r.message, r.hint));
    return;
  }
  // The claim id must dodge BOTH new ids — but seen_ids_ itself stays clean
  // (commit_event refuses any id already "in the store", and the new event id
  // is not in the store yet: the copy reserves, the original commits). The run
  // continues, so the claim id is strictly above the event id of this write.
  std::set<std::string> reserved = seen_ids_;
  reserved.insert(ev_id);
  std::string claim_id;
  if (Result r = mint_monotonic(mint_, reserved, ts, claim_id); !r.ok()) {
    out = refusal_result(Result::fail(r.code == Code::Ok ? Code::Internal : r.code,
                                      "cannot mint a claim id: " + r.message, r.hint));
    return;
  }
  // Build the event; canonical_event emits §3's own field order (L75-77).
  std::vector<Json::Pair> srcm;
  srcm.push_back({"kind", str(jkind->as_string())});
  srcm.push_back({"ref", str(jref->as_string())});
  srcm.push_back(
      {"quote", str(jquote && jquote->is_string() ? jquote->as_string() : std::string())});
  std::vector<Json::Pair> m;
  m.push_back({"id", str(ev_id)});
  m.push_back({"op", str("assert")});
  m.push_back({"claim_id", str(claim_id)});
  m.push_back({"ts", str(ts)});
  m.push_back({"scope", str(jscope->as_string())});
  m.push_back({"actor", str(std::string(kActorModel))}); // never model-supplied (OQ-22 trap)
  m.push_back({"text", str(jtext->as_string())});
  m.push_back({"source", Json::make_object(std::move(srcm))});
  m.push_back({"asserted_at", str(ts)});
  if (const Json* f = args.find("valid_from"); f && !f->is_null())
    m.push_back({"valid_from", *f});
  if (const Json* f = args.find("valid_to"); f && !f->is_null())
    m.push_back({"valid_to", *f});
  if (jconf != nullptr && !jconf->is_null())
    m.push_back({"confidence", *jconf});
  if (jrefs != nullptr && !jrefs->is_null())
    m.push_back({"refs", *jrefs});
  const Json ev = Json::make_object(std::move(m));
  std::string line;
  if (Result r = store::canonical_event(ev, line); !r.ok()) {
    out = refusal_result(r);
    return;
  }
  std::string target;
  Result cr = store::commit_event(cfg_.store_root, line, schema_, seen_ids_, target);
  if (!cr.ok()) {
    // The store refused; NOTHING landed (its S-3 law). [STORE_REJECTED] +
    // hint is the pinned literal (§4 L105).
    Result r = cr;
    if (r.hint.empty())
      r.hint = "fix the payload per the message; recall/search the live set";
    out = refusal_result(r);
    return;
  }
  // The commit LANDED on disk (append-only). Now the runtime commit duty
  // (REVISED P3-NEW-01, P1.av ruling): ONE commit per accepted write —
  // append (done above: disk truth) → RELOAD (fold source = disk truth) →
  // fold views → stage events + changed views → SINGLE commit, subject-A.
  // The store's own pre-commit gate is then green BY CONSTRUCTION:
  // fold(staged events) == staged views. Subject-B ("memoryd: fold views
  // (N paths)") survives ONLY for views-only commits; svc has no views-only
  // trigger today (no live code path changes views without an event) — none
  // is fabricated, the write path pins subject-A only. Law C (refusal after
  // the event landed = INTERNAL split-truth, git stderr verbatim, never
  // undone, never auto-retried) is UNCHANGED. The D-12 empty-views probe is
  // gone: an identical regen stages nothing, and the gate compares the staged
  // set truthfully without a probe.
  Result rr = reload_locked();
  if (!rr.ok()) {
    Result r;
    r.code = Code::StoreRejected;
    r.message = "event appended (disk truth) but the store re-read refused — nothing was folded, "
                "staged, or committed";
    r.detail = cr.detail + " | reload: " + rr.message;
    r.hint = "memoryctl lint before the next write; the appended event stands (append-only, no "
             "auto-retry)";
    out = refusal_result(r);
    return;
  }
  Result vg = regen_views_locked();
  if (!vg.ok()) {
    Result r;
    r.code = Code::StoreRejected;
    r.message = "event appended (disk truth) but the views fold refused — nothing was staged or "
                "committed";
    r.detail = cr.detail + " | fold: " + vg.message;
    r.hint = "memoryctl fold --check / lint names the break; the appended event stands "
             "(append-only, no auto-retry)";
    out = refusal_result(r);
    return;
  }
  if (Result gs = git_stage(cfg_.store_root, target); !gs.ok()) {
    out = refusal_result(git_split_truth(claim_id, ev_id, target, gs.message + " | " + gs.detail));
    return;
  }
  if (Result gvs = git_stage(cfg_.store_root, "views"); !gvs.ok()) {
    out = refusal_result(git_split_truth(claim_id, ev_id, target,
                                         "views stage: " + gvs.message + " | " + gvs.detail));
    return;
  }
  if (Result gc = git_commit_identity(cfg_.store_root, "memoryd: assert " + claim_id); !gc.ok()) {
    out = refusal_result(git_split_truth(claim_id, ev_id, target, gc.message + " | " + gc.detail));
    return;
  }
  // NAMED FIX (post-commit RELOAD): served state must equal committed state.
  if (Result rr2 = reload_locked(); !rr2.ok()) {
    Result r;
    r.code = Code::StoreRejected;
    r.message = "commit landed (" + claim_id + ") but the store re-read refused";
    r.detail = cr.detail + " | reload: " + rr2.message;
    r.hint = "memoryctl lint before the next write; the appended event stands";
    out = refusal_result(r);
    return;
  }
  std::vector<store::LintViolation> vio;
  if (Result lr = store::lint_store(cfg_.store_root, schema_, vio); !lr.ok()) {
    std::string sum;
    for (std::size_t i = 0; i < vio.size() && i < 8; ++i) {
      if (!sum.empty())
        sum += "; ";
      sum += vio[i].file + ":" + std::to_string(vio[i].line_no) + " " + vio[i].why;
    }
    if (vio.size() > 8)
      sum += "; …";
    Result r;
    r.code = Code::LintFail;
    r.message = "commit landed (" + claim_id +
                ") and views regenerated, but the "
                "store is not lint-clean";
    r.detail = cr.detail + " | " + lr.message + (sum.empty() ? "" : " | " + sum);
    r.hint = "memoryctl lint names every violation; meta/lint_exceptions.jsonl is "
             "the only place an exception may live (§3 L71)";
    out = refusal_result(r);
    return;
  }
  // Success. reload_locked() above already re-read the disk, so seen_ids_ now
  // carries both new ids; no bookkeeping here can diverge from the store.
  // The text block is what the harness renders to a human, so it says what
  // happened in words - a bare claim id is unreadable in a tool-result card and
  // the caller was left with nothing but structuredContent. Same shape as the
  // queue path (:1437 "queued: ..."). Machine fields stay in structuredContent,
  // unchanged, so no consumer breaks.
  out = tool_text("asserted " + claim_id + " into " + target + " (event " + ev_id + ")", false,
                  obj({{"claim_id", str(claim_id)},
                       {"event_id", str(ev_id)},
                       {"target", str(target)},
                       {"queued", Json::make_bool(false)}}));
}

// ---- memory_recall ----------------------------------------------------------

void Service::tool_recall(const Json& args, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  if (!args.is_object()) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_recall arguments must be an object",
                                      "tools/call arguments: {query, scope?, k?}"));
    return;
  }
  for (const Json::Pair& m : args.members()) {
    if (!key_in(m.key, {"query", "scope", "k"})) {
      out = refusal_result(Result::fail(Code::BadArgs,
                                        "memory_recall: unknown parameter \"" + m.key + "\"",
                                        "accepted: query, scope, k"));
      return;
    }
  }
  const Json* jq = args.find("query");
  if (jq == nullptr || !jq->is_string() || jq->as_string().empty()) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_recall needs a non-empty string query",
                                      "BM25 over live claims (§4 L104)"));
    return;
  }
  const Json* jscope = args.find("scope");
  if (jscope != nullptr && !jscope->is_null() &&
      (!jscope->is_string() || !store::scope_known(jscope->as_string()))) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_recall scope is not a known scope",
                                      "scopes: fleet, <box>, project:<token>, prefs"));
    return;
  }
  std::size_t k = static_cast<std::size_t>(cfg_.recall_default_k);
  if (const Json* jk = args.find("k"); jk != nullptr && !jk->is_null()) {
    if (!jk->is_number()) {
      out = refusal_result(
          Result::fail(Code::BadArgs, "k must be an integer",
                       "1..recall_max_k (server cap " + std::to_string(cfg_.recall_max_k) + ")"));
      return;
    }
    const double d = jk->as_double();
    if (d < 1.0 || d > static_cast<double>(cfg_.recall_max_k)) {
      out = refusal_result(
          Result::fail(Code::BadArgs, "k must be in 1.." + std::to_string(cfg_.recall_max_k),
                       "raise recall_max_k in the config if the default cap is too small"));
      return;
    }
    k = static_cast<std::size_t>(d);
  }
  if (Result rl = ensure_loaded_locked(); !rl.ok()) {
    out = refusal_result(rl);
    return;
  }
  // Corpus = live claims only (views-derived): T4 never enters the index
  // ("T4 … excluded from every recall", §3 L87) and T0 fuel lives only in the
  // queue, so "never raw T0" (§4 L104) holds by construction — the queue is
  // not indexed at all. Flagged for the suite (recall_never_raw_t0).
  const std::vector<bm25::Hit> hits = index_.search(jq->as_string(), k);
  std::vector<Json> items;
  for (const bm25::Hit& h : hits) {
    const ClaimRow* row = nullptr;
    for (const ClaimRow& r : live_) {
      if (r.claim_id == h.id) {
        row = &r;
        break;
      }
    }
    if (row == nullptr)
      continue; // unreachable: index built from live_
    if (jscope != nullptr && !jscope->is_null() && row->scope != jscope->as_string()) {
      continue;
    }
    items.push_back(
        obj({{"claim_id", str(row->claim_id)},
             {"score", Json::make_double(h.score)},
             {"scope", str(row->scope)},
             {"text", str(row->text)},
             {"source", obj({{"kind", str(row->source_kind)}, {"ref", str(row->source_ref)}})},
             {"ts", str(row->ts)}}));
  }
  const std::size_t found = items.size(); // size before the move: items is moved-from below
  const Json res = arr(std::move(items));
  out = tool_text(res.dump(), false,
                  obj({{"query", str(jq->as_string())},
                       {"k", Json::make_uint(k)},
                       {"count", Json::make_uint(found)},
                       {"results", res}}));
}

// ---- memory_context ---------------------------------------------------------

void Service::tool_context(const Json& args, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  if (!args.is_object()) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_context arguments must be an object",
                                      "tools/call arguments: {scope?, budget?}"));
    return;
  }
  for (const Json::Pair& m : args.members()) {
    if (!key_in(m.key, {"scope", "budget"})) {
      out = refusal_result(Result::fail(Code::BadArgs,
                                        "memory_context: unknown parameter \"" + m.key + "\"",
                                        "accepted: scope, budget"));
      return;
    }
  }
  const Json* jscope = args.find("scope");
  if (jscope != nullptr && !jscope->is_null() &&
      (!jscope->is_string() || !store::scope_known(jscope->as_string()))) {
    out = refusal_result(Result::fail(Code::BadArgs, "memory_context scope is not a known scope",
                                      "scopes: fleet, <box>, project:<token>, prefs"));
    return;
  }
  std::uint64_t budget = cfg_.context_budget_default;
  if (const Json* jb = args.find("budget"); jb != nullptr && !jb->is_null()) {
    if (!jb->is_number() || jb->as_double() < 1.0) {
      out = refusal_result(Result::fail(Code::BadArgs, "budget must be an integer >= 1",
                                        "budget is BYTES of the block (ruled P3-OQ-08), "
                                        "truncation drops whole stamped lines only"));
      return;
    }
    budget = static_cast<std::uint64_t>(jb->as_double());
  }
  if (Result rl = ensure_loaded_locked(); !rl.ok()) {
    out = refusal_result(rl);
    return;
  }
  // Deterministic block (§4 L103): live_ is in fold order (scope-sorted files,
  // claim_id order inside); each line stamped with ts and ref — the same
  // stamp shape the store's own context.md emits (store.cpp:1070-1072).
  std::string block;
  std::size_t total = 0;
  std::size_t emitted = 0;
  bool truncated = false;
  for (const ClaimRow& r : live_) {
    if (jscope != nullptr && !jscope->is_null() && r.scope != jscope->as_string()) {
      continue;
    }
    ++total;
    std::string line = "- [" + r.ts + " claim=" + r.claim_id + " ref=" + r.source_ref + "] " +
                       flatten_text(r.text) + "\n";
    if (block.size() + line.size() > budget) {
      truncated = true;
      continue; // whole lines only: a partial stamp is a lie about its ref
    }
    block += line;
    ++emitted;
  }
  out = tool_text(block, false,
                  obj({{"block", str(block)},
                       {"budget_bytes", Json::make_uint(budget)},
                       {"lines_total", Json::make_uint(total)},
                       {"lines_emitted", Json::make_uint(emitted)},
                       {"truncated", Json::make_bool(truncated)}}));
}

// ---- memory_status / GET /status -------------------------------------------

void Service::tool_status(Json& out) {
  const Json sj = status_json();
  out = tool_text(sj.dump(), false, sj);
}

// ---- POST /ingest ([LEAD-RULED 2026-12-02 — P4-prep + P8-FORWARD]) ---------
// ONE endpoint, ONE envelope, kind discriminator. Nothing here touches the
// store or the views: the queue file is the whole deliverable, and every item
// is CONSOLIDATION FUEL — memoryd never parses, ranks or processes it
// (nightly/P9 consumes; the only thing /ingest decides is whether this push
// may be appended). [SF-2 2026-12-06] The session_delta consumer landed as the
// drain's sessions-table apply — /ingest itself is untouched by it. Envelope bytes = the EXISTING
// shape written by the EXISTING Queue::push/envelope_line, so the on-disk form is field-for-field
// what the demote/retire producer already writes: {kind, claim_id, actor, ts,
// payload}. ts is stamped HERE (server-now); a client "ts" is an unknown key.
// Every refusal is the honesty quartet (honesty.hpp:26-27), every code an
// EXISTING one (BadArgs / Internal / QueueFull) — L193 frozen.
Result Service::ingest(const std::string& body, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  out = Json(); // never leave a stale response behind on an early return
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto hex_n_lower = [](const std::string& s, std::size_t n) {
    if (s.size() != n)
      return false;
    for (const char c : s) {
      const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      if (!ok)
        return false;
    }
    return true;
  };
  // A LABEL (actor, session) obeys the store's OWN actor grammar (store.cpp
  // collect_event_shape: non-empty printable ASCII 0x21-0x7E) plus the store's
  // OWN short-string bound — schema.max_ref_bytes, MEASURED at store.hpp:79
  // (2048): the one committed number in this tree for "one short string", so no
  // new tunable is invented and the number a refusal names is a real one.
  auto label_law = [&](const std::string& key, const std::string& val) -> Result {
    if (val.empty()) {
      return Result::fail(Code::BadArgs, "ingest " + key + " must be a non-empty string",
                          "labels are recorded verbatim; nothing is inferred here");
    }
    if (val.size() > schema_.max_ref_bytes) {
      return Result::fail(Code::BadArgs,
                          "ingest " + key + " is " + std::to_string(val.size()) +
                              " bytes, over the " + std::to_string(schema_.max_ref_bytes) +
                              "-byte label bound (schema.max_ref_bytes)",
                          "a label names WHO/WHICH session — the content belongs in payload");
    }
    for (const char c : val) {
      if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7E) {
        return Result::fail(
            Code::BadArgs, "ingest " + key + " must be printable ASCII without spaces",
            "the store's own actor grammar (non-empty printable ASCII) — control bytes and "
            "whitespace never reach an envelope label");
      }
    }
    return Result::success();
  };

  // 1. Size, honestly measured against the transport's own bound (mirror of
  // http_server.cpp:40; the transport itself answers 413 before a route runs,
  // so this path is the service-boundary guard for every other caller).
  if (body.size() > Queue::kBodyCapBytes) {
    return refuse(Result::fail(
        Code::BadArgs,
        "ingest body is " + std::to_string(body.size()) + " bytes, over the " +
            std::to_string(Queue::kBodyCapBytes) + "-byte body cap",
        "split the push into separate items or shorten the payload; nothing was queued"));
  }

  // 1b. Encoding, before anything is parsed: invalid UTF-8 is refused with the
  // store's own authority (store::utf8_well_formed). The untrusted payload
  // re-enters prompts downstream (fuel), so a byte sequence the store would
  // reject at its own hook is never parked in the queue instead.
  if (!store::utf8_well_formed(body)) {
    return refuse(Result::fail(
        Code::BadArgs, "ingest body is not well-formed UTF-8",
        "the store rejects non-UTF-8 at its own commit hook; the queue refuses it here, "
        "before any item is written"));
  }

  // 1c. Byte-order marks, before the parse: a UTF-8 BOM is a marker, not content,
  // so it is dropped (a client that files UTF-8 with a mark would otherwise have
  // to pre-strip, and the answer it gets is "unexpected character"). A UTF-16
  // mark is not transcoded here - that would be an invention - so the refusal
  // names the charset the wire expects. See core/json.hpp requestEncoding.
  std::string_view text = body;
  switch (requestEncoding(body)) {
  case RequestEncoding::kStripUtf8Bom:
    text = std::string_view(body.data() + kUtf8BomBytes, body.size() - kUtf8BomBytes);
    break;
  case RequestEncoding::kUtf16Mark:
    return refuse(Result::fail(Code::BadArgs,
                               "ingest body is not UTF-8: it opens with a UTF-16 byte-order mark",
                               "expected UTF-8 without BOM; nothing was queued"));
  case RequestEncoding::kNone:
    break;
  }

  // 2. Strict parse (Json is strict RFC-8259 already: control chars, bad
  // UTF-8, depth > 200, > 4096 members all refused at parse). Duplicate keys
  // are refused too — last-wins would silently pick one of two payloads.
  Json::ParseErr perr;
  bool dup_keys = false;
  const auto v = Json::parse(text, &perr, &dup_keys);
  if (!v) {
    return refuse(Result::fail(Code::BadArgs,
                               "ingest body is not valid JSON at offset " +
                                   std::to_string(perr.offset) + ": " + perr.message,
                               "POST the strict object {\"kind\":…,\"actor\":…,\"payload\":{…}}"));
  }
  if (dup_keys) {
    return refuse(Result::fail(Code::BadArgs, "ingest body has duplicate JSON keys",
                               "the envelope is unambiguous: each key exactly once"));
  }
  if (!v->is_object()) {
    return refuse(
        Result::fail(Code::BadArgs, "ingest body must be a JSON object",
                     "{\"kind\":…,\"actor\":…,\"payload\":{…}} — arrays and scalars are refused"));
  }
  for (const Json::Pair& m : v->members()) {
    if (m.key != "kind" && m.key != "actor" && m.key != "payload") {
      return refuse(
          Result::fail(Code::BadArgs, "ingest body carries unknown key \"" + m.key + "\"",
                       "the envelope is exactly {kind, actor, payload}; ts is stamped by memoryd "
                       "(server-now) and claim_id rides inside payload — a client stamp would not "
                       "be the truth"));
    }
  }

  // 3. kind — the ONE discriminator [P4-prep], session_delta opened by the
  // P8-FORWARD amendment. memoryd's native demote/retire stay internal.
  const Json* jkind = v->find("kind");
  if (jkind == nullptr || !jkind->is_string() || jkind->as_string().empty()) {
    return refuse(Result::fail(Code::BadArgs, "ingest needs a non-empty \"kind\" string",
                               "kind is one of: claim, research_note, session_delta, fuel, "
                               "session_object, session_manifest"));
  }
  const std::string kind = jkind->as_string();
  if (kind != "claim" && kind != "research_note" && kind != "session_delta" && kind != "fuel" &&
      kind != wire::kKindObject && kind != wire::kKindManifest) {
    std::string why;
    if (kind == "demote" || kind == "retire") {
      why = " — it is memoryd's own rules-queue kind (model demote/retire goes through "
            "the memory_write tool, never through the wire)";
    } else if (kind == "verdict") {
      why = " — staged vocab with no producer today";
    }
    return refuse(Result::fail(Code::BadArgs, "ingest kind \"" + kind + "\" is not accepted" + why,
                               "accepted kinds: claim, research_note, session_delta, fuel, "
                               "session_object, session_manifest"));
  }

  // 4. actor — recorded, NOT validated against any DOMAIN (OQ-13 is P4's; the
  // model-stamp trap OQ-22 lives in the WRITE path, and /ingest never writes a
  // claim, so nothing here can be self-signed into the store). Its FORMAT is the
  // store's own label grammar (label_law above).
  const Json* jactor = v->find("actor");
  if (jactor == nullptr || !jactor->is_string()) {
    return refuse(Result::fail(
        Code::BadArgs, "ingest needs a non-empty \"actor\" string",
        "who pushed it (e.g. the X1 scheduled task, printable ASCII); nothing is inferred here"));
  }
  const std::string actor = jactor->as_string();
  if (Result lr = label_law("actor", actor); !lr.ok())
    return refuse(std::move(lr));

  // 5. payload — object, preserved verbatim into the envelope (Queue law).
  const Json* jpay = v->find("payload");
  if (jpay == nullptr || !jpay->is_object()) {
    return refuse(Result::fail(
        Code::BadArgs, "ingest needs a \"payload\" object",
        "an object even when empty: {} — null is reserved for queue-internal entries"));
  }

  // 6. Kind laws — envelope shape only (dedupe is crash-idempotence, NOT
  // domain law: actor domain, quote validation, claim lifecycle all stay P4's).
  std::string sha;
  if (kind == "claim") {
    const Json* jc = jpay->find("claim_id");
    if (jc == nullptr || !jc->is_string() || !store::id_valid(jc->as_string())) {
      return refuse(Result::fail(Code::BadArgs,
                                 "kind=claim needs payload.claim_id matching ^c-[0-9a-f]{10}$",
                                 "the claim id comes from the memory_write that created the claim; "
                                 "nothing is minted here"));
    }
    if (queue_.has_claim_id(kind, jc->as_string())) {
      Result r = Result::fail(Code::BadArgs, "this claim is already queued",
                              "the queue holds one item per claim until a consumer drains it; "
                              "check the pusher's retry loop before reposting");
      r.detail = "claim_id already queued: " + jc->as_string();
      return refuse(std::move(r));
    }
  } else if (kind == "session_delta") {
    const Json* jt = jpay->find("text");
    if (jt == nullptr || !jt->is_string()) {
      return refuse(
          Result::fail(Code::BadArgs, "kind=session_delta needs payload.text (a string)",
                       "the delta itself; \"session\" and \"sha\" are the optional companions"));
    }
    const std::string text = jt->as_string();
    // Non-empty means CONTENT, not bytes: whitespace-only is the empty case
    // wearing a hat, and it is exactly what a broken pusher emits.
    const bool blank = std::all_of(text.begin(), text.end(), [](unsigned char c) {
      return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 11 || c == 12;
    });
    if (text.empty() || blank) {
      return refuse(Result::fail(
          Code::BadArgs,
          "kind=session_delta payload.text must be non-empty (whitespace does not count)",
          "a delta with no content is not fuel; nothing was queued"));
    }
    // The one committed "how big may a text be" number in this tree:
    // schema.max_text_bytes (store.hpp:76, default 16384) — the same bound the
    // store machine-checks on event text, so the refusal names a real,
    // configurable number instead of an invented one.
    if (text.size() > schema_.max_text_bytes) {
      return refuse(
          Result::fail(Code::BadArgs,
                       "kind=session_delta payload.text is " + std::to_string(text.size()) +
                           " bytes, over the " + std::to_string(schema_.max_text_bytes) +
                           "-byte text bound (schema.max_text_bytes)",
                       "split the session into several deltas; each one keeps its own sha"));
    }
    if (const Json* js = jpay->find("session"); js != nullptr) {
      if (!js->is_string()) {
        return refuse(Result::fail(Code::BadArgs,
                                   "kind=session_delta payload.session must be a string",
                                   "an opaque session label, passed through untouched"));
      }
      if (Result lr = label_law("session", js->as_string()); !lr.ok())
        return refuse(std::move(lr));
    }
    if (const Json* js = jpay->find("sha"); js != nullptr) {
      if (!js->is_string() || !hex_n_lower(js->as_string(), 12)) {
        return refuse(Result::fail(
            Code::BadArgs, "kind=session_delta payload.sha must be 12 lowercase hex digits",
            "sha12 = the first 12 hex of SHA-256 over the exact text bytes; it is what makes a "
            "crash-retry idempotent"));
      }
      sha = js->as_string();
      if (queue_.has_payload_string(kind, "sha", sha)) {
        Result r = Result::fail(
            Code::BadArgs, "this session delta is already queued",
            "the pusher retries safely on this sha; do not change the text to dodge it");
        r.detail = "sha already queued: " + sha;
        return refuse(std::move(r));
      }
      // [SF-2] Drained deltas leave the queue and enter the sessions table; a
      // re-push of an ARCHIVED sha must refuse too, or crash-idempotence would
      // silently end at the drain boundary. Same quartet shape, same existing
      // code (L193 frozen); mu_ is already held by ingest's entry lock.
      if (sess_shas_.count(sha) != 0) {
        Result r = Result::fail(Code::BadArgs, "this session delta is already archived",
                                "the sessions table holds it (drain moved it out of the queue); "
                                "the pusher retries safely on this sha");
        r.detail = "sha already archived: " + sha;
        return refuse(std::move(r));
      }
    }
  } else if (kind == "fuel") {
    // fuel - opened at /ingest by this lane. The SAME shape laws as session_delta above:
    // text is non-empty CONTENT, session and sha are optional companions. Fuel text re-enters
    // prompts downstream exactly like a delta does, so it carries the same bounds.
    const Json* jt = jpay->find("text");
    if (jt == nullptr || !jt->is_string()) {
      return refuse(
          Result::fail(Code::BadArgs, "kind=fuel needs payload.text (a string)",
                       "the fuel itself; \"session\" and \"sha\" are the optional companions"));
    }
    const std::string text = jt->as_string();
    // Non-empty means CONTENT, not bytes: whitespace-only is the empty case
    // wearing a hat, and it is exactly what a broken pusher emits.
    const bool blank = std::all_of(text.begin(), text.end(), [](unsigned char c) {
      return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 11 || c == 12;
    });
    if (text.empty() || blank) {
      return refuse(Result::fail(
          Code::BadArgs, "kind=fuel payload.text must be non-empty (whitespace does not count)",
          "fuel with no content is not fuel; nothing was queued"));
    }
    // schema.max_text_bytes, the same bound session_delta holds its text to.
    if (text.size() > schema_.max_text_bytes) {
      return refuse(Result::fail(
          Code::BadArgs,
          "kind=fuel payload.text is " + std::to_string(text.size()) + " bytes, over the " +
              std::to_string(schema_.max_text_bytes) + "-byte text bound (schema.max_text_bytes)",
          "split the payload into several fuel posts; each one keeps its own sha"));
    }
    if (const Json* js = jpay->find("session"); js != nullptr) {
      if (!js->is_string()) {
        return refuse(Result::fail(Code::BadArgs, "kind=fuel payload.session must be a string",
                                   "an opaque session label, passed through untouched"));
      }
      if (Result lr = label_law("session", js->as_string()); !lr.ok())
        return refuse(std::move(lr));
    }
    if (const Json* js = jpay->find("sha"); js != nullptr) {
      if (!js->is_string() || !hex_n_lower(js->as_string(), 12)) {
        return refuse(Result::fail(
            Code::BadArgs, "kind=fuel payload.sha must be 12 lowercase hex digits",
            "sha12 = the first 12 hex of SHA-256 over the exact text bytes; it is what makes a "
            "crash-retry idempotent"));
      }
      sha = js->as_string();
       if (queue_.has_payload_string(kind, "sha", sha)) {
         Result r = Result::fail(
             Code::BadArgs, "this fuel is already queued",
             "the pusher retries safely on this sha; do not change the text to dodge it");
         r.detail = "sha already queued: " + sha;
         return refuse(std::move(r));
       }
     }
  } else if (kind == wire::kKindObject) {
    // [ATT 2026-12-13] One base64 chunk of one attachment. The shape law lives in
    // servers/session_wire.hpp — the same header the pusher compiles — because two
    // copies of a shape is how ends drift, and this audit's whole defect was an
    // attachment concept that existed on one end only. What this door adds is the
    // bound it owns: the blob is a STRING in the envelope, so the store's own
    // schema.max_text_bytes governs it (the whole envelope still has to fit
    // schema.max_line_bytes, checked below, unchanged).
    if (const Json* jb = jpay->find("blob");
        jb != nullptr && jb->is_string() && jb->as_string().size() > schema_.max_text_bytes) {
      return refuse(Result::fail(
          Code::BadArgs,
          std::string("kind=") + wire::kKindObject + " payload.blob is " +
              std::to_string(jb->as_string().size()) + " characters, over the " +
              std::to_string(schema_.max_text_bytes) + "-byte text bound (schema.max_text_bytes)",
          "the wire's default chunk is " + std::to_string(wire::kChunkRaw) + " raw bytes = " +
              std::to_string(wire::kChunkB64) +
              " encoded; lower the chunk or raise this store's bound (data: schema.json)"));
    }
    wire::ObjectEnvelope oe;
    std::string w;
    if (!wire::parse_object(jpay->dump(), oe, w)) {
      return refuse(
          Result::fail(Code::BadArgs, "kind=" + std::string(wire::kKindObject) + ": " + w,
                       "an object chunk is {id:\"sha256:<64hex>\", n, total, bytes, blob(base64)} "
                       "with n 1-based and total matching bytes at the wire chunk size"));
    }
    // The same dedupe field as the two text kinds: a crash-retry of THIS chunk
    // (same id, same ordinal, same bytes) is a dedupe; a different chunk of the
    // same object is a different item, which is why the sha covers the ordinal.
    if (const Json* js = jpay->find("sha"); js != nullptr) {
      if (!js->is_string() || !hex_n_lower(js->as_string(), 12)) {
        return refuse(Result::fail(
            Code::BadArgs,
            "kind=" + std::string(wire::kKindObject) + " payload.sha must be 12 lowercase hex",
            "sha12 = the first 12 hex of SHA-256 over \"id:n:\"+chunk bytes; it is what makes a "
            "crash-retry idempotent"));
      }
      sha = js->as_string();
      if (queue_.has_payload_string(kind, "sha", sha)) {
        Result r = Result::fail(Code::BadArgs, "this object chunk is already queued",
                                "the pusher retries safely on this sha; renumbering a chunk to "
                                "dodge the dedupe is a different chunk, and it will be stored");
        r.detail = "sha already queued: " + sha;
        return refuse(std::move(r));
      }
    }
  } else if (kind == wire::kKindManifest) {
    // [ATT] What one session file IS: the decoded stream's length and sha256, how
    // many text chunks it claimed, and the attachmentIds it references. Without a
    // declaration the store holds fragments and CANNOT tell a whole session from a
    // truncation — the silent-partial defect sessioncat already fixed for files,
    // reappearing one hop away in the mirror of those files.
    wire::ManifestEnvelope me;
    std::string w;
    if (!wire::parse_manifest(jpay->dump(), me, w)) {
      return refuse(Result::fail(
          Code::BadArgs, "kind=" + std::string(wire::kKindManifest) + ": " + w,
          "a manifest is {session, stream_bytes, stream_sha256(64 lowercase hex), text_chunks, "
          "attachments[\"sha256:<64hex>\", …]} — the empty attachments array is honest, its "
          "absence is not"));
    }
    if (Result lr = label_law("session", me.session); !lr.ok())
      return refuse(std::move(lr));
    if (const Json* js = jpay->find("sha"); js != nullptr) {
      if (!js->is_string() || !hex_n_lower(js->as_string(), 12)) {
        return refuse(Result::fail(
            Code::BadArgs,
            "kind=" + std::string(wire::kKindManifest) + " payload.sha must be 12 lowercase hex",
            "sha12 = the first 12 hex of SHA-256 over \"manifest:\"+session+\":\"+stream_sha256"));
      }
      sha = js->as_string();
      if (queue_.has_payload_string(kind, "sha", sha)) {
        Result r = Result::fail(Code::BadArgs, "this manifest is already queued",
                                "the same declaration re-posted adds nothing; a CHANGED stream "
                                "sha is a different item and is kept as history");
        r.detail = "sha already queued: " + sha;
        return refuse(std::move(r));
      }
    }
  }
  // research_note: shape is P5's contract — nothing invented here beyond the
  // envelope (payload object, recorded verbatim).

  // 7. Stamp server-now, then append through the existing queue writer.
  const std::string ts = now_utc();
  if (ts.empty()) {
    return refuse(
        Result::fail(Code::Internal, "cannot read the UTC clock for the ingest stamp",
                     "refusing to queue an unstamped item (ts is mandatory in the envelope)"));
  }
  QueueEntry e;
  e.kind = kind;
  e.actor = actor;
  e.ts = ts;
  e.payload = jpay->dump(); // canonical compact text; envelope_line re-embeds it as an object
  if (const Json* jc = jpay->find("claim_id"); jc && jc->is_string()) {
    e.claim_id =
        jc->as_string(); // carried when present, any kind (ruling); dedup is claim-kind only
  }
  // The bytes that WOULD be written, measured before anything is written
  // (validate-before-side-effect, the same rule Queue::push follows): one
  // envelope is one JSONL line, and the store's canonical reader (store.cpp
  // read_lines, which Queue::load uses) refuses a file whose lines it cannot
  // take — so the committed per-line bound, schema.max_line_bytes (store.hpp:75,
  // default 65536), is the honest cap here. Refusal names the number.
  std::string probe;
  if (!envelope_line(e, probe)) {
    return refuse(Result::fail(Code::BadArgs, "the ingest envelope would be malformed",
                               "kind/actor/ts must be non-empty strings and payload an object — "
                               "report the kind/payload shape"));
  }
  if (probe.size() + 1 > schema_.max_line_bytes) {
    // The law is "the refusal names the real limit and the real observed size",
    // and the law at memoryd_svc.cpp:2152-2157 ("The bytes that WOULD be written …
    // one envelope is one JSONL line") says the compared quantity is the LINE,
    // envelope + the newline — so the message states probe.size() + 1, the same
    // expression this branch guards on (:2164), not one byte less.
    return refuse(Result::fail(
        Code::BadArgs,
        "the queued envelope is " + std::to_string(probe.size() + 1) + " bytes, over the " +
            std::to_string(schema_.max_line_bytes) + "-byte line bound (schema.max_line_bytes)",
        "the queue file is re-read as JSONL through the store's canonical reader: split the "
        "payload into several items (or drain the queue)"));
  }
  Result pushed =
      queue_.push(e); // cap law unchanged: Code::QueueFull at queue_max, nothing written
  if (pushed.ok() &&
      (kind == "session_delta" || kind == "fuel" || kind == wire::kKindObject ||
       kind == wire::kKindManifest) &&
      sha.empty()) {
    // The pusher is ruled to send sha; when it did not, say what that costs
    // instead of pretending the item is idempotent. The law is kind-generic, and
    // BOTH kinds dedup on the same field — session_delta at memoryd_svc.cpp:2074
    // ("this session delta is already queued") and fuel at memoryd_svc.cpp:2127
    // ("this fuel is already queued"), both queue_.has_payload_string(kind,"sha",…).
    // The wording below holds verbatim for either kind: neither can be recognised
    // as a re-push without the sha, so a crash-retry appends a second item.
    if (!pushed.detail.empty())
      pushed.detail += "; ";
    pushed.detail += "no payload.sha: a crash-retry of this push will append a second item";
  }
  out = honesty_json(pushed);
  return pushed;
}

// ---- P14-2 operator surface: browse / trace / lifecycle (design §2) ---------
// The routes live in memoryd.cpp (thin wiring); the law lives here, behind no
// socket, exactly like the four tools. Every path starts "/api/", so the
// landed gate law (core/auth.cpp:187-191 — exact "/mcp" OR the "/api/" PREFIX OR the
// "/git/" PREFIX now gated for the P16-D smart-HTTP door) covers them — this layer never
// sees a token (the OQ-17 REUSE law, unchanged by P14).

namespace {

// Strict unsigned decimal for the browse bounds: a stray sign, space or hex
// digit refuses rather than guessing (the strict-loader law again).
bool parse_u64_strict(const std::string& s, std::uint64_t& out) {
  if (s.empty() || s.size() > 19)
    return false;
  std::uint64_t v = 0;
  for (const char c : s) {
    if (c < '0' || c > '9')
      return false;
    v = v * 10 + static_cast<std::uint64_t>(c - '0');
  }
  out = v;
  return true;
}

} // namespace

Result Service::browse_claims(const std::string& raw_query, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  // Strict query keys: unknown refuses naming the key; a duplicate refuses too
  // (a caller sending tier=t1&tier=t4 must never silently get one).
  const auto params = fleet::http::parse_query(raw_query);
  std::string tier, state, scope, q;
  std::uint64_t page = 1, size = kBrowseDefaultSize;
  for (std::size_t i = 0; i < params.size(); ++i) {
    const std::string& k = params[i].first;
    const std::string& v = params[i].second;
    if (!key_in(k, {"tier", "state", "scope", "q", "page", "size"})) {
      return bad("unknown query key \"" + k + "\"", "accepted: tier, state, scope, q, page, size");
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (params[j].first == k) {
        return bad("duplicate query key \"" + k + "\"", "send each key once; filters AND together");
      }
    }
    if (k == "tier") {
      tier = v;
    } else if (k == "state") {
      state = v;
    } else if (k == "scope") {
      scope = v;
    } else if (k == "q") {
      q = v;
    } else if (k == "page") {
      if (!parse_u64_strict(v, page)) {
        return bad("page must be a decimal integer >= 1", "page starts at 1");
      }
    } else {
      if (!parse_u64_strict(v, size)) {
        return bad("size must be a decimal integer", "1.." + std::to_string(kBrowseMaxSize));
      }
    }
  }
  if (!tier.empty() && !key_in(tier, {"t1", "t2", "t3", "t4"})) {
    return bad("unknown tier filter \"" + tier + "\"", "tier ∈ t1 | t2 | t3 | t4 (dropped = t4)");
  }
  if (!state.empty() && !key_in(state, {"enabled", "disabled", "review", "dropped"})) {
    return bad("unknown state filter \"" + state + "\"",
               "state ∈ enabled | disabled | review | dropped");
  }
  if (page < 1)
    return bad("page must be >= 1", "page starts at 1");
  if (size < 1 || size > kBrowseMaxSize) {
    return bad("size must be 1.." + std::to_string(kBrowseMaxSize),
               "the bound is a display limit; total is always the full filtered count");
  }
  if (Result rl = ensure_loaded_locked(); !rl.ok())
    return refuse(rl);

  const auto row_json = [](const LifecycleRow& r) {
    return obj({{"claim_id", str(r.claim_id)},
                {"scope", str(r.scope)},
                {"tier", str(r.tier)},
                {"state", str(r.state)},
                {"actor", str(r.actor)},
                {"ts_lifecycle", str(r.ts_lifecycle)},
                {"claim_ts", str(r.claim_ts)},
                {"text", str(r.text)},
                {"source", obj({{"kind", str(r.source_kind)}, {"ref", str(r.source_ref)}})}});
  };

  // Two candidate orders, one filter pass, one page slice (§2a):
  //   * no q  → deterministic scan in (scope, claim_id) order — the fold's own
  //     emit order mirrored, so paging is stable with zero ranking cost;
  //   * with q → BM25 over `index_all_`, the SEPARATE browse-only index that
  //     covers EVERY state. `index_` (recall/context) is never widened here,
  //     so a disabled claim is findable by the browser and still invisible to
  //     memory_recall — the two indexes pinned apart by test.
  std::vector<const LifecycleRow*> cand;
  const bool ranked = !q.empty();
  if (ranked) {
    // k = doc_count() asks bm25 for every match (a browse filter is not a
    // top-k question); its score-DESC/id-ASC order is total and kept.
    for (const bm25::Hit& h : index_all_.search(q, index_all_.doc_count())) {
      const auto it = lc_.find(h.id);
      if (it == lc_.end())
        continue; // index and map move together; belt only
      cand.push_back(&it->second);
    }
  } else {
    cand.reserve(lc_.size());
    for (const auto& kv : lc_)
      cand.push_back(&kv.second);
    std::sort(cand.begin(), cand.end(), [](const LifecycleRow* a, const LifecycleRow* b) {
      if (a->scope != b->scope)
        return a->scope < b->scope;
      return a->claim_id < b->claim_id;
    });
  }
  std::vector<const LifecycleRow*> rows;
  rows.reserve(cand.size());
  for (const LifecycleRow* r : cand) {
    if (!tier.empty() && r->tier != tier)
      continue;
    if (!state.empty() && r->state != state)
      continue;
    if (!scope.empty() && r->scope != scope)
      continue;
    rows.push_back(r);
  }
  const std::uint64_t total = static_cast<std::uint64_t>(rows.size());
  std::uint64_t off = 0;
  if (page > 1) {
    off = (page - 1 > total / size) ? total : (page - 1) * size; // no overflow, no guessing
  }
  std::vector<Json> items;
  for (std::uint64_t i = off; i < total && items.size() < size; ++i) {
    items.push_back(row_json(*rows[static_cast<std::size_t>(i)]));
  }
  out = obj({{"total", Json::make_uint(total)},
             {"page", Json::make_uint(page)},
             {"size", Json::make_uint(size)},
             {"mode", str(ranked ? "bm25" : "scan")},
             {"q", str(q)},
             {"rows", arr(std::move(items))}});
  return Result::success();
}

Result Service::browse_trace(const std::string& raw_query, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  std::string cid;
  for (const auto& kv : fleet::http::parse_query(raw_query)) {
    if (kv.first != "claim_id") {
      return refuse(Result::fail(Code::BadArgs, "unknown query key \"" + kv.first + "\"",
                                 "accepted: claim_id"));
    }
    if (!cid.empty()) {
      return refuse(Result::fail(Code::BadArgs, "duplicate query key \"claim_id\"",
                                 "trace answers one claim per call"));
    }
    cid = kv.second;
  }
  if (!store::id_valid(cid)) {
    return refuse(Result::fail(Code::BadArgs, "claim_id must match ^c-[0-9a-f]{10}$",
                               "GET /api/claims and memory_recall carry claim_ids"));
  }
  if (Result rl = ensure_loaded_locked(); !rl.ok())
    return refuse(rl);
  const auto it = lc_.find(cid);
  if (it == lc_.end()) {
    return refuse(Result::fail(Code::BadArgs, "no claim with that id in this store",
                               "GET /api/claims lists every claim, every state, dropped included"));
  }
  const LifecycleRow& r = it->second;

  // Lineage = this claim's events plus the events that ENDED it (a
  // supersedes from another claim), in the fold's order (ts,id). The events
  // ARE the record (§4a) — nothing here is reconstructed or invented.
  struct EvKey {
    std::string ts, id;
    Json ev;
  };
  std::vector<EvKey> evs;
  std::vector<Json> refs;
  std::set<std::string> seen_refs;
  for (const std::string& l : event_lines_) {
    Json::ParseErr perr;
    auto ev = Json::parse(l, &perr);
    if (!ev || !ev->is_object())
      continue; // unreachable: reload folded these
    const Json* jcid = ev->find("claim_id");
    if (!jcid || !jcid->is_string())
      continue;
    const bool mine = (jcid->as_string() == cid);
    const Json* sup = ev->find("supersedes");
    const bool targets = (sup && sup->is_string() && sup->as_string() == cid);
    if (!mine && !targets)
      continue;
    if (mine) {
      if (const Json* jr = ev->find("refs"); jr && jr->is_array()) {
        for (const Json& el : jr->as_array()) {
          if (!el.is_string())
            continue;
          if (seen_refs.insert(el.as_string()).second)
            refs.push_back(str(el.as_string()));
        }
      }
    }
    EvKey k;
    if (const Json* j = ev->find("ts"); j && j->is_string())
      k.ts = j->as_string();
    if (const Json* j = ev->find("id"); j && j->is_string())
      k.id = j->as_string();
    k.ev = std::move(*ev);
    evs.push_back(std::move(k));
  }
  std::sort(evs.begin(), evs.end(), [](const EvKey& a, const EvKey& b) {
    if (a.ts != b.ts)
      return a.ts < b.ts;
    return a.id < b.id;
  });
  std::vector<Json> lineage;
  lineage.reserve(evs.size());
  for (const EvKey& k : evs) {
    const Json& e = k.ev;
    std::string op;
    if (const Json* j = e.find("op"); j && j->is_string())
      op = j->as_string();
    const Json* jcid = e.find("claim_id");
    const bool mine = jcid && jcid->is_string() && jcid->as_string() == cid;
    std::vector<Json::Pair> m;
    m.push_back({"event_id", str(k.id)});
    m.push_back({"ts", str(k.ts)});
    m.push_back({"op", str(mine ? op : "superseded")});
    if (const Json* j = e.find("actor"); j && j->is_string()) {
      m.push_back({"actor", str(j->as_string())});
    }
    if (!mine && jcid && jcid->is_string()) {
      m.push_back({"via_claim_id", str(jcid->as_string())}); // who ended this claim
    }
    if (const Json* s = e.find("supersedes"); s && s->is_string()) {
      m.push_back({"supersedes", str(s->as_string())});
    }
    if (mine && key_in(op, {"disable", "enable", "flag", "unflag", "demote", "retire"})) {
      const Json* jt = e.find("text"); // a lifecycle event's text IS the operator's reason
      m.push_back({"reason", str(jt && jt->is_string() ? jt->as_string() : std::string())});
    }
    lineage.push_back(obj(std::move(m)));
  }

  // §4c/§8-4 — the RESERVED provenance slot, honest nulls. There is no
  // durable field that could carry a session/turn/envelope-sha linkage today
  // (store.cpp kEventOrder has none), so populating it would be fabrication.
  out =
      obj({{"claim_id", str(cid)},
           {"scope", str(r.scope)},
           {"tier", str(r.tier)},
           {"state", str(r.state)},
           {"claim_ts", str(r.claim_ts)},
           {"text", str(r.text)},
           {"lifecycle",
            obj({{"actor", str(r.actor)}, {"ts", str(r.ts_lifecycle)}, {"reason", str(r.reason)}})},
           {"source", obj({{"kind", str(r.source_kind)},
                           {"ref", str(r.source_ref)},
                           {"quote", str(r.source_quote)}})},
           {"lineage", arr(std::move(lineage))},
           {"refs", arr(std::move(refs))},
           {"provenance", obj({{"session", Json()}, {"turn", Json()}, {"env_sha", Json()}})},
           {"provenance_note",
            str("reserved slot: no durable event field carries a session linkage yet; "
                "P4/P9 extraction stamps it — never inferred")}});
  return Result::success();
}

// POST /api/lifecycle — the operator-APPLIED path (§2b, [LEAD-RULED §8-1/2]).
// One action, one event, applied through the SAME sequence memory_write's
// assert uses: commit → reload → fold views → stage events+views → one commit
// → reload → lint. Refusal after the event landed is the ruled split truth
// (Internal + git stderr verbatim, never undone, never auto-retried) — reused
// here by construction, not re-narrated.
Result Service::lifecycle_op(const std::string& body, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };

  // Bounds, all measured numbers (the /ingest list): the transport mirror for
  // size, well-formed UTF-8 BEFORE the parse, id grammar via the store's own
  // validator, reason within schema.max_ref_bytes. No new tunable anywhere.
  if (body.size() > Queue::kBodyCapBytes) {
    return bad("body is " + std::to_string(body.size()) + " bytes, over the " +
                   std::to_string(Queue::kBodyCapBytes) + "-byte bound",
               "one action per request; the transport answers 413 above it");
  }
  if (!store::utf8_well_formed(body)) {
    return bad("body is not well-formed UTF-8", "invalid bytes never reach the store");
  }
  // Same request-encoding boundary as /ingest and handle_rpc (core/json.hpp): a
  // UTF-8 BOM is dropped before the parse, a UTF-16 mark names the expected
  // charset. Nothing else about the decoder changes.
  std::string_view text = body;
  switch (requestEncoding(body)) {
  case RequestEncoding::kStripUtf8Bom:
    text = std::string_view(body.data() + kUtf8BomBytes, body.size() - kUtf8BomBytes);
    break;
  case RequestEncoding::kUtf16Mark:
    return bad("body is not UTF-8: it opens with a UTF-16 byte-order mark",
               "expected UTF-8 without BOM");
  case RequestEncoding::kNone:
    break;
  }
  Json::ParseErr perr;
  const auto doc = Json::parse(text, &perr);
  if (!doc || !doc->is_object()) {
    return bad("body must be one JSON object {claim_id, action, reason}",
               "one lifecycle action per call; every field is mandatory");
  }
  for (const Json::Pair& m : doc->members()) {
    if (!key_in(m.key, {"claim_id", "action", "reason"})) {
      return bad("unknown field \"" + m.key + "\"",
                 "accepted: claim_id, action, reason — actor and ts are machine-stamped");
    }
  }
  const Json* jcid = doc->find("claim_id");
  if (jcid == nullptr || !jcid->is_string() || !store::id_valid(jcid->as_string())) {
    return bad("claim_id must be a string matching ^c-[0-9a-f]{10}$",
               "GET /api/claims and memory_recall carry claim_ids");
  }
  const std::string cid = jcid->as_string();
  const Json* jact = doc->find("action");
  if (jact == nullptr || !jact->is_string()) {
    return bad("action must be a string", "action ∈ disable | enable | flag | unflag | drop");
  }
  const std::string action = jact->as_string();
  if (!key_in(action, {"disable", "enable", "flag", "unflag", "drop"})) {
    return bad("unknown action \"" + action + "\"",
               "action ∈ disable | enable | flag | unflag | drop (drop is terminal; "
               "there is no un-drop op)");
  }
  // §1b: DROP rides the existing terminal `retire` op — no new durable op.
  const std::string op = (action == "drop") ? "retire" : action;
  const Json* jreason = doc->find("reason");
  if (jreason == nullptr || !jreason->is_string()) {
    return bad("reason must be a string",
               "the operator's own words; the event's text and source.quote are mandatory, "
               "so an unexplained lifecycle change cannot exist");
  }
  const std::string reason = jreason->as_string();
  bool blank = true;
  for (const char c : reason) {
    if (static_cast<unsigned char>(c) > 0x20) {
      blank = false;
      break;
    }
  }
  if (blank) {
    return bad("reason must not be empty", "one line of intent — the quote law is the store's");
  }
  if (reason.size() > schema_.max_ref_bytes) {
    return bad("reason is " + std::to_string(reason.size()) + " bytes, over the " +
                   std::to_string(schema_.max_ref_bytes) + "-byte bound (schema.max_ref_bytes)",
               "one line is enough; the evidence stays on the claim");
  }

  if (Result rl = ensure_loaded_locked(); !rl.ok())
    return refuse(rl);
  const auto it = lc_.find(cid);
  if (it == lc_.end()) {
    return bad("no claim with that id in this store",
               "GET /api/claims lists every claim, every state, dropped included");
  }
  // The ruled accept/reject matrix — the fold's guards mirrored exactly
  // (P14-1, the lead's flags F1-F6): a live target is enabled OR review, so
  // `disable` is legal from review; `enable` only from disabled; flag/unflag
  // refuse dropped and disabled with distinct wordings; `unflag` on an
  // enabled claim is the idempotent accept (F3). Messages name CLASSES.
  const std::string& st = it->second.state;
  const std::string scope = it->second.scope;
  const bool live_now = (st == "enabled" || st == "review");
  if (action == "disable" && !live_now) {
    return bad(st == "disabled" ? "the claim is already disabled"
                                : "the target of disable is not a live claim",
               "disable applies to a live claim (enabled or review); a dropped one is terminal");
  }
  if (action == "enable" && st != "disabled") {
    return bad(st == "dropped" ? "cannot enable a dropped claim" : "the claim is not disabled",
               "enable restores a disabled claim; a live claim needs no enable");
  }
  if ((action == "flag" || action == "unflag") && st == "dropped") {
    return bad("cannot flag or unflag a dropped claim",
               "dropped is terminal; a review mark lives on a live claim");
  }
  if ((action == "flag" || action == "unflag") && st == "disabled") {
    return bad("cannot flag or unflag a disabled claim",
               "a mark exists only on a live claim — enable it first");
  }
  if (action == "drop" && !live_now) {
    return bad(st == "disabled" ? "cannot drop a disabled claim" : "the claim is already dropped",
               "the fold's law is that only a live claim goes to T4: enable it, then drop");
  }

  const std::string ts = now_utc();
  if (ts.empty()) {
    return refuse(Result::fail(Code::Internal, "cannot read the UTC clock for the event stamp",
                               "refusing to write an unstampable event (ts is mandatory, §3 L77)"));
  }
  if (scope.empty()) { // unreachable for a fold-valid claim: assert requires scope
    return refuse(Result::fail(Code::Internal, "the target claim carries no scope",
                               "bug class: run memoryctl lint before the next write"));
  }
  std::string ev_id;
  if (Result r = mint_monotonic(mint_, seen_ids_, ts, ev_id); !r.ok()) {
    return refuse(Result::fail(r.code == Code::Ok ? Code::Internal : r.code,
                               "cannot mint an event id: " + r.message, r.hint));
  }
  // The event: actor is machine-stamped operator (never client-supplied — the
  // OQ-22 trap law), the reason rides the mandatory text, and the mandatory
  // quote carries the operator's own words with the endpoint as the ref.
  std::vector<Json::Pair> srcm;
  srcm.push_back({"kind", str(std::string(kActorOperator))});
  srcm.push_back({"ref", str("api:/api/lifecycle")});
  srcm.push_back({"quote", str(reason)});
  std::vector<Json::Pair> m;
  m.push_back({"id", str(ev_id)});
  m.push_back({"op", str(op)});
  m.push_back({"claim_id", str(cid)});
  m.push_back({"ts", str(ts)});
  m.push_back({"scope", str(scope)});
  m.push_back({"actor", str(std::string(kActorOperator))});
  m.push_back({"text", str(reason)});
  m.push_back({"source", Json::make_object(std::move(srcm))});
  if (op == "retire")
    m.push_back({"retired_at", str(ts)}); // the terminal stamp
  const Json ev = Json::make_object(std::move(m));
  std::string line;
  if (Result r = store::canonical_event(ev, line); !r.ok())
    return refuse(r);
  std::string target;
  const Result cr = store::commit_event(cfg_.store_root, line, schema_, seen_ids_, target);
  if (!cr.ok()) {
    Result r = cr; // the store refused; NOTHING landed (its S-3 law)
    if (r.hint.empty()) {
      r.hint = "fix the request per the message; GET /api/trace names the claim's state";
    }
    return refuse(r);
  }
  // ---- the runtime commit duty (the assert path's sequence, reused) --------
  const Result rr = reload_locked();
  if (!rr.ok()) {
    Result r;
    r.code = Code::StoreRejected;
    r.message = "event appended (disk truth) but the store re-read refused — nothing was "
                "folded, staged, or committed";
    r.detail = cr.detail + " | reload: " + rr.message;
    r.hint = "memoryctl lint before the next write; the appended event stands (append-only, "
             "no auto-retry)";
    return refuse(r);
  }
  const Result vg = regen_views_locked();
  if (!vg.ok()) {
    Result r;
    r.code = Code::StoreRejected;
    r.message = "event appended (disk truth) but the views fold refused — nothing was staged "
                "or committed";
    r.detail = cr.detail + " | fold: " + vg.message;
    r.hint = "memoryctl fold --check / lint names the break; the appended event stands "
             "(append-only, no auto-retry)";
    return refuse(r);
  }
  if (Result gs = git_stage(cfg_.store_root, target); !gs.ok()) {
    return refuse(git_split_truth(cid, ev_id, target, gs.message + " | " + gs.detail));
  }
  if (Result gvs = git_stage(cfg_.store_root, "views"); !gvs.ok()) {
    return refuse(
        git_split_truth(cid, ev_id, target, "views stage: " + gvs.message + " | " + gvs.detail));
  }
  if (Result gc = git_commit_identity(cfg_.store_root, "memoryd: " + op + " " + cid); !gc.ok()) {
    return refuse(git_split_truth(cid, ev_id, target, gc.message + " | " + gc.detail));
  }
  if (Result rr2 = reload_locked(); !rr2.ok()) { // served state == committed state
    Result r;
    r.code = Code::StoreRejected;
    r.message = "commit landed (" + cid + ") but the store re-read refused";
    r.detail = cr.detail + " | reload: " + rr2.message;
    r.hint = "memoryctl lint before the next write; the appended event stands";
    return refuse(r);
  }
  std::vector<store::LintViolation> vio;
  if (Result lr = store::lint_store(cfg_.store_root, schema_, vio); !lr.ok()) {
    // The same split truth the assert path reports: the commit stands, lint is
    // not clean; the store's own summary rides in detail.
    std::string sum;
    for (std::size_t i = 0; i < vio.size() && i < 8; ++i) {
      if (!sum.empty())
        sum += "; ";
      sum += vio[i].file + ":" + std::to_string(vio[i].line_no) + " " + vio[i].why;
    }
    if (vio.size() > 8)
      sum += "; …";
    Result r;
    r.code = Code::LintFail;
    r.message = "commit landed (" + cid +
                ") and views regenerated, but the "
                "store is not lint-clean";
    r.detail = cr.detail + " | " + lr.message + (sum.empty() ? "" : " | " + sum);
    r.hint = "memoryctl lint names every violation; meta/lint_exceptions.jsonl is "
             "the only place an exception may live (§3 L71)";
    return refuse(r);
  }
  // Success: the projection the reload above rebuilt IS the served truth, so
  // the reply reports what it now says, not what was requested.
  std::string new_state;
  const auto nit = lc_.find(cid);
  if (nit != lc_.end())
    new_state = nit->second.state;
  out = obj({{"code", str(fleet::to_string(Code::Ok))},
             {"message", str(action + " applied to claim " + cid)},
             {"detail", str("event " + ev_id + " committed in " + target + "; views regenerated")},
             {"hint", str("")},
             {"claim_id", str(cid)},
             {"action", str(action)},
             {"op", str(op)},
             {"state", str(new_state)},
             {"event_id", str(ev_id)},
             {"target", str(target)},
             {"applied", Json::make_bool(true)}});
  return Result::success();
}

// ---- GET /status ------------------------------------------------------------
Json Service::status_json() {
  std::lock_guard<std::mutex> lk(mu_);
  // Fresh-measured law (G14 L36): every count below is re-read from disk now,
  // not carried from a previous call. Runner-dependent fields are the ruled
  // honest nulls (OQ-14).
  const std::string measured_at = now_utc();
  if (Result rl = reload_locked(); !rl.ok()) {
    return obj({{"error", honesty_json(rl)},
                {"tiers", Json()},
                {"scopes", Json()},
                {"queue", obj({{"depth", Json()},
                               {"max", Json::make_uint(queue_.max())},
                               {"error", str(rl.message)}})},
                {"last_fold_sha256", Json()},
                {"window_manager", wm_.status_json()},
                {"measured_at", str(measured_at)},
                {"store_root", str(cfg_.store_root)},
                {"version", str(kServerVersion)}});
  }
  loaded_ = true;
  // Tier census from the live rows' actor stamps — [LEAD-RULED 2026-12-02 —
  // P3-OQ-11]: fold-derived, actor-keyed, display-only, honest trace (OQ-22
  // vocabulary ruled at P3-OQ-05). t1 is the catch-all for live claims an
  // unknown actor wrote, because only rules/operator paths can create T2/T3
  // (§3 L85-86).
  std::uint64_t t1 = 0, t2 = 0, t3 = 0;
  std::uint64_t t0_fuel = 0;
  for (const QueueEntry& e : queue_.snapshot()) {
    if (e.kind == "fuel")
      ++t0_fuel;
  }
  std::map<std::string, std::uint64_t> scopes;
  for (const ClaimRow& r : live_) {
    if (r.actor == kActorConsolidation) {
      ++t2;
    } else if (r.actor == kActorOperator) {
      ++t3;
    } else {
      ++t1;
    }
    ++scopes[r.scope];
  }
  // P14-2 §2a: the two HONEST new counts, straight from the lifecycle
  // projection this same call just re-folded. `disabled` is claims excluded
  // from recall/context right now; `review` is flagged-and-still-live (the
  // visible-but-inert mark). No other /status field moves (fresh-measured law).
  std::uint64_t n_disabled = 0, n_review = 0;
  for (const auto& kv : lc_) {
    if (kv.second.state == "disabled") {
      ++n_disabled;
    } else if (kv.second.state == "review") {
      ++n_review;
    }
  }
  std::vector<Json::Pair> scope_members;
  for (const auto& kv : scopes)
    scope_members.push_back({kv.first, Json::make_uint(kv.second)});

  // "last fold sha" per OQ-07 (a): per-file sha256 IS the published identity;
  // fold_check is the store's own byte-identity gate (it re-folds and
  // compares — read-only; it never writes).
  std::vector<store::FoldCheckRow> rows;
  const Result fck = store::fold_check(cfg_.store_root, schema_, rows);
  Json fold_val;
  if (fck.ok()) {
    std::vector<Json::Pair> fm;
    for (const store::FoldCheckRow& r : rows)
      fm.push_back({r.path, str(r.want_sha256)});
    fold_val = Json::make_object(std::move(fm));
  }

  return obj({{"tiers", obj({{"t0_fuel", Json::make_uint(t0_fuel)},
                             {"t1", Json::make_uint(t1)},
                             {"t2", Json::make_uint(t2)},
                             {"t3", Json::make_uint(t3)},
                             {"t4", Json::make_uint(t4_count_)},
                             {"disabled", Json::make_uint(n_disabled)},
                             {"review", Json::make_uint(n_review)}})},
              {"scopes", Json::make_object(std::move(scope_members))},
              {"queue", obj({{"depth", Json::make_uint(queue_.depth())},
                             {"max", Json::make_uint(queue_.max())}})},
              {"last_fold_sha256", fold_val},
              {"fold_check", honesty_json(fck.ok() ? Result::success() : fck)},
              {"window_manager", wm_.status_json()},
              {"measured_at", str(measured_at)},
              {"store_root", str(cfg_.store_root)},
              {"version", str(kServerVersion)}});
}

// The judge half of the drain (P4 lane handoff). NOT mu_-held-by-caller: the
// drain calls this WITHOUT mu_ (the apply_session_entry pattern). The judge
// RUNS on every extraction-lane entry the drain hands it (research_note /
// fuel) and answers its verdict. No runner window stands in this process — the
// window orchestration, the runner spawn, is its own unit — so the verdict is
// the measured absence, never a simulated one (G9: "judge verdicts queue and
// drain; nothing is ever faked"), and the entry stays queued for the judge
// window. When the runner machinery lands, this is the socket the drain hands
// the entry to: the judged content and this process's answer are the two ends
// of the handoff, and the drain's side of it does not move.
void Service::judge_entry(const QueueEntry& e, Json& verdict_out) {
  verdict_out =
      obj({{"ran", Json::make_bool(true)},
           {"kind", str(e.kind)},
           {"judged", Json::make_bool(false)},
           {"verdict", str("no runner window stands — judging needs the runner, and "
                           "window orchestration is its own unit; nothing is ever faked")}});
}

Result Service::drain_pending(std::size_t batch, Json& out) {
  out = Json();
  std::string zero_batch;
  if (batch == 0)
    zero_batch = "batch is zero: nothing was asked for";

  // Phase 1 — snapshot the front of the queue WITHOUT removing anything. A zero
  // batch takes nothing rather than returning early with a null `out`: the caller
  // asked for a measurement, and "null" is the silent-success shape.
  std::vector<QueueEntry> front;
  {
    std::lock_guard<std::mutex> lk(mu_);
    const std::vector<QueueEntry> all = queue_.snapshot();
    const std::size_t take = (batch == 0) ? 0 : ((all.size() < batch) ? all.size() : batch);
    front.assign(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(take));
  }

  std::size_t applied = 0;
  std::size_t judge_runs = 0; // the judge half: entries this batch handed to the judge
  Json judge_verdict;         // the judge's measured answer (present when judge_runs > 0)
  std::string stopped_at = zero_batch;
  for (const QueueEntry& e : front) {
    // [SF-2 2026-12-06] session_delta has a consumer now: the sessions
    // side-table (store_root/sessions/). Apply runs OUTSIDE mu_ (file IO; the
    // claim replay's no-reentrancy pattern — apply takes mu_ itself only to
    // read the next seq and to commit the row), and a refusal stops the prefix
    // exactly like a claim refusal does.
    if (e.kind == "session_delta") {
      if (Result ar = apply_session_entry(e); !ar.ok()) {
        stopped_at = "session_delta apply failed: " + ar.message;
        break;
      }
      ++applied;
      continue;
    }
    // [ATT 2026-12-13] The two consumers the attachment wire opens, same pattern
    // and same prefix law as session_delta: apply runs outside mu_, and a refusal
    // (an unwritable store, an unreadable staging dir) stops the prefix. A CORRUPT
    // object is deliberately not a refusal — it is recorded as hash_agrees:false and
    // the entry is handled, because wedging every session behind one bad object is
    // the worse failure.
    if (e.kind == wire::kKindObject) {
      if (Result ar = apply_object_entry(e); !ar.ok()) {
        stopped_at = "session_object apply failed: " + ar.message;
        break;
      }
      ++applied;
      continue;
    }
    if (e.kind == wire::kKindManifest) {
      if (Result ar = apply_manifest_entry(e); !ar.ok()) {
        stopped_at = "session_manifest apply failed: " + ar.message;
        break;
      }
      ++applied;
      continue;
    }
    // The judge half of the drain. `claim` and `session_delta` have consumers
    // (the store and the sessions side-table). research_note / fuel are the
    // extraction lane's, and that lane is the judge (P4): the entry REACHES the
    // judge here and the judge RUNS on it — judge_entry answers its verdict,
    // measured, never simulated (G9: "judge verdicts queue and drain; nothing
    // is ever faked"). No runner window stands in this process — the window
    // orchestration, the runner spawn, is its own unit — so the verdict is the
    // honest absence and, per the prefix law, the entry stays queued and
    // visible at the head. When the runner machinery lands, this is the socket
    // the drain hands the entry to.
    if (e.kind == "research_note" || e.kind == "fuel") {
      judge_entry(e, judge_verdict);
      ++judge_runs;
      std::string vtext =
          "the judge answered without a verdict"; // unreachable: judge_entry always answers
      if (const Json* v = judge_verdict.find("verdict"); v && v->is_string())
        vtext = v->as_string();
      stopped_at = "judge ran on \"" + e.kind + "\": " + vtext +
                   " — the entry stays queued for the judge window";
      break;
    }
    if (e.kind != "claim") {
      stopped_at = "kind \"" + e.kind + "\" has no consumer yet (extraction lane / P4)";
      break;
    }
    const auto payload = Json::parse(e.payload);
    if (!payload || !payload->is_object()) {
      stopped_at = "payload is not a JSON object";
      break;
    }
    // Rebuild exactly the memory_write argument object the schema allows
    // (additionalProperties:false), so an envelope carrying extra internal fields is
    // judged by the store, not by a bypass invented here.
    std::vector<Json::Pair> args;
    args.push_back({"op", Json::make_string("assert")});
    for (const char* const k : {"text", "scope", "valid_from", "valid_to", "confidence"}) {
      if (const Json* v = payload->find(k); v && !v->is_null())
        args.push_back({k, *v});
    }
    if (const Json* s = payload->find("source"); s && s->is_object())
      args.push_back({"source", *s});
    if (const Json* rf = payload->find("refs"); rf && rf->is_array())
      args.push_back({"refs", *rf});

    Json wout;
    call_tool("memory_write", obj(std::move(args)), wout); // takes mu_ itself
    // The success channel is structuredContent.claim_id (memoryd_svc.cpp:57-64 tool_text
    // puts the id under structuredContent; a refusal is the honesty quartet and has none).
    // Probing the TOP level reads a landed write as a refusal - that made applied stay 0
    // forever, so the queue never drained and the message named a refusal that never
    // happened. Observe the channel the writer actually answers on.
    const Json* sc = wout.find("structuredContent");
    if (!sc || !sc->find("claim_id")) {
      // Carry the writer's own reason: the quartet's message is the truth about
      // WHY this entry cannot be applied, and dropping it makes the stall
      // unanswerable for the operator who has to fix it.
      std::string why_write = "memory_write did not answer with a claim_id";
      if (const Json* msg = wout.find("message"); msg && msg->is_string())
        why_write += ": " + msg->as_string();
      stopped_at = why_write;
      break;
    }
    ++applied;
  }

  // Phase 2 — remove ONLY what was applied. Order preserved, nothing lost.
  std::size_t depth_after = 0;
  if (applied > 0) {
    std::vector<QueueEntry> removed;
    std::lock_guard<std::mutex> lk(mu_);
    const Result rewritten = queue_.drain_and_rewrite(applied, removed);
    depth_after = queue_.depth();
    // The rewrite can refuse - the queue file may be unwritable, mid-rename, or
    // unreadable as an envelope. Its Result used to be dropped here, which made the
    // answer claim "applied N" with the queue unchanged and nothing to point at.
    // The N writes DID land in the store (they cannot be undone here), so applied
    // stays as measured; what must not be silent is that the QUEUE did not advance:
    // the refusal's message goes into stopped_at, and the next drain re-applies
    // those claims (the RQ-5 re-apply ruling still decides what that means).
    if (!rewritten.ok() && stopped_at.empty()) {
      stopped_at = "queue not advanced: " + rewritten.message;
    }
  } else {
    std::lock_guard<std::mutex> lk(mu_);
    depth_after = queue_.depth();
  }

  std::vector<Json::Pair> members{
      {"attempted", Json::make_uint(front.size())},
      {"applied", Json::make_uint(applied)},
      {"depth_after", Json::make_uint(depth_after)},
      {"stopped_at", stopped_at.empty() ? Json() : Json::make_string(stopped_at)}};
  // The judge half's measurement: when this batch's head reached the judge, the
  // verdict it answered with rides the answer. Absent when the batch never
  // reached the judge — no invented section.
  if (judge_runs > 0)
    members.push_back({"judge", judge_verdict});
  out = obj(std::move(members));
  return Result::success();
}

// ---- SF-2 sessions surface (operator-ruled 2026-12-06) -------------------------
// The table law: store_root/sessions/ is a SIDECAR — index.jsonl (one row per
// applied delta, append-only, written by the drain) and blobs/ (the chunk text,
// content-addressed by sha12 when the pusher sent one, ns-<seq> when it did
// not). The events law is untouched: no event op, no view, no fold byte — the
// sidecar is not views/, so fold_check's byte-compare never sees it. Reads take
// mu_ (the doors); apply commits under mu_ in short sections (blob IO outside
// it — the drain's no-reentrancy pattern). At this scale (single-operator
// surface, one drainer) that is the honest simple lock, same law as the rest.

namespace {

// Read one blob's text. The caller turns a false into the honesty quartet —
// a missing blob is table/store divergence and must surface, never be skipped.
bool read_blob_text(const std::string& abs_path, std::string& out, std::string& why) {
  std::ifstream f(abs_path, std::ios::binary);
  if (!f) {
    why = "cannot open \"" + abs_path + "\"";
    return false;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) {
    why = "cannot read \"" + abs_path + "\"";
    return false;
  }
  out = ss.str();
  return true;
}

// The pusher's sha law (session_push_svc.hpp sha12): exactly 12 lowercase hex.
// The table reader enforces it so a hand-edited index cannot smuggle paths.
bool hex12_lower(const std::string& s) {
  if (s.size() != 12)
    return false;
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  }
  return true;
}

} // namespace

// Parsed integers arrive as Int64 kind — json.cpp:245 stores every
// non-negative value that fits in an int64 via make_int — and as_uint64() is
// a bare read of the UInt64 slot: on an Int64 value it returns 0 (pinned by
// test_json.cpp:348-354). Widen by kind, the way test_memoryd_lifecycle.cpp
// does, instead of trusting the slot.
static std::uint64_t sess_num_u64(const Json& j) {
  if (j.is_uint64())
    return j.as_uint64();
  if (j.is_int64())
    return static_cast<std::uint64_t>(j.as_int64());
  return 0;
}

Result Service::load_sessions_locked() {
  sess_rows_.clear();
  sess_by_.clear();
  sess_shas_.clear();
  const std::string dir = cfg_.store_root + "/sessions";
  std::error_code ec;
  if (!fsx::exists(dir, ec)) {
    if (ec) {
      return Result::fail(Code::StoreRejected, "cannot stat \"" + dir + "\": " + ec.message(),
                          "inspect the store before retry");
    }
    return Result::success(); // no table yet: a healthy empty (nothing pushed since ever)
  }
  const std::string idx = dir + "/index.jsonl";
  if (!fsx::exists(idx, ec)) {
    // sessions/ without an index: blob-only orphans from a crash between the
    // blob write and the index append are HEALTHY for reads — the index is
    // the truth, and a re-apply rewrites the blob (content-addressed) and
    // appends the row.
    return Result::success();
  }
  std::ifstream f(idx, std::ios::binary);
  if (!f) {
    return Result::fail(Code::StoreRejected, "cannot open \"" + idx + "\": " + std::strerror(errno),
                        "inspect the store before retry");
  }
  std::string line;
  std::uint64_t n = 0;
  while (std::getline(f, line)) {
    ++n;
    const std::string at = "sessions/index.jsonl line " + std::to_string(n);
    if (line.empty()) {
      return Result::fail(Code::StoreRejected, at + " is empty",
                          "the table is append-only JSONL written by memoryd alone; an empty "
                          "line is store damage — inspect before retry");
    }
    Json::ParseErr perr;
    const auto j = Json::parse(line, &perr);
    if (!j || !j->is_object()) {
      return Result::fail(Code::StoreRejected,
                          at + " is not a JSON object" + (j ? std::string() : ": " + perr.message),
                          "the table is append-only JSONL written by memoryd alone; a broken "
                          "line is store damage — inspect before retry");
    }
    const Json* jq = j->find("seq");
    const Json* jt = j->find("ts");
    const Json* jsn = j->find("session");
    const Json* jsh = j->find("sha");
    const Json* jby = j->find("bytes");
    const Json* jbl = j->find("blob");
    const bool shape_ok = jq && jq->is_number() && sess_num_u64(*jq) == n && jt &&
                          jt->is_string() && jsn && jsn->is_string() && jsh && jsh->is_string() &&
                          jby && jby->is_number() && jbl && jbl->is_string();
    if (!shape_ok) {
      return Result::fail(
          Code::StoreRejected,
          at + " is malformed (required: seq==line position, ts, session, sha, bytes, blob)",
          "the writer emits all six fields or nothing; see apply_session_entry's law");
    }
    if (!jsh->as_string().empty() && !hex12_lower(jsh->as_string())) {
      return Result::fail(Code::StoreRejected, at + " carries a sha that is not 12 lowercase hex",
                          "the pusher's sha law (session_push_svc.hpp sha12); empty is legal");
    }
    if (jbl->as_string().rfind("sessions/blobs/", 0) != 0) {
      return Result::fail(Code::StoreRejected, at + " blob path escapes sessions/blobs/",
                          "blobs live under sessions/blobs/ only; the writer guarantees it");
    }
    SessionRow r;
    r.seq = sess_num_u64(*jq);
    r.ts = jt->as_string();
    r.session = jsn->as_string();
    r.sha = jsh->as_string();
    r.bytes = sess_num_u64(*jby);
    r.blob = jbl->as_string();
    sess_by_[r.session].push_back(sess_rows_.size());
    sess_rows_.push_back(std::move(r));
    if (!sess_rows_.back().sha.empty())
      sess_shas_.insert(sess_rows_.back().sha);
  }
  return Result::success();
}

Result Service::apply_session_entry(const QueueEntry& e) {
  // Parse the verbatim payload the queue preserved (ingest law: payload is an
  // object with string text; session/sha optional strings).
  Json::ParseErr perr;
  const auto pay = Json::parse(e.payload, &perr);
  if (!pay || !pay->is_object()) {
    return Result::fail(Code::Internal,
                        "queued session_delta payload is not a JSON object" +
                            (pay ? std::string() : ": " + perr.message),
                        "the queue file is daemon-owned state; inspect pending.jsonl");
  }
  const Json* jt = pay->find("text");
  if (!jt || !jt->is_string()) {
    return Result::fail(Code::Internal, "queued session_delta payload has no string text",
                        "ingest law guarantees it (the session_delta branch); a queue line "
                        "without it was written outside that law — inspect");
  }
  const std::string text = jt->as_string();
  std::string session, sha;
  if (const Json* js = pay->find("session"); js && js->is_string())
    session = js->as_string();
  if (const Json* jh = pay->find("sha"); jh && jh->is_string())
    sha = jh->as_string();

  // Idempotent re-apply: an sha already archived means a previous drain
  // applied this entry and the queue rewrite was refused (the RQ-5 re-apply
  // window). Count it, write nothing twice. (No-sha entries carry the ingest
  // law's own honesty: a crash-retry of those appends a second item — same
  // law here, disclosed not hidden.)
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!sha.empty() && sess_shas_.count(sha) != 0)
      return Result::success();
  }
  std::uint64_t seq = 0;
  {
    std::lock_guard<std::mutex> lk(mu_);
    seq = sess_rows_.size() + 1; // single-drainer law: memd's drain thread only
  }

  const std::string dir = cfg_.store_root + "/sessions";
  std::error_code ec;
  fsx::create_directories(dir + "/blobs", ec);
  if (ec) {
    return Result::fail(Code::Internal, "cannot create \"" + dir + "/blobs\": " + ec.message(),
                        "the store root must be writable by memoryd");
  }
  const std::string blob_name = sha.empty() ? ("ns-" + std::to_string(seq)) : sha;
  const std::string blob_rel = "sessions/blobs/" + blob_name;
  const std::string blob_abs = cfg_.store_root + "/" + blob_rel;
  if (!fsx::exists(blob_abs, ec) && !ec) {
    // temp + rename (the queue rewrite's own idiom): a crash mid-write leaves
    // the temp file, never a half blob under the real name.
    const std::string tmp = blob_abs + ".tmp";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      if (!f) {
        return Result::fail(Code::Internal, "cannot open \"" + tmp + "\": " + std::strerror(errno),
                            "inspect disk state before retry");
      }
      f.write(text.data(), static_cast<std::streamsize>(text.size()));
      f.flush();
      if (!f) {
        return Result::fail(Code::Internal, "cannot write \"" + tmp + "\"", "inspect disk state");
      }
    }
    fsx::rename(tmp, blob_abs, ec);
    if (ec) {
      return Result::fail(Code::Internal,
                          "cannot rename \"" + tmp + "\" to the blob path: " + ec.message(),
                          "inspect disk state before retry");
    }
  }
  // The index row: append-only, one line, the table's only truth for ordering.
  const std::string row = obj({{"seq", Json::make_uint(seq)},
                               {"ts", str(e.ts)},
                               {"session", str(session)},
                               {"sha", str(sha)},
                               {"bytes", Json::make_uint(text.size())},
                               {"blob", str(blob_rel)}})
                              .dump() +
                          "\n";
  {
    std::ofstream f(dir + "/index.jsonl", std::ios::binary | std::ios::app);
    if (!f) {
      return Result::fail(Code::Internal,
                          "cannot open \"" + dir + "/index.jsonl\": " + std::strerror(errno),
                          "the blob is on disk; the row was not — a re-apply completes it");
    }
    f.write(row.data(), static_cast<std::streamsize>(row.size()));
    f.flush();
    if (!f) {
      return Result::fail(Code::Internal, "cannot append to \"" + dir + "/index.jsonl\"",
                          "the blob is on disk; the row was not — a re-apply completes it");
    }
  }
  {
    std::lock_guard<std::mutex> lk(mu_);
    const std::size_t idx = sess_rows_.size();
    sess_by_[session].push_back(idx);
    SessionRow r;
    r.seq = seq;
    r.ts = e.ts;
    r.session = session;
    r.sha = sha;
    r.bytes = text.size();
    r.blob = blob_rel;
    sess_rows_.push_back(std::move(r));
    if (!sha.empty())
      sess_shas_.insert(sha);
  }
  return Result::success();
}

// ============ [ATT 2026-12-13] the attachment side of the sessions table ============
namespace {

// Bounded whole-file read. The ceiling is known BEFORE the read
// (wire::kMaxObjectBytes), so an over-long file is a corrupt assembly to report,
// not a stream to keep buffering.
bool att_read(const std::string& p, std::string& out, std::string& why) {
  std::error_code ec;
  const auto sz = fsx::file_size(p, ec);
  if (ec) {
    why = "cannot stat: " + ec.message();
    return false;
  }
  if (sz > wire::kMaxObjectBytes) {
    why = "file is " + std::to_string(sz) + " bytes, above the " +
          std::to_string(wire::kMaxObjectBytes) + "-byte object cap";
    return false;
  }
  std::ifstream f(p, std::ios::binary);
  if (!f) {
    why = "cannot open";
    return false;
  }
  out.assign(std::string_view{});
  out.resize(static_cast<std::size_t>(sz));
  if (sz > 0 && !f.read(out.data(), static_cast<std::streamsize>(sz))) {
    why = "short read";
    return false;
  }
  return true;
}

// temp + rename: the idiom every durable write in this file follows. A crash
// mid-write leaves a .tmp, never a half object under its real name.
bool att_write_atomic(const std::string& p, const std::string& bytes, std::string& why) {
  const std::string tmp = p + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) {
      why = "cannot open \"" + tmp + "\"";
      return false;
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    f.flush();
    if (!f) {
      why = "cannot write \"" + tmp + "\"";
      return false;
    }
  }
  std::error_code ec;
  fsx::rename(tmp, p, ec);
  if (ec) {
    why = "cannot rename onto \"" + p + "\": " + ec.message();
    return false;
  }
  return true;
}

} // namespace

Result Service::apply_object_entry(const QueueEntry& e) {
  // The shape was validated at /ingest; re-validating here costs one parse and
  // means the drain never trusts a queue line it did not check.
  wire::ObjectEnvelope oe;
  std::string w;
  if (!wire::parse_object(e.payload, oe, w)) {
    return Result::fail(Code::Internal,
                        "queued session_object payload is not a valid chunk: " + w,
                        "ingest validated this payload before queueing; a stored line that fails "
                        "here was written outside that law — inspect pending.jsonl");
  }
  const std::string obj_dir = cfg_.store_root + "/sessions/objects";
  const std::string stage_dir = obj_dir + "/.staging/" + oe.hex;
  const std::string final_rel = wire::object_rel(oe.hex);
  const std::string final_abs = cfg_.store_root + "/" + final_rel;
  std::string why;

  {
    std::lock_guard<std::mutex> lk(mu_);
    if (obj_held_.count(oe.hex) != 0)
      return Result::success(); // re-apply after a failed queue rewrite: count it, copy nothing
  }

  std::error_code ec;
  fsx::create_directories(stage_dir, ec);
  if (ec) {
    return Result::fail(Code::Internal, "cannot create \"" + stage_dir + "\": " + ec.message(),
                        "the store root must be writable by memoryd");
  }

  const std::string chunk_path = stage_dir + "/" + std::to_string(oe.n);
  std::string have;
  if (!att_read(chunk_path, have, why) || have != oe.raw) {
    if (!att_write_atomic(chunk_path, oe.raw, why)) {
      return Result::fail(
          Code::Internal, "cannot stage chunk " + std::to_string(oe.n) + ": " + why,
          "inspect disk state before retry (the pusher re-sends this chunk on its own sha)");
    }
  }

  // Completeness is MEASURED by counting the staged ordinals, never inferred
  // from the ordinal that just arrived: chunks reach the queue in order but a
  // restart can re-feed any subset of them.
  std::size_t seen = 0;
  for (std::size_t n = 1; n <= oe.total; ++n) {
    std::error_code e2;
    if (fsx::exists(stage_dir + "/" + std::to_string(n), e2) && !e2)
      ++seen;
  }

  ObjectRow row;
  row.hex = oe.hex;
  row.bytes = oe.bytes;
  row.chunks_total = oe.total;
  row.chunks_seen = seen;
  row.ts = e.ts;

  auto append_row = [&](const ObjectRow& r) -> bool {
    const std::string line = obj({{"id", str("sha256:" + r.hex)},
                                  {"bytes", Json::make_uint(r.bytes)},
                                  {"chunks_total", Json::make_uint(r.chunks_total)},
                                  {"chunks_seen", Json::make_uint(r.chunks_seen)},
                                  {"complete", Json::make_bool(r.complete)},
                                  {"hash_agrees", Json::make_bool(r.hash_agrees)},
                                  {"ts", str(r.ts)},
                                  {"why", str(r.why)}})
                                 .dump() +
                             "\n";
    std::ofstream f(cfg_.store_root + "/sessions/objects.jsonl", std::ios::binary | std::ios::app);
    if (!f) {
      why = "cannot open sessions/objects.jsonl: " + std::string(std::strerror(errno));
      return false;
    }
    f.write(line.data(), static_cast<std::streamsize>(line.size()));
    f.flush();
    if (!f) {
      why = "cannot append to sessions/objects.jsonl";
      return false;
    }
    return true;
  };

  if (seen < oe.total) {
    // Partial: an in-memory account only. The JSONL keeps TERMINAL facts, and a
    // row per arriving chunk would bury the account in traffic — 227 rows for the
    // largest corpus attachment, for information disk already holds. Coverage
    // recomputes staging, so nothing is lost by not writing it here.
    std::lock_guard<std::mutex> lk(mu_);
    ObjectRow& cur = obj_rows_[oe.hex];
    cur.hex = oe.hex;
    cur.bytes = oe.bytes;
    cur.chunks_total = oe.total;
    cur.chunks_seen = seen;
    cur.complete = false;
    cur.hash_agrees = false;
    cur.ts = e.ts;
    cur.why = "incomplete: " + std::to_string(seen) + " of " + std::to_string(oe.total) +
              " chunks staged";
    return Result::success();
  }

  // The last chunk landed. Assemble in ordinal order and verify: the id IS a
  // sha256, so completeness and integrity are provable here rather than assumed
  // from a count. This is the whole reason the kind exists.
  std::string assembled;
  assembled.reserve(static_cast<std::size_t>(oe.bytes));
  for (std::size_t n = 1; n <= oe.total; ++n) {
    std::string part;
    if (!att_read(stage_dir + "/" + std::to_string(n), part, why)) {
      return Result::fail(Code::Internal,
                          "cannot read staged chunk " + std::to_string(n) + ": " + why,
                          "the chunk was counted a moment ago; inspect the staging directory");
    }
    assembled += part;
  }

  const std::string got = store::sha256_hex(assembled);
  const bool size_ok = assembled.size() == oe.bytes;
  const bool hash_ok = got == oe.hex;

  if (!size_ok || !hash_ok) {
    // A measured corruption, recorded and HANDLED — deliberately not a refusal.
    // Stopping the drain prefix would wedge every session behind one bad object;
    // the account below is what makes the corruption visible instead of silent.
    row.complete = false;
    row.hash_agrees = false;
    row.why = !size_ok ? ("assembled " + std::to_string(assembled.size()) +
                          " bytes, declared " + std::to_string(oe.bytes))
                       : ("sha256(assembly)=" + got + " does not equal the id " + oe.hex);
    std::error_code e3;
    const std::string corrupt = obj_dir + "/.corrupt/" + oe.hex;
    // The evidence has to land somewhere that exists: on Windows a rename onto a
    // missing parent silently does nothing (ec set, ignored), which is how a
    // "quarantined" corrupt blob would have stayed in the accepted staging path.
    fsx::create_directories(obj_dir + "/.corrupt", e3);
    e3.clear();
    fsx::remove_all(corrupt, e3);
    e3.clear();
    fsx::rename(stage_dir, corrupt, e3); // the evidence leaves the accepted path, not the disk
    if (!append_row(row))
      return Result::fail(Code::Internal, "cannot record the corrupt object: " + why,
                          "the assembly is in " + obj_dir + "/.corrupt/" + oe.hex);
    std::lock_guard<std::mutex> lk(mu_);
    obj_rows_[oe.hex] = row; // never obj_held_: presence is not held-ness
    return Result::success();
  }

  fsx::create_directories(fsx::path(final_abs).parent_path(), ec);
  if (ec) {
    return Result::fail(Code::Internal,
                        "cannot create the fan-out directory for \"" + final_rel + "\": " + ec.message(),
                        "the store root must be writable by memoryd");
  }
  // Always write: these bytes are the ones just hashed to the id, and an
  // existing file at that path has not been verified in this pass.
  if (!att_write_atomic(final_abs, assembled, why))
    return Result::fail(Code::Internal, "cannot write \"" + final_rel + "\": " + why,
                        "the chunks are still staged; a re-apply completes the commit");
  std::error_code e4;
  fsx::remove_all(stage_dir, e4); // spent; a leftover changes no verdict
  row.complete = true;
  row.hash_agrees = true;
  row.chunks_seen = oe.total;
  row.why.clear();
  if (!append_row(row))
    return Result::fail(Code::Internal, "cannot record the held object: " + why,
                        "\"" + final_rel + "\" is on disk and verified; the row is missing — a "
                                          "re-apply of any chunk records it");
  {
    std::lock_guard<std::mutex> lk(mu_);
    obj_rows_[oe.hex] = row;
    obj_held_.insert(oe.hex);
  }
  return Result::success();
}

Result Service::apply_manifest_entry(const QueueEntry& e) {
  wire::ManifestEnvelope me;
  std::string w;
  if (!wire::parse_manifest(e.payload, me, w)) {
    return Result::fail(Code::Internal,
                        "queued session_manifest payload is not a valid declaration: " + w,
                        "ingest validated this payload before queueing; inspect pending.jsonl");
  }
  const std::string key = me.session + "\n" + me.stream_sha256;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (manifest_key_.count(key) != 0)
      return Result::success(); // same declaration re-posted: the table already says this
  }
  // The key carries the part: a declaration split across N parts is N rows, and
  // dropping "duplicates" by (session, sha) alone would silently keep one part of
  // a split declaration and lose the rest.
  const std::string pkey = key + "\n" + std::to_string(me.part);
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (manifest_key_.count(pkey) != 0)
      return Result::success(); // this part already arrived
  }
  std::vector<Json> ids;
  ids.reserve(me.attachments.size());
  for (const std::string& h : me.attachments)
    ids.push_back(str("sha256:" + h));
  const std::string line = obj({{"session", str(me.session)},
                                {"stream_bytes", Json::make_uint(me.stream_bytes)},
                                {"stream_sha256", str(me.stream_sha256)},
                                {"text_chunks", Json::make_uint(me.text_chunks)},
                                {"part", Json::make_uint(me.part)},
                                {"parts", Json::make_uint(me.parts)},
                                {"attachments", arr(std::move(ids))},
                                {"ts", str(e.ts)}})
                               .dump() +
                           "\n";
  std::error_code ec;
  fsx::create_directories(cfg_.store_root + "/sessions", ec);
  if (ec) {
    return Result::fail(Code::Internal,
                        "cannot create the sessions directory: " + ec.message(),
                        "the store root must be writable by memoryd");
  }
  {
    std::ofstream f(cfg_.store_root + "/sessions/manifests.jsonl", std::ios::binary | std::ios::app);
    if (!f) {
      return Result::fail(Code::Internal,
                          "cannot open sessions/manifests.jsonl: " + std::string(std::strerror(errno)),
                          "nothing was recorded; the manifest is still queued for a re-apply");
    }
    f.write(line.data(), static_cast<std::streamsize>(line.size()));
    f.flush();
    if (!f)
      return Result::fail(Code::Internal, "cannot append to sessions/manifests.jsonl",
                          "a re-apply completes it");
  }
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (manifest_key_.count(pkey) == 0) { // another apply in the drain window won
      ManifestRow r;
      r.session = me.session;
      r.stream_bytes = me.stream_bytes;
      r.stream_sha256 = me.stream_sha256;
      r.text_chunks = me.text_chunks;
      r.part = me.part;
      r.parts = me.parts;
      r.attachments = me.attachments;
      r.ts = e.ts;
      manifest_key_[pkey] = manifest_rows_.size();
      manifest_rows_.push_back(std::move(r));
    }
  }
  return Result::success();
}

Result Service::load_objects_locked() {
  obj_rows_.clear();
  obj_held_.clear();
  const std::string sessions = cfg_.store_root + "/sessions";
  // Staged partials are counted FIRST, before the table is opened: an object that
  // has received chunks but never completed has NO row at all (the JSONL keeps
  // terminal facts), so a table-first load would report "absent" for a session
  // whose chunks are partly here — the one state where "incomplete: 1 of 3" is the
  // answer the operator needs.
  {
    const std::string staging = sessions + "/objects/.staging";
    std::error_code ec;
    if (fsx::exists(staging, ec) && !ec) {
      std::string bad_why;
      for (fsx::directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec) == false)
          continue;
        std::string hex;
        if (!wire::object_hex(it->path().filename().string(), hex, bad_why))
          continue; // a foreign directory is left exactly as found
        std::size_t cnt = 0;
        std::error_code ec2;
        for (fsx::directory_iterator k(it->path(), ec2), e2; !ec2 && k != e2; k.increment(ec2)) {
          const std::string name = k->path().filename().string();
          bool numeric = !name.empty();
          for (char ch : name)
            if (ch < '0' || ch > '9')
              numeric = false;
          if (numeric)
            ++cnt;
        }
        ObjectRow& cur = obj_rows_[hex];
        cur.hex = hex;
        cur.chunks_seen = cnt;
        cur.why = "incomplete: " + std::to_string(cnt) +
                  " chunk(s) staged, total not declared in this table";
      }
    }
  }
  std::string line;
  std::ifstream f(sessions + "/objects.jsonl", std::ios::binary);
  if (!f)
    return Result::success(); // no terminal rows yet — the staged counts above stand
  std::size_t ln = 0;
  while (std::getline(f, line)) {
    ++ln;
    const std::string at = "sessions/objects.jsonl line " + std::to_string(ln);
    Json::ParseErr pe;
    const auto j = Json::parse(line, &pe);
    if (!j || !j->is_object())
      return Result::fail(Code::StoreRejected, at + " is not a JSON object",
                          "the table is daemon-written; a line that cannot be read is repaired, "
                          "not skipped");
    const Json* ji = j->find("id");
    const Json* jby = j->find("bytes");
    const Json* jct = j->find("chunks_total");
    const Json* jcs = j->find("chunks_seen");
    const Json* jc = j->find("complete");
    const Json* jh = j->find("hash_agrees");
    const Json* jts = j->find("ts");
    if (!ji || !ji->is_string() || !jby || !jct || !jcs || !jc || !jc->is_bool() || !jh ||
        !jh->is_bool() || !jts || !jts->is_string()) {
      return Result::fail(Code::StoreRejected,
                          at + " is malformed (required: id, bytes, chunks_total, chunks_seen, "
                               "complete, hash_agrees, ts)",
                          "the writer emits all eight fields or nothing");
    }
    ObjectRow r;
    std::string hex_why;
    if (!wire::object_hex(ji->as_string(), r.hex, hex_why))
      return Result::fail(Code::StoreRejected, at + " carries an id this store cannot file: " + hex_why,
                          "ids are sha256:<64 lowercase hex>");
    if (!wire::json_uint(*jby, r.bytes) || !wire::json_uint(*jct, r.chunks_total) ||
        !wire::json_uint(*jcs, r.chunks_seen))
      return Result::fail(Code::StoreRejected, at + " carries a count that is not a decimal integer",
                          "counts are written by the drain as unsigned decimals");
    r.complete = jc->as_bool();
    r.hash_agrees = jh->as_bool();
    r.ts = jts->as_string();
    if (const Json* jw = j->find("why"); jw && jw->is_string())
      r.why = jw->as_string();
    obj_rows_[r.hex] = r; // last row per id wins: a re-measure outranks history
  }
  // Held-ness is RE-MEASURED, never granted by a row: a complete+agreeing row
  // counts only while the bytes are actually there.
  for (auto& kv : obj_rows_) {
    ObjectRow& r = kv.second;
    if (!r.complete || !r.hash_agrees)
      continue;
    std::error_code ec;
    if (fsx::exists(cfg_.store_root + "/" + wire::object_rel(r.hex), ec) && !ec) {
      obj_held_.insert(r.hex);
    } else {
      r.why = "the row claims the object is complete, but " + wire::object_rel(r.hex) +
              " is absent from disk";
    }
  }
  return Result::success();
}

Result Service::load_manifests_locked() {
  manifest_rows_.clear();
  manifest_key_.clear();
  std::string line;
  std::ifstream f(cfg_.store_root + "/sessions/manifests.jsonl", std::ios::binary);
  if (!f)
    return Result::success(); // none yet
  std::size_t ln = 0;
  while (std::getline(f, line)) {
    ++ln;
    const std::string at = "sessions/manifests.jsonl line " + std::to_string(ln);
    wire::ManifestEnvelope me;
    std::string w;
    if (!wire::parse_manifest(line, me, w))
      return Result::fail(Code::StoreRejected, at + " is malformed: " + w,
                          "the table is drain-written; repair the line rather than deleting the "
                          "table (deleting it deletes the account)");
    const std::string pkey =
        me.session + "\n" + me.stream_sha256 + "\n" + std::to_string(me.part);
    if (manifest_key_.count(pkey) != 0)
      continue; // first row wins on reload (the apply law already deduped; this is belt-and-braces)
    ManifestRow r;
    r.session = me.session;
    r.stream_bytes = me.stream_bytes;
    r.stream_sha256 = me.stream_sha256;
    r.text_chunks = me.text_chunks;
    r.part = me.part;
    r.parts = me.parts;
    r.attachments = me.attachments;
    if (const auto j = Json::parse(line)) {
      if (const Json* jts = j->find("ts"); jts && jts->is_string())
        r.ts = jts->as_string();
    }
    manifest_key_[pkey] = manifest_rows_.size();
    manifest_rows_.push_back(std::move(r));
  }
  return Result::success();
}

// Shared query discipline for the sessions doors: strict keys, duplicates
// refuse, bounds named (the browse_claims law, restated for this surface).
namespace {

struct SessQuery {
  std::uint64_t page = 1;
  std::uint64_t size = kSessDefaultSize;
  bool ok = false;
  std::string err, hint;
};

// Parses page/size (+ any extra allowed keys via `extra_ok`). Returns false
// with err/hint filled on the first violation; the caller turns it into the
// quartet. Keeps the five door bodies to their own business.
SessQuery parse_sess_page_query(const std::string& raw_query,
                                const std::vector<std::string>& extra_allowed = {}) {
  SessQuery q;
  const auto params = fleet::http::parse_query(raw_query);
  std::vector<std::string> allowed{"page", "size"};
  allowed.insert(allowed.end(), extra_allowed.begin(), extra_allowed.end());
  for (std::size_t i = 0; i < params.size(); ++i) {
    const std::string& k = params[i].first;
    const std::string& v = params[i].second;
    bool known = false;
    for (const std::string& a : allowed) {
      if (k == a)
        known = true;
    }
    if (!known) {
      std::string acc = "page, size";
      for (const std::string& a : extra_allowed)
        acc += ", " + a;
      q.err = "unknown query key \"" + k + "\"";
      q.hint = "accepted: " + acc;
      return q;
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (params[j].first == k) {
        q.err = "duplicate query key \"" + k + "\"";
        q.hint = "send each key once";
        return q;
      }
    }
    if (k == "page") {
      if (!parse_u64_strict(v, q.page)) {
        q.err = "page must be a decimal integer";
        q.hint = "page starts at 1";
        return q;
      }
    } else if (k == "size") {
      if (!parse_u64_strict(v, q.size)) {
        q.err = "size must be a decimal integer";
        q.hint = "1.." + std::to_string(kSessMaxSize);
        return q;
      }
    }
    // Any other allowed key (detail's "text") rides through untouched: its
    // value law belongs to the door, not to the page parser.
  }
  if (q.page < 1) {
    q.err = "page must be >= 1";
    q.hint = "page starts at 1";
    return q;
  }
  if (q.size < 1 || q.size > kSessMaxSize) {
    q.err = "size must be 1.." + std::to_string(kSessMaxSize);
    q.hint = "the bound is a display limit; totals are always the full count";
    return q;
  }
  q.ok = true;
  return q;
}

} // namespace

Result Service::sessions_coverage(const std::string& raw_query, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  const SessQuery pq = parse_sess_page_query(raw_query, {"session", "attachment"});
  if (!pq.ok)
    return bad(pq.err, pq.hint);
  std::string filt, one;
  for (const auto& kv : fleet::http::parse_query(raw_query)) {
    if (kv.first == "session")
      filt = kv.second;
    else if (kv.first == "attachment") {
      // The id filter is an address, not a substring: it parses or the door refuses.
      std::string why_id;
      if (!wire::object_hex(kv.second, one, why_id))
        return bad("attachment filter is not an attachment id: " + why_id,
                   "send the id exactly as the session file writes it (sha256:<64 lowercase hex>)");
    }
  }
  // Accounts in table order: manifest-declared sessions first (the ones with
  // something to check), then sessions that arrived with no declaration at all —
  // pre-ATT pushes, named rather than quietly absent from the report.
  //
  // Rows GROUP by (session, stream_sha256): a declaration split across parts is ONE
  // account whose references are the UNION of its parts. Treating rows as accounts
  // would report one split declaration as several sessions and drop every part but
  // the first — the exact silent-partial loss the parts split exists to avoid.
  struct Group {
    const ManifestRow* first = nullptr;
    std::vector<std::string> ids;      // union, first-seen order (deterministic)
    std::set<std::string> seen;
    std::set<std::size_t> parts_held;
  };
  std::map<std::string, std::size_t> gidx;
  std::vector<Group> groups;
  std::set<std::string> declared; // every session with any declaration, filtered or not
  for (const ManifestRow& m : manifest_rows_) {
    declared.insert(m.session);
    const std::string key = m.session + "\n" + m.stream_sha256;
    if (gidx.count(key) == 0) {
      groups.push_back(Group{});
      gidx[key] = groups.size() - 1;
    }
    Group& g = groups[gidx[key]];
    if (g.first == nullptr)
      g.first = &m;
    g.parts_held.insert(m.part);
    for (const std::string& h : m.attachments)
      if (g.seen.insert(h).second)
        g.ids.push_back(h);
  }
  std::vector<std::size_t> shown; // group indexes passing the filters, table order
  for (std::size_t gi = 0; gi < groups.size(); ++gi) {
    const Group& g = groups[gi];
    if (!filt.empty() && g.first->session.find(filt) == std::string::npos)
      continue;
    if (!one.empty() && g.seen.count(one) == 0)
      continue;
    shown.push_back(gi);
  }
  std::vector<Json> items;
  const std::uint64_t total_rows = static_cast<std::uint64_t>(shown.size());
  std::uint64_t off = 0;
  if (pq.page > 1)
    off = (pq.page - 1 > total_rows / pq.size) ? total_rows : (pq.page - 1) * pq.size;
  std::uint64_t i = 0;
  for (std::size_t si = 0; si < shown.size(); ++si) {
    if (i >= off && items.size() < pq.size) {
      const Group& g = groups[shown[si]];
      const ManifestRow& m = *g.first;
      wire::SessionAccount a;
      a.session = m.session;
      a.manifest_present = true;
      a.stream_bytes = m.stream_bytes;
      a.stream_sha256 = m.stream_sha256;
      a.text_chunks_declared = m.text_chunks;
      if (g.parts_held.size() < m.parts)
        a.note = "declaration split across " + std::to_string(m.parts) + " parts, " +
                 std::to_string(g.parts_held.size()) +
                 " present: the reference list below is PARTIAL";
      const auto it = sess_by_.find(m.session);
      if (it != sess_by_.end()) {
        a.text_chunks_held = it->second.size();
        for (const std::size_t ix : it->second)
          a.text_bytes_held += sess_rows_[ix].bytes;
      }
      for (const std::string& h : g.ids) {
        if (!one.empty() && h != one)
          continue;
        wire::ObjectAccount oa;
        oa.hex = h;
        const auto ot = obj_rows_.find(h);
        if (obj_held_.count(h) != 0) {
          oa.held = true;
          oa.hash_agrees = true;
          oa.chunks_total = ot == obj_rows_.end() ? 0 : ot->second.chunks_total;
          oa.chunks_seen = oa.chunks_total;
          oa.bytes = ot == obj_rows_.end() ? 0 : ot->second.bytes;
        } else if (ot != obj_rows_.end()) {
          oa.bytes = ot->second.bytes;
          oa.chunks_seen = ot->second.chunks_seen;
          oa.chunks_total = ot->second.chunks_total;
          oa.hash_agrees = ot->second.hash_agrees;
          oa.why = ot->second.why.empty() ? "not held" : ot->second.why;
        } else {
          oa.why = "absent: no chunk of this object has ever arrived";
        }
        if (oa.held) {
          ++a.held_count;
          a.held_bytes += oa.bytes;
        } else {
          ++a.missing_count;
          a.missing_bytes += oa.bytes;
        }
        a.attachments.push_back(std::move(oa));
      }
      items.push_back(wire::account_json(a));
    }
    ++i;
    if (i > off + pq.size)
      break;
  }
  // Sessions with text and no manifest: completeness is UNKNOWN, which the report
  // says in words. A door that listed only manifest sessions would make every
  // pre-ATT session look like it had never existed.
  std::uint64_t undeclared = 0;
  for (const auto& kv : sess_by_) {
    if (declared.count(kv.first) != 0)
      continue;
    if (!filt.empty() && kv.first.find(filt) == std::string::npos)
      continue;
    if (!one.empty())
      continue; // an attachment filter cannot match an undeclared session
    ++undeclared;
    if (items.size() < pq.size && undeclared > off) {
      wire::SessionAccount a;
      a.session = kv.first;
      a.manifest_present = false;
      a.text_chunks_held = kv.second.size();
      for (const std::size_t ix : kv.second)
        a.text_bytes_held += sess_rows_[ix].bytes;
      a.note = "no session_manifest for this session: completeness is UNKNOWN, not complete";
      items.push_back(wire::account_json(a));
    }
  }
  out = obj({{"total", Json::make_uint(total_rows + undeclared)},
             {"page", Json::make_uint(pq.page)},
             {"size", Json::make_uint(pq.size)},
             {"sessions_held_objects", Json::make_uint(obj_held_.size())},
             {"coverage", arr(std::move(items))}});
  return Result::success();
}

Result Service::sessions_list(const std::string& raw_query, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  const SessQuery pq = parse_sess_page_query(raw_query);
  if (!pq.ok)
    return bad(pq.err, pq.hint);

  // Deterministic order: session label ascending (the map's own order).
  // first_ts/last_ts are TABLE order (seq) endpoints, not clock claims.
  const std::uint64_t total = static_cast<std::uint64_t>(sess_by_.size());
  std::uint64_t off = 0;
  if (pq.page > 1)
    off = (pq.page - 1 > total / pq.size) ? total : (pq.page - 1) * pq.size;
  std::vector<Json> items;
  std::uint64_t i = 0;
  for (const auto& kv : sess_by_) {
    if (i >= off && items.size() < pq.size) {
      std::uint64_t bytes = 0;
      for (const std::size_t ix : kv.second)
        bytes += sess_rows_[ix].bytes;
      items.push_back(obj({{"session", str(kv.first)},
                           {"chunks", Json::make_uint(kv.second.size())},
                           {"bytes", Json::make_uint(bytes)},
                           {"first_ts", str(sess_rows_[kv.second.front()].ts)},
                           {"last_ts", str(sess_rows_[kv.second.back()].ts)},
                           {"last_seq", Json::make_uint(sess_rows_[kv.second.back()].seq)}}));
    }
    ++i;
    if (i > off + pq.size)
      break; // stop early once the page is filled + passed
  }
  out = obj({{"total", Json::make_uint(total)},
             {"page", Json::make_uint(pq.page)},
             {"size", Json::make_uint(pq.size)},
             {"sessions", arr(std::move(items))}});
  return Result::success();
}

Result Service::sessions_detail(const std::string& id_encoded, const std::string& raw_query,
                                Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  if (id_encoded.empty()) {
    return bad("empty session id",
               "the <id> segment is the percent-encoded session label; deltas pushed "
               "without payload.session group under the empty label, which no URL can "
               "address — the list door shows their aggregate");
  }
  const std::string id = fleet::http::percent_decode(id_encoded);
  // Hoisted off the call site: binding a braced temporary to the parser's
  // const-ref parameter trips a gcc-15 -Wfree-nonheap-object false positive in
  // the inlined vector destructor (measured on the 5e67e5a gate build).
  const std::vector<std::string> extra_keys{"text"};
  const SessQuery pq = parse_sess_page_query(raw_query, extra_keys);
  if (!pq.ok)
    return bad(pq.err, pq.hint);
  bool with_text = true;
  {
    const auto params = fleet::http::parse_query(raw_query);
    for (const auto& kv : params) {
      if (kv.first == "text") {
        if (kv.second == "1") {
          with_text = true;
        } else if (kv.second == "0") {
          with_text = false;
        } else {
          return bad("text must be \"0\" or \"1\"",
                     "1 serves each chunk's text; 0 serves the manifest only");
        }
      }
    }
  }
  const auto it = sess_by_.find(id);
  if (it == sess_by_.end()) {
    return bad("no session with that id in this store",
               "GET /api/sessions lists every session, empty label included");
  }
  const std::vector<std::size_t>& idxs = it->second;
  std::uint64_t off = 0;
  if (pq.page > 1) {
    off = (pq.page - 1 > idxs.size() / pq.size) ? idxs.size() : (pq.page - 1) * pq.size;
  }
  std::vector<Json> items;
  for (std::size_t i = off; i < idxs.size() && items.size() < pq.size; ++i) {
    const SessionRow& r = sess_rows_[idxs[i]];
    std::vector<Json::Pair> m{{"seq", Json::make_uint(r.seq)},
                              {"ts", str(r.ts)},
                              {"sha", str(r.sha)},
                              {"bytes", Json::make_uint(r.bytes)}};
    if (with_text) {
      std::string text, why;
      if (!read_blob_text(cfg_.store_root + "/" + r.blob, text, why)) {
        Result rr = Result::fail(Code::StoreRejected, "session detail cannot read a chunk: " + why,
                                 "the delta at seq " + std::to_string(r.seq) + " (sha \"" + r.sha +
                                     "\") is referenced but unreadable — inspect " + r.blob);
        rr.detail = "sha " + r.sha + " blob " + r.blob;
        return refuse(rr);
      }
      m.push_back({"text", str(text)});
    }
    items.push_back(obj(std::move(m)));
  }
  out = obj({{"session", str(id)},
             {"chunks_total", Json::make_uint(idxs.size())},
             {"page", Json::make_uint(pq.page)},
             {"size", Json::make_uint(pq.size)},
             {"chunks", arr(std::move(items))}});
  return Result::success();
}

Result Service::sessions_search(const std::string& raw_query, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  std::string q;
  bool have_q = false;
  const auto params = fleet::http::parse_query(raw_query);
  for (std::size_t i = 0; i < params.size(); ++i) {
    const std::string& k = params[i].first;
    if (k != "q") {
      return bad("unknown query key \"" + k + "\"", "accepted: q");
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (params[j].first == k) {
        return bad("duplicate query key \"" + k + "\"", "send each key once");
      }
    }
    have_q = true;
    q = params[i].second; // parse_query percent-decodes values
  }
  if (!have_q)
    return bad("missing query key \"q\"", "GET /api/sessions/search?q=<needle>");
  if (q.empty())
    return bad("query \"q\" is empty", "a search needs a needle");

  // Bounded scan in table (seq) order; both caps named in the answer. A blob
  // that cannot be read FAILS the search loudly — table/store divergence must
  // surface, never be skipped silently. Context windows may split a multi-byte
  // UTF-8 sequence at an edge; Json::dump escapes those bytes as U+FFFD, so
  // the wire stays valid and the loss is visible, not hidden.
  std::uint64_t scanned = 0;
  bool cap_stopped = false, scan_capped = false;
  std::vector<Json> hits;
  for (; scanned < sess_rows_.size(); ++scanned) {
    if (scanned >= kSessSearchScanRows) {
      scan_capped = true;
      break;
    }
    const SessionRow& r = sess_rows_[scanned];
    std::string text, why;
    if (!read_blob_text(cfg_.store_root + "/" + r.blob, text, why)) {
      Result rr = Result::fail(Code::StoreRejected, "session search cannot read a chunk: " + why,
                               "the delta at seq " + std::to_string(r.seq) + " (sha \"" + r.sha +
                                   "\") is referenced but unreadable — inspect " + r.blob);
      rr.detail = "sha " + r.sha + " blob " + r.blob;
      return refuse(rr);
    }
    const std::size_t p = text.find(q);
    if (p == std::string::npos)
      continue;
    if (hits.size() >= kSessSearchMaxHits) {
      cap_stopped = true; // stopped at the cap; more matches may exist (never fewer)
      break;
    }
    const std::size_t back = (p < kSessSearchContextBytes / 2) ? p : kSessSearchContextBytes / 2;
    const std::size_t start = p - back;
    const std::size_t end = (p + q.size() + (kSessSearchContextBytes - back) < text.size())
                                ? (p + q.size() + (kSessSearchContextBytes - back))
                                : text.size();
    hits.push_back(obj({{"session", str(r.session)},
                        {"seq", Json::make_uint(r.seq)},
                        {"ts", str(r.ts)},
                        {"sha", str(r.sha)},
                        {"match_offset", Json::make_uint(p)},
                        {"match_len", Json::make_uint(q.size())},
                        {"context", str(text.substr(start, end - start))}}));
  }
  out = obj({{"q", str(q)},
             {"scanned_rows", Json::make_uint(cap_stopped ? scanned + 1 : scanned)},
             {"total_rows", Json::make_uint(sess_rows_.size())},
             {"hits", arr(std::move(hits))},
             {"cap_stopped", Json::make_bool(cap_stopped)},
             {"scan_capped", Json::make_bool(scan_capped)}});
  return Result::success();
}

Result Service::sessions_files(const std::string& id_encoded, const std::string& raw_query,
                               Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  if (id_encoded.empty()) {
    return bad("empty session id",
               "the <id> segment is the percent-encoded session label; deltas pushed "
               "without payload.session group under the empty label, which no URL can "
               "address — the list door shows their aggregate");
  }
  const std::string id = fleet::http::percent_decode(id_encoded);
  const SessQuery pq = parse_sess_page_query(raw_query);
  if (!pq.ok)
    return bad(pq.err, pq.hint);
  const auto it = sess_by_.find(id);
  if (it == sess_by_.end()) {
    return bad("no session with that id in this store",
               "GET /api/sessions lists every session, empty label included");
  }
  const std::vector<std::size_t>& idxs = it->second;
  std::uint64_t total_bytes = 0;
  for (const std::size_t ix : idxs)
    total_bytes += sess_rows_[ix].bytes;
  std::uint64_t off = 0;
  if (pq.page > 1) {
    off = (pq.page - 1 > idxs.size() / pq.size) ? idxs.size() : (pq.page - 1) * pq.size;
  }
  std::vector<Json> items;
  for (std::size_t i = off; i < idxs.size() && items.size() < pq.size; ++i) {
    const SessionRow& r = sess_rows_[idxs[i]];
    items.push_back(obj({{"seq", Json::make_uint(r.seq)},
                         {"ts", str(r.ts)},
                         {"sha", str(r.sha)},
                         {"bytes", Json::make_uint(r.bytes)}}));
  }
  out = obj({{"session", str(id)},
             {"chunks_total", Json::make_uint(idxs.size())},
             {"total_bytes", Json::make_uint(total_bytes)},
             {"page", Json::make_uint(pq.page)},
             {"size", Json::make_uint(pq.size)},
             {"files", arr(std::move(items))}});
  return Result::success();
}

Result Service::sessions_export(const std::string& body, Json& out) {
  std::lock_guard<std::mutex> lk(mu_);
  auto refuse = [&out](Result r) {
    out = honesty_json(r);
    return r;
  };
  auto bad = [&refuse](std::string msg, std::string hint) {
    return refuse(Result::fail(Code::BadArgs, std::move(msg), std::move(hint)));
  };
  Json::ParseErr perr;
  bool dup = false;
  const auto j = Json::parse(body, &perr, &dup);
  if (!j) {
    return bad("export body is not valid JSON: " + perr.message,
               "the body is {\"session\": <label>}");
  }
  if (dup)
    return bad("export body has duplicate keys", "send each key once");
  if (!j->is_object()) {
    return bad("export body must be a JSON object", "the body is {\"session\": <label>}");
  }
  std::string session;
  bool have = false;
  for (const Json::Pair& m : j->members()) {
    if (m.key != "session") {
      return bad("unknown export key \"" + m.key + "\"", "accepted: session");
    }
    if (!m.value.is_string()) {
      return bad("export session must be a string", "the session label as pushed");
    }
    session = m.value.as_string();
    have = true;
  }
  if (!have)
    return bad("export body is missing \"session\"", "the body is {\"session\": <label>}");
  // Label grammar mirrors the ingest session-label law (printable ASCII 0x21-
  // 0x7E without spaces, bounded by schema.max_ref_bytes) — the same store
  // grammar in export's own words; ingest's label_law stays untouched (its
  // messages are pinned by its own suite).
  if (session.empty()) {
    return bad("export session must be a non-empty string", "the label as pushed by the client");
  }
  if (session.size() > schema_.max_ref_bytes) {
    return bad("export session is longer than the " + std::to_string(schema_.max_ref_bytes) +
                   "-byte label bound",
               "schema.max_ref_bytes is the store's ref-length law");
  }
  for (const char c : session) {
    if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7E) {
      return bad("export session must be printable ASCII without spaces",
                 "the label grammar the pusher's session law admits (0x21-0x7E)");
    }
  }
  const auto it = sess_by_.find(session);
  if (it == sess_by_.end()) {
    return bad("no session with that id in this store",
               "GET /api/sessions lists every session, empty label included");
  }
  const std::vector<std::size_t>& idxs = it->second;
  std::uint64_t total_bytes = 0;
  for (const std::size_t ix : idxs)
    total_bytes += sess_rows_[ix].bytes;
  std::string text;
  std::uint64_t chunks_returned = 0;
  bool truncated = false;
  for (const std::size_t ix : idxs) {
    const SessionRow& r = sess_rows_[ix];
    if (text.size() >= kSessExportMaxBytes) {
      truncated = true;
      break;
    }
    std::string chunk, why;
    if (!read_blob_text(cfg_.store_root + "/" + r.blob, chunk, why)) {
      Result rr = Result::fail(Code::StoreRejected, "session export cannot read a chunk: " + why,
                               "the delta at seq " + std::to_string(r.seq) + " (sha \"" + r.sha +
                                   "\") is referenced but unreadable — inspect " + r.blob);
      rr.detail = "sha " + r.sha + " blob " + r.blob;
      return refuse(rr);
    }
    // Chunk-boundary law: the cap never splits a chunk — the first chunk that
    // would overflow ends the export, truncated named, never half a chunk.
    if (text.size() + chunk.size() > kSessExportMaxBytes) {
      truncated = true;
      break;
    }
    text += chunk;
    ++chunks_returned;
  }
  out = obj({{"session", str(session)},
             {"chunks_total", Json::make_uint(idxs.size())},
             {"chunks_returned", Json::make_uint(chunks_returned)},
             {"total_bytes", Json::make_uint(total_bytes)},
             {"bytes_returned", Json::make_uint(text.size())},
             {"cap_bytes", Json::make_uint(kSessExportMaxBytes)},
             {"truncated", Json::make_bool(truncated)},
             {"text", str(text)}});
  return Result::success();
}

} // namespace fleet::memd
