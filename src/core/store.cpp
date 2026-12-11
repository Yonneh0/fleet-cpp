// fleetcore memory store — P2 implementation. The law lives in core/store.hpp
// and PLAN §3/§7/§8 (current text re-read 2026-12-02); every derivation/
// assumption is flagged at its site — same discipline as core/auth.cpp.
// Nothing here prints, exits, or throws across the module boundary: Json::
// parse never throws (json.hpp:54) and all filesystem work goes through the
// non-throwing error-code overloads.

#include "core/store.hpp"

// Include law (F-14 fix-batch): every standard facility this TU names is
// included directly — <initializer_list> for the braced-init-list range-fors
// (kEventOrder/kOpsAll sweeps and the {…} literals), <set> for the
// std::set<std::string> prior-id parameters, <cstddef> for std::size_t —
// never only through the libstdc++ transitive chain. (store.hpp carries its own
// direct <string_view>/<cstddef> for the same reason.)
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <filesystem>

// D-10 (build3 OQ-8 — "store files land 0644 while tokens are 0600"): the
// private-by-creation helpers live in private_fs.hpp (pack 2 exported them so
// every daemon shares one shape); they name open()/mkdir()/fchmod()/write(),
// which are POSIX, and the Windows spellings are the CRT's. Direct includes, per
// the F-14 include law at the head of this file — the compat layer is NOT pulled
// for four calls (its job is the socket surface; win_posix.hpp:636-639 is the
// cite for why the mode law itself has no Windows expression).
#if defined(_WIN32)
#include <fcntl.h>    // ::_open, ::_write, ::_close, ::_mkdir, _O_* / _S_*
#include <sys/stat.h> // the mode bits the CRT open takes
#else
#include <fcntl.h>    // ::open + O_CREAT/O_WRONLY/O_APPEND and the mode argument
#include <sys/stat.h> // ::mkdir, ::fchmod, the 0600/0700 mode bits
#include <unistd.h>   // ::write, ::close
#endif

#include "private_fs.hpp"

namespace fsx = std::filesystem;

using fleet::private_fs::close_fd;
using fleet::private_fs::create_private_dir;
using fleet::private_fs::open_private_append;
using fleet::private_fs::write_all;

namespace fleet::store {
namespace {

constexpr std::uint64_t kMaxStoreFileBytes = 16ull << 20; // bounded file read
constexpr int kMaxIdRetries = 64;
constexpr std::uint64_t kMaxSchemaCap = 1ull << 31;
constexpr std::uint64_t kMaxSchemaRefs = 4096;
constexpr char kHexDigits[] = "0123456789abcdef";

constexpr std::string_view kEventOrder[] = {"id",         "op",         "claim_id",    "ts",
                                            "scope",      "actor",      "text",        "source",
                                            "valid_from", "valid_to",   "asserted_at", "retired_at",
                                            "supersedes", "confidence", "refs"};
constexpr std::string_view kRequired[] = {"id", "claim_id", "op", "ts", "scope", "actor", "text"};
// "source" is required too — but as an OBJECT, not a string: checked in its
// own block (L75-77 field law), so it is NOT in the string-required list.
constexpr std::string_view kOptionalTs[] = {"valid_from", "valid_to", "asserted_at", "retired_at"};
constexpr std::string_view kSourceKeys[] = {"kind", "ref", "quote"};
// P14-1 (§1b, the schema diff): the vocabulary gains the two reversible
// lifecycle PAIRS — disable/enable (temporary off / restore) and flag/unflag
// (mark for review / clear). `retire` stays the only terminal DROP (the
// operator law says drop rides retire); there is no unretire by design: T4 is
// audit-only (store.hpp:88-89 law, carried by the fold's dropped state).
constexpr std::string_view kOpsAll[] = {"assert", "amend",   "demote", "retire", "link",
                                        "note",   "disable", "enable", "flag",   "unflag"};
constexpr std::string_view kSrcKinds[] = {"doc", "probe", "session", "web", "operator"};
// "Scopes: `fleet`, `<box>`, `project:*`, `prefs`." (L108) — <box> set = the
// §6 host list (x1, r9, um780, nuc, msi, n100, r9under, r1).
constexpr std::string_view kFixedScopes[] = {"fleet", "prefs", "x1",   "r9",      "um780",
                                             "nuc",   "msi",   "n100", "r9under", "r1"};

// ---- tiny shared helpers ---------------------------------------------------

template <class A, std::size_t N> bool name_in(std::string_view s, const A (&arr)[N]) {
  for (const A& x : arr) {
    if (x == s)
      return true;
  }
  return false;
}

bool char_digit(char c) { return c >= '0' && c <= '9'; }
bool char_hex_lower(char c) { return char_digit(c) || (c >= 'a' && c <= 'f'); }

int dig2(std::string_view s, std::size_t i) { return (s[i] - '0') * 10 + (s[i + 1] - '0'); }
int dig4(std::string_view s, std::size_t i) {
  return ((s[i] - '0') * 10 + (s[i + 1] - '0')) * 100 + (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
}

int days_in_month(int y, int m) {
  static const int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2) {
    const bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    return leap ? 29 : 28;
  }
  return kDays[m - 1];
}

// ---- Json object builders ---------------------------------------------------

void add_member(std::vector<fleet::Json::Pair>& m, std::string_view key, const fleet::Json* v) {
  // Absent optional = null, never a zero — "nulls not zeros for unknown".
  m.push_back({std::string(key), v ? *v : fleet::Json()});
}

// The views/claims line (DERIVED content — flagged design, §3 L65 "derived"):
// the fields the last-setting op carries, under §3's own field names (L75-77)
// in fixed order, optionals null-filled.
std::string build_claim_line(const fleet::Json& e) {
  std::vector<fleet::Json::Pair> m;
  for (std::string_view k : {"claim_id", "scope", "actor", "text"}) {
    add_member(m, k, e.find(k));
  }
  std::vector<fleet::Json::Pair> sm;
  const fleet::Json* src = e.find("source");
  for (std::string_view k : kSourceKeys) {
    add_member(sm, k, src ? src->find(k) : nullptr);
  }
  m.push_back({"source", fleet::Json::make_object(std::move(sm))});
  for (std::string_view k : {"valid_from", "valid_to", "ts"}) {
    add_member(m, k, e.find(k));
  }
  return fleet::Json::make_object(std::move(m)).dump();
}

// context.md keeps ONE LINE per claim ("every line stamped with its ts and
// ref" — §4 L103 wording, quoted in the brief's tool law); control chars in
// text flatten to spaces here (the claims file keeps the true bytes).
std::string flatten_text(std::string s) {
  for (char& c : s) {
    if (static_cast<unsigned char>(c) < 0x20)
      c = ' ';
  }
  return s;
}

std::string join_lines(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& l : lines) {
    out += l;
    out += '\n';
  }
  return out;
}

Result refuse_violations(const std::vector<std::string>& why) {
  Result r = Result::fail(Code::StoreRejected,
                          "event refused: " + std::to_string(why.size()) + " violation(s)",
                          "inspect detail; fix the named fields before commit");
  bool first = true;
  for (const std::string& w : why) {
    if (!first)
      r.detail += '\n';
    first = false;
    r.detail += w;
  }
  return r;
}

// ---- fold internals ---------------------------------------------------------

struct EvRec {
  std::string ts, id;
  fleet::Json ev;
};

struct ClaimState {
  bool live = false;
  // P14-1 §1c — DERIVED read state, in-memory ONLY (§1a: no new views/ file;
  // build_claim_line and every views/ byte stay untouched, so the fold byte-
  // identity gate, the fold --check hook gate, and nightly are untouched).
  // enabled | disabled | review | dropped. Single law: live ==
  // (lstate != disabled && lstate != dropped); `review` keeps live=true — a
  // flagged claim stays visible in recall/context (the visible-but-inert law,
  // §5) — and the fold emission guard below stays the ONLY exclusion chokepoint
  // (§3: every read surface inherits this one bool; no filter fork).
  std::string lstate = "enabled";
  std::string scope, line, ts, ref, text;
};

// Re-fold vs disk, byte-compare = truth (OQ-07 (a)); rows publish per-file
// sha256 both sides. Returns "" detail on identity, else a drift list.
// F-15 fix-batch: ONE constant pair instead of a mutable `const char*` global
// plus a hardcoded "views" twin at the scan site. The scanned directory name
// carries NO trailing slash (scan_dir appends exactly one when deriving
// relative names); the row/map keys carry the "views/" prefix, exactly what
// fold_collect emits. The static_assert is the compile-time proof the pair can
// never drift apart.
constexpr std::string_view kViewsDir = "views";
constexpr std::string_view kViewsPrefix = "views/";
static_assert(kViewsPrefix.size() == kViewsDir.size() + 1 &&
                  kViewsPrefix.substr(0, kViewsDir.size()) == kViewsDir &&
                  kViewsPrefix[kViewsDir.size()] == '/',
              "the views/ scan dir and its map-key prefix must agree (F-15)");

Result views_compare(const std::string& root, const std::vector<FoldFile>& expected,
                     std::vector<FoldCheckRow>& rows, std::string& drift) {
  rows.clear();
  drift.clear();
  std::map<std::string, std::string> want;
  for (const FoldFile& f : expected)
    want[f.path] = f.bytes;

  const fsx::path views_dir = fsx::path(root) / kViewsDir;
  ScanReport vr;
  scan_dir(views_dir.string(), true, vr);
  if (!vr.io_error.empty()) {
    return Result::fail(Code::StoreRejected, "cannot scan views/: " + vr.io_error,
                        "inspect the store before fold --check");
  }
  std::map<std::string, std::string> have;
  for (const std::string& rel : vr.files) {
    std::vector<std::string> lines;
    Result rl = read_lines((views_dir / rel).string(), lines); // absent? exists by scan
    if (!rl.ok())
      return rl;
    have[std::string(kViewsPrefix) + rel] = join_lines(lines);
  }
  std::vector<std::string> paths;
  for (const auto& kv : want)
    paths.push_back(kv.first);
  for (const auto& kv : have)
    paths.push_back(kv.first);
  std::sort(paths.begin(), paths.end());
  paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
  for (const std::string& p : paths) {
    FoldCheckRow row;
    row.path = p;
    const auto w = want.find(p);
    const auto h = have.find(p);
    if (w != want.end())
      row.want_sha256 = sha256_hex(w->second);
    if (h != have.end())
      row.have_sha256 = sha256_hex(h->second);
    rows.push_back(std::move(row));
    const bool both = w != want.end() && h != have.end();
    if (!both || w->second != h->second) {
      if (!drift.empty())
        drift += '\n';
      if (w == want.end()) {
        drift += "EXTRA on disk (fold does not generate it): " + p;
      } else if (h == have.end()) {
        drift += "MISSING on disk (fold generates it): " + p;
      } else {
        drift += "BYTES DIFFER: " + p;
      }
    }
  }
  return Result::success();
}

} // namespace

