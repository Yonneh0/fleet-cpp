#include "core/http.hpp"
#include "core/test.hpp"

#include <string>

namespace {

fleet::http::ParseResult probe(std::string_view buf, fleet::http::Request& req,
                               fleet::http::ParseErr& err, size_t max_body = 1024 * 1024) {
  return fleet::http::parse_request(buf, req, err, 16 * 1024, max_body);
}

} // namespace

FLEET_CASE(http, parses_minimal_get) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  FLEET_CHECK_EQ(req.method, std::string("GET"));
  FLEET_CHECK_EQ(req.path, std::string("/"));
  FLEET_CHECK_EQ(req.version, std::string("HTTP/1.1"));
  FLEET_CHECK_EQ(req.headers.size(), size_t{0});
  FLEET_CHECK_EQ(req.body.size(), size_t{0});
}

FLEET_CASE(http, parses_post_body) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("POST /mcp HTTP/1.1\r\ncontent-type: application/json\r\n"
                 "content-length: 4\r\n\r\nabcd",
                 req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  FLEET_CHECK_EQ(req.path, std::string("/mcp"));
  FLEET_CHECK_EQ(req.body, std::string_view("abcd"));
  FLEET_CHECK_EQ(req.headers.size(), size_t{2});
}

FLEET_CASE(http, header_lookup_case_insensitive) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nContent-Type: application/json\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok); // assert Ok BEFORE any deref (M8 fix)
  FLEET_CHECK(req.header("content-type") != nullptr);
  FLEET_CHECK_EQ(*req.header("content-type"), std::string("application/json"));
  FLEET_CHECK(req.header("missing") == nullptr);
}

FLEET_CASE(http, header_value_ows_trimmed) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  probe("GET / HTTP/1.1\r\nX-A: \t spaced \t \r\n\r\n", req, err);
  FLEET_CHECK_EQ(*req.header("x-a"), std::string("spaced"));
}

FLEET_CASE(http, need_more_no_terminator) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nX: 1\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::NeedMore);
}

FLEET_CASE(http, need_more_short_body) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("POST / HTTP/1.1\r\nContent-Length: 10\r\n\r\nabcd", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::NeedMore);
}

FLEET_CASE(http, body_exact_ok_trailing_ignored) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  FLEET_CHECK_EQ(req.body, std::string_view("hello"));
}

FLEET_CASE(http, err_over_max_body) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("POST / HTTP/1.1\r\nContent-Length: 100\r\n\r\n", req, err, 10);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 413);
}

FLEET_CASE(http, err_over_max_header) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  std::string big = "GET / HTTP/1.1\r\nX: " + std::string(500, 'a') + "\r\n\r\n";
  auto r = fleet::http::parse_request(big, req, err, 100, 1024);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 431);
}

FLEET_CASE(http, err_bad_request_line) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_lowercase_version) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET / http/1.1\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
}

FLEET_CASE(http, version_1_0_ok) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET / HTTP/1.0\r\n\r\n", req, err) == fleet::http::ParseResult::Ok);
}

FLEET_CASE(http, query_split_preserved) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  probe("GET /api/events?after=21%3A12%3A03 HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK_EQ(req.path, std::string("/api/events"));
  FLEET_CHECK_EQ(req.raw_query, std::string("after=21%3A12%3A03"));
}

FLEET_CASE(http, percent_decode_basic) {
  FLEET_CHECK_EQ(fleet::http::percent_decode("a%20b%3Ac"), std::string("a b:c"));
  FLEET_CHECK_EQ(fleet::http::percent_decode("a+b"), std::string("a+b"));
}

FLEET_CASE(http, percent_decode_invalid_escape_scans_past) {
  // Lenient semantics (matches Python urllib): an invalid escape passes through as literal
  // bytes; scanning resumes at the NEXT percent — "%%41" → "%" + decode("%41") → "%A".
  FLEET_CHECK_EQ(fleet::http::percent_decode("%zz%%41"), std::string("%zz%A"));
  FLEET_CHECK_EQ(fleet::http::percent_decode("a"), std::string("a"));
}

FLEET_CASE(http, parse_query_pairs) {
  auto q = fleet::http::parse_query("after=21%3A12%3A03&host=r9");
  FLEET_CHECK_EQ(q.size(), size_t{2});
  FLEET_CHECK_EQ(q[0].first, std::string("after"));
  FLEET_CHECK_EQ(q[0].second, std::string("21:12:03"));
  FLEET_CHECK_EQ(q[1].first, std::string("host"));
}

