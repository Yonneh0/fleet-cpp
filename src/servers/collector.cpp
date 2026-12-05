// MODULE 3 — fleet board collector implementation. See collector.hpp for the contract.
//
// Source-of-truth citations used below (all read as staged copies, line numbers of the
// copies under review; notes.md repeats the table):
//   core/honesty.hpp    Result{code,message,detail,hint} :28-39, ok() :34, success() :35,
//                       fail(Code,message,hint) :36-38, to_string(Code) :23, Code :7-21
//   core/json.hpp       Json::parse(text,err,dup) :57, find :46, members :45, as_array :44,
//                       as_string :43, as_double :42, as_int64 :40, is_* :30-37,
//                       make_array :25, make_object :26, dump :59, ParseErr :49-52
//   core/sshx.hpp       State :20, to_string(State) :23, Endpoint :25-30, Session :33,
//                       connect(ep,connect_ms,hand_ms) :45, exec(cmd,ms,out) :52,
//                       state() :60, close() :61
//   core/config.hpp     ServeSpec{port,url} :14-17, HostCfg :19-26, Meta :28-30,
//                       BoardConfig :32-35, load_board :43
//   core/http_client.hpp ClientResponse{status,reason,headers,body,header} :40-48,
//                       get(host,port,path,out,timeout_ms,max_body) :76-77
//   docs/PLAN.md        A0 board law :136-156, BINDING /api/board shape :149-154,
//                       events ring 500 + /api/events?after= :147-148, state machine
//                       vocabulary :165-169, honesty :186-189
//
// INVARIANT (same discipline as core/config.cpp:12-13): every Json as_*() accessor is
// preceded by an is_*() kind test. fleet::Json::parse never throws, so there is exactly one
// way a wrong kind can reach an accessor — a missing test — and there are none here.

#include "servers/collector.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "core/http.hpp"         // fleet::http::parse_query — the canonical query parser
#include "core/http_client.hpp"  // fleet::httpclient::{get,ClientResponse}

namespace fleet::collector {
namespace {

// ---- strict JSON readers --------------------------------------------------
// Every reader treats "absent" and "explicit null" identically (unobserved -> the optional
// is reset) and refuses a wrong kind with the dotted path in `why`. Refusal means the
// caller keeps last-good and records an event; it never means "guess".
const Json* path_find(const Json& root, std::initializer_list<const char*> keys, bool& bad,
                      std::string& why) {
  bad = false;
  const Json* cur = &root;
  std::string seen;
  for (const char* k : keys) {
    if (!seen.empty()) seen += ".";
    seen += k;
    if (!cur->is_object()) {  // json.hpp:37
      why = "metrics/probe: \"" + seen + "\" has a non-object parent";
      bad = true;
      return nullptr;
    }
    const Json* nxt = cur->find(k);  // json.hpp:46 — nullptr when the key is absent
    if (nxt == nullptr || nxt->is_null()) return nullptr;  // unobserved, not an error
    cur = nxt;
  }
  return cur;
}

bool get_str(const Json& root, std::initializer_list<const char*> keys,
             std::optional<std::string>& dst, std::string& why) {
  bool bad = false;
  const Json* v = path_find(root, keys, bad, why);
  if (bad) return false;
  if (v == nullptr) {
    dst.reset();
    return true;
  }
  if (!v->is_string()) {  // json.hpp:36
    why = "\"" + std::string(*(keys.end() - 1)) + "\": expected a string";
    return false;
  }
  dst = v->as_string();  // json.hpp:43 — kind proven
  return true;
}

// Integer leaf. Accepted as any JSON number and rounded, because strata is free to publish
// 43 as 43.0; the value must still be finite and inside the int64 range.
bool get_i64(const Json& root, std::initializer_list<const char*> keys,
             std::optional<int64_t>& dst, std::string& why) {
  bool bad = false;
  const Json* v = path_find(root, keys, bad, why);
  if (bad) return false;
  if (v == nullptr) {
    dst.reset();
    return true;
  }
  if (!v->is_number()) {  // json.hpp:34
    why = "\"" + std::string(*(keys.end() - 1)) + "\": expected a number";
    return false;
  }
  const double d = v->as_double();  // json.hpp:42 widens Int64/UInt64
  if (!std::isfinite(d) || d > 9.0e18 || d < -9.0e18) {
    why = "\"" + std::string(*(keys.end() - 1)) + "\": number out of int64 range";
    return false;
  }
  dst = std::llround(d);
  return true;
}

// Unsigned integer leaf (cpu_cores): a negative is a contract violation, not a zero.
bool get_u64(const Json& root, std::initializer_list<const char*> keys,
             std::optional<uint64_t>& dst, std::string& why) {
  std::optional<int64_t> s;
  if (!get_i64(root, keys, s, why)) return false;
  if (!s) {
    dst.reset();
    return true;
  }
  if (*s < 0) {
    why = "\"" + std::string(*(keys.end() - 1)) + "\": negative where unsigned is required";
    return false;
  }
  dst = static_cast<uint64_t>(*s);
  return true;
}

bool get_f64(const Json& root, std::initializer_list<const char*> keys,
             std::optional<double>& dst, std::string& why) {
  bool bad = false;
  const Json* v = path_find(root, keys, bad, why);
  if (bad) return false;
  if (v == nullptr) {
    dst.reset();
    return true;
  }
  if (!v->is_number()) {
    why = "\"" + std::string(*(keys.end() - 1)) + "\": expected a number";
    return false;
  }
  const double d = v->as_double();
  if (!std::isfinite(d)) {  // NaN/Infinity cannot be re-serialized by Json::dump honestly
    why = "\"" + std::string(*(keys.end() - 1)) + "\": non-finite number";
    return false;
  }
  dst = d;
  return true;
}

// Tolerant readers — for the RULING 2 enrichment fields ONLY (hardware_static.gpu_name and the
// two hardware.gpu_mem_* byte counts). They differ from the strict family above ON PURPOSE:
// these three never decide what "serve ok" means, so a wrong-typed or out-of-range spelling is
// read as UNOBSERVED (optional reset, exactly like an absent key) instead of refusing the row.
// A negative byte count is not a measurement either, so it is dropped, never clamped to zero.
std::optional<std::string> opt_str(const Json& root, std::initializer_list<const char*> keys) {
  std::string why;
  std::optional<std::string> v;
  if (!get_str(root, keys, v, why)) v.reset();
  return v;
}

std::optional<int64_t> opt_nonneg_i64(const Json& root,
                                      std::initializer_list<const char*> keys) {
  std::string why;
  std::optional<int64_t> v;
  if (!get_i64(root, keys, v, why) || (v && *v < 0)) v.reset();
  return v;
}

// Tolerant bool leaf (P13: conversation_cache.enabled). Absent / null / not-bool → unobserved.
std::optional<bool> opt_bool(const Json& root, std::initializer_list<const char*> keys) {
  bool bad = false;
  std::string why;
  const Json* v = path_find(root, keys, bad, why);
  if (bad || v == nullptr || !v->is_bool()) return std::nullopt;
  return v->as_bool();
}

// Tolerant double leaf (P13: recent-request timing columns). A wrong-kind or non-finite number is
// UNOBSERVED, not a refusal — these rows only enrich the table, they never move the "serve ok" gate.
std::optional<double> opt_f64(const Json& root, std::initializer_list<const char*> keys) {
  std::string why;
  std::optional<double> v;
  if (!get_f64(root, keys, v, why)) v.reset();
  return v;
}

// One leaf of a history array → a double, or NaN for "hole" (non-number / non-finite element). NaN
// serializes to a JSON null (json.hpp:62), which preserves the series alignment as a gap.
double leaf_or_nan(const Json& v) {
  if (!v.is_number()) return std::nan("");
  const double d = v.as_double();
  return std::isfinite(d) ? d : std::nan("");
}

// P13 §D1: nearest-rank percentile over a copy of `v` (ascending). p in [0,1]. Empty input →
// unobserved. Nearest-rank, NOT interpolated: every reported figure is an ACTUAL shipped sample,
// so no percentile can be a value the serve never measured (no-invent law). idx = ceil(p*n)-1.
std::optional<double> pctl_ascending(std::vector<double> v, double p) {
  std::sort(v.begin(), v.end());
  // Drop NaN holes (a hole is a null column in a request, not a sample).
  v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return !std::isfinite(x); }), v.end());
  if (v.empty()) return std::nullopt;
  long idx = static_cast<long>(std::ceil(p * static_cast<double>(v.size()))) - 1;
  if (idx < 0) idx = 0;
  if (idx >= static_cast<long>(v.size())) idx = static_cast<long>(v.size()) - 1;
  return v[static_cast<std::size_t>(idx)];
}

// history[key] → a ServeHistorySeries capped to kHistoryCap. Returns false when the key is absent
// or not an array (then NO series is added, and the web falls back to client successive-fetch —
// the untouched A0 law). A present array with holes keeps them as NaN → JSON null.
bool read_history_series(const Json& root, const char* key, ServeHistorySeries& out) {
  const Json* h = root.find("history");
  if (h == nullptr || !h->is_object()) return false;
  const Json* arr = h->find(key);
  if (arr == nullptr || !arr->is_array()) return false;
  const std::vector<Json>& items = arr->as_array();
  out.key = key;
  out.vals.clear();
  // Keep the most recent kHistoryCap samples: the feed appends, so a (defensively) over-long body's
  // tail is the freshest window. A normal 60-long feed array is copied whole.
  const std::size_t n = items.size();
  const std::size_t start = n > kHistoryCap ? n - kHistoryCap : 0;
  out.vals.reserve(n - start);
  for (std::size_t i = start; i < n; ++i) out.vals.push_back(leaf_or_nan(items[i]));
  return true;
}

