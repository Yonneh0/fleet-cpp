// MODULE 1 tests — offline, pure string -> struct. No files, no sockets, no ssh.
// Harness: FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ (test.hpp:35-58).
//
// NOTE on FLEET_CHECK_EQ: it streams both operands on failure (test.hpp:55-56), so it is
// only used where an `operator<<` exists (std::string, unsigned). `Code` is a SCOPED enum
// (honesty.hpp:7) with no stream overload, so code checks use FLEET_CHECK(r.code == ...).
#include <string>

#include "core/config.hpp"
#include "core/test.hpp"

namespace {

// Load `toml` expecting success; returns the parsed board (fails the case otherwise).
fleet::config::BoardConfig load_ok(const std::string& toml) {
  fleet::config::BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(err.empty());
  return cfg;
}

// Load `toml` expecting a BadArgs refusal that mentions `needle` in human_err.
void load_fails(const std::string& toml, const std::string& needle) {
  fleet::config::BoardConfig cfg;
  std::string err;
  const fleet::Result r = fleet::config::load_board(toml, cfg, err);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::BadArgs);
  FLEET_CHECK(!r.hint.empty());  // honesty: every refusal ships a next step
  FLEET_CHECK(err.find(needle) != std::string::npos);
  FLEET_CHECK(cfg.hosts.empty());  // strong guarantee: out untouched on failure
}

}  // namespace

FLEET_CASE(config, minimal_one_host) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/home/ops/.ssh/id_ed25519"
)TOML");
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
  FLEET_CHECK_EQ(cfg.hosts[0].id, "edge-1");
  FLEET_CHECK_EQ(cfg.hosts[0].host, "10.0.0.5");
}

FLEET_CASE(config, defaults_filled) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
)TOML");
  const auto& h = cfg.hosts[0];
  FLEET_CHECK_EQ(h.name, h.id);   // name defaults to id
  FLEET_CHECK_EQ(h.os, "linux");  // os default
  FLEET_CHECK_EQ(h.transport, "ssh");
  FLEET_CHECK_EQ(h.role, "");
  FLEET_CHECK(!h.gpu);
  FLEET_CHECK(!h.has_serve);
  FLEET_CHECK_EQ(cfg.meta.interval_s, 2);  // meta default when [meta] absent
}

FLEET_CASE(config, duplicate_id_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "dup"
host = "a"
user = "u"
key = "k"

[[hosts]]
id = "dup"
host = "b"
user = "u"
key = "k"
)TOML",
             "duplicate id");
}

FLEET_CASE(config, missing_id_fails) {
  load_fails(R"TOML(
[[hosts]]
host = "10.0.0.5"
user = "ops"
key = "/k"
)TOML",
             "\"id\"");
}

FLEET_CASE(config, bad_os_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
os = "plan9"
)TOML",
             "os");
}

FLEET_CASE(config, bad_port_zero_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
serve = 0
)TOML",
             "1..65535");
}

FLEET_CASE(config, bad_port_too_big_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
serve = 65536
)TOML",
             "1..65535");
}

FLEET_CASE(config, transport_none_skips_ssh_fields) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "local"
transport = "none"
)TOML");
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
  FLEET_CHECK_EQ(cfg.hosts[0].transport, "none");
  FLEET_CHECK(cfg.hosts[0].host.empty());
  FLEET_CHECK(cfg.hosts[0].user.empty());
  FLEET_CHECK(cfg.hosts[0].key.empty());
}

FLEET_CASE(config, serve_table_url_kept) {
  // Dotted keys, NOT [hosts.serve]: a section header resolves from the root, and descending
  // into the `hosts` array is refused ("cannot extend non-table key") by the parser.
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
serve.port = 9001
serve.url = "http://10.0.0.5:9001/"
)TOML");
  FLEET_CHECK(cfg.hosts[0].has_serve);
  FLEET_CHECK_EQ(cfg.hosts[0].serve.port, 9001);
  FLEET_CHECK_EQ(cfg.hosts[0].serve.url, "http://10.0.0.5:9001/");
}

FLEET_CASE(config, serve_port_only_leaves_url_empty) {
  // The loader must NOT synthesize an url (config.hpp): empty in, empty out.
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
serve = 8443
)TOML");
  FLEET_CHECK(cfg.hosts[0].has_serve);
  FLEET_CHECK_EQ(cfg.hosts[0].serve.port, 8443);
  FLEET_CHECK(cfg.hosts[0].serve.url.empty());
}

FLEET_CASE(config, serve_bad_type_fails) {
  // serve is int-or-table only; a bool is a refusal, not a silent "no serve".
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
serve = false
)TOML",
             "serve");
}

FLEET_CASE(config, unknown_key_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
colour = "blue"
)TOML",
             "unknown key");
}

FLEET_CASE(config, no_hosts_fails) {
  // hosts is REQUIRED and non-empty (lead decision): absent -> refusal, zero entries -> refusal.
  load_fails(R"TOML(
[meta]
interval_s = 3
)TOML",
             "at least one host");
  load_fails(R"TOML(
hosts = []
)TOML",
             "at least one host");
}

