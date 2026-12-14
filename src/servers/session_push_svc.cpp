// session_push_svc.cpp — logic for the X1 session-push successor (NO main()).
// V0 laws carried verbatim: state schema/atomic-write expectation, offline = ONE
// quiet line exit 0, 401 = the only loud class, 'sha already queued'/dedup =
// SUCCESS-skip with offset advance, corrupt state = rebuild+warn (dedup absorbs).
// NEW laws this lane adds: REAL TEXT (zstd-decoded; chunk = payload text <=
// 16384 bytes, the named refusal at store.hpp:76 — 413 lesson generalized),
// sha = sha256-12 of raw chunk bytes (decompressed semantics), session field
// = root-relative path. G16: text stays OPAQUE
// here; scrubbing is consumer-side at prompt-entry — none of this code scrubs.
#include "core/compat/win_posix.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono> // std::chrono::file_clock / system_clock rebasing (clock law below) —
                  // never relied on transitively from <filesystem>.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream> // read_whole_file
#include <set>
#include <string>
#include <vector>

#include "core/store.hpp" // repo canonical sha256_hex — same identity function memoryctl uses
#include "core/json.hpp"  // the attachment-lane state document (att_state_save/load)
#include "session_wire.hpp" // json_uint: a parsed decimal lands in the Int64 slot, and
                            // as_uint64() would read 0 off it (core/json.cpp:502-503)
#include "session_push_svc.hpp"

#ifdef _WIN32
#include <windows.h>
#include <winsock2.h>
#else
#include <arpa/inet.h> // htons
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "zstd.h" // vendored upstream (third_party/zstd) — NOT the system lib