// A recent-request row's columns come from a requests[] element (a nested object). Read each leaf
// with the same tolerant readers, so a request that omits a figure prints that column as a dash and
// nothing about the row's presence changes.
void read_recent_row(const Json& e, ServeRequestRow& r) {
  if (e.is_object()) {
    std::string w;
    if (!get_str(e, {"id"}, r.id, w)) r.id.reset();
    if (!get_str(e, {"finish"}, r.finish, w)) r.finish.reset();
    if (!get_i64(e, {"prompt_tokens"}, r.prompt_tokens, w)) r.prompt_tokens.reset();
    if (!get_i64(e, {"reused"}, r.reused, w)) r.reused.reset();
    if (!get_i64(e, {"output_tokens"}, r.output_tokens, w)) r.output_tokens.reset();
    r.first_engine_token_s = opt_f64(e, {"first_engine_token_s"});
    r.decode_tok_s = opt_f64(e, {"decode_tok_s"});
    r.duration_s = opt_f64(e, {"duration_s"});
    r.hit_rate = opt_f64(e, {"hit_rate"});
    // "time" is a fractional epoch seconds the serve published; keep it verbatim as a double.
    r.time = opt_f64(e, {"time"});
  }
}

// Array leaf: returns the array's elements through `items` (empty when absent/null).
bool get_arr(const Json& root, std::initializer_list<const char*> keys,
             const std::vector<Json>** items, std::string& why) {
  bool bad = false;
  const Json* v = path_find(root, keys, bad, why);
  if (bad) return false;
  *items = nullptr;
  if (v == nullptr) return true;
  if (!v->is_array()) {  // json.hpp:37
    why = "\"" + std::string(*(keys.end() - 1)) + "\": expected an array";
    return false;
  }
  *items = &v->as_array();  // json.hpp:44 — kind proven
  return true;
}

// Required string inside one array row (the row's identity: mnt / if / name).
bool req_str(const Json& row, const char* key, std::string& dst, std::string& why) {
  const Json* v = row.find(key);
  if (v == nullptr || !v->is_string()) {
    why = std::string("row is missing string key \"") + key + "\"";
    return false;
  }
  dst = v->as_string();
  return true;
}

// ---- emission helpers (body + nulls list are produced together) ----------
// One place decides whether a value is emitted or listed as null, so the "nulls" array can
// never drift from the body it describes. Member order == insertion order (Json keeps the
// vector it was built with), which is how the wire order is pinned to the schema.
struct Out {
  std::vector<Json::Pair> kv;
  std::string id;          // host id: the nulls path prefix ("x1.cpu.temp_c")
  std::string prefix;      // "" | "cpu" | "gpus[0]" | "serves[1]" …
  std::vector<std::string>* nulls = nullptr;

  std::string path_of(const char* key) const {
    std::string p = id;
    if (!prefix.empty()) {
      p += '.';
      p += prefix;
    }
    p += '.';
    p += key;
    return p;
  }

  void note_null(const char* key) {
    if (nulls != nullptr) nulls->push_back(path_of(key));
  }

  void raw(const char* key, Json v) { kv.push_back({key, std::move(v)}); }
  void s(const char* key, const std::string& v) { kv.push_back({key, Json::make_string(v)}); }
  void b(const char* key, bool v) { kv.push_back({key, Json::make_bool(v)}); }
  void u64(const char* key, uint64_t v) { kv.push_back({key, Json::make_uint(v)}); }

  void s_opt(const char* key, const std::optional<std::string>& v) {
    if (v) {
      kv.push_back({key, Json::make_string(*v)});
    } else {
      note_null(key);
      kv.push_back({key, Json()});
    }
  }
  void i_opt(const char* key, const std::optional<int64_t>& v) {
    if (v) {
      kv.push_back({key, Json::make_int(*v)});
    } else {
      note_null(key);
      kv.push_back({key, Json()});
    }
  }
  void u_opt(const char* key, const std::optional<uint64_t>& v) {
    if (v) {
      kv.push_back({key, Json::make_uint(*v)});
    } else {
      note_null(key);
      kv.push_back({key, Json()});
    }
  }
  void d_opt(const char* key, const std::optional<double>& v) {
    if (v) {
      kv.push_back({key, Json::make_double(*v)});
    } else {
      note_null(key);
      kv.push_back({key, Json()});
    }
  }

  // Optional bool (P13: cache.enabled). A null IS a nullable cell, so it is listed like the rest.
  void b_opt(const char* key, const std::optional<bool>& v) {
    if (v) {
      kv.push_back({key, Json::make_bool(*v)});
    } else {
      note_null(key);
      kv.push_back({key, Json()});
    }
  }

  // P13: a history sparkline series. NaN elements serialize to JSON null (json.hpp:62), preserving
  // the array alignment as a hole. An EMPTY array is legal here and is NOT a null (a serve that
  // published zero points still has a series) — the caller decides presence vs. absence.
  void arr_num(const char* key, const std::vector<double>& vals) {
    std::vector<Json> items;
    items.reserve(vals.size());
    for (double d : vals) {
      if (std::isfinite(d)) {
        items.push_back(Json::make_double(d));
      } else {
        items.push_back(Json());  // NaN → JSON null: a sparkline hole, never a fabricated value
      }
    }
    kv.push_back({key, Json::make_array(std::move(items))});
  }

  // ---- P13 ADDITIVE serve-key emitters (quiet: serialize a null leaf, do NOT list it) ----------
  // RULING 2 precedent: gpu_name / gpu_mem_*_bytes enrich the row but are kept OUT of nulls (they
  // extend past the §6-pinned serves[] scalar set, and the web renders a missing parity figure as a
  // gray dash without consulting nulls[]). The P13 keys (clocks, live_prompt_tokens, perf, recent,
  // cache) are the SAME class — additive beyond the pinned §6 core — so their null leaves are emitted
  // but not listed. The nulls array therefore stays a faithful list of CORE-card gaps. Documented in
  // notes.md §D5; the §6 core serve scalars above keep the listing law UNCHANGED.
  void s_quiet(const char* key, const std::optional<std::string>& v) {
    kv.push_back({key, v ? Json::make_string(*v) : Json()});
  }
  void i_quiet(const char* key, const std::optional<int64_t>& v) {
    kv.push_back({key, v ? Json::make_int(*v) : Json()});
  }
  void d_quiet(const char* key, const std::optional<double>& v) {
    kv.push_back({key, v ? Json::make_double(*v) : Json()});
  }
  void b_quiet(const char* key, const std::optional<bool>& v) {
    kv.push_back({key, v ? Json::make_bool(*v) : Json()});
  }

  // Nested object: same id/nulls, extended path prefix. The child writes into its own
  // member list, which is spliced in under `key` — so a null inside "cpu" is listed as
  // "x1.cpu.temp_c" without any string surgery afterwards.
  template <class Fn>
  void nested(const char* key, Fn&& fn) {
    Out child;
    child.id = id;
    child.prefix = prefix.empty() ? std::string(key) : prefix + "." + key;
    child.nulls = nulls;
    fn(child);
    kv.push_back({key, child.done()});
  }

  template <class Fn>
  void array_of(const char* key, std::size_t n, Fn&& fn) {
    std::vector<Json> rows;
    rows.reserve(n);
    // P13: chain the PARENT prefix too, so an array nested under a nested key (serves[0] → recent[])
    // lists its nulls by their real dotted path. For the pre-existing top-level arrays (disk/net/
    // gpus/serves, all called with an empty parent prefix) "prefix.empty() ? key : prefix+'.'+key"
    // reduces to `key` exactly, so every current null path (e.g. "x1.serves[0].ctx_used") is byte-
    // identical; only a NEW nested array gains the parent segment it always should have carried.
    std::string base = prefix.empty() ? std::string(key) : prefix + "." + key;
    for (std::size_t i = 0; i < n; ++i) {
      Out row;
      row.id = id;
      row.prefix = base + "[" + std::to_string(i) + "]";
      row.nulls = nulls;
      fn(row, i);
      rows.push_back(row.done());
    }
    kv.push_back({key, Json::make_array(std::move(rows))});
  }

  Json done() { return Json::make_object(std::move(kv)); }  // json.hpp:26
};

// fleet::Json has no string-array factory (json.hpp:20-26), so the "nulls" list gets one
// here rather than a hand-rolled string join that would break on a host id containing a
// quote.
Json arr_of_strings(const std::vector<std::string>& items) {
  std::vector<Json> arr;
  arr.reserve(items.size());
  for (const std::string& s : items) arr.push_back(Json::make_string(s));
  return Json::make_array(std::move(arr));
}