FLEET_CASE(http, parse_query_skips_empty) {
  auto q = fleet::http::parse_query("&&a=1&");
  FLEET_CHECK_EQ(q.size(), size_t{1});
  FLEET_CHECK_EQ(q[0].first, std::string("a"));
}

FLEET_CASE(http, err_bare_lf) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\nX: 1\n\n", req, err);
  // Pinned (was blessed-ambiguous NeedMore-or-Error): a bare-LF head never yields "\r\n\r\n",
  // so short of the cap this is deterministically NeedMore —
  FLEET_CHECK(r == fleet::http::ParseResult::NeedMore);
  // — and over the cap it stays 431-at-cap (existing law), now pinned instead of ambiguous:
  std::string big = "GET / HTTP/1.1\nX: " + std::string(500, 'a') + "\n\n";
  auto r2 = fleet::http::parse_request(big, req, err, 100, 1024);
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 431);
}

FLEET_CASE(http, err_bare_lf_with_crlf_terminator) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nX: 1\nY: 2\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_header_no_colon) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET / HTTP/1.1\r\nBadHeader\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_header_fold_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET / HTTP/1.1\r\nX: 1\r\n continued\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_content_length_nonnumeric) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("POST / HTTP/1.1\r\nContent-Length: 12x\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_content_length_conflict) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("POST / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n", req,
                    err) == fleet::http::ParseResult::Error);
}

FLEET_CASE(http, content_length_same_twice_ok) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("POST / HTTP/1.1\r\nContent-Length: 4\r\ncontent-length: 4\r\n\r\nabcd", req,
                    err) == fleet::http::ParseResult::Ok);
}

FLEET_CASE(http, transfer_encoding_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 501);
}

FLEET_CASE(http, err_absolute_form) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET http://evil.example/ HTTP/1.1\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
}

