// MODULE — fleet ops implementation. See ops.hpp for the law; every refusal here is the
// law answering, in the honesty shape (message + hint, honesty.hpp:26-27). No I/O.
#include "core/ops.hpp"

#include <cstddef>
#include <utility>

namespace fleet::ops {
namespace {

// The two honest 501 stubs. Declared here ONCE: the page learns them from the descriptor
// list, so the gray button and the 501 can never disagree (one source, drift law §7).
constexpr const char* kStubs[] = {"judge-window-open", "judge-window-close"};

// Built-ins are process-owned — see is_reserved().
bool in_reserved(const std::string& name) {
  if (name == kRescanName) return true;
  for (const char* s : kStubs) {
    if (name == s) return true;
  }
  return false;
}

bool is_lower_digit(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// name_ok body: [a-z0-9][a-z0-9._-]{0,63}.
bool name_shape(const std::string& name) {
  if (name.empty() || name.size() > 64) return false;
  if (!is_lower_digit(name[0])) return false;
  for (std::size_t i = 1; i < name.size(); ++i) {
    const char c = name[i];
    if (is_lower_digit(c) || c == '.' || c == '_' || c == '-') continue;
    return false;
  }
  return true;
}

bool is_placeholder_char(char c) {
  return is_lower_digit(c) || c == '.' || c == '_' || c == '-';
}

// Substitution-value gate. A value reaches a remote shell inside a fixed template; no
// escaping is attempted, so the allowed set is what needs none:
// [A-Za-z0-9._/@:+-], non-empty, bounded. Anything else (space, quote, $, ;, |, braces,
// backslash, control bytes) is a refusal that names nothing beyond the key.
bool value_ok(const std::string& v) {
  if (v.empty() || v.size() > kMaxArgValueBytes) return false;
  for (const char c : v) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) continue;
    if (c == '.' || c == '_' || c == '/' || c == '@' || c == ':' || c == '+' || c == '-') continue;
    return false;
  }
  return true;
}

// One template pass: validate braces + collect placeholder names in order (dupes kept —
// a repeated {tag} renders the same value twice, which IS the point).
// `ph` receives the ordered names; `bad` names the offending construct.
bool scan_template(const std::string& t, std::vector<std::string>& ph, std::string& bad) {
  if (t.empty() || t.size() > kMaxCommandBytes) {
    bad = t.empty() ? "command is empty" : "command exceeds the length cap";
    return false;
  }
  const std::size_t n = t.size();
  for (std::size_t i = 0; i < n; ++i) {
    const char c = t[i];
    if (c == '}') {
      bad = "stray '}' in command template";
      return false;
    }
    if (c != '{') continue;
    std::size_t j = i + 1;
    while (j < n && is_placeholder_char(t[j])) ++j;
    if (j >= n) {
      bad = "unterminated '{' in command template";
      return false;
    }
    if (j == i + 1) {  // name region empty: {{ reads as an empty-name opener
      bad = "empty placeholder '{}' in command template";
      return false;
    }
    if (t[j] != '}') {  // bad byte inside the name region — name what IS there
      bad = "malformed placeholder in command template";
      return false;
    }
    if (j - i - 1 > 64) {
      bad = "placeholder name too long in command template";
      return false;
    }
    ph.emplace_back(t.substr(i + 1, j - i - 1));
    i = j;
  }
  return true;
}

// Ordered-members reader for JSON objects (members() preserves parse order).
bool read_args_object(const Json& obj, std::vector<std::pair<std::string, std::string>>& out,
                      std::string& why) {
  for (const Json::Pair& m : obj.members()) {
    if (out.size() >= kMaxArgs) {
      why = "args: too many (cap " + std::to_string(kMaxArgs) + ")";
      return false;
    }
    if (!m.value.is_string()) {
      why = "args." + m.key + ": expected a string";
      return false;
    }
    out.emplace_back(m.key, m.value.as_string());
  }
  return true;
}

}  // namespace

bool is_stub(const std::string& name) {
  for (const char* s : kStubs) {
    if (name == s) return true;
  }
  return false;
}

const char* stub_hint() { return "backend P10"; }

bool is_reserved(const std::string& name) { return in_reserved(name); }

bool name_ok(const std::string& name) { return name_shape(name); }

const char* kind_word(Kind k) {
  switch (k) {
    case Kind::Live:    return "live";
    case Kind::Stub:    return "stub";
    case Kind::Rescan:  return "builtin";
    case Kind::Unknown: return "unknown";
  }
  return "unknown";
}