// ---- public predicates ------------------------------------------------------

bool id_valid(std::string_view s) {
  // "^c-[0-9a-f]{10}$" (L77-78) — literal reading, exact length 12.
  if (s.size() != 12 || s[0] != 'c' || s[1] != '-')
    return false;
  for (std::size_t i = 2; i < 12; ++i) {
    if (!char_hex_lower(s[i]))
      return false;
  }
  return true;
}

bool ts_valid(std::string_view t) {
  if (t.size() != 20)
    return false;
  for (int i : {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18}) {
    if (!char_digit(t[i]))
      return false;
  }
  if (t[4] != '-' || t[7] != '-' || t[10] != 'T' || t[13] != ':' || t[16] != ':' || t[19] != 'Z') {
    return false;
  }
  const int y = dig4(t, 0), mo = dig2(t, 5), d = dig2(t, 8), h = dig2(t, 11), mi = dig2(t, 14),
            se = dig2(t, 17);
  if (mo < 1 || mo > 12)
    return false;
  if (d < 1 || d > days_in_month(y, mo))
    return false;
  return h <= 23 && mi <= 59 && se <= 59; // no leap second (flagged)
}

bool scope_known(std::string_view s) {
  if (name_in(s, kFixedScopes))
    return true;
  if (s.rfind("project:", 0) != 0)
    return false;
  const std::string_view body = s.substr(8);
  if (body.empty())
    return false;
  for (char c : body) {
    const bool ok =
        (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok)
      return false;
  }
  return true;
}

bool utf8_well_formed(std::string_view s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    if (b0 == 0)
      return false;
    if (b0 < 0x80) {
      ++i;
      continue;
    }
    std::size_t extra = 0;
    unsigned char lo = 0x80, hi = 0xBF;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
      extra = 1;
    } else if (b0 == 0xE0) {
      extra = 2; // 3-byte lead: two continuation bytes (B-3 fix)
      lo = 0xA0;
    } else if (b0 >= 0xE1 && b0 <= 0xEC) {
      extra = 2;
    } else if (b0 == 0xED) {
      extra = 2;
      hi = 0x9F;
    } else if (b0 >= 0xEE && b0 <= 0xEF) {
      extra = 2;
    } else if (b0 == 0xF0) {
      extra = 3;
      lo = 0x90;
    } else if (b0 >= 0xF1 && b0 <= 0xF3) {
      extra = 3;
    } else if (b0 == 0xF4) {
      extra = 3;
      hi = 0x8F;
    } else {
      return false;
    }
    for (std::size_t k = 1; k <= extra; ++k) {
      if (i + k >= s.size())
        return false;
      const unsigned char b = static_cast<unsigned char>(s[i + k]);
      if (k == 1 && (b < lo || b > hi))
        return false;
      if (k > 1 && (b < 0x80 || b > 0xBF))
        return false;
    }
    i += extra + 1;
  }
  return true;
}

std::optional<std::string> secret_pattern_find(std::string_view line) {
  static constexpr std::string_view kWords[] = {"token", "password", "cookie"};
  std::string low;
  low.reserve(line.size());
  for (char c : line) {
    low.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c);
  }
  for (std::string_view w : kWords) {
    if (low.find(w) != std::string_view::npos)
      return std::string(w);
  }
  return std::nullopt;
}

std::optional<std::string> daily_file_name(std::string_view ts) {
  // OQ-09 RULED layout, keyed by the event's own ts (DERIVATION — flagged).
  if (!ts_valid(ts))
    return std::nullopt;
  return "events-" + std::string(ts.substr(0, 10)) + ".jsonl";
}

namespace {
// "YYYY-MM-DD" as a REAL calendar day, not a digit picture (C-5 fix-batch):
// the OQ-09 ruled layout is events-YYYY-MM-DD.jsonl, so events-2026-13-45.jsonl
// / events-2026-02-30.jsonl / events-2025-02-29.jsonl are layout violations,
// judged by the SAME law ts_valid() applies to an event's own ts — the same
// dig2/dig4/days_in_month helpers, so the two can never disagree. (Real dates
// keep passing: the committed corpus's events-2026-12-02.jsonl and a
// leap-dated events-2024-02-29.jsonl both stay legal — pinned by test.)
bool date_ok(std::string_view d) {
  if (d.size() != 10 || d[4] != '-' || d[7] != '-')
    return false;
  for (const int i : {0, 1, 2, 3, 5, 6, 8, 9}) {
    if (!char_digit(d[i]))
      return false;
  }
  const int y = dig4(d, 0), mo = dig2(d, 5), day = dig2(d, 8);
  if (mo < 1 || mo > 12)
    return false;
  return day >= 1 && day <= days_in_month(y, mo);
}

bool daily_name_ok(std::string_view name) {
  if (name.rfind("events-", 0) != 0)
    return false;
  const std::string_view body = name.substr(7); // "YYYY-MM-DD" + ".jsonl"
  if (body.size() != 16)
    return false;
  if (!date_ok(body.substr(0, 10)))
    return false;
  return body.substr(10) == ".jsonl";
}

std::string hex10(std::uint64_t bits) {
  std::string out;
  out.reserve(10);
  for (int j = 9; j >= 0; --j) {
    out.push_back(kHexDigits[(bits >> (4 * j)) & 15ULL]);
  }
  return out;
}

} // namespace
// public fleet::store::sha256_hex (B-1 fix: one entity, no ambiguity)