FLEET_CASE(http, err_method_bad_char) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  FLEET_CHECK(probe("GET( / HTTP/1.1\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
}

FLEET_CASE(http, dump_200_content_length_auto) {
  fleet::http::Response res;
  res.status = 200;
  res.set_header("Content-Type", "application/json");
  res.body = "{\"ok\":true}";
  const std::string wire = res.dump();
  FLEET_CHECK(wire.compare(0, 15, "HTTP/1.1 200 OK") == 0);
  FLEET_CHECK(wire.find("Content-Length: 11\r\n") != std::string::npos);
  FLEET_CHECK(wire.find("Content-Type: application/json\r\n") != std::string::npos);
  FLEET_CHECK(wire.compare(wire.size() - 11, 11, "{\"ok\":true}") == 0);
}

FLEET_CASE(http, dump_204_no_body_no_cl) {
  fleet::http::Response res;
  res.status = 204;
  const std::string wire = res.dump();
  FLEET_CHECK(wire.find("Content-Length") == std::string::npos);
  FLEET_CHECK_EQ(wire, std::string("HTTP/1.1 204 No Content\r\n\r\n"));
}

FLEET_CASE(http, set_header_replaces) {
  fleet::http::Response res;
  res.set_header("X-A", "1");
  res.set_header("x-a", "2");
  FLEET_CHECK_EQ(res.headers.size(), size_t{1});
  FLEET_CHECK_EQ(res.headers[0].second, std::string("2"));
}

FLEET_CASE(http, reason_table) {
  FLEET_CHECK_EQ(fleet::http::reason_phrase(404), std::string("Not Found"));
  FLEET_CHECK_EQ(fleet::http::reason_phrase(500), std::string("Internal Server Error"));
}

FLEET_CASE(http, dump_preserves_custom_reason) {
  fleet::http::Response res;
  res.status = 418;
  res.reason = "I am a teapot";
  const std::string wire = res.dump();
  FLEET_CHECK(wire.compare(0, 26, "HTTP/1.1 418 I am a teapot") == 0);
}

// ---- Staging-hardening pins (R1–R4): response poisoning, lone-CR law, reset-of-out, ----
// ---- explicit-CL cross-check, header()/decoder laws, status pins on the old Error-only ----
// ---- cluster, P1 framing refusals, reason_phrase(431). ----

FLEET_CASE(http, set_header_refuses_crlf_nul) {
  const std::string canned =
      "HTTP/1.1 500 Internal Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  fleet::http::Response res;
  res.set_header("X-A", "1");
  FLEET_CHECK(!res.is_poisoned());
  FLEET_CHECK_EQ(res.headers.size(), size_t{1});

  res.set_header(std::string("Bad\rName"), "v");            // CR in NAME → refused
  res.set_header(std::string("Bad\nName"), "v");            // LF in name → refused
  res.set_header(std::string("Bad\0Name", 8), "v");         // NUL in name → refused
  res.set_header("X-B", std::string("v\rv"));               // CR in value → refused
  res.set_header("X-C", std::string("v\nv"));               // LF in value → refused
  res.set_header("X-D", std::string("v\r\nInjected: yes")); // CRLF in value → refused
  res.set_header("X-E", std::string("v\0v", 3));            // NUL in value → refused

  FLEET_CHECK_EQ(res.headers.size(), size_t{1}); // refusal stores NOTHING — X-A untouched
  FLEET_CHECK_EQ(res.headers[0].first, std::string("X-A"));
  FLEET_CHECK_EQ(res.headers[0].second, std::string("1"));
  FLEET_CHECK(res.is_poisoned());
  const std::string wire = res.dump();
  FLEET_CHECK_EQ(wire, canned); // canned 500 — the bad bytes never reach the output
  FLEET_CHECK(wire.find("Bad") == std::string::npos);
  FLEET_CHECK(wire.find("Inject") == std::string::npos);
}

FLEET_CASE(http, reason_and_direct_writes_screened_at_dump) {
  const std::string canned =
      "HTTP/1.1 500 Internal Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  fleet::http::Response res;
  res.set_reason("I am a teapot");
  FLEET_CHECK(!res.is_poisoned());
  FLEET_CHECK_EQ(res.reason, std::string("I am a teapot"));
  res.set_reason(std::string("x\r\nInjected: yes")); // CRLF → refused, stores nothing
  FLEET_CHECK(res.is_poisoned());
  FLEET_CHECK_EQ(res.reason, std::string("I am a teapot"));
  const std::string wire = res.dump();
  FLEET_CHECK_EQ(wire, canned);

  // Direct bare-field writes (existing call style): dump() is the choke point that covers them.
  fleet::http::Response direct;
  direct.reason = std::string("a\rb");
  const std::string wire_direct = direct.dump();
  FLEET_CHECK_EQ(wire_direct, canned);
  FLEET_CHECK(direct.is_poisoned()); // dump records the violation it detects (sticky)

  // headers.push_back past set_header: same screening in dump().
  fleet::http::Response pushed;
  pushed.headers.emplace_back("X", std::string("b\nInj"));
  const std::string wire_pushed = pushed.dump();
  FLEET_CHECK_EQ(wire_pushed, canned);
}

FLEET_CASE(http, set_status_out_of_range_poisons) {
  const std::string canned =
      "HTTP/1.1 500 Internal Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  fleet::http::Response res;
  res.set_status(200); // in range: clean
  FLEET_CHECK(!res.is_poisoned());
  FLEET_CHECK_EQ(res.status, 200);

  res.set_status(0); // out of range → stores 500 + poisoned
  FLEET_CHECK_EQ(res.status, 500);
  FLEET_CHECK(res.is_poisoned());
  const std::string wire0 = res.dump();
  FLEET_CHECK_EQ(wire0, canned);

  fleet::http::Response neg;
  neg.set_status(-5);
  FLEET_CHECK_EQ(neg.status, 500);
  FLEET_CHECK(neg.is_poisoned());
  const std::string wire_neg = neg.dump();
  FLEET_CHECK_EQ(wire_neg, canned);

  fleet::http::Response high;
  high.set_status(600);
  FLEET_CHECK_EQ(high.status, 500);
  FLEET_CHECK(high.is_poisoned());
  const std::string wire_high = high.dump();
  FLEET_CHECK_EQ(wire_high, canned);

  // Direct field write outside 100..599 bypasses set_status: dump() catches it anyway.
  fleet::http::Response direct;
  direct.status = 0;
  const std::string wire_direct = direct.dump();
  FLEET_CHECK_EQ(wire_direct, canned);
}

FLEET_CASE(http, dump_204_304_explicit_cl_legitimate) {
  // H2 pin: 204/304 suppress the body legitimately, so an explicit Content-Length there is
  // NOT a framing mismatch; 1xx predates body framing and is exempt from the check too.
  fleet::http::Response res;
  res.set_status(204);
  res.set_header("Content-Length", "5");
  const std::string wire = res.dump();
  FLEET_CHECK(!res.is_poisoned());
  FLEET_CHECK_EQ(wire, std::string("HTTP/1.1 204 No Content\r\nContent-Length: 5\r\n\r\n"));

  fleet::http::Response mod;
  mod.set_status(304);
  mod.set_header("Content-Length", "5");
  const std::string wire_mod = mod.dump();
  FLEET_CHECK(!mod.is_poisoned());
  FLEET_CHECK_EQ(wire_mod, std::string("HTTP/1.1 304 Not Modified\r\nContent-Length: 5\r\n\r\n"));

  fleet::http::Response cont;
  cont.set_status(100);
  cont.set_header("Content-Length", "5");
  const std::string wire_cont = cont.dump();
  FLEET_CHECK(!cont.is_poisoned());
  // 100 has no reason_phrase table entry today → literal "Unknown" (actual behavior pinned).
  FLEET_CHECK_EQ(wire_cont, std::string("HTTP/1.1 100 Unknown\r\nContent-Length: 5\r\n\r\n"));
}

FLEET_CASE(http, dump_explicit_cl_mismatch_poisons) {
  const std::string canned =
      "HTTP/1.1 500 Internal Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  fleet::http::Response res;
  res.set_status(200);
  res.set_header("Content-Length", "5");
  res.body = "abcd"; // explicit CL 5 ≠ body 4 → framing lie refused at dump, poison recorded
  const std::string wire = res.dump();
  FLEET_CHECK(res.is_poisoned());
  FLEET_CHECK_EQ(wire, canned);
  FLEET_CHECK(wire.find("abcd") == std::string::npos);

  fleet::http::Response ok; // matching explicit CL stays legal and is not auto-duplicated
  ok.set_status(200);
  ok.set_header("Content-Length", "4");
  ok.body = "abcd";
  const std::string wire_ok = ok.dump();
  FLEET_CHECK(!ok.is_poisoned());
  FLEET_CHECK_EQ(wire_ok, std::string("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nabcd"));

  fleet::http::Response bad; // non-numeric explicit CL can never match body.size()
  bad.set_status(200);
  bad.set_header("Content-Length", "5x");
  bad.body = "abcd";
  const std::string wire_bad = bad.dump();
  FLEET_CHECK(bad.is_poisoned());
  FLEET_CHECK_EQ(wire_bad, canned);
}

FLEET_CASE(http, err_lone_cr_in_header_value) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nX-A: a\rb\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK_EQ(err.message, std::string("bare CR in head"));

  // "value ending in lone CR" shape: '…a\r' + CRLF — the first CR is CR-followed → refused.
  auto r2 = probe("GET / HTTP/1.1\r\nX-A: a\r\r\n\r\n", req, err);
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_lone_cr_in_request_line) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET\r / HTTP/1.1\r\n\r\n", req, err); // lone CR after method
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK_EQ(err.message, std::string("bare CR in head"));

  auto r2 = probe("GET / HTTP/1.1\r X: 1\r\n\r\n", req, err); // lone CR before a header line
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, out_empty_after_request_line_error) {
  // Reset-of-out law: `out` deliberately pre-poisoned, then a request-line Error — EVERY
  // field must come back EMPTY (no previous-request Authorization, no stale body view).
  const std::string old_body = "OLD";
  fleet::http::Request req;
  req.method = "POST";
  req.path = "/old";
  req.raw_query = "old=1";
  req.version = "HTTP/1.1";
  req.headers.emplace_back("authorization", std::string("Bearer stale"));
  req.body = old_body;
  fleet::http::ParseErr err;
  auto r = probe("GARBAGE\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(req.method.empty());
  FLEET_CHECK(req.path.empty());
  FLEET_CHECK(req.raw_query.empty());
  FLEET_CHECK(req.version.empty());
  FLEET_CHECK(req.headers.empty());
  FLEET_CHECK(req.body.empty());
}

FLEET_CASE(http, out_empty_after_short_body_needmore) {
  const std::string old_body = "OLD";
  fleet::http::Request req;
  req.method = "POST";
  req.path = "/old";
  req.raw_query = "old=1";
  req.version = "HTTP/1.1";
  req.headers.emplace_back("authorization", std::string("Bearer stale"));
  req.body = old_body;
  fleet::http::ParseErr err;
  auto r = probe("POST / HTTP/1.1\r\nContent-Length: 10\r\n\r\nabcd", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::NeedMore);
  FLEET_CHECK(req.method.empty());
  FLEET_CHECK(req.path.empty());
  FLEET_CHECK(req.raw_query.empty());
  FLEET_CHECK(req.version.empty());
  FLEET_CHECK(req.headers.empty());
  FLEET_CHECK(req.body.empty());
}

FLEET_CASE(http, header_first_wins_duplicates_retained) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nX-Dup: first\r\nx-dup: second\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  FLEET_CHECK_EQ(req.headers.size(), size_t{2}); // ALL duplicates retained, in send order
  FLEET_CHECK_EQ(req.headers[0].first, std::string("x-dup"));
  FLEET_CHECK_EQ(req.headers[0].second, std::string("first"));
  FLEET_CHECK_EQ(req.headers[1].second, std::string("second"));
  const std::string* v = req.header("x-dup");
  FLEET_CHECK(v != nullptr);
  FLEET_CHECK_EQ(*v, std::string("first")); // header() is FIRST-wins (documented law)
}