Json host_to_entry_json(const HostEntry& h, std::vector<std::string>& nulls) {
  Out o;
  o.id = h.id;
  o.nulls = &nulls;

  // Order per docs/PLAN.md:320 (the elided board-shape block).
  o.s("id", h.id);
  o.s("name", h.name);
  o.s("role", h.role);
  o.s("os", h.os);
  o.s("state", h.state);
  o.b("stale", h.stale);
  o.u_opt("age_s", h.age_s);
  o.i_opt("up_s", h.up_s);

  o.nested("cpu", [&](Out& c) {
    c.s_opt("model", h.cpu.model);
    c.u_opt("cores", h.cpu.cores);
    c.d_opt("load_pct", h.cpu.load_pct);
    c.i_opt("clock_mhz", h.cpu.clock_mhz);
    c.d_opt("temp_c", h.cpu.temp_c);
    c.d_opt("power_w", h.cpu.power_w);
  });

  o.nested("mem", [&](Out& m) {
    m.d_opt("used_gib", h.mem.used_gib);
    m.d_opt("total_gib", h.mem.total_gib);
    m.d_opt("swap_used_gib", h.mem.swap_used_gib);
  });

  o.array_of("disk", h.disk.size(), [&](Out& r, std::size_t i) {
    r.s("mnt", h.disk[i].mnt);
    r.d_opt("used_gib", h.disk[i].used_gib);
    r.d_opt("total_gib", h.disk[i].total_gib);
    r.i_opt("pct", h.disk[i].pct);
  });

  o.array_of("net", h.net.size(), [&](Out& r, std::size_t i) {
    r.s("if", h.net[i].iface);  // schema key is "if"
    r.d_opt("rx_mibs", h.net[i].rx_mibs);
    r.d_opt("tx_mibs", h.net[i].tx_mibs);
    r.s_opt("link", h.net[i].link);  // the probe observes no link state -> honest null
  });

  o.array_of("gpus", h.gpus.size(), [&](Out& r, std::size_t i) {
    r.s("name", h.gpus[i].name);
    r.i_opt("util_pct", h.gpus[i].util_pct);
    r.i_opt("mem_used_mib", h.gpus[i].mem_used_mib);
    r.i_opt("mem_total_mib", h.gpus[i].mem_total_mib);
    r.i_opt("temp_c", h.gpus[i].temp_c);
    r.d_opt("power_w", h.gpus[i].power_w);
    r.i_opt("fan_pct", h.gpus[i].fan_pct);
  });

  o.array_of("serves", h.serves.size(), [&](Out& r, std::size_t i) {
    const ServeRow& s = h.serves[i];
    r.raw("port", Json::make_int(s.port));
    r.s("url", s.url);
    r.b("ok", s.ok);
    r.s_opt("model", s.model);
    r.s_opt("live_state", s.live_state);
    r.i_opt("requests", s.requests);
    r.i_opt("ctx_used", s.ctx_used);  // always null: strata exposes no used-ctx figure
    r.i_opt("ctx_size", s.ctx_size);
    r.i_opt("vram_free_mib", s.vram_free_mib);
    r.i_opt("gpu_util_pct", s.gpu_util_pct);
    r.i_opt("gpu_temp_c", s.gpu_temp_c);
    r.d_opt("gpu_power_w", s.gpu_power_w);

    // ---- P13-B monitor-parity additions (additive; keys above UNTOUCHED in order). Quiet emitters:
    // null leaves are serialized but NOT listed in nulls (RULING 2 class; see Out quiet comment).
    r.i_quiet("live_prompt_tokens", s.live_prompt_tokens);
    r.i_quiet("gpu_clock_mhz", s.gpu_clock_mhz);
    r.i_quiet("gpu_clock_max_mhz", s.gpu_clock_max_mhz);
    r.i_quiet("gpu_mem_clock_mhz", s.gpu_mem_clock_mhz);
    r.i_quiet("gpu_pcie_gen", s.gpu_pcie_gen);
    // perf: three p50/p95/p99 triples computed collector-side (§D1). Always an object; a null leaf
    // is an unobserved percentile (empty sample set), rendered as a dash, not listed.
    r.nested("perf", [&](Out& p) {
      p.nested("decode_tok_s", [&](Out& t) {
        t.d_quiet("p50", s.perf_decode_tok_s.p50);
        t.d_quiet("p95", s.perf_decode_tok_s.p95);
        t.d_quiet("p99", s.perf_decode_tok_s.p99);
      });
      p.nested("first_token_s", [&](Out& t) {
        t.d_quiet("p50", s.perf_first_token_s.p50);
        t.d_quiet("p95", s.perf_first_token_s.p95);
        t.d_quiet("p99", s.perf_first_token_s.p99);
      });
      p.nested("duration_s", [&](Out& t) {
        t.d_quiet("p50", s.perf_duration_s.p50);
        t.d_quiet("p95", s.perf_duration_s.p95);
        t.d_quiet("p99", s.perf_duration_s.p99);
      });
    });
    // recent: the newest min(N,size) requests[] rows, feed order (newest-first). Empty array when the
    // serve publishes no requests[] — never a fabricated row. Row keys quiet too (parity-table cells).
    r.array_of("recent", s.recent.size(), [&](Out& rr, std::size_t j) {
      const ServeRequestRow& q = s.recent[j];
      rr.s_quiet("id", q.id);
      rr.d_quiet("time", q.time);
      rr.s_quiet("finish", q.finish);
      rr.i_quiet("prompt_tokens", q.prompt_tokens);
      rr.i_quiet("reused", q.reused);
      rr.i_quiet("output_tokens", q.output_tokens);
      rr.d_quiet("first_engine_token_s", q.first_engine_token_s);
      rr.d_quiet("decode_tok_s", q.decode_tok_s);
      rr.d_quiet("duration_s", q.duration_s);
      rr.d_quiet("hit_rate", q.hit_rate);
    });
    // cache: the Conversation cache card. An object always; absent block → all leaves null.
    r.nested("cache", [&](Out& c) {
      if (s.cache) {
        c.b_quiet("enabled", s.cache->enabled);
        c.i_quiet("budget_mib", s.cache->budget_mib);
        c.i_quiet("slots", s.cache->slots);
        c.i_quiet("parked", s.cache->parked);
        c.i_quiet("evictions", s.cache->evictions);
        c.i_quiet("parks", s.cache->parks);
        c.i_quiet("restores", s.cache->restores);
      } else {
        c.b_quiet("enabled", std::nullopt);
        c.i_quiet("budget_mib", std::nullopt);
        c.i_quiet("slots", std::nullopt);
        c.i_quiet("parked", std::nullopt);
        c.i_quiet("evictions", std::nullopt);
        c.i_quiet("parks", std::nullopt);
        c.i_quiet("restores", std::nullopt);
      }
    });
    // history: passthrough sparkline series (design §D3). An object keyed by series name; only the
    // kHistoryKeys the web draws, only those the serve actually published. An EMPTY object {} means
    // "no serve history this tick" → the web falls back to client successive-fetch (A0 preserved).
    r.nested("history", [&](Out& hh) {
      for (const ServeHistorySeries& ser : s.history) hh.arr_num(ser.key.c_str(), ser.vals);
    });
  });

  // memory — the P3 slot (docs/PLAN.md:320). A null SLOT, not an unmeasured scalar:
  // for every host that is NOT the memoryd box it stays the bare null it always was, and is
  // deliberately NOT listed in nulls. On the memoryd box the object replaces it — ok or not —
  // and its inner nulls ARE listed by the nested Out below ("nuc.memory.t2"), exactly what
  // the original comment promised. `ok`, `code` and `message` are always present (empty
  // message = nothing failed), so a reader never mistakes them for nulls.
  if (h.memory) {
    const MemorySlot& mm = *h.memory;
    o.nested("memory", [&](Out& m) {
      m.b("ok", mm.ok);
      m.s("code", mm.code);
      m.s("message", mm.message);
      m.i_opt("t0", mm.t0);
      m.i_opt("t1", mm.t1);
      m.i_opt("t2", mm.t2);
      m.i_opt("t3", mm.t3);
      m.i_opt("t4", mm.t4);
      m.i_opt("queue_depth", mm.queue_depth);
      m.i_opt("queue_max", mm.queue_max);
      m.s_opt("fold", mm.fold);
      m.s_opt("measured_at", mm.measured_at);
    });
  } else {
    o.raw("memory", Json());
  }

  o.raw("nulls", arr_of_strings(nulls));
  return o.done();
}

Json event_to_json(const EventRow& e) {
  Out o;
  // seq FIRST: it is the ordering key the page sorts on (contract A).
  o.u64("seq", e.seq);
  o.s("ts", e.ts);
  o.s("status", e.status);
  o.s("host", e.host);
  o.s("verb", e.verb);
  o.raw("dur_ms", Json::make_int(e.dur_ms));
  o.s("code", e.code);
  return o.done();
}

}  // namespace

// ---- clock ---------------------------------------------------------------
uint64_t system_now_ms() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

// ---- pure rules ----------------------------------------------------------
const char* board_state(sshx::State s) {
  switch (s) {
    case sshx::State::ready:
      return "ready";
    case sshx::State::auth_failed:
      return "auth";
    case sshx::State::refused:
      return "refused";
    case sshx::State::filtered:
      return "filtered";
    case sshx::State::down:
      return "down";
    case sshx::State::error:
      return "error";
  }
  // Unreachable for the six-value enum (core/sshx.hpp:20). A future seventh rung must not
  // default into "ready" — that would be the single most dishonest fallback available.
  return "error";
}

bool exec_forbidden(const config::HostCfg& h, std::string& why) {
  // POLICY TABLE — hard law, no configuration switch. Rationale + the operator quote live
  // in notes.md §5.
  if (h.id == "r9") {
    why = "host \"r9\" is the fleet's walled garden: read-only by default, no exec without "
          "an explicit operator instruction for that task (docs/serves.md:13)";
    return true;
  }
  if (h.os == "windows") {
    why = "no windows fleet-probe exists yet, so an exec on \"" + h.id +
          "\" (os=windows) has nothing to run — its state still comes from the ssh ladder "
          "(docs/PLAN.md:257; wave-2b Q7)";
    return true;
  }
  if (h.transport == "none") {
    why = "host \"" + h.id + "\" has transport = \"none\": no ssh coords exist, so exec is "
          "impossible by construction (core/config.hpp:19-26)";
    return true;
  }
  return false;
}