// ---- sha256 (FIPS 180-2) -----------------------------------------------------
// Constants below were RE-GENERATED from their definitions (frac(cbrt(prime))
// × 2^32 and frac(sqrt(prime)) × 2^32 at 60-digit precision, 2026-12-02);
// the test TU pins the two canonical vectors, so the
// executor's build proves this implementation against known truth.
std::string sha256_hex(std::string_view msg) {
  static const std::uint32_t kK[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
      0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
      0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
      0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
      0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
      0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
      0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
      0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
      0xc67178f2u};
  std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  std::string buf(msg);
  const std::uint64_t bitlen = static_cast<std::uint64_t>(msg.size()) * 8ull;
  buf.push_back('\x80');
  while (buf.size() % 64 != 56)
    buf.push_back('\0');
  for (int i = 7; i >= 0; --i) {
    buf.push_back(static_cast<char>((bitlen >> (8 * i)) & 0xFFull));
  }
  const auto rotr = [](std::uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); };
  for (std::size_t off = 0; off < buf.size(); off += 64) {
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      const unsigned char* p = reinterpret_cast<const unsigned char*>(buf.data()) + off + 4 * i;
      w[i] = (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
             (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s1 + w[i - 7] + s0; // uint32 wrap IS mod 2^32
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int t = 0; t < 64; ++t) {
      const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      const std::uint32_t ch = (e & f) ^ (~e & g);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t1 = hh + S1 + ch + kK[t] + w[t];
      const std::uint32_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  std::string out;
  out.reserve(64);
  for (int i = 0; i < 8; ++i) {
    for (int sh = 28; sh >= 0; sh -= 4) {
      out.push_back(kHexDigits[(h[i] >> sh) & 0xFu]);
    }
  }
  return out;
}

// ---- id generation (public) --------------------------------------------------

std::string id_from_seed(std::string_view seed) {
  // Deterministic derivation for fixtures ("c-" + 10 hex of sha256(seed)) —
  // always matches the id grammar; the fixture half of the OQ-09 "generated at
  // write" law.
  const std::string h = sha256_hex(seed);
  return "c-" + h.substr(0, 10);
}

Result next_unique_id(const std::set<std::string>& known_ids, std::string& out) {
  out.clear();
  std::random_device rd;
  for (int i = 0; i < kMaxIdRetries; ++i) {
    const std::uint64_t lo = rd();
    const std::uint64_t hi = rd() & 0xFFu;
    const std::uint64_t bits = (hi << 32) | lo; // full 40-bit id space
    const std::string id = "c-" + hex10(bits);
    if (!known_ids.count(id)) {
      out = id;
      return Result::success();
    }
  }
  return Result::fail(Code::StoreRejected,
                      "id generation refused: all " + std::to_string(kMaxIdRetries) +
                          " random candidates collided",
                      "retry the commit; a 2^40 space needs no clearing here");
}

Result next_unique_id_seeded(const std::set<std::string>& known_ids, std::string_view seed,
                             std::string& out) {
  out.clear();
  for (int i = 0; i < kMaxIdRetries; ++i) {
    const std::string id =
        id_from_seed(std::string(seed) + "#" + std::to_string(i)); // deterministic law
    if (!known_ids.count(id)) {
      out = id;
      return Result::success();
    }
  }
  return Result::fail(Code::StoreRejected,
                      "id generation refused: all " + std::to_string(kMaxIdRetries) +
                          " seeded candidates collided",
                      "choose a fresh seed");
}

// ---- event gate --------------------------------------------------------------

Result parse_event_line(std::string_view line, fleet::Json& ev) {
  if (line.empty()) {
    return Result::fail(Code::StoreRejected, "empty event line",
                        "one JSON object per line — a blank line is not an op");
  }
  for (char c : line) {
    if (c == '\r' || c == '\0') {
      return Result::fail(Code::StoreRejected,
                          "event line contains CR or NUL (store files are LF-only)",
                          "normalize the line before commit");
    }
  }
  if (const auto hit = secret_pattern_find(line)) {
    // "Secrets are rejected at the hook: token/password/cookie patterns fail
    // the commit." (L90)
    Result r = Result::fail(Code::StoreRejected,
                            "secret pattern: " + *hit +
                                " appears in the line (token/password/cookie patterns fail the "
                                "commit)",
                            "keep secrets out of the store");
    return r;
  }
  fleet::Json::ParseErr err;
  bool dup = false;
  auto parsed = fleet::Json::parse(line, &err, &dup);
  if (!parsed.has_value()) {
    // invalid UTF-8 anywhere in text is answered here (json.hpp:56-57).
    Result r =
        Result::fail(Code::StoreRejected, "event JSON rejected", "fix the JSON before commit");
    r.detail = "parse error at offset " + std::to_string(err.offset) + ": " + err.message;
    return r;
  }
  if (dup) {
    return Result::fail(Code::StoreRejected, "duplicate object keys in event line",
                        "emit each field exactly once");
  }
  if (!parsed->is_object()) {
    return Result::fail(Code::StoreRejected, "event is not a JSON object",
                        "the event object is §3's shape");
  }
  ev = std::move(*parsed);
  return Result::success();
}

std::size_t collect_event_shape(const fleet::Json& ev, const std::set<std::string>& seen_event_ids,
                                const std::string& prior_ts, std::vector<std::string>& why) {
  const std::size_t before = why.size();
  if (!ev.is_object()) {
    why.push_back("event is not a JSON object");
    return why.size() - before;
  }
  for (const auto& m : ev.members()) {
    if (!name_in(m.key, kEventOrder)) {
      why.push_back("unknown field: " + m.key);
    }
  }
  for (std::string_view k : kRequired) {
    const fleet::Json* f = ev.find(k);
    if (!f) {
      why.push_back("missing field: " + std::string(k));
    } else if (!f->is_string()) {
      why.push_back("field " + std::string(k) + " must be a string");
    }
  }
  if (const fleet::Json* f = ev.find("id"); f && f->is_string()) {
    if (!id_valid(f->as_string())) {
      why.push_back("malformed event id: want ^c-[0-9a-f]{10}$");
    } else if (seen_event_ids.count(f->as_string())) {
      why.push_back("event id already present in store"); // ids name events
    }
  }
  if (const fleet::Json* f = ev.find("claim_id");
      f && f->is_string() && !id_valid(f->as_string())) {
    why.push_back("malformed claim_id: want ^c-[0-9a-f]{10}$");
  }
  if (const fleet::Json* f = ev.find("op");
      f && f->is_string() && !name_in(f->as_string(), kOpsAll)) {
    // P14-1 §1d: the grammar is versioned with the store — an old daemon
    // reading NEW disable/enable events refuses them (unknown op), which is
    // accepted because the whole store is one build (forward-only git).
    why.push_back("invalid op: must be one of assert|amend|demote|retire|link|"
                  "note|disable|enable|flag|unflag");
  }
  if (const fleet::Json* f = ev.find("ts"); f && f->is_string()) {
    if (!ts_valid(f->as_string())) {
      why.push_back("invalid ts: want YYYY-MM-DDTHH:MM:SSZ (UTC)");
    } else if (!prior_ts.empty() && f->as_string() < prior_ts) {
      // "out-of-order ts" hook class (L95): append order inside a daily file.
      why.push_back("out-of-order ts: target file ends at " + prior_ts + ", this ts is " +
                    f->as_string());
    }
  }
  if (const fleet::Json* f = ev.find("scope");
      f && f->is_string() && !scope_known(f->as_string())) {
    why.push_back("unknown scope: want fleet|prefs|<box>|project:<token>");
  }
  if (const fleet::Json* f = ev.find("actor"); f && f->is_string()) {
    // ASSUMPTION (OQ-22 names no actor vocabulary): non-empty printable ASCII.
    const std::string_view a = f->as_string();
    bool ok = !a.empty();
    for (char c : a) {
      if (c < 0x21 || c > 0x7E)
        ok = false;
    }
    if (!ok)
      why.push_back("actor must be a non-empty printable-ASCII token");
  }
  if (const fleet::Json* f = ev.find("text"); f && f->is_string()) {
    if (f->as_string().empty()) {
      why.push_back("text must be a non-empty string");
    }
  }
  if (const fleet::Json* src = ev.find("source"); src) {
    if (!src->is_object()) {
      why.push_back("source must be an object");
    } else {
      for (const auto& m : src->members()) {
        if (!name_in(m.key, kSourceKeys)) {
          why.push_back("unknown source field: " + m.key);
        }
      }
      const fleet::Json* kind = src->find("kind");
      if (!kind) {
        why.push_back("missing source.kind");
      } else if (!kind->is_string() || !name_in(kind->as_string(), kSrcKinds)) {
        why.push_back("invalid source.kind: want doc|probe|session|web|operator");
      }
      const fleet::Json* ref = src->find("ref");
      if (!ref || !ref->is_string() || ref->as_string().empty()) {
        why.push_back("source.ref must be a non-empty string");
      }
      // "`source.quote` is mandatory (summary-only is illegal)" (L89-90).
      const fleet::Json* quote = src->find("quote");
      if (!quote || !quote->is_string() || quote->as_string().empty()) {
        why.push_back("source.quote missing or empty (summary-only is illegal)");
      }
    }
  } else {
    why.push_back("missing field: source"); // source: required, as OBJECT
  }
  for (std::string_view k : kOptionalTs) {
    const fleet::Json* f = ev.find(k);
    if (f && !f->is_null() && (!f->is_string() || !ts_valid(f->as_string()))) {
      why.push_back("invalid optional ts field: " + std::string(k));
    }
  }
  if (const fleet::Json* vf = ev.find("valid_from");
      vf && vf->is_string() && ts_valid(vf->as_string())) {
    const fleet::Json* vt = ev.find("valid_to");
    if (vt && vt->is_string() && ts_valid(vt->as_string()) &&
        !(vf->as_string() < vt->as_string())) {
      why.push_back("valid_from must precede valid_to"); // DERIVED ordering
    }
  }
  if (const fleet::Json* f = ev.find("supersedes"); f && !f->is_null()) {
    if (!f->is_string() || !id_valid(f->as_string())) {
      why.push_back("supersedes must be null or ^c-[0-9a-f]{10}$"); // ASSUM
    }
  }
  if (const fleet::Json* f = ev.find("confidence"); f && !f->is_null()) {
    // ASSUMPTION (OQ-13 sub): null or number in [0,1].
    bool ok = f->is_number();
    if (ok) {
      const double d = f->as_double();
      ok = d >= 0.0 && d <= 1.0;
    }
    if (!ok)
      why.push_back("confidence must be null or a number in [0,1]");
  }
  if (const fleet::Json* f = ev.find("refs"); f && !f->is_null()) {
    if (!f->is_array()) {
      why.push_back("refs must be null or an array of strings");
    } else {
      std::size_t i = 0;
      for (const fleet::Json& el : f->as_array()) {
        ++i;
        if (!el.is_string()) {
          why.push_back("refs[" + std::to_string(i) + "] must be a string");
          continue;
        }
        // ASSUMPTION (OQ-13 sub): element = claim id or an http(s) URL.
        const std::string_view r = el.as_string();
        bool ctrl = false;
        for (char c : r) {
          if (static_cast<unsigned char>(c) < 0x20)
            ctrl = true;
        }
        const bool url = (r.rfind("http://", 0) == 0 || r.rfind("https://", 0) == 0);
        if (!id_valid(r) && (!url || ctrl)) {
          why.push_back("refs[" + std::to_string(i) + "] is neither a claim id nor an http(s) URL");
        }
      }
    }
  }
  if (const fleet::Json* op = ev.find("op"); op && op->is_string() && op->as_string() == "link") {
    // DERIVED from the op name: link carries something.
    const fleet::Json* refs = ev.find("refs");
    if (!refs || refs->is_null() || (refs->is_array() && refs->size() == 0)) {
      why.push_back("op=link requires at least one refs element");
    }
  }
  return why.size() - before;
}

std::size_t collect_event_sizes(std::string_view raw_line, const fleet::Json& ev,
                                const StoreSchema& lim, std::vector<std::string>& why) {
  const std::size_t before = why.size();
  if (raw_line.size() > static_cast<std::size_t>(lim.max_line_bytes)) {
    why.push_back("event line too large: " + std::to_string(raw_line.size()) +
                  " bytes > max_line_bytes " + std::to_string(lim.max_line_bytes));
  }
  if (!ev.is_object())
    return why.size() - before;
  if (const fleet::Json* f = ev.find("text");
      f && f->is_string() && f->as_string().size() > static_cast<std::size_t>(lim.max_text_bytes)) {
    why.push_back("text too large: " + std::to_string(f->as_string().size()) +
                  " bytes > max_text_bytes " + std::to_string(lim.max_text_bytes));
  }
  if (const fleet::Json* src = ev.find("source"); src && src->is_object()) {
    if (const fleet::Json* q = src->find("quote");
        q && q->is_string() &&
        q->as_string().size() > static_cast<std::size_t>(lim.max_quote_bytes)) {
      why.push_back("source.quote too large: " + std::to_string(q->as_string().size()) +
                    " bytes > max_quote_bytes " + std::to_string(lim.max_quote_bytes));
    }
  }
  if (const fleet::Json* f = ev.find("refs"); f && f->is_array()) {
    if (f->size() > static_cast<std::size_t>(lim.max_refs)) {
      why.push_back("refs has " + std::to_string(f->size()) + " elements > max_refs " +
                    std::to_string(lim.max_refs));
    }
    std::size_t i = 0;
    for (const fleet::Json& el : f->as_array()) {
      ++i;
      if (el.is_string() && el.as_string().size() > static_cast<std::size_t>(lim.max_ref_bytes)) {
        why.push_back("refs[" + std::to_string(i) +
                      "] element too large: " + std::to_string(el.as_string().size()) +
                      " bytes > max_ref_bytes " + std::to_string(lim.max_ref_bytes));
      }
    }
  }
  return why.size() - before;
}

Result validate_event_line(std::string_view line, const StoreSchema& lim,
                           const std::set<std::string>& seen_event_ids, std::string prior_ts) {
  fleet::Json ev;
  Result p = parse_event_line(line, ev);
  if (!p.ok())
    return p;
  std::vector<std::string> why;
  collect_event_sizes(line, ev, lim, why);
  collect_event_shape(ev, seen_event_ids, prior_ts, why);
  if (why.empty())
    return Result::success();
  return refuse_violations(why);
}

Result validate_event(const fleet::Json& ev, const StoreSchema& lim,
                      const std::set<std::string>& seen_event_ids, std::string prior_ts) {
  std::vector<std::string> why;
  collect_event_sizes("", ev, lim, why); // "" = no raw-line claim here
  collect_event_shape(ev, seen_event_ids, prior_ts, why);
  if (why.empty())
    return Result::success();
  return refuse_violations(why);
}

Result canonical_event(const fleet::Json& ev, std::string& out) {
  out.clear();
  if (!ev.is_object()) {
    return Result::fail(Code::BadArgs, "canonical_event wants an object",
                        "call after validate_event");
  }
  std::vector<fleet::Json::Pair> m;
  for (std::string_view k : kEventOrder) {
    if (k == "source") {
      const fleet::Json* src = ev.find("source");
      if (src && src->is_object()) {
        std::vector<fleet::Json::Pair> sm;
        for (std::string_view sk : kSourceKeys) {
          add_member(sm, sk, src->find(sk));
        }
        m.push_back({"source", fleet::Json::make_object(std::move(sm))});
      } else {
        add_member(m, "source", src);
      }
    } else {
      add_member(m, k, ev.find(k));
    }
  }
  out = fleet::Json::make_object(std::move(m)).dump();
  return Result::success();
}

// The private-by-creation seams (D-10 pack 1) now live in
// src/core/private_fs.hpp so every daemon writing fleet-private bytes builds on
// one exported shape; the using-declarations above bring them into this TU
// under the names the call sites below have always used. The law the seams
// carry — mode stated to open()/mkdir() at creation, fchmod belt on the
// descriptor this call just opened, append-on-descriptor so history is never
// edited — is written where the seams are, not here.

// ---- commit op -----------------------------------------------------------------

Result commit_event(const std::string& root, std::string_view line, const StoreSchema& lim,
                    const std::set<std::string>& seen_event_ids, std::string& target_out) {
  target_out.clear();
  fleet::Json ev;
  Result p = parse_event_line(line, ev);
  if (!p.ok())
    return p;
  {
    std::vector<std::string> why;
    collect_event_sizes(line, ev, lim, why);
    collect_event_shape(ev, seen_event_ids, "", why);
    if (!why.empty())
      return refuse_violations(why);
  }
  const std::string ts = ev.find("ts")->as_string(); // shape validated above
  const std::string name = *daily_file_name(ts);
  const fsx::path events_dir = fsx::path(root) / "events";
  const fsx::path file = events_dir / name;
  // S-3 law: every refusal happens BEFORE any filesystem side effect — no
  // mkdir on a refused commit. ec declared here; the walk below only reads.
  std::error_code ec;
  // Append-order law: the target daily file's last line's ts is the bound.
  // C-4 fix-batch: the same read ALSO harvests that file's own event ids, so a
  // caller with a stale seen-set cannot smuggle a duplicate event id past the
  // append. fold/lint would catch it later, but commit is the WRITER: the
  // refusal belongs here, and it still precedes every side effect (S-3).
  std::string prior_ts;
  std::set<std::string> file_ids;
  if (fsx::exists(file, ec)) {
    std::vector<std::string> old;
    Result rl = read_lines(file.string(), old);
    if (!rl.ok())
      return rl;
    for (const std::string& o : old) {
      fleet::Json::ParseErr e1;
      const auto pj = fleet::Json::parse(o, &e1);
      if (pj && pj->is_object() && pj->find("id") && pj->find("id")->is_string()) {
        file_ids.insert(pj->find("id")->as_string());
      }
    }
    if (!old.empty()) {
      fleet::Json::ParseErr e2;
      auto last = fleet::Json::parse(old.back(), &e2);
      if (last && last->is_object() && last->find("ts") && last->find("ts")->is_string() &&
          ts_valid(last->find("ts")->as_string())) {
        prior_ts = last->find("ts")->as_string();
      } else {
        return Result::fail(Code::StoreRejected,
                            "target daily file ends in an unparseable line: cannot order",
                            "lint the store; do not append past a corrupt tail");
      }
    }
  } else if (ec) {
    return Result::fail(Code::StoreRejected, "cannot stat target event file: " + ec.message(),
                        "inspect the store before retry");
  }
  // C-4: id uniqueness against the TARGET FILE's own contents (the caller's
  // seen-set is belt, not law). Wording is the store-law string, so the
  // message/detail shape is the same refuse_violations quartet any dup gets.
  if (file_ids.count(ev.find("id")->as_string()) != 0) {
    std::vector<std::string> why;
    why.push_back("event id already present in store");
    return refuse_violations(why);
  }
  if (!prior_ts.empty() && ts < prior_ts) {
    return Result::fail(Code::StoreRejected, "out-of-order ts vs target file",
                        "later ts for this day first, or a new day's file");
  }
  // Directory side effect only once ALL refusals passed (S-3). D-10: 0700 stated
  // at creation — events/ holds claim text and quotes, so it is not world-
  // searchable either (build3 OQ-8 measured it 0775 on the NUC).
  const std::string dir_why = create_private_dir(events_dir.string());
  if (!dir_why.empty()) {
    return Result::fail(Code::StoreRejected, "cannot create events directory: " + dir_why,
                        "check the store root before retry");
  }
  // ONLY append — "history is never edited" (L77): O_APPEND, never a truncate,
  // never a rewrite path.
  // binary is NOT optional: without it the CRT translates '\n' to "\r\n" on
  // Windows, and the store's law is LF-only, so a text-mode append makes the
  // daemon's own event unreadable by its own fold ("event line contains CR or
  // NUL"). Measured live on X1: the claim appended, then fold refused it at
  // input event 23, leaving an honest half-state exactly as the law says. D-10
  // moved the append from std::ofstream onto the descriptor open_private_append
  // created at 0600 — a stream cannot state a creation mode, and letting the
  // umask choose it is the defect — and the no-translation law is now carried by
  // POSIX (no text mode exists) and by _O_BINARY on Windows.
  const std::string body = std::string(line) + '\n';
  const int fd = open_private_append(file.string());
  if (fd < 0) {
    Result r = Result::fail(Code::StoreRejected,
                            "cannot open target for append: \"" + file.string() +
                                "\": " + std::strerror(errno),
                            "inspect the store before retry");
    return r;
  }
  const bool wrote = write_all(fd, body.data(), body.size());
  const int write_errno = wrote ? 0 : errno;
  const int close_rc = close_fd(fd);
  if (!wrote || close_rc != 0) {
    Result r = Result::fail(Code::StoreRejected,
                            "append stream failed after open: the file may hold a partial line — "
                            "inspect before retry",
                            "verify the daily file's tail before retrying");
    r.detail = std::string(!wrote ? "write failed: " : "close failed: ") +
               std::strerror(!wrote ? write_errno : errno);
    return r;
  }
  target_out = "events/" + name;
  Result ok;
  ok.detail =
      "appended 1 line (" + std::to_string(line.size() + 1) + " bytes incl. LF) to " + target_out;
  return ok;
}

// ---- filesystem walks + line reads ---------------------------------------------

void scan_dir(const std::string& dir, bool recurse, ScanReport& rep) {
  rep = ScanReport{};
  std::error_code ec;
  if (!fsx::exists(dir, ec)) {
    rep.no_directory = true;
    return;
  }
  if (ec) {
    rep.io_error = ec.message();
    return;
  }
  const std::string prefix = dir + "/";
  const auto rel_of = [&prefix](const std::string& full) {
    // The comparison must not depend on which separator the platform hands back: on
    // Windows directory_iteration yields '\' between components while `prefix` was built
    // with '/', so a naive compare matches nothing and every real daily file reports as
    // "non-daily file under events/". Normalize BOTH sides for the compare only, then cut
    // the original string at the same length (1:1 char substitution keeps offsets valid).
    std::string a = full;
    std::string p = prefix;
    for (char& c : a) {
      if (c == '\\')
        c = '/';
    }
    for (char& c : p) {
      if (c == '\\')
        c = '/';
    }
    if (a.size() < p.size() || a.compare(0, p.size(), p) != 0)
      return full;
    // Return the remainder with '/' as the separator: the fold's identity map is keyed by
    // POSIX-style view paths (views/claims/fleet.jsonl), and a Windows-styled
    // views/claims\fleet.jsonl would compare as MISSING plus EXTRA over the SAME bytes.
    // Windows opens forward-slash paths, so these relative paths stay usable.
    std::string rel = full.substr(p.size());
    for (char& c : rel) {
      if (c == '\\')
        c = '/';
    }
    return rel;
  };
  if (recurse) {
    fsx::recursive_directory_iterator it(dir, ec), end{};
    while (!ec && it != end) {
      const bool is_dir = fsx::is_directory(it->path(), ec);
      if (ec)
        break;
      if (is_dir)
        rep.dirs.push_back(rel_of(it->path().string()));
      else
        rep.files.push_back(rel_of(it->path().string()));
      it.increment(ec); // non-throwing increment (++it would throw)
    }
  } else {
    fsx::directory_iterator it(dir, ec), end{};
    while (!ec && it != end) {
      const bool is_dir = fsx::is_directory(it->path(), ec);
      if (ec)
        break;
      if (is_dir)
        rep.dirs.push_back(rel_of(it->path().string()));
      else
        rep.files.push_back(rel_of(it->path().string()));
      it.increment(ec);
    }
  }
  if (ec) {
    rep.io_error = ec.message(); // partial walk is never silently accepted
  }
  std::sort(rep.files.begin(), rep.files.end());
  std::sort(rep.dirs.begin(), rep.dirs.end());
}

Result read_lines(const std::string& path, std::vector<std::string>& lines) {
  lines.clear();
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    Result r =
        Result::fail(Code::StoreRejected, "cannot open: \"" + path + "\": " + std::strerror(errno),
                     "check the store before retry");
    return r;
  }
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) {
    return Result::fail(Code::StoreRejected, "cannot read: \"" + path + "\"",
                        "inspect before retry");
  }
  const std::string content = std::move(ss).str();
  if (content.size() > kMaxStoreFileBytes) {
    return Result::fail(Code::StoreRejected,
                        "store file too large: " + std::to_string(content.size()) +
                            " bytes > 16 MiB read bound",
                        "split the file through the store's own writers");
  }
  if (content.empty())
    return Result::success();
  if (content.back() != '\n') {
    return Result::fail(Code::StoreRejected, "file does not end with LF: \"" + path + "\"",
                        "the append law keeps every line terminated; repair through ops");
  }
  std::size_t pos = 0;
  while (pos < content.size()) {
    const std::size_t nl = content.find('\n', pos);
    lines.push_back(content.substr(pos, nl - pos));
    pos = nl + 1;
  }
  return Result::success();
}

