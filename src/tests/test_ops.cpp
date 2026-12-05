// P12/A1 ops tests — the named-ops law, offline and adversarial.
// Harness: FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (test.hpp:35-58). Conventions from
// the neighbours: load_ok/load_fails shape from test_config.cpp, the parsed-shape request
// helper and the pinned 401 body from test_auth.cpp, the unstarted Collector pattern
// from test_collector.cpp:288 (ctor only → no thread, no I/O).
//
// Coverage map (each numbered line answers the brief or the adversarial amendment):
//   config strictness 1-16 · body law 17-23 · substitution law 24-31 · classify 32-34 ·
//   honesty map 35-37 · ring rows 38-40 · rescan lifecycle 41-42 · auth gate 43 ·
//   exec-failure honesty 44.
#include <atomic>
#include <cstdint>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/auth.hpp"     // needs_token + pre_hook — THE gate /api/op rides (wave-4a)
#include "core/config.hpp"   // load_board — the strict loader that refuses malformed ops
#include "core/ops.hpp"      // the module under test
#include "core/test.hpp"
#include "servers/collector.hpp"  // Collector (unstarted pattern) + EventRow

namespace {

using fleet::config::BoardConfig;
using fleet::ops::OpSpec;

// Load `toml` expecting success; returns the parsed board (fails the case otherwise).
BoardConfig load_ok(const std::string& toml) {
  BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(err.empty());
  return cfg;
}

// Load `toml` expecting a BadArgs refusal naming `needle`; a FRESH cfg must stay empty
// (strong guarantee: `out` is untouched on failure — config.hpp:44-46).
void load_fails(const std::string& toml, const std::string& needle) {
  BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::BadArgs);
  FLEET_CHECK(!r.hint.empty());  // honesty: every refusal ships a next step
  FLEET_CHECK(cfg.hosts.empty());
  FLEET_CHECK(cfg.ops.empty());
  FLEET_CHECK(err.find(needle) != std::string::npos);
}

// The minimal host table every ops config rides on (id "nuc", ssh shape).
const char* kHosts = R"TOML(
[[hosts]]
id = "nuc"
host = "10.255.0.9"
user = "ops"
key = "/k"
)TOML";

// A transport="none" host far from every wired address (no serve, not the memoryd
// endpoint) → its scrape path provably performs NO I/O (collector.cpp:1004-1018), which
// is what lets the started-Collector tests run offline.
BoardConfig io_free_cfg() {
  return load_ok(R"TOML(
[[hosts]]
id = "nuc"
host = "10.9.9.9"
transport = "none"
)TOML");
}

// Parsed-shape request (test_auth.cpp:50 pattern): method, path, optional auth header.
fleet::http::Request make_req(const std::string& method, const std::string& path,
                              const std::string& auth = "") {
  fleet::http::Request rq;
  rq.method = method;
  rq.path = path;
  rq.version = "HTTP/1.1";
  if (!auth.empty()) rq.headers.emplace_back("authorization", auth);
  return rq;
}

// The pinned 401 (wave-4a): fixed body, status, no WWW-Authenticate.
void check_401(const std::optional<fleet::http::Response>& out) {
  FLEET_CHECK(out.has_value());
  FLEET_CHECK_EQ(out->status, 401);
  FLEET_CHECK_EQ(out->body, std::string("{\"error\":\"unauthorized\"}"));
}

// A monotonic fake clock: the Collector's injected NowFn (test_collector pattern).
uint64_t fake_clock_step() {
  static std::atomic<uint64_t> t{1000};
  return t.fetch_add(1);
}

std::vector<OpSpec> sample_allowlist() {
  return {OpSpec{"fold", "nuc", "memoryctl fold --check", false},
          OpSpec{"restart-memoryd", "nuc", "systemctl --user restart memoryd", true}};
}

// Re-parse a body Json::dump() so shape asserts read the WIRE, not the C++ struct.
fleet::Json wire(const fleet::Json& j) {
  fleet::Json::ParseErr perr;
  const auto v = fleet::Json::parse(j.dump(), &perr);
  FLEET_CHECK(v.has_value());
  return *v;
}

std::string jstr(const fleet::Json& obj, const char* key) {
  const fleet::Json* v = obj.find(key);
  FLEET_CHECK(v != nullptr);
  FLEET_CHECK(v->is_string());
  return v->as_string();
}

}  // namespace