bool merge_probe_json(HostEntry& h, std::string_view stdout_text, std::string& why) {
  why.clear();
  Json::ParseErr perr;
  const auto doc = Json::parse(stdout_text, &perr);  // json.hpp:57 — never throws
  if (!doc.has_value()) {
    why = "probe output is not valid JSON at offset " + std::to_string(perr.offset) + ": " +
          perr.message;
    return false;
  }
  if (!doc->is_object()) {
    why = "probe output root is not an object";
    return false;
  }
  const Json& root = *doc;

  // Build the complete new view FIRST. The rule under test is "garbage changes nothing", so
  // a wrong kind in the LAST field must not leave a half-merged entry behind.
  HostEntry n = h;  // keeps id/name/role/os/state/sshless/serves/last-full stamps

  if (!get_i64(root, {"up_s"}, n.up_s, why)) return false;
  if (!get_str(root, {"cpu_model"}, n.cpu.model, why)) return false;
  if (!get_u64(root, {"cpu_cores"}, n.cpu.cores, why)) return false;
  if (!get_f64(root, {"load_pct"}, n.cpu.load_pct, why)) return false;
  if (!get_i64(root, {"clock_mhz"}, n.cpu.clock_mhz, why)) return false;
  if (!get_f64(root, {"temp_c"}, n.cpu.temp_c, why)) return false;
  if (!get_f64(root, {"power_w"}, n.cpu.power_w, why)) return false;
  if (!get_f64(root, {"mem", "used_gib"}, n.mem.used_gib, why)) return false;
  if (!get_f64(root, {"mem", "total_gib"}, n.mem.total_gib, why)) return false;
  if (!get_f64(root, {"mem", "swap_used_gib"}, n.mem.swap_used_gib, why)) return false;

  const std::vector<Json>* rows = nullptr;
  if (!get_arr(root, {"disk"}, &rows, why)) return false;
  n.disk.clear();
  if (rows != nullptr) {
    for (const Json& row : *rows) {
      if (!row.is_object()) {
        why = "disk row is not an object";
        return false;
      }
      DiskRow d;
      if (!req_str(row, "mnt", d.mnt, why)) return false;
      if (!get_f64(row, {"used_gib"}, d.used_gib, why)) return false;
      if (!get_f64(row, {"total_gib"}, d.total_gib, why)) return false;
      if (!get_i64(row, {"pct"}, d.pct, why)) return false;
      n.disk.push_back(std::move(d));
    }
  }

  if (!get_arr(root, {"net"}, &rows, why)) return false;
  n.net.clear();
  if (rows != nullptr) {
    for (const Json& row : *rows) {
      if (!row.is_object()) {
        why = "net row is not an object";
        return false;
      }
      NetRow nr;
      if (!req_str(row, "if", nr.iface, why)) return false;
      if (!get_f64(row, {"rx_mibs"}, nr.rx_mibs, why)) return false;
      if (!get_f64(row, {"tx_mibs"}, nr.tx_mibs, why)) return false;
      // nr.link stays null: fleet-probe does not observe link state (schema has the slot).
      n.net.push_back(std::move(nr));
    }
  }

  if (!get_arr(root, {"gpu"}, &rows, why)) return false;
  n.gpus.clear();
  if (rows != nullptr) {
    for (const Json& row : *rows) {
      if (!row.is_object()) {
        why = "gpu row is not an object";
        return false;
      }
      GpuRow g;
      if (!req_str(row, "name", g.name, why)) return false;
      if (!get_i64(row, {"util_pct"}, g.util_pct, why)) return false;
      if (!get_i64(row, {"mem_used_mib"}, g.mem_used_mib, why)) return false;
      if (!get_i64(row, {"mem_total_mib"}, g.mem_total_mib, why)) return false;
      if (!get_i64(row, {"temp_c"}, g.temp_c, why)) return false;
      if (!get_f64(row, {"power_w"}, g.power_w, why)) return false;
      if (!get_i64(row, {"fan_pct"}, g.fan_pct, why)) return false;
      // The probe's "source" key (nvidia-smi | amd-sysfs) is deliberately NOT carried:
      // docs/PLAN.md:320 for the elided gpus[] key set, and source is not in it. Raised as an
      // open question in notes.md §2 — provenance is worth a schema slot.
      n.gpus.push_back(std::move(g));
    }
  }

  // The probe line carries no "hostname" slot in the board schema either (the board knows
  // hosts by id) — it is parsed, validated by the strict parser, and dropped. Same open
  // question.
  h = std::move(n);
  return true;
}

ServeRow serve_row_from_body(const config::ServeSpec& cfg, bool transport_ok, int http_status,
                             std::string_view body) {
  ServeRow r;
  r.port = cfg.port;  // port + url are config facts, never read back from the body
  r.url = cfg.url;
  auto bail = [&r](std::string detail) {
    r.ok = false;
    r.fail_detail = std::move(detail);
    return r;
  };

  if (!transport_ok) {
    return bail("scrape produced no response (see the event code for the reason)");
  }
  if (http_status < 200 || http_status > 299) {
    // A completed exchange with a bad status is still "this serve is not answering
    // /metrics" for the board's purpose; http_client.hpp:66-68 calls it Ok, we call the
    // ROW false and keep the transport truth in the event code.
    return bail("http " + std::to_string(http_status));
  }

  Json::ParseErr perr;
  const auto doc = Json::parse(body, &perr);
  if (!doc.has_value()) {
    return bail("metrics JSON invalid at offset " + std::to_string(perr.offset) + ": " +
                perr.message);
  }
  if (!doc->is_object()) {
    return bail("metrics root is not an object");
  }
  const Json& root = *doc;

  std::string why;
  if (!get_str(root, {"engine", "model"}, r.model, why)) return bail(why);
  if (!get_str(root, {"live", "state"}, r.live_state, why)) return bail(why);
  if (!get_i64(root, {"totals", "requests"}, r.requests, why)) return bail(why);
  if (!get_i64(root, {"engine", "context"}, r.ctx_size, why)) return bail(why);
  if (!get_i64(root, {"engine", "vram_free_mib"}, r.vram_free_mib, why)) return bail(why);
  if (!r.vram_free_mib) {
    // docs/serves.md:26 and docs/state.md:29 name vram_free_mib TOP LEVEL, so accept that
    // spelling too. Neither present -> null, not 0.
    if (!get_i64(root, {"vram_free_mib"}, r.vram_free_mib, why)) return bail(why);
  }
  if (!get_i64(root, {"hardware", "gpu_util"}, r.gpu_util_pct, why)) return bail(why);
  if (!get_i64(root, {"hardware", "gpu_temp"}, r.gpu_temp_c, why)) return bail(why);
  if (!get_f64(root, {"hardware", "gpu_power"}, r.gpu_power_w, why)) return bail(why);

  // RULING 2: the card's memory, in BYTES, and the name it answers with. Read with the tolerant
  // readers above — absent / null / wrong kind / negative all land as null, because these
  // fields only enrich the synthetic gpus[] row and must not move the goalposts on "serve ok".
  // The conversion to MiB happens once, in synthesize_serve_gpu.
  r.gpu_name = opt_str(root, {"hardware_static", "gpu_name"});
  r.gpu_mem_used_bytes = opt_nonneg_i64(root, {"hardware", "gpu_mem_used"});
  r.gpu_mem_total_bytes = opt_nonneg_i64(root, {"hardware", "gpu_mem_total"});

  // ---- P13-B full-feed parse (additive; the strict gate above is UNTOUCHED) -------------------
  // Everything from here down is the monitor-parity enrichment, read with the TOLERANT readers only.
  // None of it moves "serve ok": a serve missing any of these is still live; a wrong type lands as
  // unobserved, exactly like the RULING 2 fields above. The measured live X1 feed model (notes.md
  // §"LIVE FEED") is the source of every path below — read-only GET, no percentile_stats key present.

  // live.prompt_tokens — the Context dial's numerator (live block, published). Non-negative check:
  // a negative token count is not a measurement.
  r.live_prompt_tokens = opt_nonneg_i64(root, {"live", "prompt_tokens"});

  // GPU clocks + PCIe generation (hardware block) for the clocks line.
  r.gpu_clock_mhz = opt_nonneg_i64(root, {"hardware", "gpu_clock_mhz"});
  r.gpu_clock_max_mhz = opt_nonneg_i64(root, {"hardware", "gpu_clock_max_mhz"});
  r.gpu_mem_clock_mhz = opt_nonneg_i64(root, {"hardware", "gpu_mem_clock_mhz"});
  r.gpu_pcie_gen = opt_nonneg_i64(root, {"hardware", "gpu_pcie_gen"});

  // recent[] + percentiles share ONE pass over requests[] (design §D1: percentiles computed from the
  // shipped window). requests[] measured newest-first; recent = min(N,size) from the front.
  std::string rwhy;
  const std::vector<Json>* req_items = nullptr;
  if (get_arr(root, {"requests"}, &req_items, rwhy) && req_items != nullptr) {
    const std::size_t take =
        req_items->size() < kRecentRequests ? req_items->size() : kRecentRequests;
    r.recent.reserve(take);
    for (std::size_t i = 0; i < take; ++i) {
      ServeRequestRow q;
      read_recent_row((*req_items)[i], q);
      r.recent.push_back(std::move(q));
    }
    // Percentiles over the SAME window we ship (nearest-rank, §D1). Empty vectors → null triple.
    std::vector<double> dec, ft, dur;
    dec.reserve(r.recent.size());
    ft.reserve(r.recent.size());
    dur.reserve(r.recent.size());
    for (const ServeRequestRow& q : r.recent) {
      if (q.decode_tok_s) dec.push_back(*q.decode_tok_s);
      if (q.first_engine_token_s) ft.push_back(*q.first_engine_token_s);
      if (q.duration_s) dur.push_back(*q.duration_s);
    }
    r.perf_decode_tok_s = ServePctl{pctl_ascending(dec, 0.50), pctl_ascending(dec, 0.95),
                                    pctl_ascending(dec, 0.99)};
    r.perf_first_token_s = ServePctl{pctl_ascending(ft, 0.50), pctl_ascending(ft, 0.95),
                                     pctl_ascending(ft, 0.99)};
    r.perf_duration_s = ServePctl{pctl_ascending(dur, 0.50), pctl_ascending(dur, 0.95),
                                  pctl_ascending(dur, 0.99)};
  }

  // conversation_cache block. Only present as a block if the serve published the object at all;
  // individual leaves tolerant. budget_mib is a published BUDGET (a number), not the refused
  // "cache MiB in use" — read verbatim, no derivation.
  const Json* cc = root.find("conversation_cache");
  if (cc != nullptr && cc->is_object()) {
    ServeCache c;
    c.enabled = opt_bool(root, {"conversation_cache", "enabled"});
    c.budget_mib = opt_nonneg_i64(root, {"conversation_cache", "budget_mib"});
    c.slots = opt_nonneg_i64(root, {"conversation_cache", "slots"});
    c.parked = opt_nonneg_i64(root, {"conversation_cache", "parked"});
    c.evictions = opt_nonneg_i64(root, {"conversation_cache", "evictions"});
    c.parks = opt_nonneg_i64(root, {"conversation_cache", "parks"});
    c.restores = opt_nonneg_i64(root, {"conversation_cache", "restores"});
    r.cache = c;
  }

  // history[] passthrough (design §D3): only the kHistoryKeys the web draws. An absent key adds
  // nothing (web → client fallback); a present non-array is treated as absent (tolerant).
  for (const char* hk : kHistoryKeys) {
    ServeHistorySeries ser;
    if (read_history_series(root, hk, ser)) r.history.push_back(std::move(ser));
  }

  // ctx_used: NEVER set here, by rule. strata publishes cache MiB, expert slots and
  // conversation_cache.*, never a token count in use (docs/serves.md:25-26,
  // docs/state.md:27-29). Deriving tokens from MiB would be arithmetic dressed as a
  // measurement, so the schema's ctx_used stays null and its path is listed in nulls.
  r.ok = true;
  r.fail_detail.reset();
  return r;
}

