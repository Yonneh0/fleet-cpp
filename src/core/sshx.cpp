// fleet::sshx — implementation. See sshx.hpp for the contract.
//
// Reminder of the two hard rules implemented here:
//   1. Raw TCP is proven (PLAN rule) BEFORE any SSH handshake; the state
//      ladder distinguishes refused / filtered / down from auth problems.
//   2. NO host-key verification anywhere (LAN trust model). No
//      libssh2_knownhosts_* API is called by design.
#include "core/sshx.hpp"
#include "core/compat/win_posix.hpp"

#if defined(_WIN32)
// Windows: win_posix.hpp carries the socket surface; the resolver is ws2tcpip's.
#include <ws2tcpip.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#else
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include <libssh2.h>
#include <libssh2_sftp.h> // sftp subsystem API is not in libssh2.h on 1.11

namespace fleet::sshx {
namespace {

std::once_flag g_libssh2_once;
int g_libssh2_init_rc = -1; // written once inside call_once, read after

// Human-readable text for the last libssh2 error on sess (never empty).
std::string ssh_error_text(LIBSSH2_SESSION* sess) {
  if (!sess)
    return "no libssh2 session";
  char* msg = nullptr;
  const int code = libssh2_session_last_error(sess, &msg, nullptr, 0);
  if (!msg)
    return "libssh2 error " + std::to_string(code);
  return std::string(msg);
}

// Honest mapping of a negative libssh2 rc to a Result code.
Code map_libssh2_rc(ssize_t rc) {
  if (rc == LIBSSH2_ERROR_TIMEOUT || rc == LIBSSH2_ERROR_SOCKET_TIMEOUT)
    return Code::Timeout;
  return Code::Internal;
}

// X10: the libssh2-documented non-blocking read pattern — poll the fd with the
// remaining budget, the same shape this file already uses for connect (the
// ::poll retry at tcp_connect). X9 SO_RCVTIMEO proven inert on the O_NONBLOCK
// fd born in tcp_connect (2 live measurements: 4812 ms and 4886 ms observed vs
// a 1500 ms armed timeout; libssh2's blocking-mode internal EAGAIN loop also
// ignored set_timeout) — that dead machinery is removed below. RAII: the ctor
// puts the shared session into non-blocking mode for the exec read loop; the
// dtor restores blocking mode on every exit because the other libssh2 call
// sites (sftp, later execs) share this session — non-negotiable.
class NonBlockingSession {
public:
  explicit NonBlockingSession(LIBSSH2_SESSION* s) : s_(s) { libssh2_session_set_blocking(s_, 0); }
  ~NonBlockingSession() { libssh2_session_set_blocking(s_, 1); }

private:
  LIBSSH2_SESSION* s_;
};

// Raw TCP proof for ONE address (PLAN rule, runs before any SSH code).
// Returns fd >= 0 on success. On failure returns -1 and writes the ladder
// rung into state_out/detail_out: refused "refused" | filtered "filtered" |
// down strerror | error strerror.
int tcp_connect(const addrinfo& ai, int connect_timeout_ms, State& state_out,
                std::string& detail_out) {
  const int fd = fleet::net::socket(ai.ai_family, ai.ai_socktype | O_NONBLOCK, ai.ai_protocol);
  if (fd < 0) {
    state_out = State::error;
    detail_out = std::string("socket: ") + std::strerror(errno);
    return -1;
  }
  int err = 0;
  if (fleet::net::connect(fd, ai.ai_addr, ai.ai_addrlen) != 0) {
    err = errno;
    if (err == EINPROGRESS) {
      struct pollfd pfd;
      pfd.fd = fd;
      pfd.events = POLLOUT;
      pfd.revents = 0;
      int pr = 0;
      do {
        pr = fleet::net::poll(&pfd, 1, connect_timeout_ms);
      } while (pr < 0 && errno == EINTR);
      if (pr == 0) { // no answer at all within the timeout
        fleet::net::close(fd);
        state_out = State::filtered;
        detail_out = "filtered";
        return -1;
      }
      if (pr < 0) {
        err = errno;
      } else {
        int so_err = 0;
        socklen_t so_len = sizeof so_err;
        if (fleet::net::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0)
          so_err = errno;
        err = so_err;
      }
    }
  }
  if (err == 0)
    return fd;
  fleet::net::close(fd);
  switch (err) {
  case ECONNREFUSED:
    state_out = State::refused;
    detail_out = "refused";
    break;
  case EHOSTUNREACH:
  case ENETUNREACH:
  case ENETDOWN:
    state_out = State::down;
    detail_out = std::strerror(err);
    break;
  default:
    state_out = State::error;
    detail_out = std::strerror(err);
    break;
  }
  return -1;
}

} // namespace

const char* to_string(State s) {
  switch (s) {
  case State::ready:
    return "ready";
  case State::auth_failed:
    return "auth_failed";
  case State::refused:
    return "refused";
  case State::filtered:
    return "filtered";
  case State::down:
    return "down";
  case State::error:
    return "error";
  }
  return "unknown";
}

struct Session::Impl {
  int fd = -1;
  LIBSSH2_SESSION* sess = nullptr;
  State state = State::down;
};

Session::Session() : impl_(new Impl) {}

Session::~Session() {
  close();
  delete impl_;
}

Session::Session(Session&& other) noexcept : impl_(other.impl_) { other.impl_ = nullptr; }

Session& Session::operator=(Session&& other) noexcept {
  if (this != &other) {
    close();
    delete impl_;
    impl_ = other.impl_;
    other.impl_ = nullptr;
  }
  return *this;
}

State Session::state() const { return impl_ ? impl_->state : State::down; }

void Session::close() {
  if (!impl_)
    return;
  if (impl_->sess) {
    // Best-effort polite disconnect; the peer's reply is not observed and is
    // not claimed anywhere (honesty contract).
    libssh2_session_disconnect(impl_->sess, "client closing");
    libssh2_session_free(impl_->sess);
    impl_->sess = nullptr;
  }
  if (impl_->fd >= 0) {
    fleet::net::close(impl_->fd);
    impl_->fd = -1;
  }
  impl_->state = State::down;
}

Result Session::connect(const Endpoint& ep, int connect_timeout_ms, int hand_timeout_ms) {
  close(); // idempotent; a reconnect starts from a clean slate
  if (!impl_)
    impl_ = new Impl; // only reachable after a move-from, which is UB to use anyway
  if (ep.host.empty() || ep.user.empty() || ep.key_path.empty() || ep.port <= 0 ||
      ep.port > 65535 || connect_timeout_ms <= 0 || hand_timeout_ms <= 0) {
    impl_->state = State::error;
    return Result::fail(Code::BadArgs,
                        "sshx connect: host, user, key_path and positive timeouts are required",
                        "supply a complete Endpoint");
  }

  addrinfo hints;
  std::memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  const std::string service = std::to_string(ep.port);
  addrinfo* res = nullptr;
  const int gai = ::getaddrinfo(ep.host.c_str(), service.c_str(), &hints, &res);
  if (gai != 0 || res == nullptr) {
    impl_->state = State::down;
    Result r = Result::fail(Code::HostUnreachable, "cannot resolve host " + ep.host,
                            "check the hostname and this machine's network configuration");
    r.detail = std::string("getaddrinfo: ") + ::gai_strerror(gai);
    return r;
  }

  // First address only: the ladder classification is per-attempt, and keeping
  // it single-address keeps the reported state exactly what was observed.
  State fail_state = State::error;
  std::string fail_detail;
  const int fd = tcp_connect(*res, connect_timeout_ms, fail_state, fail_detail);
  ::freeaddrinfo(res);
  if (fd < 0) {
    impl_->state = fail_state;
    const std::string msg = fail_state == State::filtered
                                ? std::string("port times out")
                                : "tcp connect to " + ep.host + ":" + service + " failed";
    Result r = Result::fail(Code::HostUnreachable, msg,
                            "check that the host is up and the port is open and not firewalled");
    r.detail = fail_detail;
    return r;
  }

  // libssh2's default blocking mode needs a blocking socket; we connected with
  // O_NONBLOCK, so clear it before handing the fd over.
  const int fl = fleet::net::fcntl(fd, F_GETFL, 0);
  if (fl >= 0)
    fleet::net::fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);