namespace fleet {
namespace push {

// constants live in the hpp (single home; both main() and tests consume them)

// ---------------- exact log lines (shared with tests) ----------------
std::string line_offline() { return "nuc offline, spooling"; }
std::string line_auth_fault() { return "HTTP 401 — AUTH FAULT, run aborted (check memoryd token)"; }
int run_exit_for(Reply r) { return r == Reply::AuthFault ? 1 : 0; }

// ---------------- sha: reuse the REPO CANONICAL (fleet::store::sha256_hex,
// core/store.hpp:122 — the same identity function memoryctl fold-checks use).
// sha-dedup key law: first 12 hex chars of the digest over the exact chunk bytes.
std::string sha12(const std::string& bytes) {
  const std::string h = fleet::store::sha256_hex(bytes);
  return h.substr(0, 12);
}

// ---------------- chunk cut (UTF-8 start boundary only) ----------------
std::size_t chunk_end(const std::string& text, std::size_t from, std::size_t max) {
  if (from >= text.size())
    return from;
  std::size_t end = from + max;
  if (end >= text.size())
    return text.size();
  // back off while `end` would start mid-sequence (continuation byte 10xxxxxx).
  while (end > from && (static_cast<std::uint8_t>(text[end]) & 0xC0) == 0x80)
    --end;
  return end;
}

// ---------------- json escape: minimal; non-ASCII raw ----------------
std::string json_escape(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 16);
  char hex[8];
  for (unsigned char c : s) {
    switch (c) {
    case '"':
      o += "\\\"";
      break;
    case '\\':
      o += "\\\\";
      break;
    case 0x08:
      o += "\\b";
      break;
    case 0x09:
      o += "\\t";
      break;
    case 0x0A:
      o += "\\n";
      break;
    case 0x0C:
      o += "\\f";
      break;
    case 0x0D:
      o += "\\r";
      break;
    default:
      if (c < 0x20) {
        std::snprintf(hex, sizeof hex, "\\u%04x", c);
        o += hex;
      } else
        o.push_back(static_cast<char>(c)); // bytes >=0x20 pass RAW (real UTF-8)
    }
  }
  return o;
}

std::string body_build(const std::string& text, const std::string& session_rel,
                       const std::string& sha) {
  return std::string("{\"kind\":\"") + kKind + "\",\"actor\":\"" + kActor +
         "\",\"payload\":{\"text\":\"" + json_escape(text) + "\",\"session\":\"" +
         json_escape(session_rel) + "\",\"sha\":\"" + sha + "\"}}";
}

// ---------------- reply classification (single table) ----------------
static std::string lower_of(std::string s) {
  for (auto& c : s)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
Reply classify(int status, const std::string& body) {
  if (status == 401)
    return Reply::AuthFault;
  if (status == 404)
    return Reply::EndpointAbsent;
  if (status != 200)
    return Reply::Rejected;
  // ok:true needle: whitespace-stripped substring ("ok":true)
  std::string ws;
  for (char c : body)
    if (!std::isspace(static_cast<unsigned char>(c)))
      ws.push_back(c);
  if (ws.find("\"ok\":true") != std::string::npos ||
      ws.find("\"code\":\"OK\"") != std::string::npos)
    return Reply::Accepted;
  std::string low = lower_of(body);
  if (low.find("already queued") != std::string::npos || low.find("dedup") != std::string::npos ||
      low.find("already archived") != std::string::npos)
    return Reply::DedupSkip;
  if (low.find("queue full") != std::string::npos || low.find("queuefull") != std::string::npos ||
      low.find("queue_full") != std::string::npos)
    return Reply::QueueFull;
  return Reply::Rejected;
}

// ---------------- name filter (V0 NAMEPAT verbatim) ----------------
bool name_match(const std::string& name) {
  static const std::string pre = "session", suf = ".jsonl.zstd";
  return name.size() >= pre.size() + suf.size() && name.compare(0, pre.size(), pre) == 0 &&
         name.compare(name.size() - suf.size(), suf.size(), suf) == 0;
}

// Suffix law only. A transcript root the operator named by hand contains transcripts;
// the prefix requirement was written for one tree's naming convention and silently
// excluded every other. Still refuses anything that is not a .jsonl.zstd, and the
// walk's other laws (no reparse points, cycle guard, unreadable size/mtime refused)
// are identical.
bool name_match_loose(const std::string& name) {
  static const std::string suf = ".jsonl.zstd";
  return name.size() > suf.size() && name.compare(name.size() - suf.size(), suf.size(), suf) == 0;
}

// ---------------- state codec ----------------
namespace st {
static bool parse_string_of(const std::string& t, std::size_t& i, std::string& out);
static bool skip_ws_of(const std::string& t, std::size_t& i);
static bool parse_uint_of(const std::string& t, std::size_t& i, std::uint64_t& out);

bool parse_string_of(const std::string& t, std::size_t& i, std::string& out) {
  if (i >= t.size() || t[i] != '"')
    return false;
  ++i;
  out.clear();
  while (i < t.size()) {
    char c = t[i];
    if (c == '"') {
      ++i;
      return true;
    }
    if (c == '\\') {
      if (i + 1 >= t.size())
        return false;
      char e = t[i + 1];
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
      case 'n':
        out.push_back('\n');
        break;
      case 't':
        out.push_back('\t');
        break;
      default:
        out.push_back('\\');
        out.push_back(e);
        break; // tolerant
      }
      i += 2;
      continue;
    }
    out.push_back(c);
    ++i;
  }
  return false;
}
bool skip_ws_of(const std::string& t, std::size_t& i) {
  while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i])))
    ++i;
  return true;
}
bool parse_uint_of(const std::string& t, std::size_t& i, std::uint64_t& out) {
  std::size_t s = i;
  out = 0;
  while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
    out = out * 10ull + static_cast<std::uint64_t>(t[i] - '0');
    ++i;
  }
  return i > s;
}
} // namespace st

