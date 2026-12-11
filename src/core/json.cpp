#include "core/json.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <format>
#include <stdexcept>

namespace fleet {

namespace {

bool utf8_valid(std::string_view s, size_t& bad_off) {
  const auto* p = reinterpret_cast<const unsigned char*>(s.data());
  size_t n = s.size(), i = 0;
  while (i < n) {
    unsigned char c = p[i];
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t len;
    unsigned cp;
    if ((c & 0xE0) == 0xC0) {
      len = 2;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      len = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      len = 4;
      cp = c & 0x07;
    } else {
      bad_off = i;
      return false;
    }
    if (i + len > n) {
      bad_off = i;
      return false;
    }
    for (size_t k = 1; k < len; ++k) {
      if ((p[i + k] & 0xC0) != 0x80) {
        bad_off = i;
        return false;
      }
      cp = (cp << 6) | (p[i + k] & 0x3F);
    }
    if (len == 2 && cp < 0x80) {
      bad_off = i;
      return false;
    } // overlong
    if (len == 3 && cp < 0x800) {
      bad_off = i;
      return false;
    } // overlong
    if (len == 4 && cp < 0x10000) {
      bad_off = i;
      return false;
    } // overlong
    if (cp >= 0xD800 && cp <= 0xDFFF) {
      bad_off = i;
      return false;
    } // encoded surrogate
    if (cp > 0x10FFFF) {
      bad_off = i;
      return false;
    }
    i += len;
  }
  return true;
}

// F4 helper: length of the canonical UTF-8 sequence starting at s[i], or 0 when the bytes
// there are not valid UTF-8 (bad lead, truncated, bad continuation, overlong, encoded
// surrogate, > 0x10FFFF). Same rules as utf8_valid, applied to one sequence at a time.
size_t utf8_seq_len(std::string_view s, size_t i) {
  const auto* p = reinterpret_cast<const unsigned char*>(s.data());
  unsigned char c = p[i];
  if (c < 0x80)
    return 1;
  size_t len;
  uint32_t cp;
  if ((c & 0xE0) == 0xC0) {
    len = 2;
    cp = c & 0x1F;
  } else if ((c & 0xF0) == 0xE0) {
    len = 3;
    cp = c & 0x0F;
  } else if ((c & 0xF8) == 0xF0) {
    len = 4;
    cp = c & 0x07;
  } else
    return 0;
  if (i + len > s.size())
    return 0;
  for (size_t k = 1; k < len; ++k) {
    if ((p[i + k] & 0xC0) != 0x80)
      return 0;
    cp = (cp << 6) | (p[i + k] & 0x3F);
  }
  if (len == 2 && cp < 0x80)
    return 0; // overlong
  if (len == 3 && cp < 0x800)
    return 0; // overlong
  if (len == 4 && cp < 0x10000)
    return 0; // overlong
  if (cp >= 0xD800 && cp <= 0xDFFF)
    return 0; // encoded surrogate
  if (cp > 0x10FFFF)
    return 0;
  return len;
}

constexpr int kMaxDepth = 200;
constexpr size_t kMaxMembers = 4096; // F5: per-object member cap; bounds the dedup scan (J5-b)

struct Ctx {
  std::string_view s;
  size_t pos = 0;
  size_t depth = 0;
  bool dup = false;

  bool eof() const { return pos >= s.size(); }
  char peek() const { return eof() ? '\0' : s[pos]; }

  void skip_ws() {
    while (!eof()) {
      char c = s[pos];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        ++pos;
      else
        break;
    }
  }

  std::runtime_error err(std::string msg) const {
    return std::runtime_error(std::to_string(pos) + ": " + msg);
  }

