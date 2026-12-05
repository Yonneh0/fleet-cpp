#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet::http {

// Framing only — sockets/loop live in the servers. Strict subset:
// CRLF only — both laws hold on the head: every LF is CR-preceded AND every CR is LF-followed
// (a lone CR anywhere in the head is refused as 400); origin-form targets,
// "HTTP/1.0|HTTP/1.1" exact case, no obs-fold,
// no absolute-form, no Transfer-Encoding; Content-Length is the only body framing.
enum class ParseResult { Ok, NeedMore, Error };

struct ParseErr {
  std::string message;
  int response_status = 400;  // what to answer (413 body, 431 header space)
};

struct Request {
  std::string method;    // token as sent
  std::string path;      // origin-form target without query
  std::string raw_query; // text after first '?', percent-escaped as sent
  std::string version;   // "HTTP/1.1" | "HTTP/1.0"
  // Names lowercased and stored in send order; values have leading/trailing OWS trimmed.
  std::vector<std::pair<std::string, std::string>> headers;
  std::string_view body;  // view into the caller's buffer — caller owns lifetime

  // header() returns the FIRST pair whose lowercased name matches; ALL duplicates are retained
  // in `headers` in send order. The argument must already be lowercase — stored names are
  // lowercased, the argument is not (a mixed-case arg simply misses and yields nullptr).
  const std::string* header(std::string_view name_lower) const;
};

// Ok: whole request (head + Content-Length body) is in buf.
// NeedMore: feed more bytes (head or body incomplete).
// Error: malformed or over limit; answer with err.response_status.
// Law: on non-Ok, `out` contents are indeterminate → parse_request empties ALL of `out` at
// entry, so after a NeedMore/Error the caller sees an empty Request — never stale fields or a
// body view into an older buffer; only read `out` after Ok.
ParseResult parse_request(std::string_view buf, Request& out, ParseErr& err,
                          size_t max_header_bytes = 16 * 1024, size_t max_body_bytes = 1024 * 1024);

// Percent-decode only ('+' stays '+'). Lenient on invalid escapes (Python urllib semantics):
// the stray '%' passes through literally and scanning resumes at the next percent.
std::string percent_decode(std::string_view in);
std::vector<std::pair<std::string, std::string>> parse_query(std::string_view raw_query);

struct Response {
  int status = 200;  // use set_status(); a direct write outside 100..599 is caught by dump()
  std::string reason;  // empty → table lookup; CR/LF/NUL refused by set_reason(), and screened
                       // when written directly to the field, by dump()
  std::vector<std::pair<std::string, std::string>> headers;  // order preserved, as given;
                       // direct pushes past set_header are screened by dump() too
  std::string body;

  void set_header(std::string name, std::string value);  // replaces same name case-insensitively;
  // refuses (stores NOTHING + poisons) when name or value contains CR, LF or NUL
  void set_status(int code);       // valid 100..599; out of range → stores 500 + poisons
  void set_reason(std::string s);  // refuses CR/LF/NUL → stores NOTHING + poisons
  bool is_poisoned() const;        // sticky once any write was refused or dump() flagged one
  std::string dump() const;        // adds Content-Length unless 204/304; on poisoned_, a status
  // outside 100..599, CR/LF/NUL in the status line or header section (reason, names, values —
  // direct field writes included), or an explicit Content-Length ≠ body.size() (cross-checked
  // except on 204/304/1xx, which suppress or predate body framing) → the canned well-formed
  // "HTTP/1.1 500 Internal Error" reply instead of the malformed framing.
 private:
  mutable bool poisoned_ = false;  // mutable: dump() records the violations it detects (sticky)
};

const char* reason_phrase(int status);

}  // namespace fleet::http