bool state_load(const std::string& text, RunState& st_out, bool& corrupt) {
  st_out = RunState{};
  corrupt = false;
  const std::string& t = text;
  if (t.find_first_not_of(" \t\r\n") == std::string::npos)
    return true; // missing/blank = clean empty
  using namespace st;
  std::size_t i = 0;
  auto expect = [&](char c) {
    skip_ws_of(t, i);
    if (i < t.size() && t[i] == c) {
      ++i;
      return true;
    }
    return false;
  };
  auto at_ws = [&]() { skip_ws_of(t, i); };
  auto end_next = [&]() { // after a member: ',' to continue, '}' to finish; else corrupt
    at_ws();
    if (expect('}'))
      return false; // object done
    if (expect(','))
      return true;
    corrupt = true;
    return false; // signal caller to bail
  };
  auto parse_value = [&](std::uint64_t& num, std::string& str, bool& is_num, bool& is_container) {
    at_ws();
    if (i < t.size() && (t[i] == '[' || t[i] == '{')) {
      is_container = true;
      return;
    } // caller owns containers
    if (i < t.size() && (std::isdigit(static_cast<unsigned char>(t[i])) || t[i] == '-')) {
      // State law: every number in push-state.json (version/offset/size, see the
      // RunState fields at session_push_svc.hpp) is an UNSIGNED count. A '-' there
      // is corruption, not zero — the old code accepted the sign and coerced
      // (`num = neg ? 0 : v;`), so a hand-edited or foreign-written state file
      // ("size":-1) silently became offset/size 0 and pushed as if nothing had
      // ever advanced. Refuse instead: corrupt=true makes state_load return false,
      // which is the warn-and-rebuild path (the law at session_push_svc.hpp:45-46,
      // "corrupt state = rebuild + warn").
      if (t[i] == '-') {
        corrupt = true;
        return;
      }
      std::uint64_t v = 0;
      if (!parse_uint_of(t, i, v)) {
        corrupt = true;
        return;
      }
      num = v;
      is_num = true;
      return;
    }
    if (!parse_string_of(t, i, str))
      corrupt = true; // parse_string_of owns the quote
  };
  if (!expect('{')) {
    corrupt = true;
    return false;
  }
  bool saw_files = false;
  at_ws();
  if (expect('}')) {
    corrupt = true;
    return false;
  } // {} without files = malformed state doc
  while (true) {
    std::string kn;
    if (!parse_string_of(t, i, kn)) {
      corrupt = true;
      return false;
    }
    if (!expect(':')) {
      corrupt = true;
      return false;
    }
    std::uint64_t num = 0;
    std::string str;
    bool is_num = false, is_cont = false;
    parse_value(num, str, is_num, is_cont);
    if (corrupt)
      return false;
    if (kn == "version") {
      if (is_cont) {
        corrupt = true;
        return false;
      }
      st_out.version = static_cast<int>(num);
    } else if (kn == "updated") {
      if (is_cont) {
        corrupt = true;
        return false;
      }
      st_out.updated = str;
    } else if (kn == "last_status") {
      if (is_cont) {
        corrupt = true;
        return false;
      }
      st_out.last_status = str;
    } else if (kn == "files") {
      if (!is_cont) {
        corrupt = true;
        return false;
      } // files must be an array
      if (!expect('[')) {
        corrupt = true;
        return false;
      }
      saw_files = true;
      at_ws();
      if (expect(']')) { /* empty list ok */
      } else
        while (true) {
          if (!expect('{')) {
            corrupt = true;
            return false;
          }
          FileRec rec;
          at_ws();
          if (expect('}')) { /* degenerate empty rec tolerated */
          } else
            while (true) {
              std::string rn;
              if (!parse_string_of(t, i, rn)) {
                corrupt = true;
                return false;
              }
              if (!expect(':')) {
                corrupt = true;
                return false;
              }
              std::uint64_t n2 = 0;
              std::string s2;
              bool n2num = false, n2cont = false;
              parse_value(n2, s2, n2num, n2cont);
              if (corrupt)
                return false;
              if (n2cont) {
                corrupt = true;
                return false;
              } // rec fields are scalars
              if (rn == "path")
                rec.path = s2;
              else if (rn == "offset")
                rec.offset = n2;
              else if (rn == "size")
                rec.size = n2;
              else if (rn == "mtime")
                rec.mtime = s2;
              if (!end_next())
                break; // '}' closes rec
              if (corrupt)
                return false;
            }
          if (corrupt)
            return false;
          st_out.files.push_back(std::move(rec));
          at_ws();
          if (expect(']'))
            break;
          if (!expect(',')) {
            corrupt = true;
            return false;
          }
        }
    } else {
      if (is_cont) {
        corrupt = true;
        return false;
      }
    } // unknown key: scalar ignored, container refused
    // unknown keys: value already parsed and ignored
    if (!end_next())
      break;
    if (corrupt)
      return false;
  }
  if (!saw_files) {
    corrupt = true;
    return false;
  }
  return true;
}

std::string state_save(const RunState& st_in) {
  std::string o = "{\"version\":" + std::to_string(st_in.version) + ",\"updated\":\"" +
                  json_escape(st_in.updated) + "\",\"last_status\":\"" +
                  json_escape(st_in.last_status) + "\",\"files\":[";
  for (std::size_t i = 0; i < st_in.files.size(); ++i) {
    if (i)
      o += ",";
    o += "{\"path\":\"" + json_escape(st_in.files[i].path) +
         "\",\"offset\":" + std::to_string(st_in.files[i].offset) +
         ",\"size\":" + std::to_string(st_in.files[i].size) + ",\"mtime\":\"" +
         json_escape(st_in.files[i].mtime) + "\"}";
  }
  o += "]}";
  return o;
}