FLEET_CASE(http, header_present_but_empty_value) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nX-Api-Token:\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  FLEET_CHECK_EQ(req.headers.size(), size_t{1});
  const std::string* tok = req.header("x-api-token");
  FLEET_CHECK(tok != nullptr);           // present-but-empty → NON-null …
  FLEET_CHECK_EQ(*tok, std::string("")); // … pointing at "" — hooks must test emptiness (M2)
}

FLEET_CASE(http, header_lookup_arg_mixed_case_null) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET / HTTP/1.1\r\nContent-Type: application/json\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Ok);
  // The lookup ARGUMENT is not lowercased — the footgun the old "case_insensitive" case missed:
  FLEET_CHECK(req.header("Content-Type") == nullptr);
  FLEET_CHECK(req.header("content-type") != nullptr);
}

FLEET_CASE(http, percent_decode_lenient_law) {
  // BY CONTRACT the decoder is lenient: it CREATES bytes (NUL, '/', '..', CRLF) and never
  // refuses — refusals live downstream (statics guard, collector::parse_seq). These pins lock
  // the decoder's actual behavior, nothing more.
  const std::string nul = fleet::http::percent_decode("%00");
  FLEET_CHECK_EQ(nul.size(), size_t{1});
  FLEET_CHECK_EQ(static_cast<int>(nul[0]), 0); // embedded NUL byte survives
  const std::string slash = fleet::http::percent_decode("%2f");
  FLEET_CHECK_EQ(slash, std::string("/"));
  const std::string dots = fleet::http::percent_decode("%2e%2e");
  FLEET_CHECK_EQ(dots, std::string(".."));
  const std::string crlf = fleet::http::percent_decode("%0d%0a");
  FLEET_CHECK_EQ(crlf, std::string("\r\n"));
  const std::string lone = fleet::http::percent_decode("%"); // truncated escapes → literal
  FLEET_CHECK_EQ(lone, std::string("%"));
  const std::string pa = fleet::http::percent_decode("%a");
  FLEET_CHECK_EQ(pa, std::string("%a"));
  const std::string ap2 = fleet::http::percent_decode("a%2");
  FLEET_CHECK_EQ(ap2, std::string("a%2"));
}

