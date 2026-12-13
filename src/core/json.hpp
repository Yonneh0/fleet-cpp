#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet {

// Strict RFC-8259 value type + recursive-descent parser + compact serializer.
// Numbers: int64 when in range, uint64 when above int64 max (and <= u64 max), double otherwise.
// Integer literals the 128-bit accumulator cannot hold (>= 2^128) are rejected, never wrapped.
// Duplicate object keys: last wins; parse reports via dup_keys.
class Json {
public:
  enum class Kind { Null, Bool, Int64, UInt64, Double, String, Array, Object };
  struct Pair; // self-reference: defined after Json closes

  Json() = default;
  static Json make_bool(bool b);
  static Json make_int(int64_t i);
  static Json make_uint(uint64_t u);
  static Json make_double(double d);
  static Json make_string(std::string s);
  static Json make_array(std::vector<Json> items);
  static Json make_object(std::vector<Pair> members);

  Kind kind() const { return kind_; }
  bool is_null() const { return kind_ == Kind::Null; }
  bool is_bool() const { return kind_ == Kind::Bool; }
  bool is_int64() const { return kind_ == Kind::Int64; }
  bool is_uint64() const { return kind_ == Kind::UInt64; }
  bool is_double() const { return kind_ == Kind::Double; }
  bool is_number() const {
    return kind_ == Kind::Int64 || kind_ == Kind::UInt64 || kind_ == Kind::Double;
  }
  bool is_string() const { return kind_ == Kind::String; }
  bool is_array() const { return kind_ == Kind::Array; }
  bool is_object() const { return kind_ == Kind::Object; }

  bool as_bool() const;
  int64_t as_int64() const;
  uint64_t as_uint64() const;
  double as_double() const; // widens int kinds
  const std::string& as_string() const;
  const std::vector<Json>& as_array() const;
  const std::vector<Pair>& members() const;
  const Json* find(std::string_view key) const; // object only; first match (post-dedup: unique)
  size_t size() const;                          // array/object member count; 0 otherwise

  struct ParseErr {
    size_t offset = 0;
    std::string message;
  };
  // Never throws. Returns nullopt + err on any violation. dup_keys (optional out): set true if the
  // text contained duplicate keys in any object. Rejects: trailing garbage, NaN/Infinity, leading
  // +, leading zeros, .5/1., control chars <0x20 in strings, invalid \u escapes, lone
  // surrogates, invalid UTF-8 anywhere in text, depth > 200, integer literals >= 2^128 (no
  // silent wrap), exponent overflow (e.g. 1e999 — inf is never a value), objects with more than
  // 4096 members.
  static std::optional<Json> parse(std::string_view text, ParseErr* err = nullptr,
                                   bool* dup_keys = nullptr);

  std::string dump() const; // compact, no unescaped ", \\, or <0x20
  // Non-finite Double emits null (JSON has no infinity/NaN); invalid UTF-8 bytes in a String
  // emit as escaped U+FFFD and NUL as an escaped U+0000, so dump() output always re-parses.

private:
  Kind kind_ = Kind::Null;
  bool b_ = false;
  int64_t i64_ = 0;
  uint64_t u64_ = 0;
  double d_ = 0;
  std::string s_;
  std::vector<Json> arr_;
  std::vector<Pair> obj_;
};

struct Json::Pair {
  std::string key;
  Json value;
};

// ---- the request-encoding boundary (not a decoder change) --------------------
// parse() above stays strict and unchanged. This only looks at the FIRST BYTES of
// a REQUEST body, where a byte-order mark is a marker rather than content:
//   kStripUtf8Bom - the body opens with EF BB BF. A UTF-8 BOM is not a character
//     and never appears at a non-zero offset, so dropping it changes no string
//     content and touches nothing past offset 2. Without this, every client that
//     files UTF-8 with a mark is forced to pre-strip before sending, and the
//     answer it gets is the decoder's "unexpected character".
//   kUtf16Mark - the body opens with FE FF or FF FE. Transcoding a whole request
//     here would be an invention, so the refusal names the charset that IS
//     expected instead. Everything else - a lone surrogate, a bad continuation
//     byte, depth, duplicate keys - stays the decoder's own honest message.
enum class RequestEncoding { kNone, kStripUtf8Bom, kUtf16Mark };
inline constexpr std::size_t kUtf8BomBytes = 3;
inline RequestEncoding requestEncoding(std::string_view body) noexcept {
  if (body.size() >= kUtf8BomBytes && static_cast<unsigned char>(body[0]) == 0xEF &&
      static_cast<unsigned char>(body[1]) == 0xBB && static_cast<unsigned char>(body[2]) == 0xBF) {
    return RequestEncoding::kStripUtf8Bom;
  }
  if (body.size() >= 2 && ((static_cast<unsigned char>(body[0]) == 0xFE &&
                            static_cast<unsigned char>(body[1]) == 0xFF) ||
                           (static_cast<unsigned char>(body[0]) == 0xFF &&
                            static_cast<unsigned char>(body[1]) == 0xFE))) {
    return RequestEncoding::kUtf16Mark;
  }
  return RequestEncoding::kNone;
}

} // namespace fleet