// bytes → MiB: integer floor division by 1048576 (RULING 2). The serve publishes memory in
// BYTES and the board's gpus[] slot is MiB, so this is a unit conversion of a number the serve
// measured — not a figure derived from an unrelated quantity. Floor, not round: a count that is
// not a whole number of MiB has not measured the fraction. Absent in → absent out, so the path
// stays an honest null and still lands in the host's nulls list. S1 admits only nonneg values,
// so `/` here is already the floor (no negative truncation toward zero to guard).
constexpr int64_t kBytesPerMib = 1048576;

std::optional<int64_t> mib_from_bytes(const std::optional<int64_t>& bytes) {
  if (!bytes) return std::nullopt;
  return *bytes / kBytesPerMib;
}

void synthesize_serve_gpu(HostEntry& h) {
  if (!h.sshless) return;  // ssh-capable hosts report their own gpus[]; never double-count
  // The source is this tick's serve, and it must have measured something.
  const ServeRow* src = nullptr;
  for (const ServeRow& s : h.serves) {
    if (s.ok && (s.gpu_util_pct || s.gpu_temp_c || s.gpu_power_w)) {
      src = &s;
      break;
    }
  }
  // UPDATE IN PLACE. BUG FOUND LIVE ON THE NUC: the first version returned as soon as it saw
  // a row named serve-gpu (the loop below used to be a duplicate-guard `return`), so the row
  // froze at whatever the FIRST scrape said — the board showed serve-gpu at 31 % / 64 C while
  // serves[0] in the same document said 99 % / 66 C. A derived figure may not outlive the
  // observation it was derived from (the same law as D-8), so: exactly one synthetic row,
  // refreshed every tick, and REMOVED when this tick's serve is not ok.
  // The row is found by its OWNERSHIP FLAG, never by name: RULING 2 puts the card's real name
  // on it, so matching kSynthGpuName would lose the row the moment a name appears — appending a
  // second synthetic row and, worse, never removing the first when the serve went not-ok. A row
  // without the flag is a measured row (fleet-probe) and this function must not touch it.
  for (std::size_t i = 0; i < h.gpus.size(); ++i) {
    if (!h.gpus[i].synth_serve_gpu) continue;
    if (src == nullptr) {
      h.gpus.erase(h.gpus.begin() + static_cast<long>(i));
      return;
    }
    GpuRow& g = h.gpus[i];
    // Verbatim when published — including when the serve publishes an empty string, which is
    // that box's own answer and not ours to rewrite. kSynthGpuName is only the no-name fallback.
    g.name = src->gpu_name ? *src->gpu_name : std::string(kSynthGpuName);
    g.util_pct = src->gpu_util_pct;
    g.temp_c = src->gpu_temp_c;
    g.power_w = src->gpu_power_w;
    // RULING 2 fills the memory pair from the published byte counts (see mib_from_bytes). When
    // the serve does not publish them they stay null, as before. fan_pct stays null by
    // construction: the serve publishes no fan, and vram_free_mib is FREE memory, which cannot
    // honestly answer "used" or "total".
    g.mem_used_mib = mib_from_bytes(src->gpu_mem_used_bytes);
    g.mem_total_mib = mib_from_bytes(src->gpu_mem_total_bytes);
    return;
  }
  if (src == nullptr) return;
  GpuRow g;
  g.synth_serve_gpu = true;  // the flag, not the name, is what identifies this row next tick
  g.name = src->gpu_name ? *src->gpu_name : std::string(kSynthGpuName);
  g.util_pct = src->gpu_util_pct;
  g.temp_c = src->gpu_temp_c;
  g.power_w = src->gpu_power_w;
  g.mem_used_mib = mib_from_bytes(src->gpu_mem_used_bytes);
  g.mem_total_mib = mib_from_bytes(src->gpu_mem_total_bytes);
  h.gpus.push_back(std::move(g));
}

bool memory_slot_from_body(std::string_view body, MemorySlot& slot, std::string& why) {
  slot = MemorySlot{};  // a fresh DEGRADED slot: every return path leaves a publishable slot
  Json::ParseErr perr;
  const auto doc = Json::parse(body, &perr);  // json.hpp:57 — never throws
  if (!doc.has_value()) {
    why = "memoryd body is not valid JSON at offset " + std::to_string(perr.offset) + ": " +
          perr.message;
    return false;
  }
  if (!doc->is_object()) {
    why = "memoryd body root is not an object";
    return false;
  }
  const Json& root = *doc;
  // "tiers" is the contract's spine: without it the answer is not a memory status, and
  // publishing ok:true over an empty card would paint a hole as a zero-tier memory.
  const Json* tiers = root.find("tiers");  // json.hpp:46 — nullptr when absent
  if (tiers == nullptr || !tiers->is_object()) {
    why = "\"tiers\": expected an object";
    return false;
  }
  // Leaves go through the collector's OWN readers, wrapped TOLERANT on purpose: absent or
  // explicit null is unobserved (the reader resets the optional and answers true), while a
  // wrong kind or an out-of-range number drops THAT leaf and keeps the rest. Refusing the
  // whole card over one bad leaf would hide the numbers that did answer; the nulls list is
  // what tells a reader which ones did not.
  std::string junk;
  if (!get_i64(root, {"tiers", "t0_fuel"}, slot.t0, junk)) slot.t0.reset();
  if (!get_i64(root, {"tiers", "t1"}, slot.t1, junk)) slot.t1.reset();
  if (!get_i64(root, {"tiers", "t2"}, slot.t2, junk)) slot.t2.reset();
  if (!get_i64(root, {"tiers", "t3"}, slot.t3, junk)) slot.t3.reset();
  if (!get_i64(root, {"tiers", "t4"}, slot.t4, junk)) slot.t4.reset();
  if (!get_i64(root, {"queue", "depth"}, slot.queue_depth, junk)) slot.queue_depth.reset();
  if (!get_i64(root, {"queue", "max"}, slot.queue_max, junk)) slot.queue_max.reset();
  if (!get_str(root, {"fold_check", "code"}, slot.fold, junk)) slot.fold.reset();
  if (!get_str(root, {"measured_at"}, slot.measured_at, junk)) slot.measured_at.reset();
  slot.ok = true;
  slot.code = "OK";
  slot.message.clear();
  return true;
}

void apply_staleness(HostEntry& h, uint64_t now_ms, int interval_s, bool ladder_only) {
  const long long iv = interval_s > 0 ? interval_s : 1;
  const uint64_t probe_cap_ms =
      static_cast<uint64_t>(kStaleTicks) * static_cast<uint64_t>(iv) * 1000ull;
  // A LADDER-ONLY host (policy forbids exec) is refreshed by the ladder pass every
  // kRetryTicks TICKS — and a tick is not interval_s of wall time: measured 3-5 s per loop on
  // the NUC with 8 hosts scraped serially (notes.md §14, GATE A). So its cap follows the
  // cadence it can actually keep, with a floor so a slow sweep cannot gray a box that was just
  // re-proved. Probe-driven hosts keep 3 × interval_s: for them the cadence IS the tick.
  // age_s below stays the raw gap either way — only the interpretation changes.
  const uint64_t ladder_cap_ms =
      std::max(static_cast<uint64_t>(kStaleTicks) * static_cast<uint64_t>(kRetryTicks) *
                   static_cast<uint64_t>(iv) * 1000ull,
               static_cast<uint64_t>(kLadderFloorS) * 1000ull);
  const uint64_t cap_ms = ladder_only ? ladder_cap_ms : probe_cap_ms;
  if (!h.have_full) {
    h.stale = true;  // never observed: gray, and no age to print
    h.age_s.reset();
    return;
  }
  // A wall clock that stepped backwards must not underflow into a huge age.
  const uint64_t age_ms = now_ms >= h.last_full_ms ? now_ms - h.last_full_ms : 0ull;
  h.age_s = age_ms / 1000ull;
  h.stale = age_ms > cap_ms;
}

const char* board_status(const std::vector<HostEntry>& hosts) {
  if (hosts.empty()) return "degraded";  // an empty board measures nothing
  for (const HostEntry& h : hosts) {
    if (h.stale || h.state != "ready") return "degraded";
  }
  return "ok";
}

std::string format_hms(uint64_t epoch_ms) {
  const std::time_t secs = static_cast<std::time_t>(epoch_ms / 1000ull);
  std::tm parts{};
  if (::gmtime_r(&secs, &parts) == nullptr) return "--:--:--";
  char buf[16];
  if (std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", parts.tm_hour, parts.tm_min,
                    parts.tm_sec) <= 0) {
    return "--:--:--";
  }
  return std::string(buf);
}

bool parse_seq(std::string_view text, uint64_t& out) {
  if (text.empty()) return false;
  uint64_t v = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;  // no sign, no spaces, no "+", no hex
    const uint64_t d = static_cast<uint64_t>(c - '0');
    // Refuse an overflow rather than wrapping into a small cursor that would re-deliver
    // (or hide) the wrong slice of the ring.
    if (v > (UINT64_MAX - d) / 10ull) return false;
    v = v * 10ull + d;
  }
  out = v;
  return true;
}

CursorDecision events_cursor(std::string_view raw_query) {
  CursorDecision d;
  for (const auto& kv : fleet::http::parse_query(raw_query)) {  // refapi/http.hpp:41
    if (kv.first != "after") continue;
    d.present = true;
    if (kv.second.empty()) return d;  // "after=" = the whole ring, not a refusal
    if (!parse_seq(kv.second, d.cursor)) {
      d.refused = true;
      d.cursor = 0;  // nothing guessed on the caller's behalf
    }
    return d;  // first after= wins (wire order; parse_query never dedupes)
  }
  return d;
}

// ---- event ring ----------------------------------------------------------
EventRing::EventRing() : next_seq_(static_cast<uint64_t>(std::time(nullptr))) {}

EventRing::EventRing(uint64_t seq_seed) : next_seq_(seq_seed) {}

void EventRing::push(EventRow e) {
  e.seq = next_seq_++;  // contract A: the ring owns numbering; monotonic, never reused
  if (rows_.size() >= kCap) {
    rows_.pop_front();
    ++dropped_;
  }
  rows_.push_back(std::move(e));
}

// std::vector has no deque-constructor; the iterator range is the copy (oldest -> newest).
std::vector<EventRow> EventRing::snapshot() const {
  return std::vector<EventRow>(rows_.begin(), rows_.end());
}

