// win_posix.hpp - the X1 (Windows) compatibility layer for the fleet stack.
//
// Design rule: NO preprocessor macros over shared names. An earlier revision of this
// file macro'd send/recv/close/connect/setsockopt, and it silently corrupted the
// compiler's own headers (MSVC's <fstream>/<locale> call write(), and sshx.hpp declares
// a member named connect). The product therefore calls these through fleet::net, and the
// Linux branch is a plain inline forward - same behavior, no macro anywhere.
//
// Why wrappers are needed at all (three things that compile but are WRONG on Windows):
//   1. WSA error codes (WSAEWOULDBLOCK=10035 ...) are not errno values; the product's
//      retry loops branch on EAGAIN/EINTR/ECONNRESET, so last-error must be translated.
//   2. SO_RCVTIMEO/SO_SNDTIMEO want DWORD milliseconds, not struct timeval; passing a
//      timeval reads tv_sec as milliseconds - silently 1000x too short.
//   3. close() on a SOCKET must be closesocket(); on a CRT fd it must be _close().
//      Dispatch uses a registry of fds returned by fleet::net::{socket,accept}, with a
//      getsockopt(SO_TYPE) probe for sockets that came from elsewhere.
// poll() is built on select(), whose socket semantics are fully defined on Windows;
// WSAPoll is deliberately not used.
#pragma once
#ifndef FLEET_COMPAT_WIN_POSIX_HPP_
#define FLEET_COMPAT_WIN_POSIX_HPP_

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)

// The MSVC CRT has no ssize_t unless basetsd.h got pulled first, which it has not here.
// Take the SDK's own guard so exactly one definition wins on every include order.
#ifndef _SSIZE_T_DEFINED
using ssize_t = long long; // x64: matches SSIZE_T
#define _SSIZE_T_DEFINED
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
// Newer UCRT hides the unqualified `stat`/`struct stat` behind this opt-in; auth.cpp
// uses the POSIX spelling, so the port asks for it explicitly.
#ifndef _USE_STD_STAT
#define _USE_STD_STAT 1
#endif
#include <aclapi.h>
#include <direct.h>
#include <fcntl.h> // the real CRT one: _open, _O_RDWR/_O_CREAT/_O_EXCL, _fchmod
#include <io.h>
#include <sddl.h> // ConvertSidToStringSidA, for naming the exposure in the refusal
#include <sys/stat.h>
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGINT
#define SIGINT 2
#endif
#ifndef SIGTERM
#define SIGTERM 15
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0x0800
#endif
#define F_GETFL 1
#define F_SETFL 2
#ifndef POLLIN
#define POLLIN 0x0001
#endif
#ifndef POLLPRI
#define POLLPRI 0x0002
#endif
#ifndef POLLOUT
#define POLLOUT 0x0004
#endif
#ifndef POLLERR
#define POLLERR 0x0008
#endif
#ifndef POLLHUP
#define POLLHUP 0x0010
#endif
#ifndef POLLNVAL
#define POLLNVAL 0x0020
#endif

namespace fleet {
namespace win {

inline int wsa_to_errno(int w) {
  switch (w) {
  case 0:
    return 0;
  case WSAEINTR:
    return EINTR;
  case WSAEWOULDBLOCK:
    return EAGAIN;
  case WSAECONNRESET:
    return ECONNRESET;
  case WSAECONNABORTED:
    return ECONNABORTED;
  case WSAECONNREFUSED:
    return ECONNREFUSED;
  case WSAETIMEDOUT:
    return ETIMEDOUT;
  case WSAEINPROGRESS:
    return EINPROGRESS;
  case WSAEALREADY:
    return EALREADY;
  case WSAEINVAL:
    return EINVAL;
  case WSAENOTSOCK:
    return ENOTSOCK;
  case WSAEMFILE:
    return EMFILE;
  case WSAENOBUFS:
    return ENOBUFS;
  case WSAEADDRINUSE:
    return EADDRINUSE;
  case WSAEACCES:
    return EACCES;
  default:
    return EIO;
  }
}
inline void note_wsa() { errno = wsa_to_errno(WSAGetLastError()); }

inline std::mutex& mu() {
  static std::mutex m;
  return m;
}
inline std::unordered_set<int>& sockets() {
  static std::unordered_set<int> s;
  return s;
}
inline std::unordered_set<int>& nonblocks() {
  static std::unordered_set<int> s;
  return s;
}
inline void track(int fd) {
  std::lock_guard<std::mutex> lk(mu());
  sockets().insert(fd);
}
inline void untrack(int fd) {
  std::lock_guard<std::mutex> lk(mu());
  sockets().erase(fd);
  nonblocks().erase(fd);
}
inline bool is_tracked_socket(int fd) {
  std::lock_guard<std::mutex> lk(mu());
  return sockets().count(fd) != 0;
}
inline bool is_nonblock(int fd) {
  std::lock_guard<std::mutex> lk(mu());
  return nonblocks().count(fd) != 0;
}
inline void set_nonblock_tracked(int fd, bool on) {
  std::lock_guard<std::mutex> lk(mu());
  if (on)
    nonblocks().insert(fd);
  else
    nonblocks().erase(fd);
}
// A handle that is not a socket answers WSAENOTSOCK, so this is a safe discriminator
// for fds that entered without going through fleet::net::socket/accept.
inline bool looks_like_socket(int fd) {
  int t = 0;
  int len = static_cast<int>(sizeof t);
  if (::getsockopt(static_cast<SOCKET>(fd), SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&t),
                   &len) == 0)
    return true;
  return WSAGetLastError() != WSAENOTSOCK;
}

struct WinsockInit {
  WinsockInit() {
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
  }
  ~WinsockInit() { WSACleanup(); }
};
inline const WinsockInit g_init{};

} // namespace win