// ---------------- zstd decode (multi-frame; streaming; growing buffer) ----------------
bool zstd_decode_all(const std::string& in, std::string& out, std::string& err,
                     std::uint64_t max_out_bytes) {
  out.clear();
  if (in.empty())
    return true;
  ZSTD_DCtx* dctx = ZSTD_createDCtx();
  if (!dctx) {
    err = "ZSTD_createDCtx returned NULL";
    return false;
  }
  std::vector<std::uint8_t> buf(16384);
  std::size_t cap = buf.size(), done = 0;
  ZSTD_inBuffer ib{in.data(), in.size(), 0};
  bool ok = true;
  while (ib.pos < ib.size) {
    ZSTD_outBuffer ob{buf.data(), cap, done};
    std::size_t prev_in = ib.pos, prev_out = done;
    std::size_t const r = ZSTD_decompressStream(dctx, &ob, &ib);
    if (ZSTD_isError(r)) {
      err = std::string("zstd: ") + ZSTD_getErrorName(r);
      ok = false;
      break;
    }
    done = ob.pos;
    if (done == cap) {
      // Bound law (the buffer used to double with NO limit; kMaxCompressedFile at
      // The decoded size of one file is bounded (the on-disk gate bounds only the
      // compressed bytes, so without this the output was unbounded). The bound is the
      // caller's — max_out_bytes, whose default is the historical kMaxRunTextBytes.
      // At the bound this is a per-file decode error on the existing path: the caller
      // refuses the file and offsets are NOT advanced. The message names the bound and
      // the bytes actually decoded, per the honesty law — and names it as the caller's
      // number, not a constant the operator cannot reach.
      const std::size_t bound = static_cast<std::size_t>(max_out_bytes);
      if (cap >= bound) {
        err = "zstd: decoded " + std::to_string(done) + " bytes and hit the " +
              std::to_string(bound) +
              "-byte decode bound (--max-decode-bytes, default kMaxRunTextBytes) — file "
              "refused, offsets NOT advanced";
        ok = false;
        break;
      }
      cap = (cap * 2 > bound) ? bound : cap * 2;
      buf.resize(cap);
    }
    if (ib.pos == prev_in && done == prev_out) { // stall guard (never progress = corrupt stream)
      err = "zstd: stream stalled without progress";
      ok = false;
      break;
    }
  }
  ZSTD_freeDCtx(dctx);
  if (!ok)
    return false;
  out.assign(buf.begin(), buf.begin() + done);
  return true;
}