std::vector<EventRow> EventRing::after_seq(uint64_t cursor) const {
  // rows_ is in push order, and seq is monotonic, so the answer is a contiguous suffix —
  // but the suffix is found by comparison, not arithmetic, because the front may have been
  // dropped by the cap.
  std::vector<EventRow> out;
  for (const EventRow& e : rows_) {
    if (e.seq > cursor) out.push_back(e);
  }
  return out;
}

void EventRing::clear() { rows_.clear(); }  // next_seq_ deliberately untouched

// ---- collector: lifecycle ------------------------------------------------
Collector::Collector(config::BoardConfig cfg, NowFn now)
    : cfg_(std::move(cfg)),
      now_(now ? std::move(now) : &system_now_ms),
      // Addendum 3: the event seq counter starts at this boot's epoch SECONDS (from the
      // injected clock, so the unit tests stay deterministic), making a client's persisted
      // after=<seq> survive a collector restart. See the EventRing header note for the
      // backward-NTP-step edge.
      ring_(now_() / 1000ull) {
  rt_.reserve(cfg_.hosts.size());
  live_.reserve(cfg_.hosts.size());
  for (const config::HostCfg& hc : cfg_.hosts) {
    HostRt rt;
    rt.cfg = hc;
    // Computed ONCE from config, never from what happened to arrive this tick: a
    // policy-forbidden ssh host can never produce a probe merge, so the ladder pass is the best
    // full update it can get and it gets the ladder-only staleness cap. transport="none" hosts
    // are excluded — their serve scrape runs every tick, so they keep the probe-side cap.
    std::string policy_why;
    rt.ladder_only = (hc.transport != "none") && exec_forbidden(hc, policy_why);
    rt_.push_back(std::move(rt));

    HostEntry e;
    e.id = hc.id;
    e.name = hc.name;
    e.role = hc.role;
    e.os = hc.os;
    e.sshless = (hc.transport == "none");
    e.state = "down";  // nothing observed yet; stale + age_s null makes that visible
    e.stale = true;
    e.age_s.reset();
    live_.push_back(std::move(e));
  }
  // Seed the published cache before any thread exists, so /api/board answers immediately
  // (all-down, all-stale) instead of 404-ing or serializing a default-constructed hole.
  cache_.interval_s = cfg_.meta.interval_s;
  cache_.hosts = live_;
  cache_.status = board_status(cache_.hosts);
  const uint64_t t = now_();
  cache_.ts = format_hms(t);
  cache_.ts_epoch = static_cast<int64_t>(t / 1000ull);
  EventRow start_row;
  start_row.ts = cache_.ts;
  start_row.status = "ok";
  start_row.verb = "start";
  start_row.code.clear();  // nothing failed; the host count travels in meta.hosts_total
  ring_.push(std::move(start_row));
}

Collector::~Collector() { stop(); }

Result Collector::start() {
  if (running_.load()) {
    return Result::fail(Code::BadArgs, "collector already running",
                        "call stop() first, or reuse the running collector");
  }
  stop_.store(false);
  try {
    thread_ = std::thread(&Collector::run_loop, this);
  } catch (const std::exception& e) {
    return Result::fail(Code::Internal, std::string("cannot start collector thread: ") + e.what(),
                        "raise the process's thread limit or lower the host count");
  }
  running_.store(true);
  return Result::success();
}

void Collector::stop() {
  stop_.store(true);
  tick_req_.store(false);  // a nudge queued against a dying loop dies with it (ops)
  loop_cv_.notify_all();
  done_cv_.notify_all();  // any exec waiter wakes, sees stop_, returns SessionGone-ish
  if (thread_.joinable()) {
    if (thread_.get_id() == std::this_thread::get_id()) {
      // Defensive: joining yourself would abort(). Nothing in this module calls stop() from
      // the collector thread; if a future change does, this keeps it a documented no-op.
      return;
    }
    thread_.join();
  }
  running_.store(false);
}

void Collector::run_loop() {
  while (!stop_.load()) {
    drain_exec();
    tick();
    // The pass just ran satisfies any rescan request that arrived during it (ops):
    // clear AFTER tick(), so a request that landed mid-tick re-arms one more pass.
    tick_req_.store(false);
    const int iv = cfg_.meta.interval_s > 0 ? cfg_.meta.interval_s : 1;
    std::unique_lock<std::mutex> lk(q_mu_);
    if (stop_.load() || !exec_q_.empty()) continue;
    if (tick_req_.load()) continue;  // nudge landed between tick and wait: skip the sleep
    loop_cv_.wait_for(lk, std::chrono::milliseconds(static_cast<long long>(iv) * 1000),
                      [this] { return stop_.load() || !exec_q_.empty() || tick_req_.load(); });
  }
  // Exiting: fail everything still queued so no handler thread waits on a dead loop.
  std::lock_guard<std::mutex> lk(q_mu_);
  for (std::shared_ptr<ExecRequest>& req : exec_q_) {
    req->result = Result::fail(Code::SessionGone, "collector stopped before the exec ran",
                               "start the service again, then retry host_exec");
    req->done = true;
  }
  exec_q_.clear();
  done_cv_.notify_all();
}

// ---- collector: helpers used only on the collector thread ----------------
size_t Collector::index_of(const std::string& id) const {
  for (std::size_t i = 0; i < rt_.size(); ++i) {
    if (rt_[i].cfg.id == id) return i;
  }
  return static_cast<size_t>(-1);
}

std::string Collector::ids_csv() const {
  std::string s;
  for (const config::HostCfg& hc : cfg_.hosts) {
    if (!s.empty()) s += ", ";
    s += hc.id;
  }
  return s;
}

void Collector::publish(BoardState snap) {
  std::lock_guard<std::mutex> lk(cache_mu_);
  cache_ = std::move(snap);
}

void Collector::event(EventRow e) {
  if (e.ts.empty()) e.ts = format_hms(now_());
  std::lock_guard<std::mutex> lk(ring_mu_);
  ring_.push(std::move(e));
}

void Collector::set_state(HostRt& rt, HostEntry& e, std::string st, int64_t dur_ms,
                          const std::string& code) {
  if (e.state == st) return;  // only transitions are events
  e.state = std::move(st);
  rt.reset_all_lanes();  // a new state invalidates what every lane was comparing against
  EventRow ev;
  ev.ts = format_hms(now_());
  ev.status = e.state;  // in-vocabulary: the event's status IS the new pinned state string
  ev.host = e.id;
  ev.verb = "state";
  ev.dur_ms = dur_ms;
  ev.code = code;
  event(std::move(ev));
}

void Collector::touch_full(HostEntry& e, uint64_t now_ms) {
  e.last_full_ms = now_ms;
  e.have_full = true;
}

// ---- collector: scraping -------------------------------------------------
void Collector::scrape_host(HostRt& rt, HostEntry& e, uint64_t now_ms) {
  std::string policy_why;
  const bool forbidden = exec_forbidden(rt.cfg, policy_why);

  // The memoryd probe runs FIRST and OUTSIDE the transport branches: it is a plain LAN HTTP
  // GET with a credential, so it has nothing to do with ssh, the exec policy, or the ladder
  // — a transport=="none" memoryd box gets polled just the same. Only the host whose wired
  // address IS the memoryd endpoint THIS RUN dials gets the probe (one comparison per host,
  // no new config key — [LEAD-RULED 2026-12-02 — P4-boardpoll-OQ-01/OQ-06]: compiled constants
  // and the address gate are the ruling; the executor verifies board.toml's host-string form
  // matches kMemorydHost as drill evidence, never by speculatively changing the gate). memoryd_host()
  // returns kMemorydHost unchanged unless the board file wrote a [memory] table, so the gate
  // and the dial below can never disagree about which endpoint is the memoryd's.
  if (rt.cfg.host == memoryd_host()) scrape_memory(rt, e);

  if (rt.cfg.transport == "none") {
    // Rule (a): X1 shape. NO ssh at all — no session, no connect attempt, no exec. The
    // serve scrape is the only observation this host can give, so the serve answer *is*
    // the state: ok -> "ready", anything else -> "down".
    if (rt.cfg.has_serve) {
      scrape_serve(rt, e);
      const bool ok = !e.serves.empty() && e.serves[0].ok;
      set_state(rt, e, ok ? "ready" : "down", 0, ok ? std::string() : std::string("serve_down"));
      if (ok) touch_full(e, now_ms);
    }
    // A transport="none" host with no serve is unobservable by every mechanism we have.
    // It stays "down" with a null age forever, which is the honest reading of that config.
    return;
  }

  // Rule (b): ONE persistent session per host across ticks. The ladder is re-passed when
  // the session is not ready and the retry cadence is due. For hosts whose policy forbids
  // exec, the SAME cadence re-passes even while ready: without a probe exec the ladder is
  // the only freshness signal that exists, and stamping freshness off a remembered
  // connection handle would be a claim, not an observation (notes.md §5).
  ++rt.ticks_since_try;
  const bool sess_ready = rt.have_connect && rt.session.state() == sshx::State::ready;
  const bool due = rt.ticks_since_try >= kRetryTicks;
  if (!rt.have_connect || (!sess_ready && due) || (forbidden && due)) {
    rt.ticks_since_try = 0;
    rt.have_connect = true;
    rt.session.close();  // idempotent (core/sshx.hpp:61): the old socket is gone first
    sshx::Endpoint ep;
    ep.host = rt.cfg.host;
    ep.port = 22;  // the board schema has no ssh port key (core/config.hpp:19-26)
    ep.user = rt.cfg.user;
    ep.key_path = rt.cfg.key;
    const uint64_t t0 = now_();
    const Result r = rt.session.connect(ep, kSshConnectTimeoutMs, kSshHandTimeoutMs);
    const int64_t dur = static_cast<int64_t>(now_() - t0);
    const sshx::State st = rt.session.state();
    set_state(rt, e, board_state(st), dur, r.ok() ? std::string() : to_string(r.code));
    if (st == sshx::State::error) {
      rt.session.close();  // unclassifiable: retry NEXT tick (brief, rule b)
      rt.ticks_since_try = kRetryTicks;
    }
    if (st == sshx::State::ready) touch_full(e, now_ms);
  }

  // Rule (d) applies to EVERY host with a serve configured, ssh or not — the brief does not
  // limit it to transport="none", and r9's strata row is exactly the fact the board exists to
  // show. FOUND LIVE: with the scrape only inside the transport="none" branch, um780/r9/msi
  // answered "serves": [] on /api/board despite serve.port in config/board.toml.
  // The scrape does NOT move state here: for an ssh host the ladder owns the state (rule b);
  // only a transport-none host lets the serve answer define it (rule a, above).
  if (rt.cfg.has_serve) scrape_serve(rt, e);

  // Rule (c): probe exec, only when the ladder says ready AND policy allows it.
  if (!forbidden && e.state == "ready") {
    std::string out_txt;
    const uint64_t t0 = now_();
    const Result r = rt.session.exec(kProbePath, kProbeExecTimeoutMs, out_txt);
    const int64_t dur = static_cast<int64_t>(now_() - t0);
    if (!r.ok()) {
      fail_event(rt, e, "probe", "fail", to_string(r.code), dur);
      if (r.code == Code::Timeout) {
        // A channel whose read deadline expired cannot be trusted for the next tick:
        // drop it, say "error", and re-prove the path immediately (core/sshx.hpp:47-51
        // makes no promise about what is still running remotely — so we claim nothing).
        rt.session.close();
        rt.ticks_since_try = kRetryTicks;
        set_state(rt, e, "error", dur, "exec_timeout");
      }
      // A nonzero exit ("exit N", e.g. fleet-probe not installed there) keeps the session:
      // that answer came from a live channel and is a real observation.
    } else {
      std::string mwhy;
      if (merge_probe_json(e, out_txt, mwhy)) {
        // A good probe body says something about the PROBE lanes and nothing about any other
        // lane. Pre-fix this cleared the one shared dedupe pair, which is how a healthy probe on
        // um780 erased the serve lane's throttle every single tick and flooded the ring.
        rt.reset_lane(FailLaneId::probe);
        rt.reset_lane(FailLaneId::probe_bad);
        touch_full(e, now_ms);
      } else {
        fail_event(rt, e, "probe_bad", "bad", "bad_json", dur);  // state stays (brief, rule c)
      }
    }
  }
}

