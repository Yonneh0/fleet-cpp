#include "core/json.hpp"
#include "core/test.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace {

fleet::Json must_json(std::string_view s, bool* dup = nullptr) {
  fleet::Json::ParseErr err;
  auto v = fleet::Json::parse(s, &err, dup);
  if (!v.has_value()) {
    throw fleet::AssertionFail("parse failed @" + std::to_string(err.offset) + ": " + err.message +
                               " on: " + std::string(s));
  }
  return *v;
}

void expect_json_fail(std::string_view s) {
  fleet::Json::ParseErr err;
  auto v = fleet::Json::parse(s, &err);
  FLEET_CHECK(!v.has_value());
  FLEET_CHECK(!err.message.empty());
}

// Same, plus the message must carry `needle` — used to pin the wording of the rejects
// added for the overflow / non-finite / member-cap fixes, so a renamed error is noticed.
void expect_json_fail_msg(std::string_view s, std::string_view needle) {
  fleet::Json::ParseErr err;
  auto v = fleet::Json::parse(s, &err);
  FLEET_CHECK(!v.has_value());
  FLEET_CHECK(err.message.find(needle) != std::string::npos);
}

} // namespace

FLEET_CASE(json, null_true_false) {
  FLEET_CHECK(must_json("null").is_null());
  FLEET_CHECK(must_json("true").as_bool());
  FLEET_CHECK(!must_json("false").as_bool());
}

FLEET_CASE(json, ints_basic) {
  FLEET_CHECK_EQ(must_json("42").as_int64(), int64_t{42});
  FLEET_CHECK_EQ(must_json("0").as_int64(), int64_t{0});
}

FLEET_CASE(json, negative_int) { FLEET_CHECK_EQ(must_json("-3").as_int64(), int64_t{-3}); }

FLEET_CASE(json, int64_min_boundary) {
  auto v = must_json("-9223372036854775808");
  FLEET_CHECK(v.is_int64());
  FLEET_CHECK_EQ(v.as_int64(), INT64_MIN);
}

FLEET_CASE(json, uint64_above_int64) {
  auto a = must_json("9223372036854775808");
  FLEET_CHECK(a.is_uint64());
  auto b = must_json("18446744073709551615");
  FLEET_CHECK_EQ(b.as_uint64(), UINT64_MAX);
}

FLEET_CASE(json, overflow_to_double) {
  auto v = must_json("18446744073709551616");
  FLEET_CHECK(v.is_double());
}

FLEET_CASE(json, doubles_basic) {
  FLEET_CHECK_EQ(must_json("3.14").as_double(), 3.14);
  FLEET_CHECK_EQ(must_json("-0.5").as_double(), -0.5);
  FLEET_CHECK_EQ(must_json("1e3").as_double(), 1000.0);
  FLEET_CHECK_EQ(must_json("1E+2").as_double(), 100.0);
}

FLEET_CASE(json, empty_containers) {
  auto a = must_json("[]");
  FLEET_CHECK(a.is_array());
  FLEET_CHECK_EQ(a.size(), size_t{0});
  auto o = must_json("{}");
  FLEET_CHECK(o.is_object());
  FLEET_CHECK_EQ(o.size(), size_t{0});
}

FLEET_CASE(json, nested_array_object) {
  auto v = must_json("[1, {\"a\": [true, null]}]");
  FLEET_CHECK_EQ(v.size(), size_t{2});
  const auto* o = v.as_array()[1].find("a");
  FLEET_CHECK(o && o->is_array());
  FLEET_CHECK(o->as_array()[0].as_bool());
  FLEET_CHECK(o->as_array()[1].is_null());
}

FLEET_CASE(json, string_escapes) {
  auto v = must_json("\"\\\"\\\\\\n\\t\\/\"");
  FLEET_CHECK_EQ(v.as_string(), std::string("\"\\\n\t/"));
}

FLEET_CASE(json, utf8_raw_bytes_pass_through) {
  auto v = must_json("\"\xC3\xA9\"");
  FLEET_CHECK_EQ(v.as_string(), std::string("\xC3\xA9"));
}

FLEET_CASE(json, surrogate_pair_encodes_utf8) {
  auto v = must_json("\"\\ud83d\\ude00\"");
  FLEET_CHECK_EQ(v.as_string(), std::string("\xF0\x9F\x98\x80"));
}

