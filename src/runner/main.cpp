// p4gold2 ck-3a - P4 extraction runner main. The ONLY main() in the runner
// binary (main() law; NEVER a fleet-test input). Exit contract (ruled OQ-37):
//   0 accepted-all | 1 internal-error | 2 input-invalid | 3 transport-down.
// stderr = CLASS NAME + one line naming fields/counts only, NEVER fuel bytes
// (G16). stdout = zero, except the --print-prompt-hex debug dump (hex only,
// lead suite ruling: templated-prompt shape is certified there + by ck-3b).
#include "runner/engine.hpp"
#include "runner/route.hpp"
#include "runner/window.hpp"

#include "core/compat/win_posix.hpp" // fleet::net: the socket/clock seam (no macros over shared names)
#include "core/honesty.hpp"
#include "core/ingest.hpp"
#include "core/job.hpp"
#include "core/scrub.hpp"
#include "core/store.hpp" // fleet::store::sha256_hex (payload.sha law)

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

// The socket/clock surface (getaddrinfo, timeval, ssize_t, AF_INET, ...) comes
// from the fleet::net seam above on BOTH platforms: win_posix.hpp pulls
// winsock2/ws2tcpip on Windows and netdb/sys/socket on POSIX. Including
// <netdb.h> here would be dead on Windows and a second source of truth.

namespace {

using fleet::runner::Deadline;
using fleet::runner::Engine;
using fleet::runner::GenStats;

struct Args {
  std::string model1b, model2b, host = "10.255.0.9", token_file;
  int port = 9143;
  int ngl = 99;
  std::uint32_t nctx = 8192;
  int max_tokens = 512; // OQ-G4 ruling (512 from recovered constants, not 256)
  int route_tokens = 16;
  std::size_t route_preview = 4096;
  int wall_sec = 120;
  std::uint32_t seed = 1234; // determinism law (pinned)
  int print_hex = -1;        // >=0: dump hex of first N templated prompt bytes, exit 0
  int dbg_route_hex = 0;     // >0: stderr hex of first N route-answer bytes
  bool dry_run = false;
};

// One stderr line — class name + fields/counts only, never fuel bytes (G16) —
// and the ruled exit code.
int fail(const char* cls, const char* detail, int code) {
  std::fprintf(stderr, "%s %s\n", cls, detail);
  return code;
}

// Strict bounded integer parse: the whole token must be digits and the value
// must land in [lo, hi]. atoi's silent 0-on-garbage turns a typo'd flag into a
// run with port 0 or zero tokens; the exit contract owes that an input-invalid.
bool argNum(const std::string& s, long long lo, long long hi, long long& out) {
  long long v = 0;
  const std::from_chars_result r = std::from_chars(s.data(), s.data() + s.size(), v);
  if (r.ec != std::errc() || r.ptr != s.data() + s.size() || v < lo || v > hi)
    return false;
  out = v;
  return true;
}

// Minimal one-shot POST over a plain socket. The landed fleet httpclient is
// GET-only, so the runner owns this hop; header values never appear in logs.
// Returns HTTP status and stores the full response body. memoryd answers 200
// for every PARSED request and carries the verdict in the compact quartet
// body, so success = 2xx AND "code":"OK" (to_string(Code::Ok) is "OK").
int postJson(const std::string& host, int port, const std::string& bearer, const std::string& path,
             const std::string& body, std::string& resp_body) {
  struct addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo* res = nullptr;
  const std::string svc = std::to_string(port);
  if (getaddrinfo(host.c_str(), svc.c_str(), &hints, &res) != 0 || res == nullptr) {
    return -1;
  }
  // Every resolved address gets its try: a hostname that resolves to more
  // than one A record must not fail because the first one is down.
  int fd = -1;
  for (const struct addrinfo* ai = res; ai != nullptr && fd < 0; ai = ai->ai_next) {
    const int f = fleet::net::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (f < 0)
      continue;
    struct timeval tv{};
    tv.tv_sec = 30;
    // The facade's setsockopt, not the bare one: win_posix.hpp hands Windows the
    // DWORD milliseconds it wants (the bare call reads tv_sec as milliseconds —
    // a silent 1000x).
    fleet::net::setsockopt(f, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    fleet::net::setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (fleet::net::connect(f, ai->ai_addr, ai->ai_addrlen) == 0) {
      fd = f;
    } else {
      fleet::net::close(f);
    }
  }
  freeaddrinfo(res);
  if (fd < 0) {
    return -1;
  }
  std::string req =
      "POST " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) + "\r\n" +
      "Authorization: Bearer " + bearer +
      "\r\n" + "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
      "\r\nConnection: close\r\n\r\n" + body;
  std::size_t sent = 0;
  while (sent < req.size()) {
    const ssize_t w = fleet::net::send(fd, req.data() + sent, req.size() - sent, 0);
    if (w <= 0) {
      fleet::net::close(fd);
      return -1;
    }
    sent += static_cast<std::size_t>(w);
  }
  // Buffered reads: header in chunks until the separator or the bound, body to
  // EOF or the 64 KiB cap (honesty bodies are small). Byte-at-a-time recv
  // would cost one syscall per byte of a ~70 KiB response.
  std::string head;
  char buf[4096];
  while (head.find("\r\n\r\n") == std::string::npos && head.size() < 4096) {
    const ssize_t r = fleet::net::recv(fd, buf, sizeof(buf), 0);
    if (r <= 0)
      break;
    head.append(buf, static_cast<std::size_t>(r));
  }
  const std::size_t sep = head.find("\r\n\r\n");
  if (sep != std::string::npos) {
    resp_body = head.substr(sep + 4); // bytes past the separator are body already
    head.resize(sep);
  }
  while (resp_body.size() <= 65536) {
    const ssize_t r = fleet::net::recv(fd, buf, sizeof(buf), 0);
    if (r <= 0)
      break;
    resp_body.append(buf, static_cast<std::size_t>(r));
  }
  fleet::net::close(fd);
  if (head.size() < 12 || head.compare(0, 7, "HTTP/1.") != 0)
    return -1;
  return std::atoi(head.c_str() + 9);
}

// Bounded token read. A bearer label is short; the cap is a guard against a
// mis-pointed --token-file (a device node, a huge file) turning into an
// unbounded slurp. `too_large` reports the cap breach so the caller can name
// it instead of mistaking it for an empty file.
std::string readFileStr(const std::string& path, bool& too_large) {
  too_large = false;
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  std::string out;
  char buf[8192];
  while (true) {
    in.read(buf, static_cast<std::streamsize>(sizeof(buf)));
    const std::streamsize got = in.gcount();
    if (got <= 0)
      break;
    out.append(buf, static_cast<std::size_t>(got));
    if (out.size() > 65536) {
      too_large = true;
      return {};
    }
    if (static_cast<std::size_t>(got) < sizeof(buf))
      break; // short read: end of file
  }
  return out;
}

} // namespace