// ---------------- HTTP over raw sockets ----------------
PostResult http_post(const std::string& endpoint, const std::string& token, const std::string& body,
                     int timeout_s) {
  PostResult pr;
#ifdef _WIN32
  (void)timeout_s; // no winsock timeout path — bounded by schtasks on X1 (see comment below)
#endif
  // parse http://host[:port]/path
  std::string ep = endpoint;
  std::string rest = ep.substr(ep.find("http://") == 0 ? 7 : 0);
  std::string host_port = rest.substr(0, rest.find('/'));
  std::string path = rest.find('/') == std::string::npos ? "/" : rest.substr(rest.find('/'));
  if (path.empty())
    path = "/";
  std::string host = host_port;
  int port = 80;
  auto colon = host_port.find(':');
  if (colon != std::string::npos) {
    host = host_port.substr(0, colon);
    port = std::atoi(host_port.substr(colon + 1).c_str());
    if (port <= 0)
      port = 80;
  }
  // Numeric IPv4 host only (default endpoint + fixture endpoints are IP form —
  // memoryd lives on the LAN address; a named host would need getaddrinfo,
  // which glibc does not expose without <net/addrinfo.h>; not-a-numeric-IP =>
  // transport-down class (quiet offline law), never a silent wrong connect.
  struct sockaddr_in target;
  target.sin_family = AF_INET;
  unsigned parts[4] = {0, 0, 0, 0};
  int slot = 0;
  bool saw_digit = false, ok_ip = true;
  for (char c : host) {
    if (c == '.') {
      if (!saw_digit || slot >= 3) {
        ok_ip = false;
        break;
      }
      // The digits already accumulated in parts[slot] are the octet: advance,
      // never zero. A zeroing advance turned 127.0.0.1 into 0.0.0.1 and every
      // push into "offline" (measured 2026-12-12, the row-431 witness).
      slot++;
      saw_digit = false;
      continue;
    }
    if (c < '0' || c > '9') {
      ok_ip = false;
      break;
    }
    parts[slot] = parts[slot] * 10u + static_cast<unsigned>(c - '0');
    if (parts[slot] > 255u) {
      ok_ip = false;
      break;
    }
    saw_digit = true;
  }
  if (!ok_ip || !saw_digit || slot != 3) {
    pr.down = true;
    pr.why = 1;
    return pr;
  }
  // The parsed octets are a host-order number; the wire wants network order.
  // Assigning them raw connected this pusher to 1.0.0.127 on a little-endian
  // box — every push "offline" everywhere, measured 2026-12-12 (why=3).
  const uint32_t host_order =
      (static_cast<uint32_t>(parts[0]) << 24) | (static_cast<uint32_t>(parts[1]) << 16) |
      (static_cast<uint32_t>(parts[2]) << 8) | static_cast<uint32_t>(parts[3]);
  target.sin_addr.s_addr = htonl(host_order);
  target.sin_port = htons(static_cast<unsigned short>(port));
  int fd = fleet::net::socket(PF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    pr.down = true;
    pr.why = 2;
    return pr;
  }
  if (fleet::net::connect(fd, (struct sockaddr*)&target, sizeof target) != 0) {
#ifdef _WIN32
    ::closesocket(fd);
#else
    fleet::net::close(fd);
#endif
    pr.down = true;
    pr.why = 3;
    return pr;
  }
  char hdr[512];
  std::snprintf(
      hdr, sizeof hdr,
      "POST %s HTTP/1.1\r\nHost: %s\r\nAuthorization: Bearer %s\r\n"
      "Content-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
      path.c_str(), host_port.c_str(), token.c_str(), body.size());
  std::string req = std::string(hdr) + body;
  bool sent_ok = false;
  std::size_t sent = 0;
#ifdef _WIN32
  // winsock BSD API (winsock2.h): send/recv take a trailing flags arg; the handle
  // closes via closesocket(). NO setsockopt timeout here: mingw's winsock has no
  // portable option path — the .exe run is bounded by the schtasks timeout-law on
  // X1 instead (documented honest flag; connect-refused fails fast anyway).
  while (sent < req.size()) {
    int n = fleet::net::send(fd, req.data() + sent, static_cast<int>(req.size() - sent), 0);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK))
      continue;
    break;
  }
  char buf[8192];
  std::string resp;
  while (resp.size() < 65536) {
    int n = fleet::net::recv(fd, buf, sizeof buf, 0);
    if (n > 0)
      resp.append(buf, buf + n);
    else
      break;
  }
  ::closesocket(fd);
#else
  struct timeval tv{};
  tv.tv_sec = timeout_s;
  tv.tv_usec = 0;
  fleet::net::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  fleet::net::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  while (sent < req.size()) {
    ssize_t n = fleet::net::write_fd(fd, req.data() + sent, req.size() - sent);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EINTR || errno == EWOULDBLOCK))
      continue;
    break;
  }
  char buf[8192];
  std::string resp;
  while (resp.size() < 65536) {
    ssize_t n = fleet::net::read_fd(fd, buf, sizeof buf);
    if (n > 0)
      resp.append(buf, buf + n);
    else
      break;
  }
  fleet::net::close(fd);
#endif
  sent_ok = (sent == req.size());
  if (!sent_ok || resp.empty()) {
    pr.down = true;
    pr.why = 4;
    return pr;
  }
  auto s1 = resp.find("HTTP/");
  if (s1 == std::string::npos) {
    pr.down = true;
    pr.why = 5;
    return pr;
  }
  // The status line reads "HTTP/1.1 200 ...": the code starts after the first
  // space following the version. A fixed +5 landed on "1.1 200" and parsed 1,
  // so every honest 200 was counted as garbage (measured 2026-12-12).
  auto sp = resp.find(' ', s1 + 5);
  pr.status = sp == std::string::npos ? 0 : std::atoi(resp.c_str() + sp + 1);
  auto sep = resp.find("\r\n\r\n");
  if (sep != std::string::npos)
    pr.body = resp.substr(sep + 4);
  return pr;
}