// ---- fold (L92-94: ordered by (ts,id), deterministic, byte-identical) ---------

Result fold_collect(const std::vector<std::string>& event_lines, std::vector<FoldFile>& files) {
  files.clear();
  std::vector<EvRec> recs;
  std::set<std::string> ids;
  for (std::size_t i = 0; i < event_lines.size(); ++i) {
    fleet::Json ev;
    Result p = parse_event_line(event_lines[i], ev);
    if (!p.ok()) {
      Result r =
          Result::fail(Code::StoreRejected, "fold refused at input event " + std::to_string(i + 1),
                       "lint locates every violation");
      r.detail = p.message;
      if (!p.detail.empty())
        r.detail += "\n" + p.detail;
      return r;
    }
    std::vector<std::string> why;
    // fold enforces the structural law (no size caps — those are commit/lint
    // policy against the store's schema document); no positional law (fold
    // order is (ts,id) itself).
    collect_event_shape(ev, ids, "", why);
    if (!why.empty()) {
      Result r =
          Result::fail(Code::StoreRejected, "fold refused at input event " + std::to_string(i + 1),
                       "lint locates every violation");
      r.detail = refuse_violations(why).detail;
      return r;
    }
    const std::string id = ev.find("id")->as_string();
    if (!ids.insert(id).second) {
      return Result::fail(Code::StoreRejected, "fold refused: duplicate event id " + id,
                          "events are unique; ids name events");
    }
    recs.push_back(
        {ts_valid(ev.find("ts")->as_string()) ? ev.find("ts")->as_string() : std::string(), id,
         std::move(ev)});
  }
  // "scans events ordered by (ts, id)" (L93) — ids are unique, so this sort
  // is total and deterministic.
  std::sort(recs.begin(), recs.end(), [](const EvRec& a, const EvRec& b) {
    if (a.ts != b.ts)
      return a.ts < b.ts;
    return a.id < b.id;
  });
  // Live-claim derivation (flagged design from L79-87 tier law): only T1+ is
  // ever recalled and "T4 retired, superseded, or incorrect — audit-only" —
  // retired/demoted/superseded states are EXCLUDED from views; the events
  // themselves ARE the audit record. State machine owns claim lineage
  // ("amend of an unborn claim" has no meaning — fail-closed, not silent).
  // P14-1 (§1c, §3): the lifecycle states (disabled/review) are derived HERE,
  // in this same walk, and feed the SAME single `live` guard below — the
  // exclusion law does not fork (§8-3: store.cpp:1249's guard is the spine).
  // Pre-P14 event sets contain none of the new ops, so this walk leaves every
  // claim at lstate=enabled and computes `live` by the existing rules only:
  // old rows read as enabled, with ZERO migration and ZERO rewrite — the
  // byte-identity of their folds is pinned by test (lc_backcompat_pre_p14_*).
  std::map<std::string, ClaimState> st;
  for (const EvRec& r : recs) {
    const fleet::Json& e = r.ev;
    const std::string cid = e.find("claim_id")->as_string();
    const std::string op = e.find("op")->as_string();
    ClaimState& cs = st[cid];
    if (op == "assert" || op == "amend") {
      if (op == "assert" && cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: claim " + cid + " asserted while already live",
                            "amend an existing claim, or retire before asserting it again");
      }
      if (op == "amend" && !cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: amend of a claim that is not live: " + cid,
                            "the claim must be asserted (and not retired) before amend");
      }
      cs.live = true;
      // P14-1 §1c: a fresh assert births the claim (state=enabled). amend
      // changes content and NEVER clears a review mark — state is untouched
      // ("review not cleared by content amend").
      if (op == "assert")
        cs.lstate = "enabled";
      cs.scope = e.find("scope")->as_string();
      cs.ts = r.ts;
      cs.text = e.find("text")->as_string();
      cs.ref = e.find("source")->find("ref")->as_string();
      cs.line = build_claim_line(e);
    } else if (op == "demote" || op == "retire") {
      if (!cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: demote/retire of a claim that is not live: " + cid,
                            "only live claims go to T4");
      }
      cs.live = false;
      cs.lstate = "dropped"; // §1c: DROP is terminal — no un-drop op exists
    } else if (op == "disable") {
      // P14-1 §1b/§1c: reversible off-switch. Legal only for a LIVE claim
      // (§6-8: never-born, already-disabled, and dropped are refused).
      if (!cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: disable of a claim that is not live: " + cid,
                            "disable applies to a live claim; a dropped one is terminal");
      }
      cs.lstate = "disabled";
      cs.live = false; // excluded from views/recall through the SAME guard
    } else if (op == "enable") {
      // The undo half of the pair: legal only where disable left a mark
      // (§6-9: enable of a non-disabled claim is refused).
      if (cs.lstate != "disabled") {
        return Result::fail(Code::StoreRejected,
                            "fold refused: enable of a claim that is not disabled: " + cid,
                            "enable restores a disabled claim; live claims need no enable");
      }
      cs.lstate = "enabled";
      cs.live = true; // the pre-disable content (line/scope/ts) is untouched
    } else if (op == "flag") {
      // Mark for review — the claim stays live (visible-but-inert, §5).
      if (cs.lstate == "dropped") {
        return Result::fail(Code::StoreRejected, "fold refused: flag of a dropped claim: " + cid,
                            "dropped is terminal; review marks a live claim");
      }
      if (!cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: flag of a claim that is not live: " + cid,
                            "flag marks a live claim; a disabled one must be enabled first");
      }
      cs.lstate = "review"; // live deliberately NOT touched
    } else if (op == "unflag") {
      // The undo half: clears the mark. Live state is unchanged throughout
      // (§6-4); an unflagged review claim reads enabled again.
      if (cs.lstate == "dropped") {
        return Result::fail(Code::StoreRejected, "fold refused: unflag of a dropped claim: " + cid,
                            "dropped is terminal; there is no un-drop op");
      }
      if (!cs.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: unflag of a claim that is not live: " + cid,
                            "a mark exists only on a live claim");
      }
      cs.lstate = "enabled"; // live stays true — nothing was ever excluded
    }
    // link/note: no live-state change (they add edges/annotations; lineage
    // stays in the events themselves — "history is never edited", L77).
    if (const fleet::Json* sup = e.find("supersedes"); sup && !sup->is_null()) {
      const std::string sup_id = sup->as_string();
      ClaimState& ss = st[sup_id];
      if (!ss.live) {
        return Result::fail(Code::StoreRejected,
                            "fold refused: supersedes " + sup_id + " is not a live claim",
                            "lineage must exist before supersession");
      }
      ss.live = false;
      ss.lstate = "dropped"; // §1c: superseded targets are DROPPED state
    }
  }
  // Emit views (deterministic: map iteration = claim_id order; scope keys
  // sorted; the identity gate needs no wall-clock anywhere — flagged design).
  std::map<std::string, std::vector<std::string>> claim_lines_by_scope;
  std::map<std::string, std::vector<std::string>> ctx_by_scope;
  for (const auto& kv : st) {
    if (!kv.second.live)
      continue;
    claim_lines_by_scope[kv.second.scope].push_back(kv.second.line);
    ctx_by_scope[kv.second.scope].push_back("- [" + kv.second.ts + " claim=" + kv.first + " ref=" +
                                            kv.second.ref + "] " + flatten_text(kv.second.text));
  }
  for (const auto& sc : claim_lines_by_scope) {
    FoldFile f;
    f.path = "views/claims/" + sc.first + ".jsonl"; // OQ-08 (a): literal name
    f.bytes = join_lines(sc.second);
    files.push_back(std::move(f));
  }
  FoldFile ctx;
  ctx.path = "views/context.md";
  ctx.bytes = "# context.md — generated by memoryctl fold; do not edit\n\n";
  for (const auto& sc : ctx_by_scope) {
    for (const std::string& line : sc.second) {
      ctx.bytes += line + "\n";
    }
  }
  files.push_back(std::move(ctx));
  std::sort(files.begin(), files.end(),
            [](const FoldFile& a, const FoldFile& b) { return a.path < b.path; });
  return Result::success();
}

