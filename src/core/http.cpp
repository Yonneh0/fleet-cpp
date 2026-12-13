#include "core/http.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>

namespace fleet::http {

namespace {

bool is_token_char(unsigned char c) {
  // RFC 7230 tchar minus separators
  static const char extra[] = "!#$%&'*+-.^_`|~";
  if (std::isalnum(c))
    return true;
  return std::strchr(extra, c) != nullptr;
}

void lower_inplace(std::string& s) {
  for (char& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

std::string_view trim_ows(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
    s.remove_suffix(1);
  return s;
}

bool is_digits(std::string_view s) {
  if (s.empty())
    return false;
  for (char c : s) {
    if (c < '0' || c > '9')
      return false;
  }
  return true;
}

bool has_cr_lf_nul(std::string_view s) {
  for (char c : s) {
    if (c == '\r' || c == '\n' || c == '\0')
      return true;
  }
  return false;
}

// Always-well-formed fallback for a poisoned Response: complete headers, zero body, close.
const char canned_server_error[] =
    "HTTP/1.1 500 Internal Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";

} // namespace

const std::string* Request::header(std::string_view name_lower) const {
  for (const auto& [k, v] : headers) {
    if (k == name_lower)
      return &v;
  }
  return nullptr;
}

ParseResult parse_request(std::string_view buf, Request& out, ParseErr& err,
                          size_t max_header_bytes, size_t max_body_bytes) {
  // Reset-of-out law: empty EVERY field of `out` (method, path, raw_query, version, headers,
  // body) at ENTRY, before any write. That entry-reset covers every Error path and the
  // head-incomplete NeedMore (nothing written yet); the body-truncated NeedMore path re-empts
  // `out` immediately before its return. Every non-Ok return therefore leaves the caller an
  // empty Request — no previous-request headers (stale Authorization), no dangling body view
  // into an older buffer. The two out_empty_* cases pin this uniform law. Cost O(headers) per
  // recv-loop iteration; negligible.
  out = Request{};

  auto fail = [&](const std::string& msg, int status) {
    err.message = msg;
    err.response_status = status;
    return ParseResult::Error;
  };

  size_t sep = buf.find("\r\n\r\n");
  if (sep == std::string_view::npos) {
    if (buf.size() > max_header_bytes)
      return fail("header blocks exceed max_header_bytes", 431);
    return ParseResult::NeedMore;
  }
  size_t head_len = sep + 4;
  if (head_len > max_header_bytes)
    return fail("header blocks exceed max_header_bytes", 431);
  std::string_view head = buf.substr(0, head_len);

  // strict CRLF: every '\n' in head must be preceded by '\r'
  for (size_t i = head.find('\n'); i != std::string_view::npos; i = head.find('\n', i + 1)) {
    if (i == 0 || head[i - 1] != '\r')
      return fail("bare LF — CRLF required", 400);
  }
  // ...and its complement: every '\r' in head must be followed by '\n'. The head always ends
  // "\r\n\r\n", so its own terminator CRs stay legal and no conforming request trips this;
  // before, a lone CR (e.g. "X: a\rb") was admitted verbatim into names/values.
  for (size_t i = head.find('\r'); i != std::string_view::npos; i = head.find('\r', i + 1)) {
    if (i + 1 >= head.size() || head[i + 1] != '\n')
      return fail("bare CR in head", 400);
  }

  size_t line_end = head.find("\r\n");
  std::string_view line = head.substr(0, line_end);
  size_t sp1 = line.find(' ');
  size_t sp2 = line.rfind(' ');
  if (sp1 == std::string_view::npos || sp2 == sp1)
    return fail("bad request line", 400);
  std::string_view method = line.substr(0, sp1);
  std::string_view target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  std::string_view version = line.substr(sp2 + 1);
  if (method.empty() || target.empty())
    return fail("bad request line", 400);
  for (char c : method) {
    if (!is_token_char(static_cast<unsigned char>(c)))
      return fail("bad method token", 400);
  }
  if (version != "HTTP/1.1" && version != "HTTP/1.0")
    return fail("bad version", 400);
  if (target.front() != '*' && target.front() != '/')
    return fail("origin-form target required", 400);
  if (target.front() == '*')
    return fail("*-form not supported", 400);
  for (char c : target) {
    unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F)
      return fail("bad character in target", 400);
  }

  out.method = std::string(method);
  out.version = std::string(version);
  size_t q = target.find('?');
  if (q == std::string_view::npos) {
    out.path = std::string(target);
  } else {
    out.path = std::string(target.substr(0, q));
    out.raw_query = std::string(target.substr(q + 1));
  }

  // headers (`out` was fully reset at entry; nothing stale can survive to here)
  size_t pos = line_end + 2;
  long long content_length = -1;
  std::string cl_seen;
  while (pos < sep) {
    size_t eol = head.find("\r\n", pos);
    if (eol == std::string_view::npos)
      eol = sep; // last line before the empty terminator
    std::string_view hline = head.substr(pos, eol - pos);
    pos = eol + 2;
    if (hline.empty())
      continue; // terminator handled by loop end
    if (hline.front() == ' ' || hline.front() == '\t')
      return fail("obs-fold not accepted", 400);
    size_t colon = hline.find(':');
    if (colon == std::string_view::npos || colon == 0)
      return fail("bad header line", 400);
    std::string name(hline.substr(0, colon));
    for (char c : name) {
      if (!is_token_char(static_cast<unsigned char>(c)))
        return fail("bad header name", 400);
    }
    lower_inplace(name);
    std::string value(trim_ows(hline.substr(colon + 1)));
    if (name == "content-length") {
      std::string v = value;
      lower_inplace(v);
      if (v.find_first_of("+-") != std::string::npos || !is_digits(v)) {
        return fail("bad Content-Length", 400);
      }
      if (content_length >= 0 && v != cl_seen)
        return fail("conflicting Content-Length", 400);
      content_length = std::strtoll(v.c_str(), nullptr, 10);
      cl_seen = v;
    } else if (name == "transfer-encoding") {
      return fail("Transfer-Encoding not supported", 501);
    }
    out.headers.emplace_back(std::move(name), std::move(value));
  }

  if (content_length >= 0) {
    if (static_cast<size_t>(content_length) > max_body_bytes)
      return fail("body too large", 413);
    if (buf.size() - head_len < static_cast<size_t>(content_length)) {
      out = Request{};
      return ParseResult::NeedMore;
    }
    out.body = buf.substr(head_len, static_cast<size_t>(content_length));
  } else {
    out.body = std::string_view();
  }
  return ParseResult::Ok;
}

std::string percent_decode(std::string_view in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size()) {
      auto hexv = [](char c) -> int {
        if (c >= '0' && c <= '9')
          return c - '0';
        if (c >= 'a' && c <= 'f')
          return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
          return c - 'A' + 10;
        return -1;
      };
      int hi = hexv(in[i + 1]), lo = hexv(in[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>(hi * 16 + lo));
        i += 2;
        continue;
      }
    }
    out.push_back(in[i]);
  }
  return out;
}