Decision classify(const std::vector<OpSpec>& allowlist, const std::string& name) {
  Decision d;
  if (name == kRescanName) {
    d.kind = Kind::Rescan;
    return d;
  }
  if (is_stub(name)) {
    d.kind = Kind::Stub;
    return d;
  }
  for (const OpSpec& e : allowlist) {
    if (e.name == name) {
      d.kind = Kind::Live;
      d.entry = &e;
      return d;
    }
  }
  d.kind = Kind::Unknown;
  return d;
}

bool template_ok(const std::string& command, std::string& why) {
  std::vector<std::string> ph;
  return scan_template(command, ph, why);
}

Sub render(const std::string& command,
           const std::vector<std::pair<std::string, std::string>>& args) {
  Sub s;
  std::vector<std::string> ph;
  std::string bad;
  if (!scan_template(command, ph, bad)) {
    s.outcome = Result::fail(Code::BadArgs, "op: " + bad,
                             "declare the command with {placeholder} slots or none");
    return s;
  }
  if (ph.empty() && !args.empty()) {
    // Substitution law, spelled out: a fixed command takes no arguments.
    s.outcome = Result::fail(Code::BadArgs, "op: command has no placeholder, args not accepted",
                             "send only {\"name\":...} for this op");
    return s;
  }
  if (!ph.empty()) {
    // Every placeholder exactly one arg; every arg names a placeholder. First mismatch
    // refuses — the key is named, the value never is (it may be anything at all).
    for (const std::string& want : ph) {
      bool found = false;
      for (const auto& kv : args) {
        if (kv.first == want) {
          found = true;
          break;
        }
      }
      if (!found) {
        s.outcome = Result::fail(Code::BadArgs, "op: missing arg \"" + want + "\"",
                                 "supply args.\"" + want + "\" as a string");
        return s;
      }
    }
    for (const auto& kv : args) {
      bool known = false;
      for (const std::string& want : ph) {
        if (kv.first == want) {
          known = true;
          break;
        }
      }
      if (!known) {
        s.outcome = Result::fail(Code::BadArgs, "op: unknown arg \"" + kv.first + "\"",
                                 "this op accepts only the placeholders its command declares");
        return s;
      }
      if (!value_ok(kv.second)) {
        s.outcome = Result::fail(Code::BadArgs, "op: arg \"" + kv.first + "\" rejected",
                                 "value: non-empty, <= 128 bytes, only [A-Za-z0-9._/@:+-]");
        return s;
      }
    }
  }
  // Render: replace each whole-token {name} with the (already gated) value.
  std::string out;
  out.reserve(command.size() + 16);
  const std::size_t n = command.size();
  for (std::size_t i = 0; i < n; ++i) {
    if (command[i] != '{') {
      out += command[i];
      continue;
    }
    std::size_t j = i + 1;
    while (j < n && is_placeholder_char(command[j])) ++j;
    const std::string key = command.substr(i + 1, j - i - 1);
    for (const auto& kv : args) {
      if (kv.first == key) {
        out += kv.second;
        break;
      }
    }
    i = j;  // skip the consumed '}'
  }
  s.cmd = std::move(out);
  return s;
}

Parsed parse_body(const std::string& json_text) {
  Parsed p;
  Json::ParseErr perr;
  const auto doc = Json::parse(json_text, &perr);
  if (!doc.has_value()) {
    p.outcome = Result::fail(Code::BadArgs, "op: body is not valid JSON",
                             "send {\"name\":\"<op>\"} (args optional)");
    return p;
  }
  if (!doc->is_object()) {
    p.outcome = Result::fail(Code::BadArgs, "op: body must be a JSON object",
                             "send {\"name\":\"<op>\"} (args optional)");
    return p;
  }
  const Json* jname = doc->find("name");
  if (jname == nullptr) {
    p.outcome = Result::fail(Code::BadArgs, "op: missing \"name\"",
                             "send {\"name\":\"<op>\"} (args optional)");
    return p;
  }
  if (!jname->is_string()) {
    p.outcome = Result::fail(Code::BadArgs, "op: \"name\" must be a string",
                             "op names are the strings from the board's ops list");
    return p;
  }
  p.name = jname->as_string();
  if (!name_shape(p.name)) {
    p.outcome = Result::fail(Code::BadArgs, "op: \"name\" shape rejected",
                             "name: [a-z0-9][a-z0-9._-]{0,63}");
    return p;
  }
  if (const Json* jargs = doc->find("args"); jargs != nullptr) {
    if (!jargs->is_object()) {
      p.outcome = Result::fail(Code::BadArgs, "op: \"args\" must be an object",
                               "args maps placeholder names to string values");
      return p;
    }
    std::string why;
    if (!read_args_object(*jargs, p.args, why)) {
      p.outcome = Result::fail(Code::BadArgs, "op: " + why,
                               "args values must be strings, at most 8 of them");
      return p;
    }
  }
  for (const Json::Pair& m : doc->members()) {
    if (m.key != "name" && m.key != "args") {
      p.outcome = Result::fail(Code::BadArgs, "op: unknown body key \"" + m.key + "\"",
                               "the body accepts only \"name\" and optional \"args\"");
      return p;
    }
  }
  return p;
}

