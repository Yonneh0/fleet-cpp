#include "core/toml.hpp"

#include <cctype>
#include <cstdlib>

namespace fleet {

const TomlValue* TomlValue::find(std::string_view key) const {
  if (!is_table())
    return nullptr;
  for (const auto& [k, v] : tbl) {
    if (k == key)
      return &v;
  }
  return nullptr;
}

const TomlValue* TomlValue::at(std::string_view dotted) const {
  const TomlValue* cur = this;
  size_t pos = 0;
  while (cur) {
    size_t dot = dotted.find('.', pos);
    std::string_view part =
        dotted.substr(pos, dot == std::string_view::npos ? std::string_view::npos : dot - pos);
    cur = cur->find(part);
    if (dot == std::string_view::npos)
      break;
    pos = dot + 1;
  }
  return cur;
}

namespace {

struct Cursor {
  std::string_view s;
  size_t pos = 0;
  size_t line = 1;
  size_t col = 1;

  bool eof() const { return pos >= s.size(); }
  char peek(size_t n = 0) const { return pos + n < s.size() ? s[pos + n] : '\0'; }
  void advance() {
    if (pos >= s.size())
      return;
    if (s[pos] == '\n') {
      ++line;
      col = 1;
    } else {
      ++col;
    }
    ++pos;
  }
};

struct Parser {
  Cursor c;
  TomlErr* err;
  TomlValue root;
  TomlValue* current = &root; // active table from section headers
  // F6/F7/F8: dotted key path of the statement whose value is being parsed, so value-level
  // rejects name the key (config-law: "config: invalid TOML at line N, col M: ..." must say
  // WHICH key; audit J7-a). Array items inherit their array's key.
  std::string diag_key = "(root)";

  explicit Parser(std::string_view text, TomlErr* e) : c{text, 0, 1, 1}, err(e) {}

  void fail(size_t line, size_t col, std::string msg) {
    if (err && err->message.empty()) {
      err->line = line;
      err->col = col;
      err->message = std::move(msg);
    }
  }
  bool stopped() const { return err && !err->message.empty(); }

  void skip_blank() { // spaces, tabs, comments, newlines
    while (!c.eof()) {
      char ch = c.peek();
      if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
        c.advance();
      } else if (ch == '#') {
        while (!c.eof() && c.peek() != '\n')
          c.advance();
      } else {
        break;
      }
    }
  }

  bool expect_line_end() {
    while (c.peek() == ' ' || c.peek() == '\t' || c.peek() == '\r')
      c.advance();
    if (c.eof())
      return true;
    if (c.peek() == '#') {
      while (!c.eof() && c.peek() != '\n')
        c.advance();
      return true;
    }
    if (c.peek() == '\n')
      return true;
    fail(c.line, c.col, "trailing characters after statement");
    return false;
  }

  static bool bare_key_char(char ch) {
    return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-';
  }

  bool parse_key_part(std::string& out) {
    char ch = c.peek();
    if (ch == '"') {
      return parse_basic_string(out);
    } else if (ch == '\'') {
      return parse_literal_string(out);
    } else if (bare_key_char(ch)) {
      size_t start = c.pos;
      while (bare_key_char(c.peek()))
        c.advance();
      out = std::string(c.s.substr(start, c.pos - start));
      return true;
    }
    fail(c.line, c.col, "expected key");
    return false;
  }

  // Returns true on ok; key path may nest ("a.b.c").
  bool parse_key_path(std::vector<std::string>& parts) {
    std::string part;
    if (!parse_key_part(part))
      return false;
    parts.push_back(std::move(part));
    for (;;) {
      while (c.peek() == ' ' || c.peek() == '\t')
        c.advance();
      if (c.peek() != '.')
        break;
      c.advance();
      while (c.peek() == ' ' || c.peek() == '\t')
        c.advance();
      if (!parse_key_part(part))
        return false;
      parts.push_back(std::move(part));
    }
    return true;
  }

  static void utf8_append(std::string& out, uint32_t cp) {
    if (cp <= 0x7f) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ff) {
      out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
      out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
      out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
  }

  bool parse_hex(size_t n, uint32_t& out) {
    out = 0;
    for (size_t k = 0; k < n; ++k) {
      char ch = c.peek();
      if (!std::isxdigit(static_cast<unsigned char>(ch))) {
        fail(c.line, c.col, "invalid unicode escape");
        return false;
      }
      out = out * 16 + (ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10);
      c.advance();
    }
    return true;
  }

