// MODULE 1 — strict board-config loader. Parses ON TOP OF the fleet TOML subset
// (toml.hpp); it never re-parses TOML text itself. See config.hpp for the data model.
//
// toml.hpp surface used (exact signatures, re-checked line by line):
//   static std::optional<Toml> Toml::parse(std::string_view text, TomlErr* err = nullptr);  // toml.hpp:53
//   const TomlValue& Toml::root() const;                                                     // toml.hpp:54
//   const TomlValue* TomlValue::find(std::string_view key) const;  // table only; nullptr     // toml.hpp:41
//   const std::vector<std::pair<std::string, TomlValue>>& TomlValue::entries() const;        // toml.hpp:39
//   bool is_string/is_int/is_bool/is_array/is_table() const;                                 // toml.hpp:27-32
//   as_string() / as_int() -> int64_t / as_bool() / as_array()                               // toml.hpp:34-38
//   struct TomlErr { size_t line; size_t col; std::string message; };                        // toml.hpp:45-49
// INVARIANT: every as_*() accessor is assert-guarded (toml.hpp:34-38), so this file ALWAYS
// checks the kind with is_*() before calling as_*(); an unchecked as_*() on the wrong kind
// is UB in NDEBUG builds.
#include "core/config.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "core/toml.hpp"