Result fold_check(const std::string& root, const StoreSchema& lim,
                  std::vector<FoldCheckRow>& rows) {
  rows.clear();
  // LAYOUT FIRST: the OQ-09 ruled name law is enforced before any fold —
  // unknown data under events/ is never silently ignored (fail-closed).
  ScanReport er;
  scan_dir((fsx::path(root) / "events").string(), false, er);
  if (er.no_directory) {
    return Result::fail(Code::StoreRejected, "no events/ directory in the store",
                        "init the store before fold --check");
  }
  if (!er.io_error.empty()) {
    return Result::fail(Code::StoreRejected, "cannot scan events/: " + er.io_error,
                        "inspect the store before retry");
  }
  for (const std::string& name : er.files) {
    if (!daily_name_ok(name)) {
      return Result::fail(Code::StoreRejected, "non-daily file under events/: " + name,
                          "ruled layout: events-YYYY-MM-DD.jsonl only (OQ-09)");
    }
  }
  // Validate every line (positional order per file) BEFORE folding.
  std::vector<std::string> all;
  std::set<std::string> seen;
  for (const std::string& name : er.files) {
    std::vector<std::string> lines;
    Result rl = read_lines((fsx::path(root) / "events" / name).string(), lines);
    if (!rl.ok())
      return rl;
    std::string prior;
    for (const std::string& ln : lines) {
      Result v = validate_event_line(ln, lim, seen, prior);
      if (!v.ok()) {
        Result r = Result::fail(Code::StoreRejected, "events in store do not validate: " + name,
                                "lint locates every violation");
        r.detail = name + ": " + v.detail;
        return r;
      }
      all.push_back(ln);
      fleet::Json::ParseErr e2;
      auto p2 = fleet::Json::parse(ln, &e2);
      if (p2 && p2->is_object() && p2->find("id") && p2->find("id")->is_string()) {
        seen.insert(p2->find("id")->as_string());
        const fleet::Json* t = p2->find("ts");
        if (t && t->is_string() && ts_valid(t->as_string()))
          prior = t->as_string();
      }
    }
  }
  std::vector<FoldFile> expected;
  Result fc = fold_collect(all, expected);
  if (!fc.ok())
    return fc;
  std::vector<FoldCheckRow> cmp_rows;
  std::string drift;
  Result vc = views_compare(root, expected, cmp_rows, drift);
  if (!vc.ok())
    return vc;
  rows = std::move(cmp_rows);
  if (!drift.empty()) {
    const std::size_t n = std::count(drift.begin(), drift.end(), '\n') + 1;
    Result r = Result::fail(Code::StoreRejected,
                            "fold identity broken: " + std::to_string(n) +
                                " views paths differ (byte-compare is the truth test)",
                            "fix views before tag — tags happen only after the check passes (L93-"
                            "94)");
    r.detail = drift;
    return r;
  }
  Result ok;
  ok.detail = "all " + std::to_string(rows.size()) +
              " views paths byte-identical; per-file sha256 published in rows";
  return ok;
}