// ---- 1-16: the [[ops]] allowlist over the STRICT loader -------------------
// Malformed ops = refuse start (config law): load_board is the boot gate, every case
// below is a boot-time refusal, so the server never binds with a broken template.

FLEET_CASE(ops, section_parses) {
  const auto cfg = load_ok(std::string(kHosts) + R"TOML(
[[ops]]
name = "fold"
host = "nuc"
command = "memoryctl fold --check"
destructive = false

[[ops]]
name = "restart-memoryd"
host = "nuc"
command = "systemctl --user restart memoryd"
destructive = true
)TOML");
  FLEET_CHECK_EQ(cfg.ops.size(), 2u);
  FLEET_CHECK_EQ(cfg.ops[0].name, "fold");
  FLEET_CHECK_EQ(cfg.ops[0].host, "nuc");
  FLEET_CHECK_EQ(cfg.ops[0].command, "memoryctl fold --check");
  FLEET_CHECK(!cfg.ops[0].destructive);
  FLEET_CHECK(cfg.ops[1].destructive);
}

FLEET_CASE(ops, absent_ok) {
  // Absent is the pre-ops config: loads clean, empty allowlist, nothing else changes.
  const auto cfg = load_ok(kHosts);
  FLEET_CHECK(cfg.ops.empty());
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
}

FLEET_CASE(ops, empty_array_ok) {
  // `ops = []` is the empty allowlist spelled out — legal, identical to absent (amendment
  // 6's other half: the inert state is representable, and the descriptors never 500).
  const auto cfg = load_ok(std::string("ops = []\n") + kHosts);
  FLEET_CHECK(cfg.ops.empty());
}

FLEET_CASE(ops, unknown_key_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "fold"
host = "nuc"
command = "x"
colour = "blue"
)TOML",
               "unknown key");
}

FLEET_CASE(ops, dup_name_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "dup"
host = "nuc"
command = "a"

[[ops]]
name = "dup"
host = "nuc"
command = "b"
)TOML",
               "duplicate name");
}

FLEET_CASE(ops, missing_name_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
host = "nuc"
command = "a"
)TOML",
               "\"name\"");
}

FLEET_CASE(ops, missing_host_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
command = "x"
)TOML",
               "\"host\"");
}

FLEET_CASE(ops, missing_command_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
)TOML",
               "\"command\"");
}

FLEET_CASE(ops, destructive_wrong_type_fails) {
  // "yes" is not a bool and 1 is not a bool — never coerced (same law as every typed key).
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "x"
destructive = "yes"
)TOML",
               "destructive: expected a bool");
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "x"
destructive = 1
)TOML",
               "destructive: expected a bool");
}

FLEET_CASE(ops, host_not_in_hosts_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "ghost"
command = "x"
)TOML",
               "not a [[hosts]] id");
}

FLEET_CASE(ops, reserved_name_fails) {
  // The door against shadowing the built-in and the stubs, from BOTH sides.
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "rescan"
host = "nuc"
command = "x"
)TOML",
               "process-owned");
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "judge-window-open"
host = "nuc"
command = "x"
)TOML",
               "process-owned");
  FLEET_CHECK(fleet::ops::is_reserved("rescan"));
  FLEET_CHECK(fleet::ops::is_reserved("judge-window-open"));
  FLEET_CHECK(fleet::ops::is_reserved("judge-window-close"));
  FLEET_CHECK(!fleet::ops::is_reserved("fold"));
}

FLEET_CASE(ops, bad_name_shape_fails) {
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "Fold Now"
host = "nuc"
command = "x"
)TOML",
               "is not [a-z0-9]");
}

FLEET_CASE(ops, bad_template_fails) {
  // Amendment 2 (config half): the '{{' literal and every brace mistake are BOOT refusals.
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "memoryctl {{ fold"
)TOML",
               "empty placeholder");
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "fold --check {}"
)TOML",
               "empty placeholder");
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "fold {bad!}"
)TOML",
               "placeholder");
  load_fails(std::string(kHosts) + R"TOML(
[[ops]]
name = "a"
host = "nuc"
command = "fold --check }"
)TOML",
               "stray");
}