namespace fleet::config {
namespace {

// True if `key` is one of `allowed`. Serves the strict unknown-key rule.
bool key_allowed(const std::string& key, std::initializer_list<const char*> allowed) {
  for (const char* a : allowed) {
    if (key == a) return true;
  }
  return false;
}

// Display name for a host entry in error messages: index always, id when already known.
std::string host_label(std::size_t index, const std::string& id) {
  std::string s = "hosts[" + std::to_string(index) + "]";
  if (!id.empty()) s += " (id \"" + id + "\")";
  return s;
}

// Reject any key of `table` that is not in `allowed` (strict schema). Caller owns the prefix.
bool no_unknown_keys(const TomlValue& table, std::initializer_list<const char*> allowed,
                     std::string& why) {
  for (const auto& kv : table.entries()) {
    if (!key_allowed(kv.first, allowed)) {
      why = "unknown key \"" + kv.first + "\"";
      return false;
    }
  }
  return true;
}

// Type-checked string reader. Missing key is NOT an error here (defaults / required checks
// belong to the caller); present-but-wrong-type is.
bool read_str(const TomlValue& table, const char* key, std::string& dst, std::string& why) {
  const TomlValue* v = table.find(key);
  if (v == nullptr) return true;
  if (!v->is_string()) {
    why = std::string(key) + ": expected a string";
    return false;
  }
  dst = v->as_string();
  return true;
}

// Type-checked int64 reader; range/width validation is the caller's job before narrowing.
bool read_int(const TomlValue& table, const char* key, std::int64_t& dst, std::string& why) {
  const TomlValue* v = table.find(key);
  if (v == nullptr) return true;
  if (!v->is_int()) {
    why = std::string(key) + ": expected an integer";
    return false;
  }
  dst = v->as_int();
  return true;
}

// Type-checked bool reader.
bool read_bool(const TomlValue& table, const char* key, bool& dst, std::string& why) {
  const TomlValue* v = table.find(key);
  if (v == nullptr) return true;
  if (!v->is_bool()) {
    why = std::string(key) + ": expected a bool (true/false)";
    return false;
  }
  dst = v->as_bool();
  return true;
}

// Port must land in 1..65535; tested on the int64 value so the cast can never wrap.
bool port_in_range(std::int64_t p) { return p >= 1 && p <= 65535; }

// Validate one [[hosts]] element into `hc`. `taken` holds ids accepted so far (uniqueness).
Result parse_host(const TomlValue& ht, std::size_t index, const std::vector<HostCfg>& taken,
                  HostCfg& hc, std::string& human_err) {
  auto fail = [&human_err, index](const std::string& id, const std::string& problem,
                                  const std::string& hint) {
    human_err = host_label(index, id) + ": " + problem;
    return Result::fail(Code::BadArgs, human_err, hint);
  };

  if (!ht.is_table()) {
    return fail("", "expected a table (a [[hosts]] block)",
                "Each [[hosts]] element must be a table of key = value lines.");
  }

  std::string bad;
  if (!no_unknown_keys(ht, {"id", "name", "role", "os", "host", "user", "key", "transport",
                            "gpu", "serve"},
                       bad)) {
    return fail("", bad,
                "Remove the key or fix its spelling; known keys are id, name, role, os, host, "
                "user, key, transport, gpu, serve.");
  }

  std::string why;
  if (!read_str(ht, "id", hc.id, why) || !read_str(ht, "name", hc.name, why) ||
      !read_str(ht, "role", hc.role, why) || !read_str(ht, "os", hc.os, why) ||
      !read_str(ht, "host", hc.host, why) || !read_str(ht, "user", hc.user, why) ||
      !read_str(ht, "key", hc.key, why) || !read_str(ht, "transport", hc.transport, why) ||
      !read_bool(ht, "gpu", hc.gpu, why)) {
    return fail(hc.id, why, "Check that key's value type against the board schema.");
  }

  if (hc.id.empty()) {
    return fail("", "missing required key \"id\"",
                "Give every host a non-empty, unique id — it is the board's join key.");
  }

  if (hc.name.empty()) hc.name = hc.id;  // name defaults to id

  if (hc.os.empty()) hc.os = "linux";  // os default
  if (hc.os != "linux" && hc.os != "windows") {
    return fail(hc.id, "os \"" + hc.os + "\" is not \"linux\" or \"windows\"",
                "Set os to \"linux\" or \"windows\" (lower case).");
  }

  if (hc.transport.empty()) hc.transport = "ssh";  // transport default
  if (hc.transport != "ssh" && hc.transport != "none") {
    return fail(hc.id, "transport \"" + hc.transport + "\" is not \"ssh\" or \"none\"",
                "Set transport to \"ssh\" (remote) or \"none\" (no ssh coords needed).");
  }

  // ssh coords: required non-empty unless transport == "none".
  if (hc.transport != "none") {
    struct Need {
      const char* key;
      const std::string& val;
    };
    for (const Need n : {Need{"host", hc.host}, Need{"user", hc.user}, Need{"key", hc.key}}) {
      if (n.val.empty()) {
        return fail(hc.id, std::string("missing required key \"") + n.key +
                               "\" (needed when transport = \"ssh\")",
                    "Add " + std::string(n.key) + " = \"...\" to this host, or set transport = \"none\".");
      }
    }
  }

  // serve: an int port OR a table with keys port and url. Any form present ⇒ has_serve = true.
  // An empty url stays empty — the loader never synthesizes an url (config.hpp).
  if (const TomlValue* sv = ht.find("serve"); sv != nullptr) {
    hc.has_serve = true;
    if (sv->is_int()) {
      const std::int64_t p = sv->as_int();
      if (!port_in_range(p)) {
        return fail(hc.id, "serve port " + std::to_string(p) + " is outside 1..65535",
                    "Use a TCP port in 1..65535.");
      }
      hc.serve.port = static_cast<int>(p);
    } else if (sv->is_table()) {
      if (!no_unknown_keys(*sv, {"port", "url"}, bad)) {
        return fail(hc.id, "serve: " + bad, "The serve table accepts only port and url.");
      }
      std::int64_t p = hc.serve.port;  // absent port keeps the ServeSpec default (8080)
      std::string url;
      if (!read_int(*sv, "port", p, why) || !read_str(*sv, "url", url, why)) {
        return fail(hc.id, "serve: " + why, "serve.port must be an integer, serve.url a string.");
      }
      if (!port_in_range(p)) {
        return fail(hc.id, "serve.port " + std::to_string(p) + " is outside 1..65535",
                    "Use a TCP port in 1..65535.");
      }
      hc.serve.port = static_cast<int>(p);
      hc.serve.url = url;
    } else {
      return fail(hc.id, "serve must be a port number or dotted keys serve.port / serve.url",
                  "Write serve = 8080, or dotted keys serve.port = 8080 and serve.url = \"http://...\" inside this [[hosts]] block.");
    }
  }

  for (const HostCfg& prev : taken) {
    if (prev.id == hc.id) {
      return fail(hc.id, "duplicate id \"" + hc.id + "\"",
                  "Host ids must be unique — they key the board; rename one of the two entries.");
    }
  }
  return Result::success();
}

// ---- [[ops]]: the named-operation allowlist (P12/A1; rules live in core/ops.hpp) ----
// Entry law, strict in the same style as parse_host: known keys only; name required,
// well-shaped, unique, and NEVER a process-owned reserved name (a config that could
// declare "rescan" could shadow the built-in — that door stays shut); host required and
// must name a [[hosts]] id (ops on a host the board does not know are config rot);
// command required, non-empty, placeholder-shape valid (ops::template_ok); destructive
// is a bool, default false — the loader never infers destructiveness from the text.
Result parse_op(const TomlValue& ot, std::size_t index, const std::vector<HostCfg>& hosts,
                const std::vector<ops::OpSpec>& taken, ops::OpSpec& spec,
                std::string& human_err) {
  auto label = [&spec, index]() {
    std::string s = "ops[" + std::to_string(index) + "]";
    if (!spec.name.empty()) s += " (name \"" + spec.name + "\")";
    return s;
  };
  auto fail = [&human_err, &label](const std::string& problem, const std::string& hint) {
    human_err = label() + ": " + problem;
    return Result::fail(Code::BadArgs, human_err, hint);
  };

  if (!ot.is_table()) {
    return fail("expected a table (a [[ops]] block)",
                "Each [[ops]] element must be a table with name, host, command, destructive.");
  }

  std::string bad;
  if (!no_unknown_keys(ot, {"name", "host", "command", "destructive"}, bad)) {
    return fail(bad,
                "Remove the key or fix its spelling; known keys are name, host, command, "
                "destructive.");
  }

  std::string why;
  if (!read_str(ot, "name", spec.name, why) || !read_str(ot, "host", spec.host, why) ||
      !read_str(ot, "command", spec.command, why) ||
      !read_bool(ot, "destructive", spec.destructive, why)) {
    return fail(why, "Check that key's value type against the ops schema.");
  }

  if (spec.name.empty()) {
    return fail("missing required key \"name\"",
                "Give every op a non-empty, unique name — it is what the board sends.");
  }
  if (!ops::name_ok(spec.name)) {
    return fail("name \"" + spec.name + "\" is not [a-z0-9][a-z0-9._-]{0,63}",
                "Use lower-case letters, digits, dot, underscore and dash; start with a "
                "letter or digit.");
  }
  if (ops::is_reserved(spec.name)) {
    return fail("name \"" + spec.name + "\" is process-owned",
                "rescan and the judge-window stub names belong to the process; an allowlist "
                "entry cannot declare them.");
  }
  for (const ops::OpSpec& prev : taken) {
    if (prev.name == spec.name) {
      return fail("duplicate name \"" + spec.name + "\"",
                  "Op names must be unique — they key the allowlist; rename one of the two.");
    }
  }

  if (spec.host.empty()) {
    return fail("missing required key \"host\"",
                "Name the host id (a [[hosts]] id) this op runs on.");
  }
  bool host_known = false;
  for (const HostCfg& hc : hosts) {
    if (hc.id == spec.host) {
      host_known = true;
      break;
    }
  }
  if (!host_known) {
    return fail("host \"" + spec.host + "\" is not a [[hosts]] id",
                "Every op names a host the board has; add the host or fix the id.");
  }

  if (spec.command.empty()) {
    return fail("missing required key \"command\"",
                "The command is the fixed template this op runs; placeholders are the "
                "optional {name} slots inside it.");
  }
  if (!ops::template_ok(spec.command, why)) {
    return fail(why, "Braces may only wrap a whole placeholder: {name} with a name from "
                     "[a-z0-9._-]{1,64}.");
  }
  return Result::success();
}

}  // namespace

Result load_board(const std::string& toml_text, BoardConfig& out, std::string& human_err) {
  human_err.clear();

  // Single refusal funnel: message == human_err, always with an actionable hint
  // (honesty contract, honesty.hpp:26-38).
  auto fail = [&human_err](const std::string& what, const std::string& hint) {
    human_err = what;
    return Result::fail(Code::BadArgs, what, hint);
  };

  TomlErr perr;
  const auto doc = Toml::parse(toml_text, &perr);
  if (!doc.has_value()) {
    return fail("config: invalid TOML at line " + std::to_string(perr.line) + ", col " +
                    std::to_string(perr.col) + ": " + perr.message,
                "Fix the TOML syntax and reload the board file.");
  }

  const TomlValue& root = doc->root();
  if (!root.is_table()) {
    return fail("config: top level is not a table",
                "A board file is a TOML document of tables ([[hosts]] and optionally [meta]).");
  }

  std::string bad;
  if (!no_unknown_keys(root, {"hosts", "meta", "ops", "memory"}, bad)) {
    return fail("config: " + bad,
                "Only [[hosts]], [[ops]], [meta] and [memory] are recognized at the top level.");
  }

  // Built locally so `out` is written only when the whole document validated.
  BoardConfig cfg;

  // ---- hosts: [[hosts]] array-of-tables — required, non-empty -------------
  const TomlValue* hosts = root.find("hosts");
  if (hosts == nullptr) {
    return fail("config: missing [[hosts]]: the board needs at least one host",
                "Add at least one [[hosts]] block with id, host, user and key (or transport = \"none\").");
  }
  if (!hosts->is_array()) {
    return fail("config: hosts: must be an array of tables ([[hosts]])",
                "Write one [[hosts]] block per host instead of assigning a value to hosts.");
  }
  const std::vector<TomlValue>& arr = hosts->as_array();
  if (arr.empty()) {
    return fail("config: hosts: empty, the board needs at least one host",
                "Add at least one [[hosts]] block with id, host, user and key (or transport = \"none\").");
  }
  for (std::size_t i = 0; i < arr.size(); ++i) {
    HostCfg hc;  // transport "ssh", serve absent, gpu false
    if (Result r = parse_host(arr[i], i, cfg.hosts, hc, human_err); !r.ok()) return r;
    cfg.hosts.push_back(std::move(hc));
  }

  // ---- ops: optional [[ops]] array-of-tables (P12/A1 named operations) -----
  // Parsed AFTER hosts so an entry can be cross-checked against the real host table.
  // Absent or empty = the allowlist is empty: no config-declared op can run (the process
  // built-ins and the 501 stubs still answer — core/ops.hpp::classify).
  if (const TomlValue* ov = root.find("ops"); ov != nullptr) {
    if (!ov->is_array()) {
      return fail("config: ops: must be an array of tables ([[ops]])",
                  "Write one [[ops]] block per named op instead of assigning a value to ops.");
    }
    const std::vector<TomlValue>& oarr = ov->as_array();
    for (std::size_t i = 0; i < oarr.size(); ++i) {
      ops::OpSpec spec;  // destructive false unless the entry says otherwise
      if (Result r = parse_op(oarr[i], i, cfg.hosts, cfg.ops, spec, human_err); !r.ok()) return r;
      cfg.ops.push_back(std::move(spec));
    }
  }

  // ---- meta: optional table ----------------------------------------------
  if (const TomlValue* mt = root.find("meta"); mt != nullptr) {
    if (!mt->is_table()) {
      return fail("config: meta: expected a table ([meta])",
                  "Write a [meta] section; interval_s and token_file are the only keys it accepts.");
    }
    if (!no_unknown_keys(*mt, {"interval_s", "token_file"}, bad)) {
      return fail("config: meta: " + bad,
                  "Only interval_s and token_file are recognized inside [meta].");
    }
    std::string why;
    std::int64_t iv = cfg.meta.interval_s;
    if (!read_int(*mt, "interval_s", iv, why)) {
      return fail("config: meta: " + why, "meta.interval_s must be an integer number of seconds.");
    }
    if (iv < 1) {
      return fail("config: meta: interval_s " + std::to_string(iv) + " must be >= 1",
                  "Set interval_s to a positive number of seconds (default 2).");
    }
    if (iv > std::numeric_limits<int>::max()) {
      return fail("config: meta: interval_s " + std::to_string(iv) + " is too large",
                  "Keep interval_s within a 32-bit integer range.");
    }
    // token_file: optional string path (wave-4a). Absent = empty = no token; present-but-
    // not-a-string is a refusal in the same host-scoped style as every other typed key
    // ("config: meta: token_file: expected a string"). No existence check here: the loader
    // does no I/O (config.hpp:3-4), the caller stats the file and refuses to start without it.
    std::string token_file = cfg.meta.token_file;
    if (!read_str(*mt, "token_file", token_file, why)) {
      return fail("config: meta: " + why,
                  "meta.token_file must be a string path, e.g. token_file = \"/etc/fleet/token\".");
    }
    cfg.meta.token_file = std::move(token_file);
    cfg.meta.interval_s = static_cast<int>(iv);
  }

  // ---- memory: optional [memory] table (P14-3 control→memoryd hop) ----------
  // Same strict style as every other block. host/port name the LAN endpoint;
  // token_file is a PATH per the landed secret law — the same 0600 file memoryd
  // reads (its config/memoryd.toml token_file), never the token's bytes, and the
  // loader does NO I/O: auth::load_token stats and validates it at startup
  // (control_server main 1c), exactly as it does for meta.token_file.
  if (const TomlValue* mm = root.find("memory"); mm != nullptr) {
    if (!mm->is_table()) {
      return fail("config: memory: expected a table ([memory])",
                  "Write a [memory] section; host, port and token_file are the only keys it accepts.");
    }
    if (!no_unknown_keys(*mm, {"host", "port", "token_file"}, bad)) {
      return fail("config: memory: " + bad,
                  "Only host, port and token_file are recognized inside [memory].");
    }
    std::string why;
    std::int64_t pt = cfg.memory.port;
    if (!read_int(*mm, "port", pt, why)) {
      return fail("config: memory: " + why,
                  "memory.port must be an integer TCP port (the memoryd default is 9121).");
    }
    if (!port_in_range(pt)) {
      return fail("config: memory: memory.port " + std::to_string(pt) + " is outside 1..65535",
                  "Use a TCP port in 1..65535.");
    }
    std::string mhost = cfg.memory.host;
    if (!read_str(*mm, "host", mhost, why)) {
      return fail("config: memory: " + why,
                  "memory.host must be a string endpoint, e.g. host = \"127.0.0.1\".");
    }
    if (mhost.empty()) {
      return fail("config: memory: host: empty — omit the key to keep the default 127.0.0.1",
                  "Give memory.host a non-empty LAN endpoint, or remove the key.");
    }
    // token_file: optional string path; empty = the hop carries no credential
    // (announced at startup, not assumed). No existence check here — same no-I/O
    // law as meta.token_file (config.cpp:388-391): the caller stats the file.
    std::string mtok = cfg.memory.token_file;
    if (!read_str(*mm, "token_file", mtok, why)) {
      return fail("config: memory: " + why,
                  "memory.token_file must be a string path or omitted, e.g. token_file = "
                  "\"/home/yonneh/.config/fleet/memoryd.token\".");
    }
    cfg.memory.port = static_cast<int>(pt);
    cfg.memory.host = std::move(mhost);
    cfg.memory.token_file = std::move(mtok);
    cfg.memory.configured = true;  // the table was WRITTEN: an explicit endpoint, not a default
  }

  out = std::move(cfg);
  return Result::success();
}

}  // namespace fleet::config