// ---- lint both directions (§8 L207: clean passes, dirty is rejected) ----------

Result load_lint_exceptions(std::string_view text, std::vector<LintException>& out) {
  out.clear();
  std::size_t line_no = 0;
  std::size_t pos = 0;
  while (pos <= text.size()) {
    const std::size_t nl = text.find('\n', pos);
    const std::string ln = nl == std::string_view::npos ? std::string(text.substr(pos))
                                                        : std::string(text.substr(pos, nl - pos));
    pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
    ++line_no;
    if (ln.empty())
      continue;
    fleet::Json::ParseErr err;
    bool dup = false;
    auto p = fleet::Json::parse(ln, &err, &dup);
    if (!p || !p->is_object() || dup) {
      Result r = Result::fail(Code::StoreRejected,
                              "lint-exception document line " + std::to_string(line_no) +
                                  " does not parse",
                              "entries are {file, why[, line]} objects");
      r.detail = p && !p->is_object() ? "not an object" : err.message;
      return r;
    }
    LintException e;
    for (const auto& m : p->members()) {
      if (m.key == "file" && m.value.is_string() && !m.value.as_string().empty()) {
        e.file = m.value.as_string();
      } else if (m.key == "why" && m.value.is_string() && !m.value.as_string().empty()) {
        e.why_needle = m.value.as_string();
      } else if (m.key == "line" && m.value.is_int64() && m.value.as_int64() >= 1) {
        e.line_no = static_cast<std::uint64_t>(m.value.as_int64());
      } else {
        Result r = Result::fail(Code::StoreRejected,
                                "lint-exception document line " + std::to_string(line_no) +
                                    " has a bad or unknown field: " + m.key,
                                "entries are {file, why[, line]}");
        return r;
      }
    }
    if (e.file.empty() || e.why_needle.empty()) {
      Result r = Result::fail(Code::StoreRejected,
                              "lint-exception document line " + std::to_string(line_no) +
                                  " is missing file or why",
                              "entries are {file, why[, line]}");
      return r;
    }
    out.push_back(std::move(e));
    if (pos > text.size())
      break;
  }
  return Result::success();
}