  bool parse_basic_string(std::string& out) {
    size_t sl = c.line, sc = c.col;
    c.advance(); // "
    while (!c.eof() && c.peek() != '"') {
      char ch = c.peek();
      if (ch == '\n') {
        fail(sl, sc, "unterminated string");
        return false;
      }
      if (ch == '\\') {
        c.advance();
        char e = c.peek();
        c.advance();
        switch (e) {
        case '"':
          out.push_back('"');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 'u':
        case 'U': {
          // F8: validate the unicode escapes (backslash-u 4 hex digits, backslash-U 8).
          // Reject > 0x10FFFF, reject NUL (config -> sshx c_str() is the truncation
          // hazard), reject unpaired surrogates; a valid PAIR (D800-DBFF followed by
          // DC00-DFFF) becomes one canonical UTF-8 4-byte sequence. The simple escapes
          // above (b f n r t backslash quote) are unchanged. JSON-side NUL passthrough is
          // untouched (spec) — this rejection is TOML-only.
          uint32_t cp;
          if (!parse_hex(e == 'u' ? 4 : 8, cp))
            return false;
          if (cp > 0x10FFFF) {
            fail(c.line, c.col, "unicode escape out of range in key '" + diag_key + "'");
            return false;
          }
          if (cp == 0) {
            fail(c.line, c.col,
                 "NUL escape is not allowed in TOML strings, key '" + diag_key + "'");
            return false;
          }
          if (cp >= 0xD800 && cp <= 0xDBFF) { // leading surrogate — must pair
            if (c.peek() != '\\' || c.peek(1) != 'u') {
              fail(c.line, c.col, "lone surrogate escape in key '" + diag_key + "'");
              return false;
            }
            c.advance(); // backslash
            c.advance(); // u
            uint32_t lo;
            if (!parse_hex(4, lo))
              return false;
            if (lo < 0xDC00 || lo > 0xDFFF) {
              fail(c.line, c.col, "lone surrogate escape (bad trail) in key '" + diag_key + "'");
              return false;
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            fail(c.line, c.col, "lone surrogate escape (trail first) in key '" + diag_key + "'");
            return false;
          }
          utf8_append(out, cp);
          break;
        }
        default:
          fail(c.line, c.col - 1, "unknown escape");
          return false;
        }
      } else {
        if (static_cast<unsigned char>(ch) < 0x20) {
          fail(c.line, c.col, "control character in string");
          return false;
        }
        out.push_back(ch);
        c.advance();
      }
    }
    if (c.eof()) {
      fail(sl, sc, "unterminated string");
      return false;
    }
    c.advance(); // closing "
    return true;
  }

  bool parse_literal_string(std::string& out) {
    size_t sl = c.line, sc = c.col;
    c.advance(); // '
    while (!c.eof() && c.peek() != '\'') {
      char ch = c.peek();
      if (ch == '\n') {
        fail(sl, sc, "unterminated literal string");
        return false;
      }
      if (static_cast<unsigned char>(ch) < 0x20 && ch != '\t') {
        // F8-adjacent: the RAW-NUL door. The escape above refuses a NUL typed as an escape;
        // a NUL byte written raw inside single quotes must not reach a config string either
        // (identical sshx c_str() truncation hazard). Tab stays legal per TOML.
        fail(c.line, c.col, "control character in literal string");
        return false;
      }
      out.push_back(ch);
      c.advance();
    }
    if (c.eof()) {
      fail(sl, sc, "unterminated literal string");
      return false;
    }
    c.advance(); // closing '
    return true;
  }

  bool parse_number(TomlValue& v) {
    size_t start = c.pos;
    bool is_float = false;
    if (c.peek() == '+' || c.peek() == '-')
      c.advance();
    while (std::isdigit(static_cast<unsigned char>(c.peek())) || c.peek() == '_')
      c.advance();
    if (c.peek() == '.') {
      is_float = true;
      c.advance();
      while (std::isdigit(static_cast<unsigned char>(c.peek())) || c.peek() == '_')
        c.advance();
    }
    if (c.peek() == 'e' || c.peek() == 'E') {
      is_float = true;
      c.advance();
      if (c.peek() == '+' || c.peek() == '-')
        c.advance();
      while (std::isdigit(static_cast<unsigned char>(c.peek())))
        c.advance();
    }
    std::string tok(c.s.substr(start, c.pos - start));
    std::string clean;
    for (char ch : tok) {
      if (ch != '_')
        clean.push_back(ch);
    }
    if (clean.empty() || clean == "+" || clean == "-") {
      fail(c.line, c.col, "bad number");
      return false;
    }
    // F6: no leading zeros, int OR float ("01", "-0123", "01.5" are errors). A lone 0 and 0.5
    // stay legal. JSON refuses the same input (json.cpp), so accepting them here made the two
    // readers disagree and turned "serve.port = 08080" into a silent 8080.
    size_t d0 = (clean[0] == '+' || clean[0] == '-') ? 1 : 0;
    if (clean.size() > d0 + 1 && clean[d0] == '0' &&
        std::isdigit(static_cast<unsigned char>(clean[d0 + 1]))) {
      fail(c.line, c.col,
           "leading zeros are not allowed for key '" + diag_key + "' (value '" + clean + "')");
      return false;
    }
    if (is_float) {
      char* end = nullptr;
      v.d = std::strtod(clean.c_str(), &end);
      if (end != clean.c_str() + clean.size()) {
        fail(c.line, c.col, "bad float");
        return false;
      }
      v.kind = TomlValue::Kind::Float;
    } else {
      bool neg = clean[0] == '-';
      size_t i0 = (clean[0] == '+' || clean[0] == '-') ? 1 : 0;
      if (i0 >= clean.size()) {
        fail(c.line, c.col, "bad int");
        return false;
      }
      // F7: accumulate in uint64_t (well-defined) with the range test BEFORE the multiply/add,
      // so there is no signed-overflow UB and out-of-range input is REJECTED, not wrapped. The
      // magnitude limit is 2^63 for negatives (so INT64_MIN itself still parses) and INT64_MAX
      // otherwise: 9223372036854775808 is an error, 9223372036854775807 is not.
      uint64_t val = 0;
      const uint64_t limit = neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
      for (size_t i = i0; i < clean.size(); ++i) {
        const unsigned d = static_cast<unsigned>(clean[i] - '0');
        if (val > (limit - d) / 10) {
          fail(c.line, c.col,
               "integer out of int64 range for key '" + diag_key + "' (value '" + clean + "')");
          return false;
        }
        val = val * 10 + d;
      }
      v.i = neg ? static_cast<int64_t>(-val) : static_cast<int64_t>(val); // -val: unsigned, defined
      v.kind = TomlValue::Kind::Int;
    }
    return true;
  }

  bool parse_array(TomlValue& v) {
    c.advance(); // [
    v.kind = TomlValue::Kind::Array;
    for (;;) {
      skip_blank();
      if (c.peek() == ']') {
        c.advance();
        return true;
      }
      TomlValue item;
      if (!parse_value(item))
        return false;
      v.arr.push_back(std::move(item));
      skip_blank();
      if (c.peek() == ',') {
        c.advance();
        continue;
      }
      if (c.peek() == ']') {
        c.advance();
        return true;
      }
      fail(c.line, c.col, "expected , or ] in array");
      return false;
    }
  }

  bool parse_value(TomlValue& v) {
    if (stopped())
      return false;
    char ch = c.peek();
    if (ch == '"') {
      v.kind = TomlValue::Kind::String;
      return parse_basic_string(v.str);
    }
    if (ch == '\'') {
      v.kind = TomlValue::Kind::String;
      return parse_literal_string(v.str);
    }
    if (c.s.substr(c.pos, 4) == "true") {
      c.advance();
      c.advance();
      c.advance();
      c.advance();
      v.kind = TomlValue::Kind::Bool;
      v.b = true;
      return true;
    }
    if (c.s.substr(c.pos, 5) == "false") {
      for (int k = 0; k < 5; ++k)
        c.advance();
      v.kind = TomlValue::Kind::Bool;
      v.b = false;
      return true;
    }
    if (ch == '[')
      return parse_array(v);
    if (ch == '{') {
      fail(c.line, c.col, "inline tables are not supported");
      return false;
    }
    if (ch == '+' || ch == '-' || std::isdigit(static_cast<unsigned char>(ch)))
      return parse_number(v);
    fail(c.line, c.col, "unexpected value token");
    return false;
  }

  // Navigate (creating tables) along key path under base.
  TomlValue* descend(TomlValue* base, const std::vector<std::string>& parts) {
    TomlValue* cur = base;
    for (size_t i = 0; i < parts.size(); ++i) {
      const std::string& key = parts[i];
      const TomlValue* found = cur->find(key);
      if (!found) {
        cur->tbl.emplace_back(key, TomlValue{});
        cur = &cur->tbl.back().second;
        cur->kind = TomlValue::Kind::Table;
        continue;
      }
      // mutable lookup: const find is safe, but we need a pointer into tbl
      for (auto& [k, v] : cur->tbl) {
        if (k == key) {
          if (!v.is_table()) {
            fail(c.line, c.col, "cannot extend non-table key");
            return nullptr;
          }
          cur = &v;
          break;
        }
      }
    }
    return cur;
  }

  // J7-a: dotted key path for error messages ("serve.port"), used by diag_key and by the
  // table-header rejects, which have the path in hand but used to report position only.
  static std::string join_path(const std::vector<std::string>& parts) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
      if (i)
        out.push_back('.');
      out += parts[i];
    }
    return out;
  }