namespace net {

// Guaranteed-on initialization, called from the socket entry points. The namespace-scope
// `inline const WinsockInit g_init{}` above cannot be trusted for this: nothing odr-uses
// it, so whether its dynamic initializer runs before another TU calls socket() is not a
// guarantee I can rely on - and the symptom is exactly what a lost initializer looks like
// (the http_client suite failing at socket() on a box where the servers work fine).
// A function-local static is initialized on first control flow through it, thread-safe
// since C++11, and cannot be optimized away.
inline void wsa_ensure() {
  static const struct WsaOnce {
    WSADATA d;
    WsaOnce() { WSAStartup(MAKEWORD(2, 2), &d); }
  } once{};
}

inline int socket(int domain, int type, int protocol) {
  wsa_ensure();
  const bool nb = (type & O_NONBLOCK) != 0;
  SOCKET s = ::socket(domain, type & ~O_NONBLOCK, protocol);
  if (s == INVALID_SOCKET) {
    win::note_wsa();
    return -1;
  }
  const int fd = static_cast<int>(s);
  win::track(fd);
  if (nb) {
    u_long v = 1;
    ::ioctlsocket(s, FIONBIO, &v);
    win::set_nonblock_tracked(fd, true);
  }
  return fd;
}

inline int accept(int fd, struct sockaddr* addr, socklen_t* len) {
  SOCKET s = ::accept(static_cast<SOCKET>(fd), addr, len);
  if (s == INVALID_SOCKET) {
    win::note_wsa();
    return -1;
  }
  const int out = static_cast<int>(s);
  win::track(out);
  if (win::is_nonblock(fd)) {
    u_long v = 1;
    ::ioctlsocket(s, FIONBIO, &v);
    win::set_nonblock_tracked(out, true);
  }
  return out;
}

inline int connect(int fd, const struct sockaddr* addr, socklen_t len) {
  const int r = ::connect(static_cast<SOCKET>(fd), addr, static_cast<int>(len));
  if (r == SOCKET_ERROR) {
    const int wsa = ::WSAGetLastError();
    // The POSIX contract: a non-blocking connect reports "in progress" as EINPROGRESS.
    // Winsock reports it as WSAEWOULDBLOCK instead, and callers in this tree test
    // `errno == EINPROGRESS` - so translating WSAEWOULDBLOCK only here (not globally,
    // where it legitimately means "try again later" on a read) is what makes the
    // non-blocking connect path work. Without it every connect in the stack dies on
    // the first branch: measured as control-server's memory hop returning
    // `connect 127.0.0.1:9121: Resource temporarily unavailable` against a memoryd
    // that answers GET /status 200, and as the 11 httpclient cases failing in <1 ms.
    if (wsa == WSAEWOULDBLOCK) {
      errno = EINPROGRESS;
    } else {
      errno = win::wsa_to_errno(wsa);
    }
  }
  return r;
}

inline ssize_t send(int fd, const void* buf, size_t n, int flags) {
  const int r =
      ::send(static_cast<SOCKET>(fd), static_cast<const char*>(buf), static_cast<int>(n), flags);
  if (r == SOCKET_ERROR) {
    win::note_wsa();
    return -1;
  }
  return r;
}

inline ssize_t recv(int fd, void* buf, size_t n, int flags) {
  const int r =
      ::recv(static_cast<SOCKET>(fd), static_cast<char*>(buf), static_cast<int>(n), flags);
  if (r == SOCKET_ERROR) {
    win::note_wsa();
    return -1;
  }
  return r;
}

inline int shutdown(int fd, int how) {
  const int r = ::shutdown(static_cast<SOCKET>(fd), how);
  if (r == SOCKET_ERROR)
    win::note_wsa();
  return r;
}

inline int close(int fd) {
  if (win::is_tracked_socket(fd) || win::looks_like_socket(fd)) {
    win::untrack(fd);
    if (::closesocket(static_cast<SOCKET>(fd)) == SOCKET_ERROR) {
      win::note_wsa();
      return -1;
    }
    return 0;
  }
  return ::_close(fd);
}

// fd read/write for the few sites that use the POSIX surface (fd 2 logging in the
// runner, the pusher's own socket I/O). Never for STL streams - those keep .read/.write.
inline ssize_t read_fd(int fd, void* buf, size_t n) {
  if (win::is_tracked_socket(fd) || win::looks_like_socket(fd))
    return recv(fd, buf, n, 0);
  return ::_read(fd, buf, static_cast<unsigned>(n > 0x7fff0000 ? 0x7fff0000 : n));
}
inline ssize_t write_fd(int fd, const void* buf, size_t n) {
  if (win::is_tracked_socket(fd) || win::looks_like_socket(fd))
    return send(fd, buf, n, 0);
  return ::_write(fd, buf, static_cast<unsigned>(n > 0x7fff0000 ? 0x7fff0000 : n));
}

// Accepts the POSIX struct timeval for the two timeout options and hands Windows the
// DWORD milliseconds it wants, keeping the product's 1 ms floor. Value is void* like
// POSIX, because callers pass int, timeval, and linger - not char.
inline int setsockopt(int fd, int level, int opt, const void* val, socklen_t len) {
  const char* p = static_cast<const char*>(val);
  if ((opt == SO_RCVTIMEO || opt == SO_SNDTIMEO) &&
      len == static_cast<socklen_t>(sizeof(struct timeval))) {
    // `struct timeval` spelled with the tag for clarity; struct timeval is the elaborated type
    // specifier and always names the type -- the bare tag also works in C++ once declared, so this
    // is style, not a fix.
    const struct timeval* tv = static_cast<const struct timeval*>(val);
    DWORD ms = static_cast<DWORD>(tv->tv_sec) * 1000u + static_cast<DWORD>(tv->tv_usec / 1000);
    if (ms < 1)
      ms = 1;
    if (::setsockopt(static_cast<SOCKET>(fd), level, opt, reinterpret_cast<const char*>(&ms),
                     static_cast<int>(sizeof ms)) == SOCKET_ERROR) {
      win::note_wsa();
      return -1;
    }
    return 0;
  }
  if (::setsockopt(static_cast<SOCKET>(fd), level, opt, p, static_cast<int>(len)) == SOCKET_ERROR) {
    win::note_wsa();
    return -1;
  }
  return 0;
}

// POSIX getsockopt takes void*; winsock takes char*. Callers pass int* for SO_ERROR
// after a non-blocking connect, which is the whole point of the call.
inline int getsockopt(int fd, int level, int opt, void* val, socklen_t* len) {
  const int r = ::getsockopt(static_cast<SOCKET>(fd), level, opt, static_cast<char*>(val),
                             reinterpret_cast<int*>(len));
  if (r == SOCKET_ERROR) {
    win::note_wsa();
    return -1;
  }
  return 0;
}

// Only the O_NONBLOCK idiom exists in this tree. F_GETFL answers from the registry
// because Windows cannot query the state back.
inline int fcntl(int fd, int cmd, ...) {
  int arg = 0;
  if (cmd == F_SETFL) {
    va_list ap;
    va_start(ap, cmd);
    arg = va_arg(ap, int);
    va_end(ap);
  }
  if (cmd == F_GETFL)
    return win::is_nonblock(fd) ? O_NONBLOCK : 0;
  if (cmd == F_SETFL) {
    const bool on = (arg & O_NONBLOCK) != 0;
    u_long v = on ? 1UL : 0UL; // ioctlsocket wants a non-const u_long
    const int r = ::ioctlsocket(static_cast<SOCKET>(fd), FIONBIO, &v);
    win::set_nonblock_tracked(fd, on);
    if (r == SOCKET_ERROR) {
      win::note_wsa();
      return -1;
    }
    return 0;
  }
  errno = EINVAL;
  return -1;
}

inline int poll(struct pollfd* pfds, unsigned long nfds, int timeout_ms) {
  fd_set r, w, e;
  FD_ZERO(&r);
  FD_ZERO(&w);
  FD_ZERO(&e);
  for (unsigned long i = 0; i < nfds; ++i) {
    pfds[i].revents = 0;
    if (!win::is_tracked_socket(static_cast<int>(pfds[i].fd)) &&
        !win::looks_like_socket(static_cast<int>(pfds[i].fd))) {
      pfds[i].revents = POLLNVAL;
      continue;
    }
    if (pfds[i].events & POLLIN)
      FD_SET(pfds[i].fd, &r);
    if (pfds[i].events & POLLOUT)
      FD_SET(pfds[i].fd, &w);
    if (pfds[i].events & POLLPRI)
      FD_SET(pfds[i].fd, &e);
  }
  // `struct timeval` spelled with the tag for clarity; struct timeval is the elaborated type
  // specifier and always names the type -- the bare tag also works in C++ once declared, so this is
  // style, not a fix (twin of :308).
  struct timeval tv;
  struct timeval* ptv = nullptr;
  if (timeout_ms >= 0) {
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    ptv = &tv;
  }
  const int n = ::select(0, &r, &w, &e, ptv);
  if (n == SOCKET_ERROR) {
    win::note_wsa();
    return -1;
  }
  if (n == 0)
    return 0;
  int counted = 0;
  for (unsigned long i = 0; i < nfds; ++i) {
    short rv = 0;
    if (FD_ISSET(pfds[i].fd, &r))
      rv |= POLLIN;
    if (FD_ISSET(pfds[i].fd, &w))
      rv |= POLLOUT;
    if (FD_ISSET(pfds[i].fd, &e))
      rv |= POLLPRI;
    if (rv)
      ++counted;
    pfds[i].revents = rv;
  }
  return counted;
}

} // namespace net
} // namespace fleet