FLEET_CASE(json, err_lone_surrogate_high) { expect_json_fail("\"\\ud83dx\""); }
FLEET_CASE(json, err_lone_surrogate_low) { expect_json_fail("\"\\udc00\""); }
FLEET_CASE(json, err_bad_surrogate_trail) { expect_json_fail("\"\\ud83d\\u0041\""); }
FLEET_CASE(json, err_bad_escape_hex) { expect_json_fail("\"\\uZZZZ\""); }
FLEET_CASE(json, err_unknown_escape) { expect_json_fail("\"\\q\""); }

FLEET_CASE(json, err_control_in_string) {
  std::string s = "\"a";
  s += '\x01';
  s += "b\"";
  expect_json_fail(s);
}

FLEET_CASE(json, err_unterminated_string) { expect_json_fail("\"abc"); }
FLEET_CASE(json, err_trailing_garbage) { expect_json_fail("1 2"); }
FLEET_CASE(json, err_leading_plus) { expect_json_fail("+1"); }
FLEET_CASE(json, err_leading_zero) {
  expect_json_fail("01");
  expect_json_fail("-01");
}
FLEET_CASE(json, err_dot_leading) { expect_json_fail(".5"); }
FLEET_CASE(json, err_dot_trailing) { expect_json_fail("1."); }
FLEET_CASE(json, err_nan_infinity) {
  expect_json_fail("NaN");
  expect_json_fail("Infinity");
  expect_json_fail("-Infinity");
}
FLEET_CASE(json, err_empty_input) { expect_json_fail("   "); }
FLEET_CASE(json, err_bad_literal) {
  expect_json_fail("tru");
  expect_json_fail("nulll");
}
FLEET_CASE(json, err_missing_colon) { expect_json_fail("{\"a\" 1}"); }
FLEET_CASE(json, err_bad_comma) {
  expect_json_fail("[1,,2]");
  expect_json_fail("[1 2]");
}
FLEET_CASE(json, err_invalid_utf8) { expect_json_fail("\"\xFF\xFE\""); }

FLEET_CASE(json, depth_limit_rejected) {
  expect_json_fail(std::string(201, '[') + std::string(201, ']'));
}

FLEET_CASE(json, depth_200_ok) {
  auto v = must_json(std::string(200, '[') + std::string(200, ']'));
  FLEET_CHECK(v.is_array());
}

FLEET_CASE(json, dup_key_last_wins_and_flagged) {
  bool dup = false;
  auto v = must_json("{\"a\":1,\"b\":2,\"a\":3}", &dup);
  FLEET_CHECK(dup);
  FLEET_CHECK_EQ(v.find("a")->as_int64(), int64_t{3});
  FLEET_CHECK_EQ(v.size(), size_t{2});
}

FLEET_CASE(json, no_dup_flag_on_clean_input) {
  bool dup = true;
  must_json("{\"a\":1,\"b\":2}", &dup);
  FLEET_CHECK(!dup);
}

FLEET_CASE(json, object_order_preserved_in_dump) {
  auto v = must_json("{\"z\":1,\"m\":2,\"a\":3}");
  FLEET_CHECK_EQ(v.dump(), std::string("{\"z\":1,\"m\":2,\"a\":3}"));
}

FLEET_CASE(json, roundtrip_mixed) {
  const std::string text = "{\"arr\":[1,-2,3.5,\"s\",true,null,[{},[]]],\"s\":\"a\\u00e9b\"}";
  auto v = must_json(text);
  auto w = must_json(v.dump());
  FLEET_CHECK_EQ(w.dump(), v.dump());
}

FLEET_CASE(json, dump_double_always_has_dot_or_exp) {
  FLEET_CHECK_EQ(fleet::Json::make_double(1.0).dump(), std::string("1.0"));
  const std::string big = fleet::Json::make_double(1e300).dump();
  FLEET_CHECK(big.find_first_of("eE") != std::string::npos);
  FLEET_CHECK_EQ(must_json(big).as_double(), 1e300);
}

FLEET_CASE(json, dump_negative_zero_keeps_sign) {
  auto d = fleet::Json::make_double(-0.0);
  auto v = must_json(d.dump());
  FLEET_CHECK(v.is_double());
  FLEET_CHECK(std::signbit(v.as_double()));
}

FLEET_CASE(json, dump_escapes_control_chars) {
  std::string s = "a";
  s += '\x01';
  s += "b\"c\\";
  FLEET_CHECK_EQ(fleet::Json::make_string(s).dump(), std::string("\"a\\u0001b\\\"c\\\\\""));
}