void Collector::scrape_serve(HostRt& rt, HostEntry& e) {
  const uint64_t now_ms = now_();
  if (!rt.cfg.has_serve) {
    e.serves.clear();  // no serve configured: an empty array, never a fabricated row
    return;
  }
  httpclient::ClientResponse resp;
  const uint64_t t0 = now_ms;
  // Rule (d): 800 ms, 1 MiB, "/metrics" on the host's configured address/port. The URL in
  // the row is the CONFIG url (config.hpp:12-17 never synthesizes one); the wire target is
  // cfg.host — the wired slot, which is the address with an owner (docs/lan.md:3).
  const Result r = httpclient::get(rt.cfg.host, rt.cfg.serve.port, "/metrics", resp,
                                   kServeTimeoutMs, kServeMaxBody);
  const int64_t dur = static_cast<int64_t>(now_() - t0);

  ServeRow row = serve_row_from_body(rt.cfg.serve, r.ok(), r.ok() ? resp.status : 0,
                                     r.ok() ? std::string_view(resp.body) : std::string_view());
  std::string code;
  if (!row.ok) {
    if (!r.ok()) {
      code = to_string(r.code);  // "timeout" | "remote_error" | "bad_args" | …
    } else if (resp.status < 200 || resp.status > 299) {
      code = "http_" + std::to_string(resp.status);
    } else {
      code = "bad_json";
    }
  }
  e.serves.clear();
  e.serves.push_back(std::move(row));  // rule (d): this tick's truth, including ok:false

  const bool ok = e.serves[0].ok;
  if (!rt.have_serve_seen || rt.serve_ok_seen != ok) {
    rt.have_serve_seen = true;
    rt.serve_ok_seen = ok;
    if (ok) rt.reset_lane(FailLaneId::serve);  // the serve lane's own recovery clears its own slot
    EventRow ev;
    ev.ts = format_hms(now_ms);
    ev.status = ok ? "ok" : "fail";
    ev.host = e.id;
    ev.verb = "serve";
    ev.dur_ms = dur;
    ev.code = code;
    event(std::move(ev));
  } else if (!ok) {
    fail_event(rt, e, "serve", "fail", code, dur);  // identical failure: deduped (D-10)
  }
}

// ---- the memoryd probe target (the ONE place that answers "which endpoint is the
// memoryd's") ---------------------------------------------------------------
// The ruled compiled default (OQ-01: 10.255.0.9:9121, collector.hpp kMemorydHost/kMemorydPort)
// is returned unless the board file WROTE the [memory] table — config::Memory::configured is
// set only inside that block (core/config.cpp:447), and its values were range-checked by the
// strict loader (config.port_in_range at :422, host non-empty at :431). So: no table = the
// ruling, byte for byte; a table = an explicit endpoint, which is how a dev session points the
// probe at its own loopback memoryd. No new key, no env, no new parse path (the zero-getenv law,
// session_push.cpp:12 / memoryd.cpp:408).
std::string Collector::memoryd_host() const {
  return cfg_.memory.configured ? cfg_.memory.host : std::string(kMemorydHost);
}

int Collector::memoryd_port() const {
  return cfg_.memory.configured ? cfg_.memory.port : kMemorydPort;
}

// Pure selection, no I/O — declared and justified in collector.hpp. Returns a PATH (possibly
// empty); the bytes are read by auth::load_token at the call site below, and every message
// this path can produce names the PATH, never the bytes (auth.cpp:106/113/134/143/161).
const std::string& probe_token_file(const config::BoardConfig& cfg) {
  return cfg.memory.token_file;
}

void Collector::scrape_memory(HostRt& rt, HostEntry& e) {
  // Credential: MEMORYD's own token file — `[memory].token_file` (config.hpp:44-57) — read
  // through the fleet's OWN token module (core/auth.hpp, the reuse law: one token policy, never
  // a fork). NOT `meta.token_file`, which is the board's INBOUND gate secret: the two are
  // distinct files under the fresh-token-per-daemon posture, and presenting the inbound secret
  // to memoryd's gate can only ever answer 401. Loaded once per host life: a refusal is a fact
  // about the box, and re-reading it every 2 s would turn a config error into a tick-rate
  // mystery. auth's own law keeps the secret out of every message: they name the PATH, never
  // the bytes. [The pre-fix text here named meta.token_file; that conflation WAS the defect —
  // the [memory] hop was wired into the /api/memory/* proxy (control_server.cpp:849-857, 912-919)
  // and this scrape was never rewired, so the card rendered {code:"http_401"} forever.]
  //
  // [LEAD-RULED 2026-12-02 — P4-boardpoll-OQ-04] This function runs ONLY for the memoryd
  // host, so "I have no credential" is an OBSERVED state of that host, not an absent
  // subsystem: the slot goes DEGRADED ({ok:false, code:"no_token"}) and says why. A null
  // slot asserts "no memoryd here", which would be false in this state. Null stays reserved
  // for the hosts this function never runs for. The webui already renders this as 'no token'.
  if (!rt.mem_token_tried) {
    rt.mem_token_tried = true;
    if (probe_token_file(cfg_).empty()) {
      MemorySlot bad;
      bad.code = "no_token";
      bad.message = "[memory] token_file is not configured, so no credential can be presented";
      e.memory = std::move(bad);
      fail_event(rt, e, "memory", "fail", "no_token", 0);  // once: the guard is the lane
      return;
    }
    const auth::LoadResult lr = auth::load_token(probe_token_file(cfg_));
    if (!lr.ok) {
      MemorySlot bad;
      bad.code = "no_token";
      bad.message = lr.message;  // path only, by auth's law; publishable verbatim
      e.memory = std::move(bad);
      fail_event(rt, e, "memory", "fail", "no_token", 0);  // once: the guard is the lane
      return;
    }
    rt.mem_token = std::move(lr.token);
  }

  httpclient::ClientResponse resp;
  const uint64_t t0 = now_();
  const std::vector<std::pair<std::string, std::string>> hdr = {
      {"Authorization", "Bearer " + rt.mem_token}};
  // Same cap and cap-in-bytes as a serve scrape (kServeTimeoutMs / kServeMaxBody): this is
  // a serve scrape with a credential and a different path, and inventing a second pair of
  // knobs here would be two tunables to reason about where one suffices. The TARGET is the
  // ruled default or the board's explicit [memory] endpoint (see memoryd_host()/memoryd_port()
  // below and collector.hpp:129-141) — never a guess: httpclient's own refusal names the
  // host:port it was given, so a relocated probe's event line says which one was dialed.
  const Result r = httpclient::get(memoryd_host(), memoryd_port(), kMemorydPath, resp,
                                   kServeTimeoutMs, kServeMaxBody, hdr);
  const int64_t dur = static_cast<int64_t>(now_() - t0);

  MemorySlot slot;
  std::string code;
  if (!r.ok()) {
    code = to_string(r.code);  // "TIMEOUT" | "REMOTE_ERROR" | "BAD_ARGS"
    slot.code = code;
    slot.message = r.message;  // names host:port / the violation; the token is never in it
  } else if (resp.status < 200 || resp.status > 299) {
    code = "http_" + std::to_string(resp.status);  // a 401 here means the tokens diverged
    slot.code = code;
    slot.message = "memoryd answered " + std::to_string(resp.status);
  } else {
    std::string why;
    if (memory_slot_from_body(resp.body, slot, why)) {
      code = "OK";
    } else {
      code = "bad_json";  // 200 with a body that is not the memory contract
      slot.code = code;
      slot.message = why;
    }
  }
  e.memory = std::move(slot);

  // [D-10 FIX round9] TRANSITION-ONLY emit (memory_lane_emit, collector.hpp): first
  // observation (first-fail included), then silence while the state holds — ANY code — and
  // one event on recovery-ok. On ITS OWN flags (rt.mem_*): a healthy serve and a dead
  // memoryd must not mask each other's transitions. Deliberately absent still: no
  // set_state call anywhere in this function. A dead memoryd makes one card degraded; it
  // never makes a host, or the board, down.
  const bool ok = e.memory->ok;
  if (memory_lane_emit(rt.have_mem_seen, rt.mem_ok_seen, ok)) {
    if (ok) rt.reset_lane(FailLaneId::memory);  // and not the serve lane's — see the flood note
    EventRow ev;
    ev.ts = format_hms(now_());
    ev.status = ok ? "ok" : "fail";
    ev.host = e.id;
    ev.verb = "memory";
    ev.dur_ms = dur;
    ev.code = code;
    event(std::move(ev));
  }
}