// ---------------------------------------------------------------- non-socket surface
//
// Signals: probed against this SDK (ucrt 10.0.26100 + clang 20.1.8) - sigset_t,
// SIG_BLOCK, sigemptyset/sigfillset/sigaddset/sigdelset/sigismember, sigprocmask and
// sigwait are ALL absent, so they are implemented here rather than declared. Windows
// delivers CTRL_C_EVENT/CTRL_CLOSE/CTRL_LOGOFF/CTRL_SHUTDOWN through a console handler
// and nothing else, so that handler is the single delivery path and the mask is real
// state consulted by sigwait - the daemons' "block signals, sigwait in main" design
// keeps its meaning instead of being stubbed away.
#ifndef SIG_BLOCK
#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2
#endif
using sigset_t = unsigned long long; // 64 slots; no POSIX realtime signals in this tree
// CRT lacks these POSIX typedef names entirely (measured against ucrt 10.0.26100), so
// they are declared here before anything in this file uses them.
using mode_t = unsigned short;
using suseconds_t = long;
using pid_t = int;
inline int sigemptyset(sigset_t* s) {
  *s = 0;
  return 0;
}
inline int sigfillset(sigset_t* s) {
  *s = ~sigset_t(0);
  return 0;
}
inline int sigaddset(sigset_t* s, int sig) {
  if (sig < 0 || sig >= 64) {
    errno = EINVAL;
    return -1;
  }
  *s |= (1ull << sig);
  return 0;
}
inline int sigdelset(sigset_t* s, int sig) {
  if (sig < 0 || sig >= 64) {
    errno = EINVAL;
    return -1;
  }
  *s &= ~(1ull << sig);
  return 0;
}
inline int sigismember(const sigset_t* s, int sig) {
  if (sig < 0 || sig >= 64) {
    errno = EINVAL;
    return -1;
  }
  return ((*s >> sig) & 1ull) ? 1 : 0;
}
namespace win {
inline sigset_t& sig_mask() {
  static sigset_t m;
  return m;
}
inline std::mutex& sig_mu() {
  static std::mutex m;
  return m;
}
inline std::condition_variable& sig_cv() {
  static std::condition_variable cv;
  return cv;
}
inline std::deque<int>& sig_queue() {
  static std::deque<int> q;
  return q;
}
inline BOOL WINAPI ctrl_handler(DWORD type) {
  const int sig = (type == CTRL_C_EVENT) ? SIGINT : SIGTERM;
  {
    std::lock_guard<std::mutex> lk(sig_mu());
    sig_queue().push_back(sig);
  }
  sig_cv().notify_all();
  return TRUE; // consumed: the daemon exits when sigwait hands it the number
}
inline void ensure_ctrl_handler() {
  static std::once_flag f;
  std::call_once(f, [] { ::SetConsoleCtrlHandler(&ctrl_handler, TRUE); });
}
// The 0600 law in Windows terms. A file is private when every ACCESS-ALLOW ACE names a
// principal this logon already is: the user, its own groups, the logon SID, SYSTEM, or
// Administrators (the machine's own operators, who can read anything through backup
// privilege, so pretending their absence protects the secret would be theatre). Anything
// else - Everyone, Users, another user's SID, a share-wide group - is exposure and the
// answer is a refusal naming what was found. A missing or unreadable DACL is also a
// refusal: same fail-closed direction as the POSIX mode check it replaces.
inline bool acl_private_to_owner(const std::string& path, std::string* why) {
  unsigned long needed = 0;
  if (::GetFileSecurityA(path.c_str(), DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION,
                         nullptr, 0, &needed) ||
      ::GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0) {
    if (why)
      *why = "cannot read the file's security descriptor";
    return false;
  }
  std::vector<char> buf(needed);
  SECURITY_DESCRIPTOR* sd = reinterpret_cast<SECURITY_DESCRIPTOR*>(buf.data());
  if (!::GetFileSecurityA(path.c_str(), DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION, sd,
                          needed, &needed)) {
    if (why)
      *why = "cannot read the file's DACL";
    return false;
  }
  BOOL present = FALSE, defaulted = FALSE;
  ACL* dacl = nullptr;
  if (!::GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)) {
    if (why)
      *why = "malformed security descriptor";
    return false;
  }
  if (!present) {
    if (why)
      *why = "no DACL: the file grants access to everyone";
    return false;
  }
  if (!dacl)
    return true; // present but NULL means explicitly no access for anyone