// ---------------- walk (READ-ONLY; never follow links; find-style keys) ----------------
// One walk, one law, one predicate: the session-tree walk and the attachment-store
// walk differ ONLY in which file names they collect. Forking the walk to add the
// attachment lane would have meant two places to get the no-follow, cycle-guard and
// mtime rules right — and this file's history shows how often those three rules move.
static void walk_rec(const std::string& dir, const std::string& root, int depth, int max_depth,
                     std::set<std::string>& visited, std::vector<Walked>& out,
                     std::vector<std::string>& nf, bool (*accept)(const std::string& name)) {
  if (depth > max_depth) {
    nf.push_back("skip: depth cap hit, not descended: " + dir);
    return;
  }
  std::error_code ec;
  std::filesystem::directory_iterator it(dir, ec);
  if (ec) {
    nf.push_back("skip: unreadable dir (offsets NOT advanced): " + dir + " — " + ec.message());
    return;
  }
  for (const auto& e : it) {
    const std::filesystem::path& p = e.path();
    std::string name = p.filename().string(); // char-based: V0 keys are ASCII paths
    std::string child =
        dir + "/" + name; // '/' separators = V0 find-style keys; Windows opens these fine
    std::error_code eec;
    if (std::filesystem::is_symlink(child, eec)) {
      nf.push_back("skip: path under a symlink (not followed): " + child);
      continue;
    }
#ifdef _WIN32
    // Enforces the law at session_push_svc.hpp:90-92 ("walk roots READ-ONLY;
    // NEVER follows junctions/symlinked dirs"). The old mask was WRONG: the SDK
    // contract (C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0\um\winnt.h:15315)
    // says `#define FILE_ATTRIBUTE_REPARSE_POINT 0x00000400`, and 0xF0000000 & 0x400
    // == 0, so the test was never true for a junction or an NTFS symlink dir and the
    // law was not enforced on Windows at all. Test the documented constant, not a
    // literal. INVALID_FILE_ATTRIBUTES (every bit set) must be excluded first or a
    // FAILED attribute call would read as "link" and skip a plain directory - the
    // same order win_posix.hpp:709-710 uses. A reparse point IS a link for this
    // walk, so it is reported through nf (not_followed), which the caller logs.
    const DWORD attr = GetFileAttributesA(child.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
      nf.push_back("skip: path under a junction/symlink (reparse point, not followed): " + child);
      continue;
    }
#endif
    if (std::filesystem::is_directory(child, eec)) {
      auto can = std::filesystem::canonical(child, eec);
      // A failed canonical() would leave the cycle guard keyed on nothing, so the raw
      // path stands as the key - and the weakening is said here, not swallowed (the
      // walk's law, session_push_svc.hpp:104-106, is that every skip travels in nf).
      if (eec)
        nf.push_back("skip: canonical failed (cycle key falls back to the raw path): " + child);
      std::string canon = eec ? child : can.string();
      if (!visited.insert(canon).second) {
        nf.push_back("skip: already visited (cycle/junction re-encounter, not followed): " + child);
        continue;
      }
      walk_rec(child, root, depth + 1, max_depth, visited, out, nf, accept);
    } else if (std::filesystem::is_regular_file(child, eec)) {
      if (!accept(name))
        continue; // garbage filter, V0 NAMEPAT verbatim
      Walked w;
      w.key = child;
      if (child.size() > root.size() + 1 && child.compare(0, root.size(), root) == 0 &&
          child[root.size()] == '/')
        w.rel = child.substr(root.size() + 1);
      else
        w.rel = name;
      std::uintmax_t fsz = std::filesystem::file_size(child, eec);
      if (!eec)
        w.size = static_cast<std::uint64_t>(fsz);
      else
        w.size_unknown = true; // not a measurement: 0 would be a claim, and the
                               // consumer's whole-decode bound would then be vacuous.
                               // The consumer logs and skips; offsets stay put.
      auto lt = std::filesystem::last_write_time(child, eec);
      if (!eec) {
        // Clock law (this value is consumed at session_push.cpp:127 and :146-147:
        // `now_s - atoll(mtime) < kFreshSec`, with now_s = std::time(nullptr)).
        // last_write_time returns a std::chrono::file_clock duration; its epoch is
        // NOT the system epoch on every standard library, so writing
        // lt.time_since_epoch() here and subtracting a Unix time there assumes two
        // unrelated epochs are equal - where they differ the subtraction is
        // permanently true and the mid-write guard defers every file forever
        // (nothing is ever pushed). Rebase instead: only the OFFSET between the file
        // stamp and file_clock::now() is used, applied to system_clock::now(), so
        // the value written here shares the epoch of the consumer by construction.
        using file_ns =
            std::chrono::duration<long long, std::nano>; // std::nano, the
                                                         // ratio in <ratio>; std::chrono::nano
                                                         // does not exist (gcc 15.3 named it)
        const file_ns file_now =
            std::chrono::duration_cast<file_ns>(std::chrono::file_clock::now().time_since_epoch());
        const file_ns sys_now = std::chrono::duration_cast<file_ns>(
            std::chrono::system_clock::now().time_since_epoch());
        const file_ns file_stamp = std::chrono::duration_cast<file_ns>(lt.time_since_epoch());
        const auto secs =
            std::chrono::duration_cast<std::chrono::seconds>(sys_now + (file_stamp - file_now))
                .count();
        w.mtime = std::to_string(secs);
      } else {
        // Ruled: DEFER, never guess. An mtime this OS could not read is not an
        // "old file" - it says nothing about whether a write is in flight, and
        // session_push.cpp:146-147 turns that question into "push or skip". So the
        // entry is refused for this tick (offsets stay where they are) and
        // travels in nf; a 15-minute pusher costs one tick, a half-transcript
        // in the store costs a claim that no longer unwinds.
        nf.push_back("skip: mtime unreadable: deferring, file may be mid-write: " + child);
        continue;
      }
      out.push_back(std::move(w));
    } else {
      // Nothing is dropped in silence: this walk's own law (session_push_svc.hpp:104-106,
      // "Collected not-followed notices for the belt-guard log") and the consumer logs
      // each one verbatim (session_push.cpp:125). A stat error and "not a file" are
      // different facts, so they are two lines.
      if (eec)
        nf.push_back("skip: entry not classifiable (stat failed): " + child + " - " +
                     eec.message());
      else
        nf.push_back("skip: neither a directory nor a regular file (not pushed): " + child);
    }
  }
}

