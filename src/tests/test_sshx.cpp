// Tests for fleet::sshx (suite: sshx).
//
// Live cases need a real sshd and run ONLY when the environment variable
// FLEET_SSH_LIVE=1 is set; otherwise their bodies return early — a skip
// counts as a pass. Live facts on the NUC dev host: sshd on 127.0.0.1:22
// accepts user yonneh with the passphrase-less key /home/yonneh/.ssh/id_ai
// (no .pub file exists; sshx derives the public key from the private file).
#include "core/honesty.hpp"
#include "core/sshx.hpp"
#include "core/test.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace {

using fleet::Code;
using fleet::Result;
using fleet::sshx::Endpoint;
using fleet::sshx::Session;
using fleet::sshx::State;
using fleet::sshx::to_string;

bool live_enabled() {
  const char* v = std::getenv("FLEET_SSH_LIVE");
  return v != nullptr && std::string(v) == "1";
}

Endpoint live_endpoint() {
  Endpoint ep;
  ep.host = "127.0.0.1";
  ep.port = 22;
  ep.user = "yonneh";
  ep.key_path = "/home/yonneh/.ssh/id_ai";
  return ep;
}

// Failure messages carry the code + ssh-side text so ft_live.json stays
// diagnosable without rerunning under a debugger.
void expect_ok(const Result& r, const char* what) {
  if (!r.ok()) {
    throw fleet::AssertionFail(std::string(what) + ": expected OK, got " +
                               fleet::to_string(r.code) + " [" + r.message + "] detail=" +
                               r.detail);
  }
}

void expect_code(const Result& r, Code want, const char* what) {
  if (r.code != want) {
    throw fleet::AssertionFail(std::string(what) + ": expected " + fleet::to_string(want) +
                               ", got " + fleet::to_string(r.code) + " [" + r.message +
                               "] detail=" + r.detail);
  }
}

bool detail_has(const Result& r, const char* needle) {
  return r.detail.find(needle) != std::string::npos;
}

}  // namespace

FLEET_CASE(sshx, to_string_all_states) {
  const State all[] = {State::ready, State::auth_failed, State::refused, State::filtered,
                       State::down, State::error};
  const char* want[] = {"ready", "auth_failed", "refused", "filtered", "down", "error"};
  for (size_t i = 0; i < sizeof all / sizeof all[0]; ++i) {
    FLEET_CHECK_EQ(std::string(to_string(all[i])), want[i]);
  }
  // Out-of-range values must still yield a sane, non-empty name.
  FLEET_CHECK(std::string(to_string(static_cast<State>(42))).size() > 0);
}

FLEET_CASE(sshx, endpoint_defaults) {
  Endpoint ep;
  FLEET_CHECK_EQ(ep.port, 22);
  FLEET_CHECK(ep.host.empty());
  FLEET_CHECK(ep.user.empty());
  FLEET_CHECK(ep.key_path.empty());
}

FLEET_CASE(sshx, connect_bad_address) {
  Endpoint ep;
  ep.host = "no-such-host.invalid";
  ep.port = 22;
  ep.user = "nobody";
  ep.key_path = "/nonexistent/key";
  Session s;
  const Result r = s.connect(ep, 1000, 1000);
  expect_code(r, Code::HostUnreachable, "connect_bad_address");
  FLEET_CHECK(!r.message.empty());
  FLEET_CHECK(!r.hint.empty());
  const State st = s.state();
  FLEET_CHECK(st == State::down || st == State::error);
}

FLEET_CASE(sshx, live_exec_echo) {
  if (!live_enabled()) return;
  Session s;
  expect_ok(s.connect(live_endpoint(), 5000, 5000), "live_exec_echo connect");
  FLEET_CHECK(s.state() == State::ready);
  std::string out;
  expect_ok(s.exec("echo hi", 5000, out), "live_exec_echo exec");
  FLEET_CHECK_EQ(out, std::string("hi\n"));
}

FLEET_CASE(sshx, live_exec_exit_code) {
  if (!live_enabled()) return;
  Session s;
  expect_ok(s.connect(live_endpoint(), 5000, 5000), "live_exec_exit_code connect");
  std::string out;
  const Result r = s.exec("false", 5000, out);
  expect_code(r, Code::RemoteError, "live_exec_exit_code");
  FLEET_CHECK(detail_has(r, "exit"));
}

