#pragma once
// MODULE — fleet ops: the named-operation allowlist policy (P12/A1 board ops).
// Pure logic: no I/O, no threads, no sockets — every rule below is a function over data,
// so src/tests/test_ops.cpp exercises all of it offline. The control server owns the
// route and the execution hand-off; this module only ever ANSWERS.
//
// THE LAW, stated plainly:
//   * Operators trigger NAMED ops. Commands are declared in config ([[ops]], strict
//     loader, core/config.cpp) as a FIXED template + host + destructive flag. There is
//     no free-form command anywhere in this surface: a request carries a name and, only
//     where the template declares {placeholders}, string args substituted into exactly
//     those slots. A template with no placeholder accepts NO args (substitution law).
//   * An unknown name is 404 — never guessed, never fuzzy-matched.
//   * A name the process knows but cannot execute today is 501 ("ops inert") with the
//     honest reason ("backend P10" for the judge-window stubs) — the board renders those
//     gray so the operator sees the gap instead of a dead button.
//   * Values substituted into a template pass a hard charset gate (no spaces, no shell
//     metacharacters, no quotes). The command travels to a remote shell; escaping is not
//     attempted, refusal is (a value that needs quoting is a value that should not be in
//     a fixed template at all).
// Codes: only the frozen fleet::Code set (core/honesty.hpp:7-21) — BadArgs for every
// request-shape refusal, CapabilityUnavailable for policy/inert answers, Internal for
// self-contradictions. No new Codes, ever, without a ruling.

#include <string>
#include <utility>
#include <vector>

#include "core/honesty.hpp"  // fleet::{Result, Code, to_string}
#include "core/json.hpp"     // fleet::Json (bodies + descriptor list)

namespace fleet::ops {

// One allowlist entry: the config is the ONLY source of executable text.
struct OpSpec {
  std::string name;     // requested over the wire; [a-z0-9][a-z0-9._-]{0,63}
  std::string host;     // a host id from [[hosts]] — validated by the strict loader
  std::string command;  // fixed template; {placeholder} slots only (template_ok)
  bool destructive = false;  // the page double-taps ARM->CONFIRM for these
};

// The one built-in global op: an in-process nudge of the collector loop. It runs nothing
// remote and owns no command text, so it needs no allowlist entry.
inline constexpr const char* kRescanName = "rescan";

// Honest 501 stubs: names the board renders gray, answered until P10 lands the backend.
bool is_stub(const std::string& name);
const char* stub_hint();  // "backend P10" — the refusal sentence, verbatim in every path

// Reserved names are process-owned: declaring one in [[ops]] is a config refusal, so no
// operator edit can shadow the built-in or its stub.
bool is_reserved(const std::string& name);

// Op-name wire shape: [a-z0-9][a-z0-9._-]{0,63}. Same law for config and requests.
bool name_ok(const std::string& name);

// ---- classify (the decision the route makes first) ------------------------
enum class Kind { Live, Stub, Rescan, Unknown };
const char* kind_word(Kind k);  // descriptor vocabulary: "live" | "stub" | "builtin" | "unknown"

struct Decision {
  Kind kind = Kind::Unknown;
  const OpSpec* entry = nullptr;  // set only for Kind::Live (pointer into the caller's vector)
};
Decision classify(const std::vector<OpSpec>& allowlist, const std::string& name);

// ---- template law ----------------------------------------------------------
inline constexpr std::size_t kMaxCommandBytes = 4096;
inline constexpr std::size_t kMaxArgValueBytes = 128;
inline constexpr std::size_t kMaxArgs = 8;

// A template is plain text plus whole-token {placeholder} slots:
//   placeholder name [a-z0-9._-]{1,64}; braces only ever appear as a matched pair around
//   a valid name; "{", "}", "{}", "{b ad}", "{!bad}" are all refusals (config law: the
//   operator sees the refusal at boot, never a half-rendered command at click time).
bool template_ok(const std::string& command, std::string& why);

// Substitute args into a template. args = wire order (name, value) pairs.
// Laws, in order of enforcement:
//   * template with NO placeholder + any args  -> BadArgs (no placeholder = no args);
//   * every placeholder needs exactly one arg, every arg must name a placeholder
//     (missing or extra -> BadArgs; the refusal names the key);
//   * value non-empty, <= kMaxArgValueBytes, and every byte in
//     [A-Za-z0-9._/@:+-] — no whitespace, no $ ` ; | & < > ( ) { } ' " \ ever.
struct Sub {
  Result outcome = Result::success();
  std::string cmd;  // set only when outcome.ok()
};
Sub render(const std::string& command,
           const std::vector<std::pair<std::string, std::string>>& args);

// ---- request body law ------------------------------------------------------
// Strict parse of the POST /api/op body: a JSON object, "name" required (name_ok),
// "args" OPTIONAL object of string->string (<= kMaxArgs), and NOTHING else at either
// level. Any violation is the same-shape BadArgs refusal; the route answers 400.
struct Parsed {
  Result outcome = Result::success();
  std::string name;
  std::vector<std::pair<std::string, std::string>> args;  // wire order, only string values
};
Parsed parse_body(const std::string& json_text);

// ---- response bodies (strict JSON, machine keys, no prose walls) ----------
Json ok_body(const std::string& name, const std::string& host);
Json fail_body(const std::string& name, const Result& r);   // code = to_string(Code)
Json unknown_body(const std::string& name);                 // 404 shape
Json inert_body(const std::string& name);                   // 501 shape ("ops inert")
Json descriptors_body(const std::vector<OpSpec>& allowlist);
// One descriptor row: {name, host, destructive, state}. "" host = global (the page puts
// those on the global Ops row); state == "stub" is what grays a button.
Json descriptor(const OpSpec& e);
Json builtin_descriptors();  // rescan (live, global) + the 501 stubs (global)

// ---- honesty Code -> HTTP status (the route's one mapping) ----------------
int status_for(Code c);

// The one place an EXECUTED (or attempted-live) op learns what it returns: HTTP status,
// body, and the ring row's two honest words (status/code). The route cannot invent a
// prettier outcome than this function gives it, and the test suite pins this function —
// that is the whole point of its existing. verb is always "op-<name>".
struct Outcome {
  int http_status = 500;
  Json body;             // ok_body / fail_body shape
  std::string row_status;  // "ok" | "fail"
  std::string row_code;    // to_string(Code), "" when row_status == "ok"
  std::string row_host;    // the op's host ("" for the global built-in)
  std::string verb;        // "op-" + name
};
Outcome finish(const std::string& name, const std::string& host, const Result& r);

}  // namespace fleet::ops