  bool parse_statement() {
    if (c.peek() == '[') {
      bool array_table = c.peek(1) == '[';
      size_t steps = array_table ? 2 : 1;
      for (size_t k = 0; k < steps; ++k)
        c.advance();
      std::vector<std::string> parts;
      if (!parse_key_path(parts))
        return false;
      while (c.peek() == ' ' || c.peek() == '\t')
        c.advance();
      if (c.peek() != ']') {
        fail(c.line, c.col, "unterminated table header");
        return false;
      }
      c.advance();
      if (array_table) {
        if (c.peek() != ']') {
          fail(c.line, c.col, "unterminated array-of-tables header");
          return false;
        }
        c.advance();
      }
      if (!expect_line_end())
        return false;
      std::vector<std::string> parent_path(parts.begin(), parts.end() - 1);
      TomlValue* parent = descend(&root, parent_path);
      if (!parent)
        return false;
      const std::string& leaf = parts.back();
      TomlValue* existing = nullptr;
      for (auto& [k, v] : parent->tbl) {
        if (k == leaf) {
          existing = &v;
          break;
        }
      }
      if (array_table) {
        if (existing && !existing->is_array()) {
          fail(c.line, c.col, "redeclared key as array-of-tables");
          return false;
        }
        if (!existing) {
          parent->tbl.emplace_back(leaf, TomlValue{});
          existing = &parent->tbl.back().second;
          existing->kind = TomlValue::Kind::Array;
        }
        existing->arr.emplace_back();
        existing->arr.back().kind = TomlValue::Kind::Table;
        current = &existing->arr.back();
      } else {
        if (existing) {
          fail(c.line, c.col,
               "table redeclared '" + join_path(parts) + "'"); // J7-a: name the table
          return false;
        }
        TomlValue* t = descend(&root, parts);
        if (!t)
          return false;
        current = t;
      }
      return true;
    }

    std::vector<std::string> parts;
    if (!parse_key_path(parts))
      return false;
    diag_key = join_path(parts);
    while (c.peek() == ' ' || c.peek() == '\t')
      c.advance();
    if (c.peek() != '=') {
      fail(c.line, c.col, "expected = after key");
      return false;
    }
    c.advance();
    while (c.peek() == ' ' || c.peek() == '\t')
      c.advance();
    TomlValue v;
    if (!parse_value(v))
      return false;
    if (!expect_line_end())
      return false;
    TomlValue* table =
        parts.size() > 1
            ? descend(current, std::vector<std::string>(parts.begin(), parts.end() - 1))
            : current;
    if (!table)
      return false;
    const std::string& key = parts.back();
    if (table->find(key)) {
      fail(c.line, c.col, "duplicate key '" + diag_key + "'"); // J7-a: name the key
      return false;
    }
    table->tbl.emplace_back(key, std::move(v));
    return true;
  }
};

} // namespace

std::optional<Toml> Toml::parse(std::string_view text, TomlErr* err) {
  if (text.substr(0, 3) == "\xEF\xBB\xBF")
    text.remove_prefix(3);
  Toml t;
  Parser p(text, err);
  for (;;) {
    p.skip_blank();
    if (p.c.eof())
      break;
    size_t before = p.c.pos;
    if (!p.parse_statement())
      return std::nullopt;
    if (p.c.pos == before) { // safety: no progress
      p.fail(p.c.line, p.c.col, "parser made no progress");
      return std::nullopt;
    }
  }
  t.root_ = std::move(p.root);
  return t;
}

} // namespace fleet