FLEET_CASE(http, nine_error_inputs_status_pinned) {
  // Every previously Error-only input (audit :93,:99,:155,:162,:169,:176,:183,:205,:212) now
  // pins the exact status — a refactor must not silently move any of these off 400.
  fleet::http::Request req;
  fleet::http::ParseErr err;

  FLEET_CHECK(probe("GET\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET / http/1.1\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET / HTTP/1.1\r\nX: 1\nY: 2\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET / HTTP/1.1\r\nBadHeader\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET / HTTP/1.1\r\nX: 1\r\n continued\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("POST / HTTP/1.1\r\nContent-Length: 12x\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("POST / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n", req,
                    err) == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET http://evil.example/ HTTP/1.1\r\n\r\n", req, err) ==
              fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  FLEET_CHECK(probe("GET( / HTTP/1.1\r\n\r\n", req, err) == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_h2_preface_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_options_star_form_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("OPTIONS * HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_tab_separators_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET\t/\tHTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  auto r2 = probe("GET /\tHTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_double_space_request_line) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET  /  HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  auto r2 = probe("GET /  HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  auto r3 = probe("GET  /HTTP/1.1\r\n\r\n", req, err);
  FLEET_CHECK(r3 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, err_missing_version_rejected) {
  fleet::http::Request req;
  fleet::http::ParseErr err;
  auto r = probe("GET /\r\n\r\n", req, err); // request line with no version at all
  FLEET_CHECK(r == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
  auto r2 = probe("GET / \r\n\r\n", req, err); // trailing SP → empty version
  FLEET_CHECK(r2 == fleet::http::ParseResult::Error);
  FLEET_CHECK_EQ(err.response_status, 400);
}

FLEET_CASE(http, reason_phrase_431) {
  FLEET_CHECK_EQ(fleet::http::reason_phrase(431), std::string("Request Header Fields Too Large"));
}
