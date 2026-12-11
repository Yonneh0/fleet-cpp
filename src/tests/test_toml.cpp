#include "core/test.hpp"
#include "core/toml.hpp"

#include <cstdint>
#include <string>

namespace {

fleet::Toml must_parse(std::string_view s) {
  fleet::TomlErr err;
  auto t = fleet::Toml::parse(s, &err);
  if (!t.has_value()) {
    throw fleet::AssertionFail("parse failed: line " + std::to_string(err.line) + " col " +
                               std::to_string(err.col) + ": " + err.message +
                               " input: " + std::string(s));
  }
  return *t;
}

void expect_fail(std::string_view s) {
  fleet::TomlErr err;
  auto t = fleet::Toml::parse(s, &err);
  FLEET_CHECK(!t.has_value());
  FLEET_CHECK(!err.message.empty());
  FLEET_CHECK(err.line > 0);
}

// Config-law shape: the reject must carry the KEY, not only the position (audit J7-a).
// Pass the key quoted, e.g. "'serve.port'", so a substring of another word cannot pass.
void expect_fail_naming(std::string_view s, std::string_view needle) {
  fleet::TomlErr err;
  auto t = fleet::Toml::parse(s, &err);
  FLEET_CHECK(!t.has_value());
  FLEET_CHECK(err.message.find(needle) != std::string::npos);
  FLEET_CHECK(err.line > 0);
}

} // namespace

FLEET_CASE(toml, parses_kv_string) {
  auto t = must_parse("name = \"fleet\"\n");
  auto* v = t.root().find("name");
  FLEET_CHECK(v != nullptr);
  FLEET_CHECK(v->is_string());
  FLEET_CHECK_EQ(v->as_string(), std::string("fleet"));
}

FLEET_CASE(toml, parses_signed_ints) {
  auto t = must_parse("a = 42\nb = -3\nc = +7\n");
  FLEET_CHECK_EQ(t.root().find("a")->as_int(), int64_t{42});
  FLEET_CHECK_EQ(t.root().find("b")->as_int(), int64_t{-3});
  FLEET_CHECK_EQ(t.root().find("c")->as_int(), int64_t{7});
}

FLEET_CASE(toml, parses_underscore_int) {
  auto t = must_parse("n = 1_000_000\n");
  FLEET_CHECK_EQ(t.root().find("n")->as_int(), int64_t{1000000});
}

FLEET_CASE(toml, parses_floats) {
  auto t = must_parse("x = 3.14\ny = 1e3\nz = -0.5\n");
  FLEET_CHECK(t.root().find("x")->is_float());
  FLEET_CHECK(t.root().find("y")->is_float());
  FLEET_CHECK(t.root().find("z")->is_float());
}

FLEET_CASE(toml, parses_bools) {
  auto t = must_parse("on = true\noff = false\n");
  FLEET_CHECK(t.root().find("on")->as_bool());
  FLEET_CHECK(!t.root().find("off")->as_bool());
}

FLEET_CASE(toml, comments_and_blanks) {
  auto t = must_parse("# lead\n\nkey = 1 # trailing\n\n# tail\n");
  FLEET_CHECK_EQ(t.root().find("key")->as_int(), int64_t{1});
}

FLEET_CASE(toml, literal_string_is_raw) {
  auto t = must_parse("path = 'C:\\projects\\docs'\n");
  FLEET_CHECK_EQ(t.root().find("path")->as_string(), std::string("C:\\projects\\docs"));
}

FLEET_CASE(toml, basic_string_escapes) {
  auto t = must_parse("s = \"a\\nb\\t\\\\\\\"q\\\" \\u00e9\"\n");
  const std::string& v = t.root().find("s")->as_string();
  FLEET_CHECK_EQ(v, std::string("a\nb\t\\\"q\" \xC3\xA9"));
}

FLEET_CASE(toml, quoted_key_keeps_dot) {
  auto t = must_parse("\"my.key\" = 5\n");
  FLEET_CHECK(t.root().find("my.key") != nullptr);
  FLEET_CHECK(t.root().find("my") == nullptr);
}

FLEET_CASE(toml, dotted_key_nests) {
  auto t = must_parse("a.b.c = 5\n");
  const auto* v = t.root().at("a.b.c");
  FLEET_CHECK(v != nullptr);
  FLEET_CHECK_EQ(v->as_int(), int64_t{5});
}