  bool eat(char c) {
    if (peek() != c)
      return false;
    ++pos;
    return true;
  }
};

// F2: strtod with range discipline. errno is cleared before the call, then:
//  - ERANGE + non-finite result  -> exponent OVERFLOW ("1e999"): parse error. No ±inf
//    ever enters Double, so dump() can never be handed a non-finite by the parser.
//  - ERANGE + finite result      -> underflow flushed to 0 ("-1e-999"): ACCEPTED as
//    Double 0.0/-0.0. errno cannot tell the two directions apart on its own, so the
//    branch distinguishes them on the result: overflow is always ±inf, underflow is
//    always finite (0 or subnormal), and a flushed 0 is still an honest value.
double strtod_strict(const std::string& tok, Ctx& c) {
  errno = 0;
  double d = std::strtod(tok.c_str(), nullptr);
  const bool range_err = errno == ERANGE;
  errno = 0; // do not leave our errno use for others to misread
  if (range_err && !std::isfinite(d))
    throw c.err("number out of range");
  return d;
}

void utf8_append(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

bool hex4(Ctx& c, uint32_t& out) {
  out = 0;
  for (int k = 0; k < 4; ++k) {
    char ch = c.peek();
    int v;
    if (ch >= '0' && ch <= '9')
      v = ch - '0';
    else if (ch >= 'a' && ch <= 'f')
      v = ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F')
      v = ch - 'A' + 10;
    else
      throw c.err("invalid \\u escape");
    out = out * 16 + static_cast<uint32_t>(v);
    ++c.pos;
  }
  return true;
}

Json parse_string(Ctx& c) {
  ++c.pos; // opening quote
  std::string out;
  while (true) {
    if (c.eof())
      throw c.err("unterminated string");
    char ch = c.peek();
    if (ch == '"') {
      ++c.pos;
      return Json::make_string(std::move(out));
    }
    if (ch == '\\') {
      ++c.pos;
      char e = c.peek();
      ++c.pos;
      switch (e) {
      case '"':
        out.push_back('"');
        break;
      case '\\':
        out.push_back('\\');
        break;
      case '/':
        out.push_back('/');
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u': {
        uint32_t cp;
        hex4(c, cp);
        if (cp >= 0xD800 && cp <= 0xDBFF) { // leading surrogate — must pair
          if (c.peek() != '\\')
            throw c.err("lone surrogate (no escape follows)");
          ++c.pos;
          if (c.peek() != 'u') {
            --c.pos;
            throw c.err("lone surrogate (not \\u)");
          }
          ++c.pos;
          uint32_t lo;
          hex4(c, lo);
          if (lo < 0xDC00 || lo > 0xDFFF)
            throw c.err("lone surrogate (bad trail)");
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          throw c.err("lone surrogate (trail first)");
        }
        utf8_append(out, cp);
        break;
      }
      default:
        throw c.err("unknown escape");
      }
    } else if (static_cast<unsigned char>(ch) < 0x20) {
      throw c.err("control char in string");
    } else {
      out.push_back(ch);
      ++c.pos;
    }
  }
}

Json parse_number(Ctx& c) {
  size_t start = c.pos;
  if (c.peek() == '+')
    throw c.err("leading + not allowed");
  bool neg = c.eat('-');
  if (c.peek() < '0' || c.peek() > '9')
    throw c.err("bad number start");
  if (c.peek() == '0') {
    ++c.pos;
    if (c.peek() >= '0' && c.peek() <= '9')
      throw c.err("leading zero");
  } else {
    while (c.peek() >= '0' && c.peek() <= '9')
      ++c.pos;
  }
  bool is_double = false;
  if (c.peek() == '.') {
    is_double = true;
    ++c.pos;
    if (c.peek() < '0' || c.peek() > '9')
      throw c.err("digit after .");
    while (c.peek() >= '0' && c.peek() <= '9')
      ++c.pos;
  }
  if (c.peek() == 'e' || c.peek() == 'E') {
    is_double = true;
    ++c.pos;
    if (c.peek() == '+' || c.peek() == '-')
      ++c.pos;
    if (c.peek() < '0' || c.peek() > '9')
      throw c.err("digit in exponent");
    while (c.peek() >= '0' && c.peek() <= '9')
      ++c.pos;
  }
  std::string tok(c.s.substr(start, c.pos - start));
  if (!is_double) {
    // F1: the accumulator must never wrap. Check BEFORE the multiply/add: a magnitude the
    // 128-bit accumulator cannot hold is a parse error (never clamped, never silently
    // wrapped — 10^128 and 2^128+5 used to arrive as Int64(0) and Int64(5)).
    const __uint128_t kAccumMax = ~(__uint128_t)0;
    __uint128_t v = 0;
    for (char ch : tok) {
      if (ch < '0' || ch > '9')
        continue;
      const unsigned d = static_cast<unsigned>(ch - '0');
      if (v > (kAccumMax - d) / 10)
        throw c.err("integer literal out of range");
      v = v * 10 + d;
    }
    if (neg) {
      if (v <= (__uint128_t)INT64_MAX + 1)
        return Json::make_int(-(__int128_t)v);
      return Json::make_double(strtod_strict(tok, c));
    }
    if (v <= (__uint128_t)UINT64_MAX) {
      uint64_t u = (uint64_t)v;
      if (u <= (uint64_t)INT64_MAX)
        return Json::make_int((int64_t)u);
      return Json::make_uint(u);
    }
  }
  return Json::make_double(strtod_strict(tok, c));
}

Json parse_value(Ctx& c);

Json parse_array(Ctx& c) {
  ++c.pos; // [
  std::vector<Json> items;
  c.skip_ws();
  if (c.eat(']'))
    return Json::make_array(std::move(items));
  while (true) {
    items.push_back(parse_value(c));
    c.skip_ws();
    if (c.eat(',')) {
      c.skip_ws();
      continue;
    }
    if (c.eat(']'))
      return Json::make_array(std::move(items));
    throw c.err("expected , or ] in array");
  }
}

Json parse_object(Ctx& c) {
  ++c.pos; // {
  std::vector<Json::Pair> members;
  c.skip_ws();
  if (c.eat('}'))
    return Json::make_object(std::move(members));
  size_t seen = 0;
  while (true) {
    // F5: hard cap on members per object. Counted per member OCCURRENCE (duplicate keys
    // included), because the dedup scan below is linear in members: capping only distinct
    // keys would still let a 1 MiB body buy ~10^9 comparisons. With this cap a single
    // object costs at most kMaxMembers^2 compares — bounded, not minutes of CPU.
    if (++seen > kMaxMembers)
      throw c.err("object member limit");
    c.skip_ws();
    if (c.peek() != '"')
      throw c.err("expected string key");
    Json key = parse_string(c);
    c.skip_ws();
    if (!c.eat(':'))
      throw c.err("expected : after key");
    c.skip_ws();
    Json value = parse_value(c);
    bool found = false;
    for (auto& p : members) {
      if (p.key == key.as_string()) {
        p.value = std::move(value);
        found = true;
        break;
      }
    }
    if (found) {
      c.dup = true;
    } else {
      members.push_back({key.as_string(), std::move(value)});
    }
    c.skip_ws();
    if (c.eat(','))
      continue;
    if (c.eat('}'))
      return Json::make_object(std::move(members));
    throw c.err("expected , or } in object");
  }
}

Json parse_value(Ctx& c) {
  if (++c.depth > kMaxDepth)
    throw c.err("depth limit");
  Json out;
  char ch = c.peek();
  switch (ch) {
  case '{':
    out = parse_object(c);
    break;
  case '[':
    out = parse_array(c);
    break;
  case '"':
    out = parse_string(c);
    break;
  case 't':
    if (c.s.substr(c.pos, 4) == "true") {
      c.pos += 4;
      out = Json::make_bool(true);
    } else {
      throw c.err("bad literal");
    }
    break;
  case 'f':
    if (c.s.substr(c.pos, 5) == "false") {
      c.pos += 5;
      out = Json::make_bool(false);
    } else {
      throw c.err("bad literal");
    }
    break;
  case 'n':
    if (c.s.substr(c.pos, 4) == "null") {
      c.pos += 4;
    } else {
      throw c.err("bad literal");
    }
    break;
  default:
    if (ch == '-' || (ch >= '0' && ch <= '9')) {
      out = parse_number(c);
    } else {
      throw c.err("unexpected character");
    }
  }
  --c.depth;
  return out;
}

} // namespace

Json Json::make_bool(bool b) {
  Json j;
  j.kind_ = Kind::Bool;
  j.b_ = b;
  return j;
}
Json Json::make_int(int64_t i) {
  Json j;
  j.kind_ = Kind::Int64;
  j.i64_ = i;
  return j;
}
Json Json::make_uint(uint64_t u) {
  Json j;
  j.kind_ = Kind::UInt64;
  j.u64_ = u;
  return j;
}
Json Json::make_double(double d) {
  Json j;
  j.kind_ = Kind::Double;
  j.d_ = d;
  return j;
}
Json Json::make_string(std::string s) {
  Json j;
  j.kind_ = Kind::String;
  j.s_ = std::move(s);
  return j;
}
Json Json::make_array(std::vector<Json> items) {
  Json j;
  j.kind_ = Kind::Array;
  j.arr_ = std::move(items);
  return j;
}
Json Json::make_object(std::vector<Pair> members) {
  Json j;
  j.kind_ = Kind::Object;
  j.obj_ = std::move(members);
  return j;
}

bool Json::as_bool() const { return b_; }
int64_t Json::as_int64() const { return i64_; }
uint64_t Json::as_uint64() const { return u64_; }
double Json::as_double() const {
  switch (kind_) {
  case Kind::Double:
    return d_;
  case Kind::Int64:
    return static_cast<double>(i64_);
  case Kind::UInt64:
    return static_cast<double>(u64_);
  default:
    return 0;
  }
}
const std::string& Json::as_string() const { return s_; }
const std::vector<Json>& Json::as_array() const { return arr_; }
const std::vector<Json::Pair>& Json::members() const { return obj_; }

const Json* Json::find(std::string_view key) const {
  if (!is_object())
    return nullptr;
  for (const auto& p : obj_) {
    if (p.key == key)
      return &p.value; // after parse dedup there are no dups
  }
  return nullptr;
}

size_t Json::size() const {
  switch (kind_) {
  case Kind::Array:
    return arr_.size();
  case Kind::Object:
    return obj_.size();
  case Kind::String:
    return s_.size();
  default:
    return 0;
  }
}

std::optional<Json> Json::parse(std::string_view text, ParseErr* err, bool* dup_keys) {
  size_t bad = 0;
  if (!utf8_valid(text, bad)) {
    if (err) {
      err->offset = bad;
      err->message = "invalid UTF-8 in text";
    }
    return std::nullopt;
  }
  Ctx c{text, 0, 0, false};
  try {
    c.skip_ws();
    if (c.eof())
      throw c.err("empty input");
    Json v = parse_value(c);
    c.skip_ws();
    if (!c.eof())
      throw c.err("trailing garbage");
    if (dup_keys)
      *dup_keys = c.dup;
    return v;
  } catch (const std::runtime_error& e) {
    if (err) {
      std::string w = e.what();
      size_t colon = w.find(": ");
      size_t off = 0;
      if (colon != std::string::npos) {
        off = std::strtoul(w.substr(0, colon).c_str(), nullptr, 10);
        w = w.substr(colon + 2);
      }
      err->offset = off;
      err->message = std::move(w);
    }
    return std::nullopt;
  }
}

std::string Json::dump() const {
  std::string out;
  switch (kind_) {
  case Kind::Null:
    out = "null";
    break;
  case Kind::Bool:
    out = b_ ? "true" : "false";
    break;
  case Kind::Int64:
    out = std::to_string(i64_);
    break;
  case Kind::UInt64:
    out = std::to_string(u64_);
    break;
  case Kind::Double: {
    // F3: RFC-8259 has no infinity/NaN, and the old path emitted "inf.0"/"nan.0"
    // (the .0-append fired because format gives "inf"/"nan", which have no . e E).
    // A non-finite Double therefore serializes as null — always valid JSON.
    if (!std::isfinite(d_)) {
      out = "null";
      break;
    }
    out = std::format("{}", d_);
    if (out.find_first_of(".eE") == std::string::npos)
      out += ".0";
    break;
  }
  case Kind::String: {
    out.push_back('"');
    for (size_t i = 0; i < s_.size(); ++i) {
      unsigned char ch = static_cast<unsigned char>(s_[i]);
      if (ch >= 0x80) {
        // F4: raw bytes pass through only when they form valid UTF-8 (byte-identical
        // to the old output for valid strings). An invalid sequence becomes an
        // escaped U+FFFD (backslash + u f f f d), one per bad byte, so dump() output
        // always re-parses with Json::parse itself (utf8_valid gate included).
        const size_t len = utf8_seq_len(s_, i);
        if (len) {
          out.append(s_, i, len);
          i += len - 1; // the for-loop ++i lands past the sequence
        } else {
          out += "\\ufffd";
        }
        continue;
      }
      switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        // F4: every control byte <0x20 is escaped as backslash-u 00xx, NUL included.
        if (ch < 0x20)
          out += std::format("\\u{:04x}", ch);
        else
          out.push_back(static_cast<char>(ch));
      }
    }
    out.push_back('"');
    break;
  }
  case Kind::Array: {
    out.push_back('[');
    bool first = true;
    for (const auto& item : arr_) {
      if (!first)
        out.push_back(',');
      out += item.dump();
      first = false;
    }
    out.push_back(']');
    break;
  }
  case Kind::Object: {
    out.push_back('{');
    bool first = true;
    for (const auto& p : obj_) {
      if (!first)
        out.push_back(',');
      out += Json::make_string(p.key).dump();
      out.push_back(':');
      out += p.value.dump();
      first = false;
    }
    out.push_back('}');
    break;
  }
  }
  return out;
}

} // namespace fleet