FLEET_CASE(sshx, live_exec_timeout) {
  if (!live_enabled()) return;
  Session s;
  expect_ok(s.connect(live_endpoint(), 5000, 5000), "live_exec_timeout connect");
  std::string out;
  const auto t0 = std::chrono::steady_clock::now();
  const Result r = s.exec("sleep 5", 1500, out);
  const long long elapsed_ms = static_cast<long long>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count());
  expect_code(r, Code::Timeout, "live_exec_timeout");
  FLEET_CHECK(elapsed_ms < 3000);  // hard pin: the deadline, not 3x it, bounds the case
  FLEET_CHECK(!r.hint.empty());
  // Honest Timeout paths only: a stalled single read ("read timeout") or the
  // aggregate deadline; either is an observed expiry, nothing else is honest.
  FLEET_CHECK(detail_has(r, "read timeout") || detail_has(r, "aggregate deadline"));
}

// X7 regression pin: the read loop must honor an AGGREGATE wall-clock
// deadline. The old code (per-call set_timeout only) keeps feeding a
// continuously-producing command and never returns Code::Timeout here.
FLEET_CASE(sshx, live_exec_aggregate_timeout) {
  if (!live_enabled()) return;
  Session s;
  expect_ok(s.connect(live_endpoint(), 5000, 5000), "live_exec_aggregate_timeout connect");
  std::string out;
  const auto t0 = std::chrono::steady_clock::now();
  // Fixture premise fix: /dev/zero | head was TOO FAST on the NUC (100 MB in
  // ~790 ms -> EOF -> Ok). This producer streams ~20 B/s forever: no EOF inside
  // any window, and the read loop has no output-byte cap, so no shortcut exit.
  const Result r = s.exec("while :; do echo x; sleep 0.05; done", 1200, out);
  const long long elapsed_ms = static_cast<long long>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
          .count());
  expect_code(r, Code::Timeout, "live_exec_aggregate_timeout");
  FLEET_CHECK(elapsed_ms < 3000);
  // Expected path is aggregate; either string is an observed expiry; the wall bound <3000 ms above is load-bearing.
  FLEET_CHECK(detail_has(r, "read timeout") || detail_has(r, "aggregate deadline"));
}

FLEET_CASE(sshx, live_auth_fail) {
  if (!live_enabled()) return;
  Endpoint ep = live_endpoint();
  ep.user = "nosuchuser123";
  Session s;
  const Result r = s.connect(ep, 5000, 5000);
  expect_code(r, Code::AuthFailed, "live_auth_fail");
  FLEET_CHECK(!r.message.empty());
  FLEET_CHECK(s.state() == State::auth_failed);
}

FLEET_CASE(sshx, live_refused) {
  if (!live_enabled()) return;
  Endpoint ep = live_endpoint();
  ep.port = 1;
  Session s;
  const Result r = s.connect(ep, 1500, 1500);
  expect_code(r, Code::HostUnreachable, "live_refused");
  FLEET_CHECK(detail_has(r, "refused"));
  FLEET_CHECK(s.state() == State::refused);
}

FLEET_CASE(sshx, live_filtered) {
  if (!live_enabled()) return;
  Endpoint ep;
  ep.host = "192.0.2.1";  // TEST-NET-1: unroutable; blackhole or ICMP-unreachable
  ep.port = 22;
  ep.user = "nobody";
  ep.key_path = "/nonexistent/key";
  Session s;
  const Result r = s.connect(ep, 1500, 1500);
  expect_code(r, Code::HostUnreachable, "live_filtered");
  const State st = s.state();
  FLEET_CHECK(st == State::filtered || st == State::down);
}

FLEET_CASE(sshx, live_sftp_roundtrip) {
  if (!live_enabled()) return;
  std::mt19937_64 rng(std::random_device{}());
  constexpr size_t n = 1024;
  std::string data(n, '\0');
  for (size_t i = 0; i < n; ++i) data[i] = static_cast<char>(rng() & 0xffU);

  const std::string src = fleet::tmp_dir() + "/sshx_in.bin";
  const std::string remote = fleet::tmp_dir() + "/sshx_test.bin";
  const std::string got = fleet::tmp_dir() + "/sshx_out.bin";
  {
    std::ofstream f(src, std::ios::binary | std::ios::trunc);
    FLEET_CHECK(f.good());
    f.write(data.data(), static_cast<std::streamsize>(n));
    FLEET_CHECK(f.good());
  }
  Session s;
  expect_ok(s.connect(live_endpoint(), 5000, 5000), "live_sftp_roundtrip connect");
  expect_ok(s.sftp_put(src, remote), "live_sftp_roundtrip put");
  expect_ok(s.sftp_get(remote, got), "live_sftp_roundtrip get");

  std::ifstream f(got, std::ios::binary);
  FLEET_CHECK(f.good());
  const std::string back((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(back.size(), n);
  FLEET_CHECK(back == data);

  std::remove(src.c_str());
  std::remove(remote.c_str());
  std::remove(got.c_str());
}