FLEET_CASE(ops, wrong_type_fails) {
  load_fails(std::string("ops = 5\n") + kHosts, "array of tables");
}

FLEET_CASE(ops, bad_toml_fails) {
  load_fails("[[ops\nname = \"oops\"", "invalid TOML");
}

FLEET_CASE(ops, strong_guarantee_ok) {
  // A config that fails at the ops section leaves an ALREADY-LOADED cfg untouched
  // (strong guarantee, config.hpp:44-46 — the boot keeps nothing half-swapped).
  BoardConfig cfg = load_ok(std::string(kHosts) + R"TOML(
[[ops]]
name = "keep"
host = "nuc"
command = "x"
)TOML");
  FLEET_CHECK_EQ(cfg.ops.size(), 1u);
  std::string err;
  const fleet::Result r = fleet::config::load_board(std::string(kHosts) + R"TOML(
[[ops]]
name = "ghost"
host = "nowhere"
command = "x"
)TOML",
                                                   cfg, err);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(cfg.ops.size(), 1u);
  FLEET_CHECK_EQ(cfg.ops[0].name, "keep");
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
}

// ---- 17-23: the POST body law --------------------------------------------

FLEET_CASE(ops, body_minimal_ok) {
  const auto p = fleet::ops::parse_body("{\"name\":\"fold\"}");
  FLEET_CHECK(p.outcome.ok());
  FLEET_CHECK_EQ(p.name, "fold");
  FLEET_CHECK(p.args.empty());
}

FLEET_CASE(ops, body_args_ok) {
  const auto p = fleet::ops::parse_body("{\"name\":\"go\",\"args\":{\"tag\":\"v1.2\",\"scope\":\"all\"}}");
  FLEET_CHECK(p.outcome.ok());
  FLEET_CHECK_EQ(p.args.size(), 2u);
  FLEET_CHECK_EQ(p.args[0].first, "tag");   // wire order preserved
  FLEET_CHECK_EQ(p.args[0].second, "v1.2");
  FLEET_CHECK_EQ(p.args[1].first, "scope");
}

FLEET_CASE(ops, body_wrong_json_types_fail) {
  // Amendment 7: valid JSON of the WRONG type — four refusals, never a crash, never a
  // silent empty name. "{}" misses the key; the rest are not objects at all.
  for (const char* body : {"{}", "[]", "\"string\"", "42"}) {
    const auto p = fleet::ops::parse_body(body);
    FLEET_CHECK(!p.outcome.ok());
    FLEET_CHECK(p.outcome.code == fleet::Code::BadArgs);
    FLEET_CHECK(!p.outcome.hint.empty());
  }
}

FLEET_CASE(ops, body_freeform_cmd_refused) {
  // The whole point of the surface: a request CANNOT smuggle a command. Only name+args.
  const auto p = fleet::ops::parse_body("{\"name\":\"fold\",\"cmd\":\"rm -rf /\"}");
  FLEET_CHECK(!p.outcome.ok());
  FLEET_CHECK(p.outcome.code == fleet::Code::BadArgs);
  FLEET_CHECK(p.outcome.message.find("cmd") != std::string::npos);
}

FLEET_CASE(ops, body_args_wrong_type_fails) {
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"a\",\"args\":{\"n\":5}}").outcome.ok());
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"a\",\"args\":[1]}").outcome.ok());
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"a\",\"args\":\"x\"}").outcome.ok());
}

FLEET_CASE(ops, body_name_shape_fails) {
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"FOLD\"}").outcome.ok());
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"\"}").outcome.ok());
  FLEET_CHECK(!fleet::ops::parse_body("{\"name\":\"-x\"}").outcome.ok());
}

FLEET_CASE(ops, body_empty_args_eq_absent) {
  // Amendment 1: "args":{} and no args at all are the SAME path (zero-length pairs).
  const auto a = fleet::ops::parse_body("{\"name\":\"fold\",\"args\":{}}");
  const auto b = fleet::ops::parse_body("{\"name\":\"fold\"}");
  FLEET_CHECK(a.outcome.ok());
  FLEET_CHECK(b.outcome.ok());
  FLEET_CHECK(a.args.empty());
  FLEET_CHECK(b.args.empty());
  FLEET_CHECK_EQ(a.name, b.name);
}