Result lint_store(const std::string& root, const StoreSchema& lim,
                  std::vector<LintViolation>& violations) {
  violations.clear();
  std::vector<LintException> ex;
  std::string ex_path = (fsx::path(root) / "meta" / "lint_exceptions.jsonl").string();
  {
    std::ifstream f(ex_path, std::ios::binary);
    if (f) {
      std::ostringstream ss;
      ss << f.rdbuf();
      Result le = load_lint_exceptions(std::move(ss).str(), ex);
      if (!le.ok()) {
        violations.push_back({"meta/lint_exceptions.jsonl", 0, le.message + " " + le.detail});
      }
    }
  }
  std::size_t files_scanned = 0;
  std::size_t events_seen = 0;
  ScanReport er;
  scan_dir((fsx::path(root) / "events").string(), false, er);
  if (er.no_directory) {
    violations.push_back({"events", 0, "no events/ directory in the store"});
  } else if (!er.io_error.empty()) {
    violations.push_back({"events", 0, "cannot scan events/: " + er.io_error});
  } else {
    std::set<std::string> seen;
    for (const std::string& name : er.files) {
      if (!daily_name_ok(name)) {
        violations.push_back({"events/" + name, 0, "unexpected file under events/: " + name});
        continue;
      }
      std::vector<std::string> lines;
      Result rl = read_lines((fsx::path(root) / "events" / name).string(), lines);
      if (!rl.ok()) {
        violations.push_back({"events/" + name, 0, rl.message});
        continue;
      }
      ++files_scanned;
      std::string prior;
      std::size_t ln_no = 0;
      for (const std::string& ln : lines) {
        ++ln_no;
        ++events_seen;
        Result v = validate_event_line(ln, lim, seen, prior);
        if (!v.ok()) {
          std::istringstream vs(v.detail);
          std::string w;
          while (std::getline(vs, w)) {
            if (!w.empty())
              violations.push_back({"events/" + name, ln_no, w});
          }
        }
        fleet::Json::ParseErr e2;
        auto p2 = fleet::Json::parse(ln, &e2);
        if (p2 && p2->is_object() && p2->find("id") && p2->find("id")->is_string()) {
          seen.insert(p2->find("id")->as_string());
          const fleet::Json* t = p2->find("ts");
          if (t && t->is_string() && ts_valid(t->as_string()))
            prior = t->as_string();
        }
      }
    }
  }
  // The views/drift state: fold consistency AND fold identity (the "view
  // drift" hook class, L95). Events that fail per-line law can still fold to
  // an identity check — but a fold that REFUSES is its own violation row.
  {
    std::vector<std::string> all;
    ScanReport er2;
    scan_dir((fsx::path(root) / "events").string(), false, er2);
    if (!er2.no_directory && er2.io_error.empty()) {
      bool layout_ok = true;
      for (const std::string& name : er2.files) {
        if (!daily_name_ok(name))
          layout_ok = false;
      }
      if (layout_ok) {
        for (const std::string& name : er2.files) {
          std::vector<std::string> lines;
          Result rl = read_lines((fsx::path(root) / "events" / name).string(), lines);
          if (rl.ok()) {
            for (const std::string& ln : lines)
              all.push_back(ln);
          }
        }
        std::vector<FoldFile> expected;
        Result fc = fold_collect(all, expected);
        if (!fc.ok()) {
          violations.push_back(
              {"events", 0, "fold inconsistency: " + fc.message + " " + fc.detail});
        } else {
          std::vector<FoldCheckRow> rows;
          std::string drift;
          Result vc = views_compare(root, expected, rows, drift);
          if (!vc.ok()) {
            violations.push_back({"views", 0, vc.message + " " + vc.detail});
          } else if (!drift.empty()) {
            std::istringstream ds(drift);
            std::string d;
            while (std::getline(ds, d)) {
              if (d.empty())
                continue;
              const std::size_t sp = d.find(": ");
              const std::string p = sp == std::string::npos ? d : d.substr(sp + 2);
              violations.push_back({p.empty() ? std::string("views") : p, 0, d});
            }
          }
        }
      }
    }
  }
  // Apply the ONLY exception mechanism the plan allows (L71).
  const auto exempted = [&ex](const LintViolation& v) {
    for (const LintException& e : ex) {
      if (e.file == v.file && (e.line_no == 0 || e.line_no == v.line_no) &&
          v.why.find(e.why_needle) != std::string::npos) {
        return true;
      }
    }
    return false;
  };
  std::vector<LintViolation> kept;
  for (const LintViolation& v : violations) {
    if (!exempted(v))
      kept.push_back(v);
  }
  const std::size_t applied = violations.size() - kept.size();
  violations = std::move(kept);
  if (violations.empty()) {
    Result ok;
    ok.detail = "measured: " + std::to_string(files_scanned) + " daily files, " +
                std::to_string(events_seen) + " events, " + std::to_string(ex.size()) +
                " exception entries, " + std::to_string(applied) + " exemptions applied";
    return ok;
  }
  Result r =
      Result::fail(Code::LintFail,
                   "lint refused: " + std::to_string(violations.size()) + " violation(s) (" +
                       std::to_string(applied) + " exceptions applied)",
                   "fix the named lines, or record an exception in meta/lint_exceptions.jsonl");
  for (const LintViolation& v : violations) {
    if (!r.detail.empty())
      r.detail += '\n';
    r.detail += v.file + ":" + std::to_string(v.line_no) + " " + v.why;
  }
  return r;
}

