#pragma once
// fleet::sshx — SSH executor.
//
// Contract (PLAN): raw TCP is PROVEN before any SSH handshake. connect()
// walks a state ladder (resolved → refused/filtered/down → handshake → auth
// → ready) and reports exactly what was observed; no unobserved result is
// ever claimed. Every failure ships message + hint (honesty.hpp).
//
// TRUST MODEL — NO HOST-KEY VERIFICATION: this module deliberately does NOT
// verify server host keys (no libssh2_knownhosts_* calls anywhere). It is for
// a managed LAN where peers are trusted by network position. Do not use across
// untrusted networks.
#include <string>
#include <string_view>

#include "core/honesty.hpp"

namespace fleet::sshx {

enum class State { ready, auth_failed, refused, filtered, down, error };

// Never returns nullptr; unknown values map to "unknown".
const char* to_string(State s);

struct Endpoint {
  std::string host;
  int port = 22;
  std::string user;
  std::string key_path;
};

// Move-only SSH session. The destructor closes; close() is idempotent.
//
// THREAD CONTRACT — Session is NOT thread-safe. At any instant exactly ONE
// owner thread may touch a given Session (fleet-control: only the collector
// thread ever touches sessions). No concurrent calls on one Session, and a
// Session must never be shared across threads; there is no internal
// synchronization, so a second thread touching one Session is a plain data
// race (UB) — nothing here detects or diagnoses it.
class Session {
public:
  Session();
  ~Session();
  Session(Session&& other) noexcept;
  Session& operator=(Session&& other) noexcept;
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // Raw TCP first (connect_timeout_ms), then libssh2 handshake + publickey
  // auth (hand_timeout_ms). On failure, state() reflects the ladder rung that
  // failed: refused | filtered | down | auth_failed | error.
  Result connect(const Endpoint& ep, int connect_timeout_ms, int hand_timeout_ms);

  // Runs cmd, captures ALL stdout to EOF into stdout_out.
  // timeout_ms covers channel open/exec/read: expiry → Code::Timeout (the
  // command may still be running remotely — that is what the hint says).
  // Nonzero exit → Code::RemoteError with detail "exit N" (session stays
  // ready). stdout_out is cleared on entry.
  Result exec(std::string_view cmd, int timeout_ms, std::string& stdout_out);

  // sftp upload/download. The remote file is opened WRONLY|CREAT|TRUNC mode
  // 0644 for put, RDONLY for get; 64 KiB chunks; sftp and channel handles are
  // freed on every path. timeout_ms is the transfer's aggregate wall-clock
  // deadline (exec's shape): expiry → Code::Timeout naming the bytes moved so
  // far, and the session goes to error state — a half-transferred file is a
  // half-trusted file, so reconnect beats reuse.
  Result sftp_put(const std::string& local, const std::string& remote, int timeout_ms);
  Result sftp_get(const std::string& remote, const std::string& local, int timeout_ms);

  State state() const;
  void close();

private:
  struct Impl; // hides socket/libssh2 types from users; defined in sshx.cpp
  Impl* impl_ = nullptr;
};

} // namespace fleet::sshx