// ---- 24-31: the substitution law -----------------------------------------

FLEET_CASE(ops, render_multi_ok) {
  const auto s = fleet::ops::render("a {x} b {y} c", {{"y", "2"}, {"x", "1"}});
  FLEET_CHECK(s.outcome.ok());
  FLEET_CHECK_EQ(s.cmd, std::string("a 1 b 2 c"));
}

FLEET_CASE(ops, render_repeat_ok) {
  // A repeated {tag} renders the same gated value twice — which IS the point.
  const auto s = fleet::ops::render("{t}/{t}", {{"t", "x1"}});
  FLEET_CHECK(s.outcome.ok());
  FLEET_CHECK_EQ(s.cmd, std::string("x1/x1"));
}

FLEET_CASE(ops, render_no_placeholder_rejects_args) {
  // THE substitution law (brief): no placeholder = no args accepted.
  const auto s = fleet::ops::render("memoryctl fold --check", {{"anything", "x"}});
  FLEET_CHECK(!s.outcome.ok());
  FLEET_CHECK(s.outcome.code == fleet::Code::BadArgs);
  FLEET_CHECK(s.cmd.empty());  // nothing half-rendered ever exists
}

FLEET_CASE(ops, render_no_args_ok) {
  const auto s = fleet::ops::render("systemctl --user restart memoryd", {});
  FLEET_CHECK(s.outcome.ok());
  FLEET_CHECK_EQ(s.cmd, std::string("systemctl --user restart memoryd"));
}

FLEET_CASE(ops, render_missing_arg_names_key) {
  // Amendment 1+2: missing placeholder arg refuses, NAMES THE KEY, and — load-bearing —
  // the refusal has cmd EMPTY: a half-substituted command structurally cannot reach exec.
  const auto s = fleet::ops::render("fold {scope} --now", {});
  FLEET_CHECK(!s.outcome.ok());
  FLEET_CHECK(s.outcome.code == fleet::Code::BadArgs);
  FLEET_CHECK(s.outcome.message.find("scope") != std::string::npos);
  FLEET_CHECK(s.cmd.empty());
}

FLEET_CASE(ops, render_extra_arg_named) {
  // Amendment 1: an arg the template does not declare → BadArgs naming the arg.
  const auto s = fleet::ops::render("fold {scope}", {{"scope", "all"}, {"surprise", "x"}});
  FLEET_CHECK(!s.outcome.ok());
  FLEET_CHECK(s.outcome.message.find("surprise") != std::string::npos);
  FLEET_CHECK(s.cmd.empty());
}

FLEET_CASE(ops, render_unsafe_values_rejected) {
  // The charset gate, byte for byte. Message names the ARG, never echoes the VALUE
  // (amendment 1: values may carry paths or secrets — names are safe, values are not).
  const std::vector<std::string> bad = {
      "a b", "a$b", "a;b", "a|b", "a`b", "a\"b", "a'b", "a}b", "a{b", "a\\b", "a\nb",
      "", std::string(129, 'x')};
  for (const std::string& v : bad) {
    const auto s = fleet::ops::render("x {tag}", {{"tag", v}});
    FLEET_CHECK(!s.outcome.ok());
    FLEET_CHECK(s.outcome.code == fleet::Code::BadArgs);
    FLEET_CHECK(s.outcome.message.find("tag") != std::string::npos);
    FLEET_CHECK(s.cmd.empty());
  }
  const auto leak = fleet::ops::render("x {tag}", {{"tag", "p;SECRETVAL"}});
  FLEET_CHECK(!leak.outcome.ok());
  FLEET_CHECK(leak.outcome.message.find("SECRETVAL") == std::string::npos);  // no value echo
}

FLEET_CASE(ops, render_charset_ok) {
  const auto s = fleet::ops::render("x {tag}", {{"tag", "Aa9._/@:+-X"}});
  FLEET_CHECK(s.outcome.ok());
  FLEET_CHECK_EQ(s.cmd, std::string("x Aa9._/@:+-X"));
}

// ---- 32-34: classify + descriptors ----------------------------------------