std::vector<Walked> walk_roots(const std::vector<std::string>& roots,
                               std::vector<std::string>& not_followed, int max_depth,
                               bool loose_names) {
  std::vector<Walked> out;
  for (const auto& r : roots) {
    std::set<std::string> visited;
    std::error_code ec;
    auto cr = std::filesystem::canonical(r, ec);
    if (!ec)
      visited.insert(cr.string());
    walk_rec(r, r, 0, max_depth, visited, out, not_followed,
             loose_names ? name_match_loose : name_match);
  }
  std::sort(out.begin(), out.end(), [](const Walked& a, const Walked& b) { return a.key < b.key; });
  return out;
}

// An attachment object file is named by its own content: 64 lowercase hex, no
// extension, inside a two-level fan-out (ab/<64hex>). Anything else in the tree —
// a journal, a .tmp, a stray README — is not an object and is not pushed.
static bool object_name_match(const std::string& name) {
  if (name.size() != 64)
    return false;
  for (char c : name) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  }
  return true;
}

std::vector<Walked> walk_attachment_store(const std::vector<std::string>& roots,
                                          std::vector<std::string>& not_followed, int max_depth) {
  std::vector<Walked> out;
  for (const auto& r : roots) {
    std::set<std::string> visited;
    std::error_code ec;
    auto cr = std::filesystem::canonical(r, ec);
    if (!ec)
      visited.insert(cr.string());
    walk_rec(r, r, 0, max_depth, visited, out, not_followed, object_name_match);
  }
  std::sort(out.begin(), out.end(), [](const Walked& a, const Walked& b) { return a.key < b.key; });
  return out;
}

bool read_whole_file(const std::string& path, std::string& out, std::string& why,
                     std::uint64_t cap) {
  std::error_code ec;
  const std::uintmax_t sz = std::filesystem::file_size(path, ec);
  if (ec) {
    why = "cannot stat: " + ec.message();
    return false;
  }
  if (sz > cap) {
    why = "file is " + std::to_string(sz) + " bytes, above the " + std::to_string(cap) +
          "-byte cap";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    why = "cannot open";
    return false;
  }
  out.assign(std::string_view{});
  out.resize(static_cast<std::size_t>(sz));
  if (sz > 0 && !in.read(out.data(), static_cast<std::streamsize>(sz))) {
    why = "short read";
    return false;
  }
  return true;
}