std::vector<std::pair<std::string, std::string>> parse_query(std::string_view raw_query) {
  std::vector<std::pair<std::string, std::string>> out;
  size_t pos = 0;
  while (pos <= raw_query.size()) {
    size_t amp = raw_query.find('&', pos);
    std::string_view pair_view =
        raw_query.substr(pos, amp == std::string_view::npos ? std::string_view::npos : amp - pos);
    pos = amp == std::string_view::npos ? raw_query.size() + 1 : amp + 1;
    if (pair_view.empty())
      continue;
    size_t eq = pair_view.find('=');
    if (eq == std::string_view::npos) {
      out.emplace_back(percent_decode(pair_view), std::string());
    } else {
      out.emplace_back(percent_decode(pair_view.substr(0, eq)),
                       percent_decode(pair_view.substr(eq + 1)));
    }
  }
  return out;
}

const char* reason_phrase(int status) {
  switch (status) {
  case 200:
    return "OK";
  case 201:
    return "Created";
  case 204:
    return "No Content";
  case 301:
    return "Moved Permanently";
  case 302:
    return "Found";
  case 304:
    return "Not Modified";
  case 400:
    return "Bad Request";
  case 401:
    return "Unauthorized";
  case 403:
    return "Forbidden";
  case 404:
    return "Not Found";
  case 405:
    return "Method Not Allowed";
  case 409:
    return "Conflict";
  case 411:
    return "Length Required";
  case 413:
    return "Content Too Large";
  case 429:
    return "Too Many Requests";
  case 431:
    return "Request Header Fields Too Large";
  case 500:
    return "Internal Server Error";
  case 501:
    return "Not Implemented";
  case 503:
    return "Service Unavailable";
  default:
    return "Unknown";
  }
}

bool Response::is_poisoned() const { return poisoned_; }

void Response::set_header(std::string name, std::string value) {
  if (has_cr_lf_nul(name) || has_cr_lf_nul(value)) {
    poisoned_ = true; // refuse: store NOTHING; dump() will emit the canned 500 instead
    return;
  }
  std::string lower = name;
  lower_inplace(lower);
  for (auto& [k, v] : headers) {
    std::string kl = k;
    lower_inplace(kl);
    if (kl == lower) {
      v = std::move(value);
      return;
    }
  }
  headers.emplace_back(std::move(name), std::move(value));
}

void Response::set_status(int code) {
  if (code < 100 || code > 599) {
    status = 500; // out of range: keep the wire well-formed, flag the caller's bug
    poisoned_ = true;
    return;
  }
  status = code;
}

void Response::set_reason(std::string s) {
  if (has_cr_lf_nul(s)) {
    poisoned_ = true; // refuse: keep the current reason; dump() is canned either way
    return;
  }
  reason = std::move(s);
}

std::string Response::dump() const {
  // FIRST action — the framing choke point. dump() has no error channel, so every violation
  // collapses to the canned, always-well-formed 500 (and poisons the Response, sticky). This
  // covers direct `reason` field writes and `headers.push_back` sites that bypass set_header.
  if (poisoned_ || status < 100 || status > 599)
    return canned_server_error;
  if (has_cr_lf_nul(reason)) {
    poisoned_ = true;
    return canned_server_error;
  }
  bool has_cl = false;
  for (const auto& [k, v] : headers) {
    if (has_cr_lf_nul(k) || has_cr_lf_nul(v)) {
      poisoned_ = true;
      return canned_server_error;
    }
    std::string kl = k;
    lower_inplace(kl);
    if (kl == "content-length") {
      has_cl = true;
      // Cross-check an explicit Content-Length against body.size(). 204/304 suppress the body
      // legitimately (pinned wire) and 1xx predates body framing, so the check skips those.
      if (status >= 200 && status != 204 && status != 304) {
        std::string cv = v;
        if (!is_digits(cv) || cv != std::to_string(body.size())) {
          poisoned_ = true;
          return canned_server_error;
        }
      }
    }
  }
  std::string out = "HTTP/1.1 " + std::to_string(status) + " " +
                    (reason.empty() ? reason_phrase(status) : reason) + "\r\n";
  for (const auto& [k, v] : headers)
    out += k + ": " + v + "\r\n";
  if (!has_cl && status != 204 && status != 304) {
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }
  out += "\r\n";
  if (status != 204 && status != 304)
    out += body;
  return out;
}

} // namespace fleet::http