FLEET_CASE(ops, classify_all_kinds) {
  auto allow = sample_allowlist();
  const auto live = fleet::ops::classify(allow, "fold");
  FLEET_CHECK(live.kind == fleet::ops::Kind::Live);
  FLEET_CHECK(live.entry != nullptr);
  FLEET_CHECK_EQ(live.entry->host, "nuc");
  FLEET_CHECK(fleet::ops::classify(allow, "judge-window-open").kind == fleet::ops::Kind::Stub);
  FLEET_CHECK(fleet::ops::classify(allow, "judge-window-close").kind == fleet::ops::Kind::Stub);
  FLEET_CHECK(fleet::ops::classify(allow, "rescan").kind == fleet::ops::Kind::Rescan);
  FLEET_CHECK(fleet::ops::classify(allow, "no-such-op").kind == fleet::ops::Kind::Unknown);
  // Defense in depth: even an allowlist that somehow held a reserved name (the loader
  // refuses it — reserved_name_fails above) could not shadow the built-in.
  auto rogue = {OpSpec{"rescan", "nuc", "x", false}};
  const auto d = fleet::ops::classify(std::vector<OpSpec>(rogue), "rescan");
  FLEET_CHECK(d.kind == fleet::ops::Kind::Rescan);
  FLEET_CHECK(d.entry == nullptr);
}

FLEET_CASE(ops, descriptors_absent_section) {
  // Amendment 6: ops section ABSENT (empty allowlist) → builtins only, 200-shape, never
  // a 500: this function has no error path to miss.
  const fleet::Json w = wire(fleet::ops::descriptors_body({}));
  const fleet::Json* ops = w.find("ops");
  FLEET_CHECK(ops != nullptr);
  FLEET_CHECK(ops->is_array());
  FLEET_CHECK_EQ(ops->size(), 3u);  // rescan + the two honest stubs
  const fleet::Json& r0 = ops->as_array()[0];
  FLEET_CHECK_EQ(jstr(r0, "name"), "rescan");
  FLEET_CHECK_EQ(jstr(r0, "host"), "");
  FLEET_CHECK_EQ(jstr(r0, "state"), "live");
  const fleet::Json& r1 = ops->as_array()[1];
  FLEET_CHECK_EQ(jstr(r1, "name"), "judge-window-open");
  FLEET_CHECK_EQ(jstr(r1, "state"), "stub");  // what grays the button
  FLEET_CHECK_EQ(jstr(ops->as_array()[2], "name"), "judge-window-close");
}

FLEET_CASE(ops, descriptors_live_plus_builtin) {
  const fleet::Json w = wire(fleet::ops::descriptors_body(sample_allowlist()));
  const fleet::Json& rows = *w.find("ops");
  FLEET_CHECK_EQ(rows.size(), 5u);  // fold, restart, then rescan + 2 stubs
  FLEET_CHECK_EQ(jstr(rows.as_array()[0], "name"), "fold");
  FLEET_CHECK_EQ(jstr(rows.as_array()[0], "state"), "live");
  const fleet::Json* dmg = rows.as_array()[1].find("destructive");
  FLEET_CHECK(dmg != nullptr);
  FLEET_CHECK(dmg->is_bool());
  FLEET_CHECK(dmg->as_bool());
}

// ---- 35-37: the honesty map (ops::finish — the route cannot lie past this) --

FLEET_CASE(ops, finish_ok_shape) {
  const auto o = fleet::ops::finish("fold", "nuc", fleet::Result::success());
  FLEET_CHECK_EQ(o.http_status, 200);
  FLEET_CHECK_EQ(o.row_status, "ok");
  FLEET_CHECK(o.row_code.empty());
  FLEET_CHECK_EQ(o.verb, "op-fold");
  FLEET_CHECK_EQ(o.row_host, "nuc");
  const fleet::Json w = wire(o.body);
  FLEET_CHECK_EQ(jstr(w, "status"), "ok");
  FLEET_CHECK_EQ(jstr(w, "op"), "fold");
  FLEET_CHECK_EQ(jstr(w, "host"), "nuc");
}