  HANDLE tok = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok)) {
    if (why)
      *why = "cannot open this process token";
    return false;
  }
  std::vector<char> tokbuf(8192);
  TOKEN_GROUPS* groups = reinterpret_cast<TOKEN_GROUPS*>(tokbuf.data());
  unsigned long tlen = static_cast<unsigned long>(tokbuf.size());
  if (!::GetTokenInformation(tok, TokenGroups, groups, tlen, &tlen)) {
    ::CloseHandle(tok);
    if (why)
      *why = "cannot enumerate this logon's groups";
    return false;
  }
  auto allowed = [&](SID* sid) -> bool {
    // Logon SID and this logon's groups, read the layout-agnostic way: Groups[] is valid
    // in both the classic and the newer TOKEN_GROUPS layout, and TokenUser gives the
    // user SID without depending on either.
    char ubuf[512];
    unsigned long ulen = sizeof ubuf;
    if (::GetTokenInformation(tok, TokenUser, ubuf, ulen, &ulen)) {
      const TOKEN_USER* tu = reinterpret_cast<const TOKEN_USER*>(ubuf);
      if (::EqualSid(sid, reinterpret_cast<SID*>(tu->User.Sid)))
        return true;
    }
    // Only the logon SID counts among the group entries, and it is identified by its
    // attribute, NOT by position. My first version accepted EVERY token group, which is
    // how the check passed on a token file whose DACL grants `BUILTIN\Users: Read` and
    // `NT AUTHORITY\Authenticated Users: Modify` - i.e. a world-readable secret on a LAN
    // box, reported as private. Those are ordinary group SIDs present in nearly every
    // token; trusting them as trustees defeats the entire point of the 0600 law.
    for (unsigned long i = 0; i < groups->GroupCount; ++i) {
      if ((groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == 0)
        continue;
      if (::EqualSid(sid, groups->Groups[i].Sid))
        return true;
    }
    SID_IDENTIFIER_AUTHORITY nt{SECURITY_NT_AUTHORITY};
    PSID system_sid = nullptr, admins = nullptr;
    bool ok = false;
    if (::AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0,
                                   &system_sid)) {
      ok = ::EqualSid(sid, system_sid) != FALSE;
      ::FreeSid(system_sid);
    }
    if (!ok && ::AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                          DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
      ok = ::EqualSid(sid, admins) != FALSE;
      ::FreeSid(admins);
    }
    return ok;
  };
  const ACCESS_MASK read_bits =
      GENERIC_READ | GENERIC_ALL | READ_CONTROL | FILE_READ_DATA | FILE_READ_EA;
  bool private_file = true;
  for (unsigned long i = 0; i < dacl->AceCount; ++i) {
    void* ace = nullptr;
    if (!::GetAce(dacl, i, &ace)) {
      ::CloseHandle(tok);
      if (why)
        *why = "cannot read DACL entry";
      return false;
    }
    ACCESS_ALLOWED_ACE* a = reinterpret_cast<ACCESS_ALLOWED_ACE*>(ace);
    if (a->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
      continue; // explicit deny only helps privacy
    if ((a->Mask & read_bits) == 0)
      continue;
    SID* sid = reinterpret_cast<SID*>(&a->SidStart);
    if (allowed(sid))
      continue;
    if (why) {
      char* text = nullptr;
      std::string who = "?";
      if (::ConvertSidToStringSidA(sid, &text)) {
        who = text;
        ::LocalFree(text);
      }
      *why = "DACL grants read access to " + who;
    }
    private_file = false;
    break;
  }
  ::CloseHandle(tok);
  return private_file;
}
} // namespace win