  std::call_once(g_libssh2_once, [] { g_libssh2_init_rc = libssh2_init(0); });
  if (g_libssh2_init_rc != 0) {
    fleet::net::close(fd);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "libssh2_init failed",
                            "the libssh2 runtime is broken; reinstall libssh2");
    r.detail = "libssh2_init rc " + std::to_string(g_libssh2_init_rc);
    return r;
  }

  LIBSSH2_SESSION* sess = libssh2_session_init();
  if (!sess) {
    fleet::net::close(fd);
    impl_->state = State::error;
    return Result::fail(Code::Internal, "libssh2_session_init failed",
                        "out of memory or libssh2 not initialized");
  }
  libssh2_session_set_timeout(sess, hand_timeout_ms);

  // NO host-key verification by design (LAN trust) — see sshx.hpp header.
  const int hrc = libssh2_session_handshake(sess, fd);
  if (hrc != 0) {
    const std::string text = ssh_error_text(sess);
    libssh2_session_free(sess);
    fleet::net::close(fd);
    impl_->state = State::error;
    Result r =
        Result::fail(map_libssh2_rc(hrc), "ssh handshake with " + ep.host + " failed: " + text,
                     "check that the peer is actually an SSH server on this port");
    r.detail = "handshake rc " + std::to_string(hrc);
    return r;
  }

  // Honesty preflight (X1-A): try to open the key LOCALLY before any auth
  // call. A key file that cannot be read here is a local fault: state stays
  // error (NOT auth_failed), the remote is never blamed, and no unobserved
  // result about the server is claimed.
  {
    std::ifstream key_probe(ep.key_path, std::ios::binary);
    if (!key_probe) {
      libssh2_session_free(sess);
      fleet::net::close(fd);
      impl_->state = State::error;
      return Result::fail(Code::BadArgs, "cannot read local key file",
                          "check the key path in board.toml on the control host");
    }
  }

  // Publickey auth from the private key file only: publickeyfile=nullptr makes
  // libssh2 derive the public key from the private key file, so a missing
  // .pub file is fine. Empty passphrase.
  const int arc = libssh2_userauth_publickey_fromfile_ex(sess, ep.user.c_str(),
                                                         static_cast<unsigned>(ep.user.size()),
                                                         nullptr, // derive pub from priv
                                                         ep.key_path.c_str(), "");
  if (arc != 0) {
    const std::string text = ssh_error_text(sess);
    libssh2_session_free(sess);
    fleet::net::close(fd);
    if (arc == LIBSSH2_ERROR_AUTHENTICATION_FAILED) {
      // The server rejected the identity: this is the only cause for which
      // auth_failed/Code::AuthFailed is honest.
      impl_->state = State::auth_failed;
      Result r = Result::fail(Code::AuthFailed,
                              "publickey auth as " + ep.user + "@" + ep.host + " failed: " + text,
                              "verify the key file exists, is a valid private key, and its public "
                              "half is in the remote user's authorized_keys");
      r.detail = "userauth rc " + std::to_string(arc);
      return r;
    }
    if (arc == LIBSSH2_ERROR_TIMEOUT || arc == LIBSSH2_ERROR_SOCKET_TIMEOUT) {
      // Auth stalled inside the server's reply: observed locally, never an
      // identity rejection; do not blame the remote authorized_keys.
      impl_->state = State::error;
      Result r = Result::fail(Code::Timeout, "auth timed out",
                              "server accepted TCP but stalled during auth");
      r.detail = "userauth rc " + std::to_string(arc);
      return r;
    }
    impl_->state = State::error;
    Result r =
        Result::fail(Code::Internal, "userauth call failed without a server verdict: " + text,
                     "not an identity rejection; reconnect and retry, or check the key locally");
    r.detail = "userauth rc " + std::to_string(arc);
    return r;
  }

  impl_->sess = sess;
  impl_->fd = fd;
  impl_->state = State::ready;
  return Result::success();
}