FLEET_CASE(ops, finish_fail_honest) {
  // Amendment 4: a dropped channel mid-flight answers with the HONEST code word and a
  // fail row — nothing is softened into ok, nothing is invented.
  const auto o = fleet::ops::finish(
      "fold", "nuc",
      fleet::Result::fail(fleet::Code::HostUnreachable, "no ready ssh channel for \"nuc\"",
                          "retry after the ladder re-dials"));
  FLEET_CHECK_EQ(o.http_status, 502);
  FLEET_CHECK_EQ(o.row_status, "fail");
  FLEET_CHECK_EQ(o.row_code, "HOST_UNREACHABLE");
  const fleet::Json w = wire(o.body);
  FLEET_CHECK_EQ(jstr(w, "status"), "fail");
  FLEET_CHECK_EQ(jstr(w, "code"), "HOST_UNREACHABLE");
  FLEET_CHECK(jstr(w, "hint").find("ladder") != std::string::npos);  // next step travels
  const auto q = fleet::ops::finish("fold", "nuc",
                                    fleet::Result::fail(fleet::Code::QueueFull, "full", "retry"));
  FLEET_CHECK_EQ(q.http_status, 503);
  FLEET_CHECK_EQ(q.row_code, "QUEUE_FULL");
}

FLEET_CASE(ops, status_map_all) {
  using fleet::Code;
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Ok), 200);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::AuthFailed), 401);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::BadArgs), 400);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::CapabilityUnavailable), 403);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::HostUnreachable), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::RemoteError), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::TransportSeveredRisk), 502);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Timeout), 504);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::QueueFull), 503);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::SessionGone), 503);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::Internal), 500);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::StoreRejected), 500);
  FLEET_CHECK_EQ(fleet::ops::status_for(Code::LintFail), 500);
}

// ---- 38-40: the ring rows (same seq law, same ring — proven, not asserted) --

FLEET_CASE(ops, ring_row_verb) {
  // Brief case: an executed op lands ONE row with verb op-<name> + host + dur_ms, on the
  // collector's OWN ring — caller-supplied seq is overwritten by the ring's law.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  fleet::collector::EventRow e;
  e.seq = 999;  // must be ignored: push owns seq
  e.status = "ok";
  e.host = "nuc";
  e.verb = "op-fold";
  e.dur_ms = 42;
  c.push_event(std::move(e));
  const auto rows = c.events_after(0);
  const fleet::collector::EventRow* found = nullptr;
  for (const auto& r : rows) {
    if (r.verb == "op-fold") {
      FLEET_CHECK(found == nullptr);  // exactly one
      found = &r;
    }
  }
  FLEET_CHECK(found != nullptr);
  FLEET_CHECK_EQ(found->host, "nuc");
  FLEET_CHECK_EQ(found->dur_ms, 42);
  FLEET_CHECK(found->status == "ok");
  FLEET_CHECK(found->seq != 999);  // the ring assigned it (contract A)
}

FLEET_CASE(ops, ring_concurrent_push) {
  // Amendment 3: two ops the same instant is the general case of N handler threads.
  // 4×25 push_event from 4 threads: every row present, seq unique, seq strictly
  // increasing in ring order — ring_mu_ + push-owns-seq hold under the race.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  std::vector<std::thread> ts;
  for (int t = 0; t < 4; ++t) {
    ts.emplace_back([&c, t] {
      for (int i = 0; i < 25; ++i) {
        fleet::collector::EventRow e;
        e.status = "ok";
        e.host = "nuc";
        e.verb = "op-t" + std::to_string(t) + "-" + std::to_string(i);
        c.push_event(std::move(e));
      }
    });
  }
  for (auto& th : ts) th.join();
  const auto rows = c.events_after(0);
  std::set<uint64_t> seqs;
  uint64_t prev = 0;
  int mine = 0;
  for (const auto& r : rows) {
    if (r.verb.compare(0, 4, "op-t") != 0) continue;  // op-t<N>-<i> rows only
    ++mine;
    FLEET_CHECK(seqs.insert(r.seq).second);  // unique
    if (mine > 1) FLEET_CHECK(r.seq > prev);  // ring order is seq order
    prev = r.seq;
  }
  FLEET_CHECK_EQ(mine, 100);
}