// Identical consecutive failures for one host+lane are repeated only every kFailRepeatEvery-th
// time (decision D-10): the 500-row ring is a shared history, and one box with a missing probe at
// 2 s ticks would erase the whole board's past within ~17 minutes. The first occurrence always
// travels, and any change of code/verb/status resets that lane. THE LANE IS PER VERB NOW: the
// pre-fix single per-host slot let a lane that succeeded clear a lane that kept failing, so the
// throttle never engaged — measured as 497 of 500 ring rows being one key (FailLane, collector.hpp).
void Collector::fail_event(HostRt& rt, const HostEntry& e, const char* verb,
                           const char* status, const std::string& code, int64_t dur_ms) {
  const std::string key = std::string(verb) + "|" + status + "|" + code;
  if (!fail_lane_emit(rt.lane(fail_lane_of(verb)), key)) return;
  EventRow ev;
  ev.ts = format_hms(now_());
  ev.status = status;
  ev.host = e.id;
  ev.verb = verb;
  ev.dur_ms = dur_ms;
  ev.code = code;
  event(std::move(ev));
}

void Collector::tick() {
  const uint64_t now_ms = now_();
  for (std::size_t i = 0; i < rt_.size(); ++i) {
    scrape_host(rt_[i], live_[i], now_ms);
    if (live_[i].sshless) synthesize_serve_gpu(live_[i]);  // rule (e), idempotent
    apply_staleness(live_[i], now_ms, cfg_.meta.interval_s, rt_[i].ladder_only);  // rule (f)
  }
  BoardState snap;
  snap.ts = format_hms(now_ms);
  snap.ts_epoch = static_cast<int64_t>(now_ms / 1000ull);
  snap.interval_s = cfg_.meta.interval_s;
  snap.hosts = live_;
  snap.status = board_status(snap.hosts);
  publish(std::move(snap));
}

// ---- collector: reader side ---------------------------------------------
BoardState Collector::snapshot() const {
  std::lock_guard<std::mutex> lk(cache_mu_);
  return cache_;
}

std::vector<EventRow> Collector::events_after(uint64_t cursor) const {
  std::lock_guard<std::mutex> lk(ring_mu_);
  return ring_.after_seq(cursor);
}

uint64_t Collector::events_dropped() const {
  std::lock_guard<std::mutex> lk(ring_mu_);
  return ring_.dropped();
}

// ---- ops surface (P12/A1) ------------------------------------------------
// The SAME emitter, now callable by handler threads too: ring_mu_ guards the rows and
// EventRing::push owns the seq law (assigned under the lock, monotonic within a boot),
// so an op row and a scrape row cannot interleave mid-push and cannot duplicate a seq.
// This is not a second ring and never will be (one cursor, one history — contract A).
void Collector::push_event(EventRow e) {
  if (e.ts.empty()) e.ts = format_hms(now_());
  std::lock_guard<std::mutex> lk(ring_mu_);
  ring_.push(std::move(e));
}

bool Collector::request_tick() {
  // stop_ is the loop's own truth (running_ flips only after the join); a nudge that
  // lands on a dying loop must be refused, not pretended to be queued.
  if (stop_.load() || !running_.load()) return false;
  tick_req_.store(true);
  loop_cv_.notify_all();
  return true;
}

// ---- collector: exec hand-off -------------------------------------------
Result Collector::request_exec(const std::string& id, std::string_view cmd, int timeout_ms,
                               std::string& stdout_out) {
  stdout_out.clear();

  const config::HostCfg* hc = nullptr;
  for (const config::HostCfg& c : cfg_.hosts) {
    if (c.id == id) {
      hc = &c;
      break;
    }
  }
  if (hc == nullptr) {
    // docs/PLAN.md:131: no defaultHost — every host-scoped call names a host or is refused
    // with the known list.
    return Result::fail(Code::BadArgs, "unknown host id \"" + id + "\"",
                        "known ids: " + ids_csv());
  }
  std::string why;
  if (exec_forbidden(*hc, why)) {
    // The policy table's sentence IS the hint: it names the rule and where it comes from.
    return Result::fail(Code::CapabilityUnavailable, "host_exec on \"" + id + "\" is refused",
                        why);
  }
  if (cmd.empty()) {
    return Result::fail(Code::BadArgs, "host_exec: empty command", "pass a non-empty command");
  }

  int wait_ms = timeout_ms > 0 ? timeout_ms : kExecTimeoutMs;
  bool clamped = false;
  if (wait_ms > kExecTimeoutMs) {  // "bounded 5 s" is the contract, not a default
    wait_ms = kExecTimeoutMs;
    clamped = true;
  }

  auto req = std::make_shared<ExecRequest>();
  req->id = id;
  req->cmd.assign(cmd);
  req->sshx_timeout_ms = wait_ms;
  {
    std::lock_guard<std::mutex> lk(q_mu_);
    if (stop_.load()) {
      return Result::fail(Code::SessionGone, "collector is not running",
                          "start the service before calling host_exec");
    }
    if (exec_q_.size() >= kExecQueueDepth) {
      return Result::fail(Code::QueueFull,
                          "exec queue full (" + std::to_string(exec_q_.size()) + " waiting)",
                          "retry after the running execs finish");
    }
    exec_q_.push_back(req);
  }
  loop_cv_.notify_all();

  std::unique_lock<std::mutex> lk(q_mu_);
  const bool finished = done_cv_.wait_for(
      lk, std::chrono::milliseconds(static_cast<long long>(wait_ms) + kExecWaitMarginMs),
      [&req, this] { return req->done || stop_.load(); });
  if (!finished || !req->done) {
    req->abandoned = true;  // drain_exec will skip it if it has not started yet
    if (stop_.load()) {
      return Result::fail(Code::SessionGone, "collector stopped while the exec was queued",
                          "the command may still have run on " + id + "; nothing is claimed");
    }
    return Result::fail(Code::Timeout,
                        "exec result not observed within " +
                            std::to_string(wait_ms + kExecWaitMarginMs) + " ms",
                        "the command may still be running on " + id + " (nothing is claimed)");
  }
  if (!req->result.ok()) return req->result;
  stdout_out = req->stdout_out;
  if (clamped) {
    // Honest footnote inside detail (honesty.hpp:27 — detail is for machine consumers): the
    // caller asked for longer than the contract allows.
    Result r = req->result;
    r.detail = "timeout_ms clamped to " + std::to_string(kExecTimeoutMs);
    return r;
  }
  return req->result;
}

void Collector::drain_exec() {
  for (;;) {
    std::shared_ptr<ExecRequest> req;
    {
      std::lock_guard<std::mutex> lk(q_mu_);
      if (exec_q_.empty()) return;
      req = std::move(exec_q_.front());
      exec_q_.pop_front();
    }
    if (req->abandoned) continue;  // caller already gave up: do not spend the tick

    Result r = Result::fail(Code::Internal, "exec skipped", "collector did not evaluate host");
    std::string out;
    int64_t dur_ms = 0;
    const size_t idx = index_of(req->id);
    if (idx == static_cast<size_t>(-1)) {
      r = Result::fail(Code::BadArgs, "unknown host id \"" + req->id + "\"",
                       "known ids: " + ids_csv());
    } else {
      HostRt& rt = rt_[idx];
      if (rt.session.state() != sshx::State::ready) {
        // Never claim a result we cannot produce: no ready channel, no exec. The hint names
        // when the ladder will speak again.
        r = Result::fail(Code::HostUnreachable, "no ready ssh channel for \"" + req->id + "\"",
                         "state is \"" + live_[idx].state + "\"; the collector re-dials every " +
                             std::to_string(kRetryTicks) + " ticks, retry after that");
      } else {
        const uint64_t t0 = now_();
        r = rt.session.exec(req->cmd, req->sshx_timeout_ms, out);
        dur_ms = static_cast<int64_t>(now_() - t0);
        if (r.code == Code::Timeout) {
          rt.session.close();  // same reasoning as the probe path: trust nothing after a read deadline
          rt.ticks_since_try = kRetryTicks;
        }
      }
      // Control operations are events too (docs/PLAN.md:320) — every exec travels, no
      // dedupe: these are operator actions, not a looping failure.
      EventRow ev;
      ev.ts = format_hms(now_());
      ev.status = r.ok() ? "ok" : "fail";
      ev.host = req->id;
      ev.verb = "exec";
      ev.dur_ms = dur_ms;
      ev.code = r.ok() ? std::string() : to_string(r.code);
      event(std::move(ev));
    }
    {
      std::lock_guard<std::mutex> lk(q_mu_);
      req->stdout_out = std::move(out);
      req->result = std::move(r);
      req->done = true;
    }
    done_cv_.notify_all();
  }
}

// ---- serialization ------------------------------------------------------
Json board_to_json(const BoardState& b, const std::vector<EventRow>& events) {
  std::vector<Json> host_rows;
  host_rows.reserve(b.hosts.size());
  std::size_t hosts_stale = 0;
  for (const HostEntry& h : b.hosts) {
    std::vector<std::string> nulls;
    host_rows.push_back(host_to_entry_json(h, nulls));
    if (h.stale) ++hosts_stale;
  }

  std::vector<Json> event_rows;
  event_rows.reserve(events.size());
  for (const EventRow& e : events) event_rows.push_back(event_to_json(e));

  Out meta;
  meta.raw("interval_s", Json::make_int(b.interval_s));
  meta.raw("hosts_total", Json::make_uint(host_rows.size()));
  meta.raw("hosts_stale", Json::make_uint(hosts_stale));

  Out top;
  top.s("ts", b.ts);
  top.raw("ts_epoch", Json::make_int(b.ts_epoch));
  top.s("status", b.status);
  top.raw("hosts", Json::make_array(std::move(host_rows)));
  top.raw("events", Json::make_array(std::move(event_rows)));
  top.raw("meta", meta.done());
  return top.done();
}

}  // namespace fleet::collector