Result Session::exec(std::string_view cmd, int timeout_ms, std::string& stdout_out) {
  stdout_out.clear();
  if (!impl_ || impl_->state != State::ready || !impl_->sess) {
    return Result::fail(Code::SessionGone, "exec requires a ready session",
                        "call connect() and retry");
  }
  if (cmd.empty() || timeout_ms <= 0) {
    return Result::fail(Code::BadArgs, "exec requires a non-empty command and a positive timeout",
                        "pass a command string and timeout_ms > 0");
  }
  const std::string cmd_str(cmd); // NUL-terminated copy for the C API
  libssh2_session_set_timeout(impl_->sess, timeout_ms);
  // LIVE arm, kept: the session is still blocking here, so this timeout bounds
  // the channel_open_session/exec calls below. The read loop is bounded by the
  // aggregate deadline + X10 poll, not by any socket timeout (X9 inert — see
  // the X10 class note and the read-loop comment).

  LIBSSH2_CHANNEL* ch = libssh2_channel_open_session(impl_->sess);
  if (!ch) {
    const std::string text = ssh_error_text(impl_->sess);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot open ssh channel: " + text,
                            "reconnect before issuing more commands");
    r.detail = "channel_open_session failed";
    return r;
  }
  if (libssh2_channel_exec(ch, cmd_str.c_str()) != 0) {
    const std::string text = ssh_error_text(impl_->sess);
    libssh2_channel_free(ch);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot exec remote command: " + text,
                            "check the remote shell and retry");
    r.detail = "channel_exec failed";
    return r;
  }

  // Read ALL stdout to EOF; partial output already appended is kept and
  // reported honestly on every error path.
  // X7 (ruled): the aggregate wall-clock deadline (start + timeout_ms) bounds
  // the read loop itself — a continuously-producing command cannot overrun.
  // X9 SO_RCVTIMEO was proven inert on this module's socket fd — 2 live
  // measurements: stalls ran 4812 ms / 4886 ms against a 1500 ms armed
  // timeout; the fd is born O_NONBLOCK in tcp_connect, recv returns EAGAIN
  // immediately, and SO_RCVTIMEO never fires. X10 replaces the re-arming
  // machinery with the non-blocking pattern already used for connect: the
  // session runs non-blocking (RAII below; its dtor restores blocking on
  // EVERY return path), a stalled channel_read returns EAGAIN, and poll
  // waits on the fd with the remaining budget — chunked to <=1000 ms so
  // the top-of-loop deadline check re-asserts even on a half-alive socket.
  NonBlockingSession non_blocking(impl_->sess);
  // Constructed after channel_exec succeeded: scope = rest of exec(), so the
  // dtor runs on the deadline, read-timeout, read-error, exit-status and Ok
  // returns alike.
  char buf[16384];
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  int reads = 0;
  for (;;) {
    const long long rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now())
                                 .count();
    if (rem_ms <= 0) {
      libssh2_channel_close(ch);
      libssh2_channel_free(ch);
      impl_->state = State::error;
      Result r = Result::fail(Code::Timeout,
                              "command did not finish within " + std::to_string(timeout_ms) + " ms",
                              "command may still be running remotely");
      r.detail = "aggregate deadline exceeded after " + std::to_string(reads) + " reads";
      return r;
    }
    // rem_ms > 0 is proven above; the poll below is capped at 1000 ms, so its
    // timeout argument always fits int.
    const ssize_t n = libssh2_channel_read(ch, buf, sizeof buf);
    if (n > 0) {
      stdout_out.append(buf, static_cast<size_t>(n));
      ++reads;
      continue;
    }
    if (n == 0)
      break; // EOF: the whole of stdout was observed
    if (n == LIBSSH2_ERROR_EAGAIN) {
      // X10: the documented non-blocking wait. Ask libssh2 which direction the
      // channel is blocked in, then poll the socket with the remaining budget;
      // any poll success, poll timeout, or EINTR interrupt is retried through
      // the loop (the top-of-loop deadline check bounds it). Simplification,
      // disclosed: POLLOUT is OR-ed in when a send direction is flagged; a
      // send-only case keeps POLLIN in the mask too — a needlessly-satisfied
      // POLLIN just re-enters the bounded read, it cannot overrun rem_ms.
      const unsigned dirs = libssh2_session_block_directions(impl_->sess);
      short ev = POLLIN;
      if (dirs & LIBSSH2_SESSION_BLOCK_OUTBOUND)
        ev |= POLLOUT;
      const long long poll_ms = (rem_ms > 1000) ? 1000 : rem_ms;
      struct pollfd pfd;
      pfd.fd = impl_->fd; // state == ready implies impl_->fd >= 0 (set at connect)
      pfd.events = ev;
      pfd.revents = 0;
      const int pr = fleet::net::poll(&pfd, 1, static_cast<int>(poll_ms));
      if (pr > 0)
        continue; // socket ready: retry the read
      if (pr == 0)
        continue; // chunk elapsed: the top-of-loop deadline check fires
      if (errno == EINTR)
        continue; // interrupted: retry, as tcp_connect's poll does
      // pr < 0 with a real errno: fall through to the read-error result below.
    }
    const std::string text = ssh_error_text(impl_->sess);
    // Defensive only: with the session non-blocking, a stalled read surfaces
    // as the EAGAIN handled above, so LIBSSH2_ERROR_TIMEOUT / SOCKET_TIMEOUT
    // can no longer arrive from a socket stall; the branch is kept intact for
    // safety. A poll-error fall-through (n == LIBSSH2_ERROR_EAGAIN) is NOT
    // timed_out here and takes the SessionGone path below, per design.
    const bool timed_out = (n == LIBSSH2_ERROR_TIMEOUT || n == LIBSSH2_ERROR_SOCKET_TIMEOUT);
    libssh2_channel_close(ch);
    libssh2_channel_free(ch);
    // Ruling 2026-12-01: a timed-out read may leave the stream stalled; predictable reconnect beats
    // reusing an unknown-state session.
    impl_->state = State::error;
    if (timed_out) {
      Result r = Result::fail(Code::Timeout,
                              "command did not finish within " + std::to_string(timeout_ms) + " ms",
                              "command may still be running remotely");
      r.detail = "read timeout: " + text;
      return r;
    }
    Result r = Result::fail(Code::SessionGone, "failed reading command output: " + text,
                            "reconnect before issuing more commands");
    r.detail = "channel_read rc " + std::to_string(n);
    return r;
  }

  const int exit_status = libssh2_channel_get_exit_status(ch);
  libssh2_channel_close(ch);
  libssh2_channel_free(ch);
  if (exit_status < 0) {
    impl_->state = State::error;
    Result r = Result::fail(Code::SessionGone, "exit status never observed",
                            "treat the command outcome as unknown; reconnect and re-run if safe");
    r.detail = "exit status unavailable";
    return r;
  }
  if (exit_status != 0) {
    // The command failed; the session itself is still healthy and stays ready.
    Result r = Result::fail(Code::RemoteError, "remote command exited nonzero",
                            "inspect detail and captured stdout for the cause");
    r.detail = "exit " + std::to_string(exit_status);
    return r;
  }
  return Result::success();
}