FLEET_CASE(ops, ring_row_survives_wrap) {
  // Amendment last: op rows survive the 500-cap. Push cap+20 op rows: the ring holds
  // exactly kCap, dropped() publishes the loss, seq stays monotone ACROSS the wrap, and
  // the newest op row — the one the operator just clicked — is always on the board.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  const int kFill = static_cast<int>(fleet::collector::kEventCap) + 20;
  for (int i = 0; i < kFill; ++i) {
    fleet::collector::EventRow e;
    e.status = "ok";
    e.verb = "op-fill-" + std::to_string(i);
    c.push_event(std::move(e));
  }
  const auto rows = c.events_after(0);
  FLEET_CHECK_EQ(rows.size(), fleet::collector::kEventCap);
  FLEET_CHECK(c.events_dropped() >= 20u);
  for (std::size_t i = 1; i < rows.size(); ++i) {
    FLEET_CHECK(rows[i].seq > rows[i - 1].seq);  // monotone across the boundary
  }
  FLEET_CHECK(rows.back().verb == "op-fill-" + std::to_string(kFill - 1));
}

// ---- 41-42: the rescan lifecycle (amendment 3b/5: both orders, no hang) ----

FLEET_CASE(ops, request_tick_before_start_false) {
  // Amendment 5(a): the startup race — a nudge BEFORE the loop exists answers honestly
  // "not queued" (false) the first time and every time; nothing hangs, nothing is lost
  // pretending to be queued. The op row then carries fail/CAPABILITY_UNAVAILABLE (route
  // law; finish maps it to 503).
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  FLEET_CHECK(!c.request_tick());
  FLEET_CHECK(!c.request_tick());  // idempotent refusal, still no hang
  FLEET_CHECK(!c.running());
}

FLEET_CASE(ops, request_tick_running_coalesced) {
  // Amendment 5(b) + 3: with the loop running (transport=none host → provably I/O-free
  // tick), two Rescans both answer "accepted" and coalesce into the single pending flag:
  // the loop consumes it post-tick, so the worst case is one extra pass, never two
  // queued rescans and never a stuck nudge. stop() then refuses new nudges.
  fleet::collector::Collector c(io_free_cfg(), &fake_clock_step);
  FLEET_CHECK(c.start().ok());
  FLEET_CHECK(c.running());
  FLEET_CHECK(c.request_tick());
  FLEET_CHECK(c.request_tick());  // coalesced: same flag, second accept is a no-op nudge
  c.stop();
  FLEET_CHECK(!c.running());
  FLEET_CHECK(!c.request_tick());  // a dying loop's flag died with it (stop clears it)
}

// ---- 43: auth gate — /api/op rides the SAME pre_hook, proven for this path --

FLEET_CASE(ops, auth_gate_op_path) {
  // Brief case auth-missing-401, for the ops path specifically: the gate is fleet::auth
  // and /api/op is a /api/ path — one gate for the whole surface, no second plumbing.
  FLEET_CHECK(fleet::auth::needs_token("/api/op"));
  const auto hook = fleet::auth::pre_hook("sekret");
  check_401(hook(make_req("POST", "/api/op")));          // missing credential
  check_401(hook(make_req("POST", "/api/op", "Bearer nope")));
  check_401(hook(make_req("GET", "/api/op")));           // descriptors gated too
  FLEET_CHECK(!hook(make_req("POST", "/api/op", "Bearer sekret")).has_value());
  FLEET_CHECK(!hook(make_req("GET", "/api/op", "Bearer sekret")).has_value());
}

// ---- 44: exec-path failure — honest code, no wedge (amendment 4) -----------

FLEET_CASE(ops, exec_stopped_honest_code) {
  // The collector stopped: request_exec answers SESSION_GONE immediately (it does NOT
  // hang and does NOT queue into the void), finish() maps it to 503 + a fail row — the
  // op's whole failure story is two pure calls and no wedged state.
  fleet::config::BoardConfig cfg = load_ok(kHosts);  // an ssh-shape host: policy allows
  fleet::collector::Collector c(cfg, &fake_clock_step);
  c.stop();  // idempotent on a never-started collector; sets the stop flag
  std::string out;
  const fleet::Result r = c.request_exec("nuc", "memoryctl fold --check", 0, out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::SessionGone);
  FLEET_CHECK(out.empty());
  const auto o = fleet::ops::finish("fold", "nuc", r);
  FLEET_CHECK_EQ(o.http_status, 503);
  FLEET_CHECK_EQ(o.row_status, "fail");
  FLEET_CHECK_EQ(o.row_code, "SESSION_GONE");
}