Json ok_body(const std::string& name, const std::string& host) {
  return Json::make_object({{"status", Json::make_string("ok")},
                            {"op", Json::make_string(name)},
                            {"host", Json::make_string(host)}});
}

Json fail_body(const std::string& name, const Result& r) {
  return Json::make_object({{"status", Json::make_string("fail")},
                            {"op", Json::make_string(name)},
                            {"code", Json::make_string(to_string(r.code))},
                            {"message", Json::make_string(r.message)},
                            {"hint", Json::make_string(r.hint)}});
}

Json unknown_body(const std::string& name) {
  return Json::make_object({{"status", Json::make_string("fail")},
                            {"code", Json::make_string("UNKNOWN_OP")},
                            {"op", Json::make_string(name)}});
}

Json inert_body(const std::string& name) {
  return Json::make_object({{"status", Json::make_string("inert")},
                            {"code", Json::make_string("OPS_INERT")},
                            {"op", Json::make_string(name)},
                            {"message", Json::make_string(stub_hint())}});
}

Json descriptor(const OpSpec& e) {
  return Json::make_object({{"name", Json::make_string(e.name)},
                            {"host", Json::make_string(e.host)},
                            {"destructive", Json::make_bool(e.destructive)},
                            {"state", Json::make_string("live")}});
}

Json builtin_descriptors() {
  std::vector<Json> rows;
  rows.push_back(Json::make_object({{"name", Json::make_string(kRescanName)},
                                    {"host", Json::make_string("")},
                                    {"destructive", Json::make_bool(false)},
                                    {"state", Json::make_string("live")}}));
  for (const char* s : kStubs) {
    // Stubs carry destructive=true so the ARM->CONFIRM law is inherited the day P10 lands
    // the backend; today they are gray either way (state "stub").
    rows.push_back(Json::make_object({{"name", Json::make_string(s)},
                                      {"host", Json::make_string("")},
                                      {"destructive", Json::make_bool(true)},
                                      {"state", Json::make_string("stub")}}));
  }
  return Json::make_array(std::move(rows));
}

Json descriptors_body(const std::vector<OpSpec>& allowlist) {
  std::vector<Json> rows;
  rows.reserve(allowlist.size() + 3);
  for (const OpSpec& e : allowlist) rows.push_back(descriptor(e));
  const Json builtins = builtin_descriptors();
  for (const Json& b : builtins.as_array()) rows.push_back(b);
  return Json::make_object({{"ops", Json::make_array(std::move(rows))}});
}

int status_for(Code c) {
  switch (c) {
    case Code::Ok:                    return 200;
    case Code::AuthFailed:            return 401;
    case Code::BadArgs:               return 400;
    case Code::CapabilityUnavailable: return 403;
    case Code::HostUnreachable:       return 502;
    case Code::RemoteError:           return 502;
    case Code::TransportSeveredRisk:  return 502;
    case Code::Timeout:               return 504;
    case Code::QueueFull:             return 503;
    case Code::SessionGone:           return 503;
    case Code::Internal:              return 500;
    case Code::StoreRejected:         return 500;
    case Code::LintFail:              return 500;
  }
  return 500;
}

Outcome finish(const std::string& name, const std::string& host, const Result& r) {
  Outcome o;
  o.verb = "op-" + name;
  o.row_host = host;
  o.http_status = status_for(r.code);
  if (r.ok()) {
    o.row_status = "ok";
    o.body = ok_body(name, host);
    return o;
  }
  // A refusal is a refusal everywhere: the row says "fail" + the honesty Code word, and
  // the body ships the same Result the transport handed back (message + hint, never a
  // fake ok). No Code is translated into a softer one here — the map is status_for alone.
  o.row_status = "fail";
  o.row_code = to_string(r.code);
  o.body = fail_body(name, r);
  return o;
}

}  // namespace fleet::ops