Result Session::sftp_put(const std::string& local, const std::string& remote, int timeout_ms) {
  if (!impl_ || impl_->state != State::ready || !impl_->sess) {
    return Result::fail(Code::SessionGone, "sftp_put requires a ready session",
                        "call connect() and retry");
  }
  if (local.empty() || remote.empty() || timeout_ms <= 0) {
    return Result::fail(Code::BadArgs,
                        "sftp_put requires local and remote paths and a positive timeout",
                        "pass both paths and timeout_ms > 0");
  }
  libssh2_session_set_timeout(impl_->sess, 10000); // bring-up floor; the transfer
                                                   // loop below carries the caller's deadline
  std::ifstream in(local, std::ios::binary);
  if (!in) {
    return Result::fail(Code::BadArgs, "cannot open local file " + local,
                        "check that the file exists and is readable");
  }
  LIBSSH2_SFTP* sftp = libssh2_sftp_init(impl_->sess);
  if (!sftp) {
    const std::string text = ssh_error_text(impl_->sess);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot start sftp subsystem: " + text,
                            "check that sshd allows the sftp subsystem");
    r.detail = "sftp_init failed";
    return r;
  }
  LIBSSH2_SFTP_HANDLE* h = libssh2_sftp_open(
      sftp, remote.c_str(), LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC,
      LIBSSH2_SFTP_S_IRUSR | LIBSSH2_SFTP_S_IWUSR | LIBSSH2_SFTP_S_IRGRP | LIBSSH2_SFTP_S_IROTH);
  if (!h) {
    const std::string text = ssh_error_text(impl_->sess);
    const unsigned long sftp_err = libssh2_sftp_last_error(sftp);
    libssh2_sftp_shutdown(sftp);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot open remote file " + remote + ": " + text,
                            "check remote directory permissions and disk state");
    r.detail = "sftp_open WRONLY|CREAT|TRUNC failed, sftp_err " + std::to_string(sftp_err);
    return r;
  }

  // X7 sibling: the transfer honors an aggregate wall-clock deadline (exec's
  // shape): the session runs non-blocking for the copy (the RAII dtor restores
  // blocking on every return path), a stalled write returns EAGAIN and poll
  // waits with the remaining budget chunked to <=1000 ms, and the top-of-loop
  // check re-asserts the deadline. The Timeout Result names the bytes moved.
  // A half-transferred file is a half-trusted file: the deadline path parks the
  // session in error state (the 2026-12-01 ruling on stalled streams).
  Result result = Result::success();
  std::vector<char> buf(65536);
  NonBlockingSession non_blocking(impl_->sess);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  uint64_t transferred = 0;
  bool deadline_hit = false;
  while (result.ok() && !deadline_hit) {
    const long long rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now())
                                 .count();
    if (rem_ms <= 0) {
      deadline_hit = true;
      break;
    }
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const std::streamsize got = in.gcount();
    if (got <= 0) {
      if (in.bad()) {
        result = Result::fail(Code::Internal, "cannot read local file " + local,
                              "check disk state and retry");
        result.detail = "ifstream read failed";
      }
      break; // clean EOF
    }
    std::streamsize off = 0;
    while (off < got) {
      const ssize_t w = libssh2_sftp_write(h, buf.data() + off, static_cast<size_t>(got - off));
      if (w == LIBSSH2_ERROR_EAGAIN) {
        const long long rem2 = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   deadline - std::chrono::steady_clock::now())
                                   .count();
        if (rem2 <= 0) {
          deadline_hit = true;
          break;
        }
        const unsigned dirs = libssh2_session_block_directions(impl_->sess);
        short ev = POLLOUT; // a write stalls on the outbound side
        if (!(dirs & LIBSSH2_SESSION_BLOCK_OUTBOUND))
          ev |= POLLIN; // defensive: wait on both if the direction flag is absent
        const long long poll_ms = (rem2 > 1000) ? 1000 : rem2;
        struct pollfd pfd;
        pfd.fd = impl_->fd;
        pfd.events = ev;
        pfd.revents = 0;
        const int pr = fleet::net::poll(&pfd, 1, static_cast<int>(poll_ms));
        if (pr > 0 || pr == 0)
          continue; // ready, or chunk elapsed: re-enter; deadline re-checked above
        if (errno == EINTR)
          continue;
        const std::string text = ssh_error_text(impl_->sess);
        result = Result::fail(Code::SessionGone, "sftp write wait failed: " + text,
                              "reconnect before issuing more commands");
        result.detail = "poll rc " + std::to_string(pr) + ", errno " + std::to_string(errno);
        break;
      }
      if (w < 0) {
        const std::string text = ssh_error_text(impl_->sess);
        const unsigned long sftp_err = libssh2_sftp_last_error(sftp);
        result = Result::fail(map_libssh2_rc(w), "sftp write failed: " + text,
                              "reconnect and re-upload; the remote file is TRUNCated on retry");
        result.detail =
            "sftp_write rc " + std::to_string(w) + ", sftp_err " + std::to_string(sftp_err);
        break;
      }
      if (w == 0) {
        result = Result::fail(Code::Internal, "sftp write stalled (zero-byte write)",
                              "reconnect and re-upload");
        result.detail = "sftp_write returned 0";
        break;
      }
      off += w;
      transferred += static_cast<uint64_t>(w);
    }
  }
  libssh2_sftp_close(h);
  libssh2_sftp_shutdown(sftp);
  if (deadline_hit) {
    impl_->state = State::error;
    Result r = Result::fail(Code::Timeout,
                            "sftp_put did not finish within " + std::to_string(timeout_ms) + " ms",
                            "the remote file is partial; reconnect and re-upload");
    r.detail =
        "aggregate deadline exceeded after " + std::to_string(transferred) + " bytes written";
    return r;
  }
  if (!result.ok())
    impl_->state = State::error;
  return result;
}