FLEET_CASE(config, meta_interval_zero_fails) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
interval_s = 0
)TOML",
             "interval_s");
}

FLEET_CASE(config, meta_interval_ok) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
interval_s = 7
)TOML");
  FLEET_CHECK_EQ(cfg.meta.interval_s, 7);
  FLEET_CHECK_EQ(cfg.hosts.size(), 1u);
}

FLEET_CASE(config, two_hosts_two_entries) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "a"
host = "10.0.0.1"
user = "ops"
key = "/k"
gpu = true

[[hosts]]
id = "b"
name = "second"
transport = "none"
os = "windows"
)TOML");
  FLEET_CHECK_EQ(cfg.hosts.size(), 2u);
  FLEET_CHECK(cfg.hosts[0].gpu);
  FLEET_CHECK_EQ(cfg.hosts[0].name, "a");
  FLEET_CHECK_EQ(cfg.hosts[1].id, "b");
  FLEET_CHECK_EQ(cfg.hosts[1].name, "second");
  FLEET_CHECK_EQ(cfg.hosts[1].os, "windows");
  FLEET_CHECK(!cfg.hosts[1].gpu);
}

FLEET_CASE(config, hosts_wrong_type_fails) {
  // `hosts = "x"` is valid TOML but not an array of tables -> BadArgs (never coerced).
  load_fails(R"TOML(
hosts = "x"
)TOML",
             "array of tables");
}

FLEET_CASE(config, bad_toml_fails) {
  load_fails("[[hosts\nid = \"oops\"", "invalid TOML");
}

// ---- wave-4a: [meta] token_file (optional Bearer-token path) ----------------

FLEET_CASE(config, meta_token_file_present) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
interval_s = 5
token_file = "/etc/fleet/token"
)TOML");
  FLEET_CHECK_EQ(cfg.meta.interval_s, 5);  // the two meta keys coexist
  const std::string tf = cfg.meta.token_file;  // local first: no operand inside a temporary
  FLEET_CHECK_EQ(tf, std::string("/etc/fleet/token"));
}

FLEET_CASE(config, meta_token_file_absent_stays_empty) {
  // Absent is legal and means "no token". Three shapes: no [meta] at all, [meta] with only
  // interval_s, and the explicit empty string. All three land on an empty path; the loader
  // NEVER stats or opens the path (config.hpp:3-4), so an unwritable path loads fine too.
  const auto no_meta = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
)TOML");
  FLEET_CHECK(no_meta.meta.token_file.empty());

  const auto meta_without = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
interval_s = 3
)TOML");
  FLEET_CHECK(meta_without.meta.token_file.empty());
  FLEET_CHECK_EQ(meta_without.meta.interval_s, 3);

  const auto empty_str = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
token_file = ""
)TOML");
  FLEET_CHECK(empty_str.meta.token_file.empty());
}

FLEET_CASE(config, meta_token_file_bad_type_fails) {
  // Wrong types are refusals, never coerced to a path. The message carries the
  // host-scoped-style scope: "config: meta: token_file: expected a string".
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
token_file = 123
)TOML",
             "token_file: expected a string");
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[meta]
token_file = true
)TOML",
             "config: meta:");
}

// ---- [studio] (phase C mount pack): Option A keys, strict like every other table ----

FLEET_CASE(config, studio_section_parses) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[studio]
data_root = "/home/ops/studio"
engine_lib = "/opt/fleet/libiea.so"
)TOML");
  FLEET_CHECK(cfg.studio.configured);
  FLEET_CHECK_EQ(cfg.studio.data_root, "/home/ops/studio");
  FLEET_CHECK_EQ(cfg.studio.engine_lib, "/opt/fleet/libiea.so");
}

FLEET_CASE(config, studio_engine_lib_optional) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[studio]
data_root = "/home/ops/studio"
)TOML");
  FLEET_CHECK(cfg.studio.configured);
  FLEET_CHECK_EQ(cfg.studio.data_root, "/home/ops/studio");
  FLEET_CHECK(cfg.studio.engine_lib.empty());  // no engine: a REPORTED state, not an error
}

FLEET_CASE(config, studio_absent_is_unconfigured) {
  const auto cfg = load_ok(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"
)TOML");
  FLEET_CHECK(!cfg.studio.configured);  // absent table: doors unregistered, announced at boot
  FLEET_CHECK(cfg.studio.data_root.empty());
}

FLEET_CASE(config, studio_without_data_root_refuses) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[studio]
engine_lib = "/opt/fleet/libiea.so"
)TOML",
             "data_root");  // every studio path derives from it; a table without it names nothing
}

FLEET_CASE(config, studio_empty_data_root_refuses) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[studio]
data_root = ""
)TOML",
             "data_root");
}

FLEET_CASE(config, studio_unknown_key_refuses) {
  load_fails(R"TOML(
[[hosts]]
id = "edge-1"
host = "10.0.0.5"
user = "ops"
key = "/k"

[studio]
data_root = "/home/ops/studio"
weights_dir = "/somewhere/else"
)TOML",
             "weights_dir");  // Option A: dirs DERIVE from data_root; no second knob exists
}