FLEET_CASE(toml, section_table) {
  auto t = must_parse("[host]\nid = \"r9\"\nport = 8080\n");
  const auto* h = t.root().find("host");
  FLEET_CHECK(h && h->is_table());
  FLEET_CHECK_EQ(h->find("id")->as_string(), std::string("r9"));
  FLEET_CHECK_EQ(h->find("port")->as_int(), int64_t{8080});
}

FLEET_CASE(toml, array_of_tables) {
  auto t = must_parse("[[host]]\nid = \"r9\"\n[[host]]\nid = \"nuc\"\nserve = true\n");
  const auto* a = t.root().find("host");
  FLEET_CHECK(a && a->is_array());
  FLEET_CHECK_EQ(a->as_array().size(), size_t{2});
  FLEET_CHECK_EQ(a->as_array()[0].find("id")->as_string(), std::string("r9"));
  FLEET_CHECK(a->as_array()[0].find("serve") == nullptr);
  FLEET_CHECK(a->as_array()[1].find("serve")->as_bool());
}

FLEET_CASE(toml, array_values_multiline_trailing_comma) {
  auto t = must_parse("ports = [\n  1,\n  2,\n  3,  # ok\n]\n");
  const auto* p = t.root().find("ports");
  FLEET_CHECK(p && p->is_array());
  FLEET_CHECK_EQ(p->as_array().size(), size_t{3});
  FLEET_CHECK_EQ(p->as_array()[2].as_int(), int64_t{3});
}

FLEET_CASE(toml, keys_stay_in_section) {
  auto t = must_parse("[sec]\nnext = 1\n");
  const auto* s = t.root().find("sec");
  FLEET_CHECK(s && s->is_table());
  FLEET_CHECK_EQ(s->entries().size(), size_t{1});
  FLEET_CHECK_EQ(s->find("next")->as_int(), int64_t{1});
  FLEET_CHECK(t.root().find("next") == nullptr);
}

FLEET_CASE(toml, crlf_endings) {
  auto t = must_parse("a = 1\r\n[b]\r\nc = \"x\"\r\n");
  FLEET_CHECK_EQ(t.root().find("a")->as_int(), int64_t{1});
  FLEET_CHECK_EQ(t.root().at("b.c")->as_string(), std::string("x"));
}

FLEET_CASE(toml, utf8_bom_is_stripped) {
  auto t = must_parse("\xEF\xBB\xBFkey = 2\n");
  FLEET_CHECK_EQ(t.root().find("key")->as_int(), int64_t{2});
}

FLEET_CASE(toml, err_unterminated_string) { expect_fail("s = \"abc\n"); }
FLEET_CASE(toml, err_missing_value) { expect_fail("k =\n"); }
FLEET_CASE(toml, err_trailing_garbage) { expect_fail("k = 1 2\n"); }
FLEET_CASE(toml, err_duplicate_key) { expect_fail("a = 1\na = 2\n"); }
FLEET_CASE(toml, err_table_redeclared) { expect_fail("[a]\n[a]\n"); }
FLEET_CASE(toml, err_bad_array_separator) { expect_fail("p = [1,,2]\n"); }
FLEET_CASE(toml, err_open_array) { expect_fail("p = [1,2\n"); }
FLEET_CASE(toml, err_inline_table_rejected) { expect_fail("t = { a = 1 }\n"); }
FLEET_CASE(toml, err_empty_key) { expect_fail("= 5\n"); }

FLEET_CASE(toml, err_control_char_in_string) {
  std::string s = "\"a";
  s += '\x01';
  s += "b\"";
  expect_fail(s);
}

FLEET_CASE(toml, err_mismatched_array_table_header) { expect_fail("[[host]\nid = 1\n"); }

// ---- leading zeros (F6): rejected for ints AND floats, and the message names the key ----

FLEET_CASE(toml, err_leading_zero_int) {
  expect_fail_naming("port = 01\n", "'port'");
  expect_fail_naming("n = 007\n", "'n'");
}

FLEET_CASE(toml, err_leading_zero_float) { expect_fail_naming("x = 01.5\n", "'x'"); }