Result Session::sftp_get(const std::string& remote, const std::string& local, int timeout_ms) {
  if (!impl_ || impl_->state != State::ready || !impl_->sess) {
    return Result::fail(Code::SessionGone, "sftp_get requires a ready session",
                        "call connect() and retry");
  }
  if (local.empty() || remote.empty() || timeout_ms <= 0) {
    return Result::fail(Code::BadArgs,
                        "sftp_get requires remote and local paths and a positive timeout",
                        "pass both paths and timeout_ms > 0");
  }
  libssh2_session_set_timeout(impl_->sess, 10000); // bring-up floor; the transfer
                                                   // loop below carries the caller's deadline
  LIBSSH2_SFTP* sftp = libssh2_sftp_init(impl_->sess);
  if (!sftp) {
    const std::string text = ssh_error_text(impl_->sess);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot start sftp subsystem: " + text,
                            "check that sshd allows the sftp subsystem");
    r.detail = "sftp_init failed";
    return r;
  }
  LIBSSH2_SFTP_HANDLE* h = libssh2_sftp_open(sftp, remote.c_str(), LIBSSH2_FXF_READ, 0);
  if (!h) {
    const std::string text = ssh_error_text(impl_->sess);
    const unsigned long sftp_err = libssh2_sftp_last_error(sftp);
    libssh2_sftp_shutdown(sftp);
    impl_->state = State::error;
    Result r = Result::fail(Code::Internal, "cannot open remote file " + remote + ": " + text,
                            "check that the remote file exists and is readable");
    r.detail = "sftp_open RDONLY failed, sftp_err " + std::to_string(sftp_err);
    return r;
  }
  std::ofstream out(local, std::ios::binary | std::ios::trunc);
  if (!out) {
    libssh2_sftp_close(h);
    libssh2_sftp_shutdown(sftp);
    return Result::fail(Code::BadArgs, "cannot create local file " + local,
                        "check that the directory exists and is writable");
  }

  // X7 sibling, get side: same aggregate-deadline shape as the put above and
  // as exec(); the Timeout Result names the bytes read into the local file.
  Result result = Result::success();
  std::vector<char> buf(65536);
  NonBlockingSession non_blocking(impl_->sess);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  uint64_t transferred = 0;
  bool deadline_hit = false;
  while (result.ok() && !deadline_hit) {
    const long long rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now())
                                 .count();
    if (rem_ms <= 0) {
      deadline_hit = true;
      break;
    }
    const ssize_t n = libssh2_sftp_read(h, buf.data(), buf.size());
    if (n == 0)
      break; // clean EOF: whole remote file observed
    if (n == LIBSSH2_ERROR_EAGAIN) {
      const long long rem2 = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now())
                                 .count();
      if (rem2 <= 0) {
        deadline_hit = true;
        break;
      }
      const unsigned dirs = libssh2_session_block_directions(impl_->sess);
      short ev = POLLIN; // a read stalls on the inbound side
      if (!(dirs & LIBSSH2_SESSION_BLOCK_INBOUND))
        ev |= POLLOUT; // defensive: wait on both if the direction flag is absent
      const long long poll_ms = (rem2 > 1000) ? 1000 : rem2;
      struct pollfd pfd;
      pfd.fd = impl_->fd;
      pfd.events = ev;
      pfd.revents = 0;
      const int pr = fleet::net::poll(&pfd, 1, static_cast<int>(poll_ms));
      if (pr > 0 || pr == 0)
        continue; // ready, or chunk elapsed: re-enter; deadline re-checked above
      if (errno == EINTR)
        continue;
      const std::string text = ssh_error_text(impl_->sess);
      result = Result::fail(Code::SessionGone, "sftp read wait failed: " + text,
                            "reconnect before issuing more commands");
      result.detail = "poll rc " + std::to_string(pr) + ", errno " + std::to_string(errno);
      break;
    }
    if (n < 0) {
      const std::string text = ssh_error_text(impl_->sess);
      const unsigned long sftp_err = libssh2_sftp_last_error(sftp);
      result = Result::fail(map_libssh2_rc(n), "sftp read failed: " + text,
                            "reconnect and re-download; the local file is incomplete");
      result.detail =
          "sftp_read rc " + std::to_string(n) + ", sftp_err " + std::to_string(sftp_err);
      break;
    }
    out.write(buf.data(), n);
    if (!out.good()) {
      result = Result::fail(Code::Internal, "cannot write local file " + local,
                            "check disk space and retry");
      result.detail = "ofstream write failed";
      break;
    }
    transferred += static_cast<uint64_t>(n);
  }
  out.close();
  libssh2_sftp_close(h);
  libssh2_sftp_shutdown(sftp);
  if (deadline_hit) {
    impl_->state = State::error;
    Result r = Result::fail(Code::Timeout,
                            "sftp_get did not finish within " + std::to_string(timeout_ms) + " ms",
                            "the local file is partial; reconnect and re-download");
    r.detail = "aggregate deadline exceeded after " + std::to_string(transferred) + " bytes read";
    return r;
  }
  if (!result.ok())
    impl_->state = State::error;
  return result;
}

// ---- deadline law: name resolution is unbounded (B6b, 2026-12-11) ------------
// connect() validates connect_timeout_ms / hand_timeout_ms above, but the
// getaddrinfo() resolve that follows has no portable POSIX timeout: it can block
// for the resolver's own duration before those budgets are ever consulted. They
// bound the TCP connect and the SSH handshake AFTER resolution, not the resolution
// itself. No resolver timeout is invented here and none is claimed; the honest
// contract is that an unresolvable or slow host can outlast connect_timeout_ms,
// and the connect/handshake budgets begin to bite only once resolution returns.
// (The same law guards exchange() in src/core/http_client.cpp.)

} // namespace fleet::sshx