// The helpers above sit in a top-level win namespace because the global-scope POSIX shims
// in this file call them; the product's convention is fleet::win, so the one the product
// calls is exposed there rather than by moving code and breaking the shims.
namespace fleet {
namespace win {
using ::win::acl_private_to_owner;
} // namespace win
} // namespace fleet
inline int sigprocmask(int how, const sigset_t* set, sigset_t* oldset) {
  if (oldset)
    *oldset = win::sig_mask();
  if (!set)
    return 0;
  switch (how) {
  case SIG_BLOCK:
    win::sig_mask() |= *set;
    return 0;
  case SIG_UNBLOCK:
    win::sig_mask() &= ~*set;
    return 0;
  case SIG_SETMASK:
    win::sig_mask() = *set;
    return 0;
  default:
    errno = EINVAL;
    return -1;
  }
}
inline int sigwait(const sigset_t* set, int* sig) {
  win::ensure_ctrl_handler();
  std::unique_lock<std::mutex> lk(win::sig_mu());
  auto ready = [&] {
    for (int s : win::sig_queue()) {
      if (s >= 0 && s < 64 && ((*set >> s) & 1ull))
        return true;
    }
    return false;
  };
  // Block until a waited signal arrives - POSIX sigwait has no timeout. My first
  // version polled for 250 ms and returned EAGAIN so a stuck console handler would
  // stay visible; that "visibility" was bought by breaking every daemon's shutdown
  // loop, because memoryd treated the spurious EAGAIN as fatal and exited 250 ms
  // after coming up (measured: "sigwait failed: Resource temporarily unavailable").
  // A waiting daemon should wait.
  win::sig_cv().wait(lk, ready);
  for (auto it = win::sig_queue().begin(); it != win::sig_queue().end(); ++it) {
    if (*it >= 0 && *it < 64 && ((*set >> *it) & 1ull)) {
      *sig = *it;
      win::sig_queue().erase(it);
      return 0;
    }
  }
  return EINTR;
}