FLEET_CASE(toml, err_leading_zero_signed) {
  expect_fail_naming("y = -0123\n", "'y'");
  expect_fail_naming("z = +01\n", "'z'");
}

FLEET_CASE(toml, leading_zero_single_and_fraction_ok) {
  auto t = must_parse("a = 0\nb = 0.5\nc = -0\nd = +0\ne = 0.0\n");
  FLEET_CHECK_EQ(t.root().find("a")->as_int(), int64_t{0});
  FLEET_CHECK(t.root().find("b")->is_float());
  FLEET_CHECK_EQ(t.root().find("b")->as_float(), 0.5);
  FLEET_CHECK_EQ(t.root().find("c")->as_int(), int64_t{0});
  FLEET_CHECK_EQ(t.root().find("d")->as_int(), int64_t{0});
  FLEET_CHECK_EQ(t.root().find("e")->as_float(), 0.0);
}

FLEET_CASE(toml, err_leading_zero_dotted_names_full_path) {
  expect_fail_naming("serve.port = 08080\n", "'serve.port'");
}

// ---- int64 range (F7): extremes exact, 2^63 a reject, no signed-overflow UB ----

FLEET_CASE(toml, int64_boundaries_ok) {
  auto t = must_parse("a = 9223372036854775807\nb = -9223372036854775808\n");
  FLEET_CHECK(t.root().find("a")->is_int());
  FLEET_CHECK_EQ(t.root().find("a")->as_int(), INT64_MAX);
  FLEET_CHECK(t.root().find("b")->is_int());
  FLEET_CHECK_EQ(t.root().find("b")->as_int(), INT64_MIN);
}

FLEET_CASE(toml, err_int64_overflow) { expect_fail_naming("x = 9223372036854775808\n", "'x'"); }

FLEET_CASE(toml, err_int64_underflow) { expect_fail_naming("x = -9223372036854775809\n", "'x'"); }

FLEET_CASE(toml, err_int64_overflow_in_array_names_key) {
  expect_fail_naming("ports = [1, 99999999999999999999999999]\n", "'ports'");
}

// ---- string escape validation (F8) ----

FLEET_CASE(toml, err_escape_lone_surrogate) { expect_fail_naming("s = \"\\uD800\"\n", "'s'"); }

FLEET_CASE(toml, err_escape_out_of_range) { expect_fail("s = \"\\U00110000\"\n"); }

FLEET_CASE(toml, err_escape_nul) {
  expect_fail("s = \"\\u0000\"\n");
  expect_fail("s = \"\\U00000000\"\n");
}

FLEET_CASE(toml, surrogate_pair_encodes_utf8) {
  auto t = must_parse("a = \"\\uD83D\\uDE00\"\nb = \"\\U0001F600\"\n");
  FLEET_CHECK_EQ(t.root().find("a")->as_string(), std::string("\xF0\x9F\x98\x80"));
  FLEET_CHECK_EQ(t.root().find("b")->as_string(), std::string("\xF0\x9F\x98\x80"));
}

FLEET_CASE(toml, err_escape_bad_surrogate_trail) { expect_fail("s = \"\\uD83D\\u0041\"\n"); }

FLEET_CASE(toml, err_escape_trail_first) { expect_fail("s = \"\\uDC00\"\n"); }

FLEET_CASE(toml, err_raw_nul_in_literal_string) {
  // The raw-NUL door (single quotes): a NUL typed as an escape is refused by the escape
  // check, and a NUL typed raw inside '...' is refused here — same sshx c_str() hazard.
  std::string s = "p = 'a";
  s += '\0';
  s += "b'\n";
  expect_fail(s);
}

FLEET_CASE(toml, escape_simple_set_unchanged) {
  auto t = must_parse("s = \"\\b\\f\\n\\r\\t\\\\\\\"\"\n");
  FLEET_CHECK_EQ(t.root().find("s")->as_string(), std::string("\b\f\n\r\t\\\""));
}

// ---- error messages name the key/table (J7-a) ----

FLEET_CASE(toml, err_duplicate_key_names_key) { expect_fail_naming("a = 1\na = 2\n", "'a'"); }

FLEET_CASE(toml, err_table_redeclared_names_table) { expect_fail_naming("[a]\n[a]\n", "'a'"); }