FLEET_CASE(json, whitespace_tolerated) {
  auto v = must_json(" \t\n {\"a\" : [ 1 , 2 ] } \r\n");
  FLEET_CHECK_EQ(v.find("a")->size(), size_t{2});
}

// ---- accumulator overflow (F1): never a silent wrap, never a clamp ----

FLEET_CASE(json, err_wrap_10_pow_128) {
  // 10^128 is exactly 0 mod 2^128: the base parser stored it as Int64(0).
  expect_json_fail_msg(std::string("1") + std::string(128, '0'), "integer literal out of range");
}

FLEET_CASE(json, err_wrap_2pow128_plus5) {
  // 2^128 + 5 wrapped to Int64(5) in the base parser.
  expect_json_fail_msg("340282366920938463463374607431768211461", "integer literal out of range");
}

FLEET_CASE(json, err_wrap_negative) {
  expect_json_fail_msg(std::string("-1") + std::string(128, '0'), "integer literal out of range");
}

FLEET_CASE(json, accum_boundary_2pow128) {
  // One below the accumulator's ceiling is still an honest number: it lands on Double.
  auto v = must_json("340282366920938463463374607431768211455");
  FLEET_CHECK(v.is_double());
  // The ceiling itself is a reject, not an approximation.
  expect_json_fail_msg("340282366920938463463374607431768211456", "integer literal out of range");
}

FLEET_CASE(json, int64_max_boundary) {
  auto v = must_json("9223372036854775807");
  FLEET_CHECK(v.is_int64());
  FLEET_CHECK_EQ(v.as_int64(), INT64_MAX);
}

// ---- strtod range (F2): inf never enters Double; flushed zeros stay accepted ----

FLEET_CASE(json, err_exponent_overflow) {
  expect_json_fail_msg("1e999", "number out of range");
  expect_json_fail_msg("-1e999", "number out of range");
}

FLEET_CASE(json, exponent_underflow_accepts_zero) {
  auto p = must_json("1e-999");
  FLEET_CHECK(p.is_double());
  FLEET_CHECK_EQ(p.as_double(), 0.0);
  auto n = must_json("-1e-999");
  FLEET_CHECK(n.is_double());
  FLEET_CHECK_EQ(n.as_double(), 0.0);
  FLEET_CHECK(std::signbit(n.as_double())); // glibc flushes the negative side to -0.0
}

// ---- non-finite emission + literal spellings (F3) ----

FLEET_CASE(json, dump_non_finite_double_is_null) {
  const double inf = std::numeric_limits<double>::infinity();
  const double nan = std::numeric_limits<double>::quiet_NaN();
  FLEET_CHECK(fleet::Json::make_double(inf).is_double()); // the API still accepts it
  FLEET_CHECK_EQ(fleet::Json::make_double(inf).dump(), std::string("null"));
  FLEET_CHECK_EQ(fleet::Json::make_double(-inf).dump(), std::string("null"));
  FLEET_CHECK_EQ(fleet::Json::make_double(nan).dump(), std::string("null"));
  FLEET_CHECK(must_json(fleet::Json::make_double(inf).dump()).is_null()); // emitted text re-parses
}

FLEET_CASE(json, rejects_inf_nan_spellings) {
  expect_json_fail("inf");
  expect_json_fail("-inf");
  expect_json_fail("nan");
  expect_json_fail("NAN");
  expect_json_fail("Infinity");
  expect_json_fail("-Infinity");
}

// ---- emit sanitization (F4): output must re-parse ----

FLEET_CASE(json, dump_invalid_utf8_becomes_replacement_escape) {
  const std::string text = fleet::Json::make_string(std::string("\xFF\xFE")).dump();
  FLEET_CHECK_EQ(text, std::string("\"\\ufffd\\ufffd\""));
  const auto back = must_json(text); // the whole-document UTF-8 gate now lets it through
  FLEET_CHECK_EQ(back.as_string(), std::string("\xEF\xBF\xBD\xEF\xBF\xBD"));
}

FLEET_CASE(json, dump_truncated_utf8_becomes_replacement_escape) {
  // A 3-byte lead plus one continuation: both bytes are bad on their own.
  FLEET_CHECK_EQ(fleet::Json::make_string(std::string("\xE2\x82")).dump(),
                 std::string("\"\\ufffd\\ufffd\""));
}