// ---- schema document (OQ-12 primary (a)) --------------------------------------

Result schema_parse(std::string_view text, StoreSchema& out) {
  fleet::Json::ParseErr err;
  bool dup = false;
  auto p = fleet::Json::parse(text, &err, &dup);
  if (!p || !p->is_object() || dup) {
    Result r =
        Result::fail(Code::StoreRejected, "schema document does not parse", "it is strict JSON");
    r.detail = (!p || !p->is_object()) ? err.message : "duplicate keys";
    return r;
  }
  StoreSchema s;
  for (const auto& m : p->members()) {
    if (m.key == "schema") {
      if (!m.value.is_string() || m.value.as_string().empty() || m.value.as_string().size() > 64) {
        return Result::fail(Code::StoreRejected, "schema document: bad or unknown field: schema",
                            "keys: schema, max_line_bytes, max_text_bytes, "
                            "max_quote_bytes, max_refs, max_ref_bytes");
      }
      s.schema = m.value.as_string();
    } else if (m.key == "max_line_bytes" || m.key == "max_text_bytes" ||
               m.key == "max_quote_bytes" || m.key == "max_ref_bytes") {
      if (!m.value.is_number()) {
        return Result::fail(Code::StoreRejected, "schema document: " + m.key + " is not a number",
                            "caps are integers");
      }
      const double d = m.value.as_double();
      if (!(d >= 1.0) || d > static_cast<double>(kMaxSchemaCap)) {
        return Result::fail(Code::StoreRejected,
                            "schema document: " + m.key + " out of range [1, 2^31]",
                            "a typo must not silently allow gigabyte lines");
      }
      const std::uint64_t v = static_cast<std::uint64_t>(d);
      if (static_cast<double>(v) != d) {
        // C-6 fix-batch: a cap is a byte COUNT — an integral law. The old code
        // truncated 12.5 to 12 silently, so the machine-checked bound was not
        // the bound anybody wrote down. Refuse; never truncate.
        return Result::fail(Code::StoreRejected, "schema document: " + m.key + " is not an integer",
                            "caps are integers; a fractional cap is refused, not truncated");
      }
      if (m.key == "max_line_bytes")
        s.max_line_bytes = v;
      else if (m.key == "max_text_bytes")
        s.max_text_bytes = v;
      else if (m.key == "max_quote_bytes")
        s.max_quote_bytes = v;
      else
        s.max_ref_bytes = v;
    } else if (m.key == "max_refs") {
      if (!m.value.is_number()) {
        return Result::fail(Code::StoreRejected, "schema document: max_refs is not a number",
                            "count cap");
      }
      const double d = m.value.as_double();
      if (!(d >= 1.0) || d > static_cast<double>(kMaxSchemaRefs)) {
        return Result::fail(Code::StoreRejected, "schema document: max_refs out of range [1, 4096]",
                            "count cap");
      }
      const std::uint64_t rv = static_cast<std::uint64_t>(d);
      if (static_cast<double>(rv) != d) { // C-6 fix-batch: same integral law
        return Result::fail(Code::StoreRejected, "schema document: max_refs is not an integer",
                            "a count cap is an integer; 2.5 is refused, not truncated");
      }
      s.max_refs = rv;
    } else {
      Result r = Result::fail(Code::StoreRejected, "schema document: unknown field: " + m.key,
                              "the minimal schema law (OQ-12 (a)) is closed");
      return r;
    }
  }
  out = std::move(s);
  return Result::success();
}

std::string schema_dump(const StoreSchema& s) {
  std::vector<fleet::Json::Pair> m;
  m.push_back({"schema", fleet::Json::make_string(s.schema)});
  m.push_back({"max_line_bytes", fleet::Json::make_uint(s.max_line_bytes)});
  m.push_back({"max_text_bytes", fleet::Json::make_uint(s.max_text_bytes)});
  m.push_back({"max_quote_bytes", fleet::Json::make_uint(s.max_quote_bytes)});
  m.push_back({"max_refs", fleet::Json::make_uint(s.max_refs)});
  m.push_back({"max_ref_bytes", fleet::Json::make_uint(s.max_ref_bytes)});
  return fleet::Json::make_object(std::move(m)).dump();
}

} // namespace fleet::store