// ---------------- attachment-lane state (own document, Json-shaped) ----------------
// Load is strict about what it CONSUMES and forgiving about what it does not
// recognise: a key this version does not read is not a corruption (forward read),
// but a refs/objects array carrying a non-string / non-object element is — that is
// a document this writer did not write, and silently dropping half of an
// attachment ledger is how objects go missing forever.
bool att_state_load(const std::string& text, AttState& st, bool& corrupt) {
  corrupt = false;
  st = AttState();
  if (text.empty())
    return true; // missing file is a clean empty state (same law as the run state)
  Json::ParseErr pe;
  const auto j = Json::parse(text, &pe);
  if (!j || !j->is_object()) {
    corrupt = true;
    return false;
  }
  if (const Json* jv = j->find("version"); jv && jv->is_number())
    st.version = static_cast<int>(jv->as_int64());
  if (const Json* ju = j->find("updated"); ju && ju->is_string())
    st.updated = ju->as_string();
  if (const Json* js = j->find("last_status"); js && js->is_string())
    st.last_status = js->as_string();
  if (const Json* jr = j->find("refs"); jr) {
    if (!jr->is_array()) {
      corrupt = true;
      return false;
    }
    for (const Json& e : jr->as_array()) {
      if (!e.is_string()) {
        corrupt = true;
        return false;
      }
      st.refs.push_back(e.as_string());
    }
  }
  if (const Json* jm = j->find("manifests"); jm) {
    if (!jm->is_array()) {
      corrupt = true;
      return false;
    }
    for (const Json& e : jm->as_array()) {
      if (!e.is_string()) {
        corrupt = true;
        return false;
      }
      st.manifests.push_back(e.as_string());
    }
  }
  if (const Json* jo = j->find("objects"); jo) {
    if (!jo->is_array()) {
      corrupt = true;
      return false;
    }
    for (const Json& e : jo->as_array()) {
      if (!e.is_object()) {
        corrupt = true;
        return false;
      }
      ObjRec r;
      const Json* jh = e.find("hex");
      if (!jh || !jh->is_string()) {
        corrupt = true;
        return false;
      }
      r.hex = jh->as_string();
      const Json* jp = e.find("pushed");
      const Json* jz = e.find("size");
      std::uint64_t np = 0, nz = 0;
      if (jp && wire::json_uint(*jp, np))
        r.pushed = np;
      if (jz && wire::json_uint(*jz, nz))
        r.size = nz;
      st.objects.push_back(std::move(r));
    }
  }
  return true;
}

std::string att_state_save(const AttState& st) {
  std::vector<Json> refs, mans, objs;
  for (const std::string& r : st.refs)
    refs.push_back(Json::make_string(r));
  for (const std::string& m : st.manifests)
    mans.push_back(Json::make_string(m));
  for (const ObjRec& o : st.objects) {
    objs.push_back(Json::make_object({{"hex", Json::make_string(o.hex)},
                                      {"pushed", Json::make_uint(o.pushed)},
                                      {"size", Json::make_uint(o.size)}}));
  }
  return Json::make_object({{"version", Json::make_int(st.version)},
                            {"updated", Json::make_string(st.updated)},
                            {"last_status", Json::make_string(st.last_status)},
                            {"refs", Json::make_array(std::move(refs))},
                            {"manifests", Json::make_array(std::move(mans))},
                            {"objects", Json::make_array(std::move(objs))}})
      .dump();
}

std::size_t count_chunks(const std::string& text) {
  // The same cut the text lane performs, replayed with no caps beyond the payload
  // bound: any other arithmetic would disagree with what was actually sent
  // wherever a chunk ended early on a UTF-8 boundary.
  std::size_t n = 0;
  std::size_t at = 0;
  while (at < text.size()) {
    const std::size_t e = chunk_end(text, at, kMaxTextBytes);
    if (e == at)
      break; // the clamp left no room for one whole sequence (the text lane's own stop)
    ++n;
    at = e;
  }
  return n;
}

} // namespace push
} // namespace fleet