// process spawn/logging helpers the CRT only offers with leading underscores
inline FILE* popen(const char* command, const char* mode) { return ::_popen(command, mode); }
inline int pclose(FILE* stream) { return ::_pclose(stream); }
// Windows has no 0600. It can express one bit of that law - the write bit - through the
// read-only attribute, so that is what fchmod maps to, through the fd's real handle.
// The group/world half of the POSIX mode is NOT expressible; the token-file privacy law
// is enforced on the DACL instead, see fleet::win::acl_private_to_owner below.
inline int fchmod(int fd, mode_t mode) {
  const HANDLE h = reinterpret_cast<HANDLE>(::_get_osfhandle(fd));
  if (h == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return -1;
  }
  FILE_BASIC_INFO bi{};
  if (!::GetFileInformationByHandleEx(h, FileBasicInfo, &bi, sizeof bi)) {
    errno = EIO;
    return -1;
  }
  const bool want_write = (mode & _S_IWRITE) != 0;
  const DWORD want = want_write ? (bi.FileAttributes & ~FILE_ATTRIBUTE_READONLY)
                                : (bi.FileAttributes | FILE_ATTRIBUTE_READONLY);
  if (want == bi.FileAttributes)
    return 0;
  bi.FileAttributes = want;
  if (!::SetFileInformationByHandle(h, FileBasicInfo, &bi, sizeof bi)) {
    errno = EACCES;
    return -1;
  }
  return 0;
}
inline int unlink(const char* path) { return ::_unlink(path); }
inline int mkstemp(char* tmpl) {
  // POSIX: replace the trailing XXXXXX, create exclusively, return an open fd.
  const size_t n = std::strlen(tmpl);
  if (n < 6 || std::strncmp(tmpl + n - 6, "XXXXXX", 6) != 0) {
    errno = EINVAL;
    return -1;
  }
  for (int attempt = 0; attempt < 1000; ++attempt) {
    char suffix[7];
    static const char alpha[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 6; ++i)
      suffix[i] = alpha[static_cast<unsigned>(std::rand()) % 36];
    suffix[6] = '\0';
    std::memcpy(tmpl + n - 6, suffix, 7);
    const int fd = ::_open(tmpl, _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd != -1)
      return fd;
    if (errno != EEXIST)
      return -1;
  }
  errno = EEXIST;
  return -1;
}
inline char* mkdtemp(char* tmpl) {
  const size_t n = std::strlen(tmpl);
  if (n < 6 || std::strncmp(tmpl + n - 6, "XXXXXX", 6) != 0) {
    errno = EINVAL;
    return nullptr;
  }
  for (int attempt = 0; attempt < 1000; ++attempt) {
    char suffix[7];
    static const char alpha[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int i = 0; i < 6; ++i)
      suffix[i] = alpha[static_cast<unsigned>(std::rand()) % 36];
    suffix[6] = '\0';
    std::memcpy(tmpl + n - 6, suffix, 7);
    if (::_mkdir(tmpl) == 0)
      return tmpl;
    if (errno != EEXIST)
      return nullptr;
  }
  errno = EEXIST;
  return nullptr;
}
// CreateSymbolicLinkA needs SeCreateSymbolicLinkPrivilege unless Windows Developer Mode
// is on; without it this fails EACCES, which is the honest answer, not a fake success.
inline int symlink(const char* target, const char* linkpath) {
  std::string t(target);
  for (char& c : t) {
    if (c == '/')
      c = '\\';
  }
  DWORD attr = ::GetFileAttributesA(target);
  const BOOL is_dir = (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
  if (!::CreateSymbolicLinkA(linkpath, t.c_str(), is_dir ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0)) {
    const DWORD e = ::GetLastError();
    errno = (e == ERROR_PRIVILEGE_NOT_HELD || e == ERROR_ACCESS_DENIED) ? EACCES : EEXIST;
    return -1;
  }
  return 0;
}

// shutdown() how-values: winsock names them SD_*, POSIX names them SHUT_*, same integers.
#ifndef SHUT_RD
#define SHUT_RD SD_RECEIVE
#endif
#ifndef SHUT_WR
#define SHUT_WR SD_SEND
#endif
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif

// wait-status macros. Windows' _pclose delivers the child's exit code directly, and a
// console child cannot die of a signal, so WIFSIGNALED is constant-false here rather than
// pretending to decode a status word that does not exist on this platform.
#ifndef WIFEXITED
#define WIFEXITED(s) (1)
#endif
#ifndef WEXITSTATUS
#define WEXITSTATUS(s) (static_cast<int>(s) & 0xff)
#endif
#ifndef WIFSIGNALED
#define WIFSIGNALED(s) (0)
#endif
#ifndef WTERMSIG
#define WTERMSIG(s) (0)
#endif

// pthread_sigmask over the sigprocmask above: this stack calls only the pthread form.
inline int pthread_sigmask(int how, const sigset_t* set, sigset_t* oldset) {
  return sigprocmask(how, set, oldset);
}

// UCRT's clock_gettime() knows CLOCK_REALTIME but not CLOCK_MONOTONIC, and its
// declaration cannot be replaced, so the product calls fleet::net::clock_gettime, which
// answers CLOCK_MONOTONIC from QueryPerformanceCounter (100 ns ticks -> ns) and passes
// CLOCK_REALTIME through to the CRT.
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
#endif
// UCRT has neither clock_gettime nor clockid_t (measured: 'unknown type name clockid_t'
// and 'use of undeclared identifier clock_gettime'), so both clocks are implemented
// here: monotonic from QueryPerformanceCounter, realtime from the system time adjusted
// from 1601 to the POSIX epoch.
typedef int clockid_t;
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
#endif
inline int fleet_clock_gettime(int clock_id, struct timespec* tp) {
  if (clock_id == CLOCK_MONOTONIC) {
    LARGE_INTEGER c, f;
    if (!::QueryPerformanceCounter(&c) || !::QueryPerformanceFrequency(&f) || f.QuadPart == 0) {
      errno = EINVAL;
      return -1;
    }
    const long double ns = (static_cast<long double>(c.QuadPart) * 1000000000.0L) / f.QuadPart;
    tp->tv_sec = static_cast<long>(ns / 1000000000.0L);
    tp->tv_nsec = static_cast<long>(ns - static_cast<long double>(tp->tv_sec) * 1000000000.0L);
    return 0;
  }
  if (clock_id == CLOCK_REALTIME) {
    FILETIME ft;
    ::GetSystemTimePreciseAsFileTime(&ft);
    const unsigned long long hundred_ns =
        (static_cast<unsigned long long>(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) -
        116444736000000000ULL; // 1601-01-01 -> 1970-01-01
    tp->tv_sec = static_cast<long>(hundred_ns / 10000000ULL);
    tp->tv_nsec = static_cast<long>((hundred_ns % 10000000ULL) * 100ULL);
    return 0;
  }
  errno = EINVAL;
  return -1;
}
namespace fleet {
namespace net {
inline int clock_gettime(int clock_id, struct timespec* tp) {
  return fleet_clock_gettime(clock_id, tp);
}
} // namespace net
} // namespace fleet

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
// POSIX realpath: resolved absolute path, no trailing slash except the root, malloc'd
// when the caller passes nullptr.
inline char* realpath(const char* path, char* resolved) {
  char buf[PATH_MAX * 2];
  if (!::_fullpath(buf, path, sizeof buf)) {
    errno = ENOENT;
    return nullptr;
  }
  std::string s(buf);
  for (char& c : s) {
    if (c == '\\')
      c = '/';
  }
  while (s.size() > 3 && (s.back() == '/'))
    s.pop_back();
  if (resolved) {
    std::snprintf(resolved, PATH_MAX, "%s", s.c_str());
    return resolved;
  }
  char* out = static_cast<char*>(std::malloc(s.size() + 1));
  if (!out) {
    errno = ENOMEM;
    return nullptr;
  }
  std::memcpy(out, s.data(), s.size() + 1);
  return out;
}
using mode_t = unsigned short; // declared above with the signal types; repeated for readers
using suseconds_t = long;
using pid_t = int;
inline int mkdir(const char* path, mode_t) { return ::_mkdir(path); }
#ifndef S_ISREG
#define S_ISREG(m) ((((m)) & _S_IFMT) == _S_IFREG)
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) ((((m)) & _S_IFMT) == _S_IFDIR)
#endif

using fleet_ssize_t = long long;
inline int usleep(unsigned us) {
  ::Sleep(us / 1000u + (us % 1000u ? 1u : 0u));
  return 0;
}
inline unsigned sleep(unsigned s) {
  ::Sleep(s * 1000u);
  return 0;
}
struct fleet_timespec {
  long tv_sec;
  long tv_nsec;
};
inline int nanosleep(const struct timespec* req, struct timespec* rem) {
  (void)rem;
  ::Sleep(static_cast<DWORD>(req->tv_sec * 1000u + req->tv_nsec / 1000000L) + 1u);
  return 0;
}
inline int getpid() { return static_cast<int>(::GetCurrentProcessId()); }
inline int strcasecmp_(const char* a, const char* b) { return _stricmp(a, b); }
inline char* strtok_r(char* s, const char* d, char** p) { return strtok_s(s, d, p); }
inline struct tm* gmtime_r(const time_t* t, struct tm* r) {
  return (gmtime_s(r, t) == 0) ? r : nullptr;
}
inline struct tm* localtime_r(const time_t* t, struct tm* r) {
  return (localtime_s(r, t) == 0) ? r : nullptr;
}

struct statvfs {
  unsigned long f_bsize;
  unsigned long f_frsize;
  unsigned long f_blocks;
  unsigned long f_bfree;
  unsigned long f_bavail;
};
inline int statvfs(const char* path, struct statvfs* st) {
  ULARGE_INTEGER avail{}, total{}, tfree{};
  if (!::GetDiskFreeSpaceExA(path && *path ? path : ".", &avail, &total, &tfree)) {
    errno = ENOENT;
    return -1;
  }
  st->f_bsize = 4096;
  st->f_frsize = 4096;
  st->f_blocks = static_cast<unsigned long>(total.QuadPart / 4096ULL);
  st->f_bfree = static_cast<unsigned long>(tfree.QuadPart / 4096ULL);
  st->f_bavail = static_cast<unsigned long>(avail.QuadPart / 4096ULL);
  return 0;
}
#define _SC_NPROCESSORS_ONLN 84
inline long sysconf(int name) {
  if (name == _SC_NPROCESSORS_ONLN)
    return static_cast<long>(::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
  errno = EINVAL;
  return -1;
}

#else // ---------------------------------------------------------- POSIX: plain forwards

#include <arpa/inet.h>
#include <cstdarg>
#include <cstddef>
// <ctime> is not decoration: glibc declares clock_gettime and CLOCK_MONOTONIC only in
// <time.h>/<ctime>, and <sys/time.h> below does NOT pull them in. Measured on the NUC
// (gcc 15.3.0, -std=c++23): the include set as it stood answers "'clock_gettime' was not
// declared" and "'CLOCK_MONOTONIC' was not declared"; with <ctime> added, the same probe
// compiles. The forward at the bottom of this namespace block calls ::clock_gettime.
#include <ctime>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fleet {
namespace net {
inline int socket(int d, int t, int p) { return ::socket(d, t, p); }
inline int accept(int fd, struct sockaddr* a, socklen_t* l) { return ::accept(fd, a, l); }
inline int connect(int fd, const struct sockaddr* a, socklen_t l) { return ::connect(fd, a, l); }
inline ssize_t send(int fd, const void* b, size_t n, int f) { return ::send(fd, b, n, f); }
inline ssize_t recv(int fd, void* b, size_t n, int f) { return ::recv(fd, b, n, f); }
inline int shutdown(int fd, int h) { return ::shutdown(fd, h); }
inline int close(int fd) { return ::close(fd); }
inline ssize_t read_fd(int fd, void* b, size_t n) { return ::read(fd, b, n); }
inline ssize_t write_fd(int fd, const void* b, size_t n) { return ::write(fd, b, n); }
// The value is `const void*`, like the POSIX prototype and like the Windows side at
// :305 (whose own comment at :303-304 says "Value is void* like POSIX, because
// callers pass int, timeval, and linger - not char"). A `const char*` parameter here
// rejects every real call: callers pass `&tv` of a `struct timeval`
// (core/http_server.cpp:65, core/http_client.cpp:105, runner/main.cpp:83-84,
// servers/session_push_svc.cpp:588-589) and an `int` (core/http_server.cpp:300).
inline int setsockopt(int fd, int lvl, int opt, const void* v, socklen_t l) {
  return ::setsockopt(fd, lvl, opt, v, l);
}
// getsockopt joins setsockopt here, not the callers: the callers go through fleet::net by
// design (no macros over shared names, file law at :3-7), and the Windows branch already
// exports its own at :328. A missing forward here is what gcc reported as "'getsockopt' is
// not a member of 'fleet::net'; did you mean 'setsockopt'?" at core/http_client.cpp:412,
// core/memory_proxy.cpp:368 and core/sshx.cpp:105 (all three read SO_ERROR after poll on a
// non-blocking connect). Signature mirrors the Windows branch exactly: `void*` value,
// `socklen_t*` length, like the POSIX prototype. ::getsockopt is declared by the
// <sys/socket.h> already included above (measured on the NUC: a bare getsockopt(SO_ERROR)
// probe with that include compiles).
inline int getsockopt(int fd, int lvl, int opt, void* v, socklen_t* l) {
  return ::getsockopt(fd, lvl, opt, v, l);
}
inline int fcntl(int fd, int cmd, ...) {
  va_list ap;
  va_start(ap, cmd);
  const int arg = va_arg(ap, int);
  va_end(ap);
  return ::fcntl(fd, cmd, arg);
}
inline int poll(struct pollfd* p, unsigned long n, int t) { return ::poll(p, n, t); }
inline int clock_gettime(int c, struct timespec* t) { return ::clock_gettime(c, t); }
} // namespace net
} // namespace fleet

#endif // _WIN32
#endif // FLEET_COMPAT_WIN_POSIX_HPP_