int main(int argc, char** argv) {
  Args a;
  long long num;
  for (int i = 1; i < argc; ++i) {
    const std::string k = argv[i];
    const bool has_val = i + 1 < argc;
    if (k == "--model1b" && has_val) {
      a.model1b = argv[++i];
    } else if (k == "--model2b" && has_val) {
      a.model2b = argv[++i];
    } else if (k == "--host" && has_val) {
      a.host = argv[++i];
    } else if (k == "--port" && has_val) {
      if (!argNum(argv[++i], 1, 65535, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--port needs a value in 1-65535", 2);
      a.port = static_cast<int>(num);
    } else if (k == "--token-file" && has_val) {
      a.token_file = argv[++i];
    } else if (k == "--ngl" && has_val) {
      if (!argNum(argv[++i], std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--ngl needs an int32 value", 2);
      a.ngl = static_cast<int>(num);
    } else if (k == "--nctx" && has_val) {
      if (!argNum(argv[++i], 1, 4294967295LL, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--nctx needs a value in 1-4294967295", 2);
      a.nctx = static_cast<std::uint32_t>(num);
    } else if (k == "--max-tokens" && has_val) {
      if (!argNum(argv[++i], 1, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--max-tokens needs a positive int32 value", 2);
      a.max_tokens = static_cast<int>(num);
    } else if (k == "--route-tokens" && has_val) {
      if (!argNum(argv[++i], 1, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--route-tokens needs a positive int32 value", 2);
      a.route_tokens = static_cast<int>(num);
    } else if (k == "--route-preview" && has_val) {
      if (!argNum(argv[++i], 1, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--route-preview needs a positive int32 value", 2);
      a.route_preview = static_cast<std::size_t>(num);
    } else if (k == "--wall-sec" && has_val) {
      if (!argNum(argv[++i], 0, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--wall-sec needs a non-negative int32 value", 2);
      a.wall_sec = static_cast<int>(num);
    } else if (k == "--seed" && has_val) {
      if (!argNum(argv[++i], 0, 4294967295LL, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--seed needs a value in 0-4294967295", 2);
      a.seed = static_cast<std::uint32_t>(num);
    } else if (k == "--print-prompt-hex" && has_val) {
      if (!argNum(argv[++i], 0, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--print-prompt-hex needs a non-negative int32 value", 2);
      a.print_hex = static_cast<int>(num);
    } else if (k == "--dbg-route-hex" && has_val) {
      if (!argNum(argv[++i], 0, 2147483647, num))
        return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                    "--dbg-route-hex needs a non-negative int32 value", 2);
      a.dbg_route_hex = static_cast<int>(num);
    } else if (k == "--dry-run") {
      a.dry_run = true;
    } else {
      return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                  "unknown or value-less argument", 2);
    }
  }

  // Suite smoke hook (lead ruling): fully-templated prompt hex prefix after
  // model load, BEFORE any generate; zero network, zero generation.
  if (a.print_hex >= 0) {
    if (a.model2b.empty()) {
      return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                  "print-prompt-hex needs --model2b", 2);
    }
    Engine e;
    std::string err;
    if (!e.load(a.model2b, a.ngl, a.nctx, err)) {
      return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                  "engine load failed", 1);
    }
    const std::string canned =
        fleet::runner::fuelBlock("FIXTURE line one 42.\nFIXTURE line two.\n", "probe", 0, 1);
    std::string perr;
    const std::string prompt = e.templatedPrompt(canned, perr);
    if (prompt.empty()) {
      return fail(fleet::job::className(fleet::job::ExitClass::kInternalError), "template empty",
                  1);
    }
    std::printf("support_thinking=%d\n", e.supportsThinking() ? 1 : 0);
    std::printf("add_bos=%d\n", e.vocabAddsBos() ? 1 : 0);
    const std::size_t n = prompt.size() < static_cast<std::size_t>(a.print_hex)
                              ? prompt.size()
                              : static_cast<std::size_t>(a.print_hex);
    for (std::size_t j = 0; j < n; ++j) {
      std::printf("%02x", static_cast<unsigned char>(prompt[j]));
    }
    std::printf("\n");
    return 0;
  }

  if (a.model1b.empty() || a.model2b.empty() || a.token_file.empty()) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                "model1b model2b token-file required", 2);
  }

  // Input leg = STDIN (ruled OQ-37): header JSON line then raw fuel bytes.
  const std::string in((std::istreambuf_iterator<char>(std::cin)),
                       std::istreambuf_iterator<char>());
  const fleet::job::Parsed ps = fleet::job::parseStream(in);
  if (!ps.ok) {
    // reason already carries the class name ("class: why") — printing it twice
    // would put the class name on the line twice.
    std::fprintf(stderr, "%s\n", ps.reason.c_str());
    return static_cast<int>(ps.exit_class);
  }

  // The job name rides three surfaces: the stderr run lines (one line, G16),
  // the FUEL_JOB meta line, and the ingest payload's session label — where the
  // store's label grammar applies (printable ASCII, no spaces). A job that
  // violates the grammar can never complete a full run, so refuse it here, as
  // input-invalid, before any model load or generation.
  if (!fleet::ingest::labelOk(ps.header.job)) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                "job label violates the ingest label grammar", 2);
  }

  bool token_too_large = false;
  std::string token = readFileStr(a.token_file, token_too_large);
  if (token_too_large) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "token file exceeds the read cap", 1);
  }
  while (!token.empty() && (token.back() == '\n' || token.back() == '\r')) {
    token.pop_back();
  }
  if (token.empty()) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "token file empty or missing", 1);
  }
  // A token byte outside printable ASCII would ride into the Authorization
  // header raw — a CR or LF there forges a second header line.
  for (char c : token) {
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7e)
      return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                  "token file carries non-printable bytes", 1);
  }

  Engine e1, e2;
  std::string err;
  if (!e1.load(a.model1b, a.ngl, a.nctx, err)) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "1B engine load failed", 1);
  }
  if (!e2.load(a.model2b, a.ngl, a.nctx, err)) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "2B engine load failed", 1);
  }

  // G16: NEUTRALIZE BEFORE LLAMA. Vocab-marker pre-pass first, then the
  // codepoint escape. Quote verification runs on the shown (neutralized)
  // chunk; verifiedQuote maps escapes back to raw fuel bytes (kDecoded).
  std::vector<std::string> markers = e2.markers();
  for (const auto& m : e1.markers()) {
    bool found = false;
    for (const auto& x : markers) {
      if (x == m) {
        found = true;
        break;
      }
    }
    if (!found)
      markers.push_back(m);
  }
  std::string vocab_pass;
  if (!fleet::scrub::escapeVocab(ps.fuel, markers, vocab_pass)) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid), "escapeVocab refusal",
                2);
  }
  const fleet::scrub::Outcome neut = fleet::scrub::neutralize(vocab_pass);
  if (!fleet::scrub::isNeutral(neut.text)) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "neutralizer post-check failed", 1);
  }
  const std::string& shown = neut.text;

  Deadline dl;
  dl.set(fleet::runner::nowMonoUs(), static_cast<std::int64_t>(a.wall_sec) * 1000000);

  const auto onGenRc = [&](int rc) -> int {
    if (rc == 1)
      return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                  "generation window breach or decode error", 1);
    if (rc == 2)
      return fail(fleet::job::className(fleet::job::ExitClass::kInputInvalid),
                  "prompt/context too large", 2);
    if (rc == 3)
      return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                  "repetition watchdog abort", 1);
    return 0;
  };

  // Route-first (ruled): the 1B decides; the 2B fires only on kept chunks.
  {
    const std::string body = fleet::runner::routeBlock(shown, a.route_preview);
    std::string out;
    GenStats st;
    const int rc = e1.generate(body, a.route_tokens, dl, a.seed, out, st);
    if (rc != 0)
      return onGenRc(rc);
    if (a.dbg_route_hex > 0) {
      const std::size_t hn = out.size() < static_cast<std::size_t>(a.dbg_route_hex)
                                 ? out.size()
                                 : static_cast<std::size_t>(a.dbg_route_hex);
      std::fprintf(stderr, "route_hex=");
      for (std::size_t j = 0; j < hn; ++j)
        std::fprintf(stderr, "%02x", static_cast<unsigned char>(out[j]));
      std::fprintf(stderr, "\n");
    }
    bool defaulted = false;
    const bool keep = fleet::runner::routeKeeps(out, defaulted);
    if (!keep) {
      std::fprintf(stderr, "run job=%s ct=%u ci=%u route=drop rtg=%zu claims=0\n",
                   ps.header.job.c_str(), (unsigned)ps.header.chunk_total,
                   (unsigned)ps.header.chunk_index, st.tokens);
      return 0; // accepted-all over the empty set; 2B prompt NEVER built
    }
    if (defaulted) {
      // routeKeeps' contract: an ambiguous answer defaults to keep, and the
      // caller records that it did (no-silent-backfill). Fields/counts only.
      std::fprintf(stderr, "run job=%s ct=%u ci=%u route=default rtg=%zu\n",
                   ps.header.job.c_str(), (unsigned)ps.header.chunk_total,
                   (unsigned)ps.header.chunk_index, st.tokens);
    }
  }

  std::string out;
  GenStats st;
  {
    const std::string body = fleet::runner::fuelBlock(shown, ps.header.job, ps.header.chunk_index,
                                                      ps.header.chunk_total);
    const int rc = e2.generate(body, a.max_tokens, dl, a.seed, out, st);
    if (rc != 0)
      return onGenRc(rc);
  }

  // verifiedQuote contract (extract.cpp, measured): chunk = RAW fuel bytes; a
  // model returning the neutralized spelling verifies via kDecoded and the
  // store lands the fuel's own bytes.
  const fleet::runner::ParseReport rep = fleet::runner::parseClaims(out, ps.fuel);
  // Honest observed-counts line (counts only, never fuel text): one stderr
  // line per run, so a harness can read the ledger.
  std::fprintf(stderr, "run job=%s ct=%u ci=%u tg=%zu lines=%zu mal=%zu rj=%zu claims=%zu\n",
               ps.header.job.c_str(), (unsigned)ps.header.chunk_total,
               (unsigned)ps.header.chunk_index, st.tokens, rep.lines, rep.malformed,
               rep.rejected_quote, rep.claims.size());
  if (rep.claims.empty()) {
    // Zero claims = honest nothing-to-ingest (vacuous accepted-all); the gold
    // gate counts facts_found=0 and the runner never fakes.
    return 0;
  }

  std::size_t accepted = 0, refused = 0;
  for (const auto& c : rep.claims) {
    std::string env;
    fleet::ingest::Payload p;
    p.text = fleet::runner::claimLine(c);
    // payload.sha law (memoryd_svc fuel branch, measured): sha12 = first 12
    // hex of SHA-256 over the exact text bytes -> per-envelope unique,
    // crash-retry idempotent (queue dedups by sha).
    p.sha = fleet::store::sha256_hex(p.text).substr(0, 12);
    p.session = ps.header.job;
    const fleet::Result r = fleet::ingest::buildFuel("extract", p, env);
    if (!r.ok()) {
      ++refused;
      continue;
    }
    if (a.dry_run) {
      ++accepted;
      continue;
    }
    std::string resp_body;
    const int status = postJson(a.host, a.port, token, "/ingest", env, resp_body);
    if (status < 0)
      return fail(fleet::job::className(fleet::job::ExitClass::kTransportDown), "queue hop down",
                  3);
    if (status >= 200 && status < 300 && resp_body.find("\"code\":\"OK\"") != std::string::npos) {
      ++accepted;
    } else {
      ++refused;
    }
  }
  if (refused != 0) {
    return fail(fleet::job::className(fleet::job::ExitClass::kInternalError),
                "store refused claims", 1);
  }
  return accepted == rep.claims.size() ? 0 : 1;
}