FLEET_CASE(json, dump_valid_utf8_is_byte_identical) {
  const std::string s = "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"; // 2-, 3- and 4-byte sequences
  const std::string text = fleet::Json::make_string(s).dump();
  FLEET_CHECK_EQ(text, std::string("\"") + s + "\""); // valid bytes still pass raw
  const fleet::Json doc = must_json(text);
  FLEET_CHECK_EQ(doc.as_string(), s);
}

FLEET_CASE(json, dump_nul_escapes_and_roundtrips) {
  std::string s = "a";
  s += '\0';
  s += "b";
  const std::string text = fleet::Json::make_string(s).dump();
  FLEET_CHECK_EQ(text, std::string("\"a\\u0000b\""));
  const fleet::Json doc = must_json(text);
  FLEET_CHECK_EQ(doc.as_string(), s);
}

FLEET_CASE(json, parse_u0000_passthrough_is_unchanged) {
  // JSON is the spec side: an escaped NUL must still become a real 0 byte (TOML rejects it).
  auto v = must_json("\"\\u0000\"");
  FLEET_CHECK(v.is_string());
  FLEET_CHECK_EQ(v.size(), size_t{1});
  FLEET_CHECK_EQ(v.as_string(), std::string("\0", 1));
}

// ---- object member cap (F5) ----

FLEET_CASE(json, err_member_limit) {
  std::string ok = "{";
  for (int i = 0; i < 4096; ++i) {
    if (i)
      ok.push_back(',');
    ok += "\"k" + std::to_string(i) + "\":1";
  }
  ok.push_back('}');
  FLEET_CHECK_EQ(must_json(ok).size(), size_t{4096}); // exactly at the cap parses
  const std::string over = ok.substr(0, ok.size() - 1) + ",\"k9999\":1}";
  expect_json_fail_msg(over, "object member limit");
}

FLEET_CASE(json, err_member_limit_counts_duplicate_occurrences) {
  // The cap counts member occurrences, not distinct keys — that is what bounds the dedup
  // scan (audit J5-b). Same key 4097 times is still a reject.
  std::string s = "{";
  for (int i = 0; i < 4097; ++i) {
    if (i)
      s.push_back(',');
    s += "\"a\":1";
  }
  s.push_back('}');
  expect_json_fail_msg(s, "object member limit");
}

// ---- honest pins of accessor reality (not endorsements) ----

FLEET_CASE(json, as_uint64_on_int64_kind_returns_zero) {
  // Json::as_uint64() is a bare return of u64_ with NO kind check and NO assert, so reading
  // the wrong kind yields the untouched default member — in EVERY build mode. The
  // "assert-guarded under NDEBUG" lore (test_collector.cpp:220-223) is false for Json.
  // Pinned as-is so a future kind-check has to be a deliberate change that updates this.
  auto v = must_json("5");
  FLEET_CHECK(v.is_int64());
  FLEET_CHECK_EQ(v.as_uint64(), uint64_t{0});
  FLEET_CHECK_EQ(fleet::Json::make_double(1.5).as_int64(), int64_t{0});
}

FLEET_CASE(json, uint_kind_not_preserved_by_roundtrip) {
  // The exact footgun: make_uint below int64 max dumps as a plain integer and comes back Int64.
  const auto j = fleet::Json::make_uint(5);
  FLEET_CHECK(j.is_uint64());
  const auto w = must_json(j.dump());
  FLEET_CHECK(!w.is_uint64());
  FLEET_CHECK(w.is_int64());
}

// ---- error shape (G5): the offset re-decode must not silently regress to 0 ----

FLEET_CASE(json, error_offset_is_reported) {
  fleet::Json::ParseErr e1;
  FLEET_CHECK(!fleet::Json::parse("1e999", &e1).has_value());
  FLEET_CHECK_EQ(e1.offset, size_t{5}); // thrown after the token was consumed
  FLEET_CHECK_EQ(e1.message, std::string("number out of range"));

  fleet::Json::ParseErr e2;
  FLEET_CHECK(!fleet::Json::parse("{\"a\":1,\"a\" 2}", &e2).has_value());
  FLEET_CHECK_EQ(e2.offset, size_t{11}); // position of the missing ':'
  FLEET_CHECK_EQ(e2.message, std::string("expected : after key"));

  fleet::Json::ParseErr e3;
  FLEET_CHECK(!fleet::Json::parse("01", &e3).has_value());
  FLEET_CHECK_EQ(e3.offset, size_t{1}); // base behavior: just past the leading 0
}
