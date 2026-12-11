#pragma once
#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet {

// Strict-TOML subset for fleet config (PLAN §7): strings, ints, floats, bools, arrays,
// [tables], [[array-of-tables]], dotted keys, comments. Anything else fails closed.
// No inline tables, no multiline strings — unsupported constructs are ERRORS, not warnings.
// Ints: no leading zeros ("01", "01.5", "-0123" are errors; "0" and "0.5" are legal) and no
// wrap: out of int64 range is an error. Strings: the backslash-u / backslash-U escapes are
// validated — no NUL, no lone surrogates, at most 0x10FFFF; a valid surrogate
// pair encodes as a 4-byte UTF-8 sequence. Value-level rejects name the key they belong to.
class TomlValue {
public:
  enum class Kind { String, Int, Float, Bool, Array, Table };

  Kind kind = Kind::Table;
  std::string str;
  int64_t i = 0;
  double d = 0;
  bool b = false;
  std::vector<TomlValue> arr;
  std::vector<std::pair<std::string, TomlValue>> tbl; // order preserved

  bool is_string() const { return kind == Kind::String; }
  bool is_int() const { return kind == Kind::Int; }
  bool is_float() const { return kind == Kind::Float; }
  bool is_bool() const { return kind == Kind::Bool; }
  bool is_array() const { return kind == Kind::Array; }
  bool is_table() const { return kind == Kind::Table; }

  const std::string& as_string() const {
    assert(is_string());
    return str;
  }
  int64_t as_int() const {
    assert(is_int());
    return i;
  }
  double as_float() const {
    assert(is_float());
    return d;
  }
  bool as_bool() const {
    assert(is_bool());
    return b;
  }
  const std::vector<TomlValue>& as_array() const {
    assert(is_array());
    return arr;
  }
  const std::vector<std::pair<std::string, TomlValue>>& entries() const {
    assert(is_table());
    return tbl;
  }

  const TomlValue* find(std::string_view key) const;  // table only; nullptr otherwise
  const TomlValue* at(std::string_view dotted) const; // "a.b.c" walk; nullptr if any step missing
};

struct TomlErr {
  size_t line = 0;
  size_t col = 0;
  std::string message;
};

class Toml {
public:
  static std::optional<Toml> parse(std::string_view text, TomlErr* err = nullptr);
  const TomlValue& root() const { return root_; }

private:
  TomlValue root_;
};

} // namespace fleet
