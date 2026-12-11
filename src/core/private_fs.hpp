// private_fs.hpp — the private-by-creation seams of D-10, exported (pack 2).
//
// The store's content is fleet-private and this fleet's standing law for a
// private file is the token-file law: owner only, 0600 (core/auth.cpp:116-137
// refuses to start a daemon over a token that carries ANY group/world bit).
// Pack 1 (committed acbbce9) put the seams inside src/core/store.cpp; pack 2
// exports them here so every daemon that writes fleet-private bytes builds on
// the same race-free shape instead of re-deriving it:
//
//   * The mode is stated to open()/mkdir() themselves. The kernel applies it
//     at the instant it creates the inode, so there is no interval in which a
//     file exists and is readable by someone the law excludes. chmod-after-
//     open (or fs::permissions on a path) leaves exactly that interval, and it
//     follows a symlink planted at the path in the meantime — the fix must not
//     be a two-step on a path.
//   * open()'s mode argument is filtered by ANDNOT umask, so any umask can only
//     REMOVE bits: 0600 can never come out wider. The fchmod(fd, 0600) right
//     after the open is the belt that restores the FULL mode under a hostile
//     umask (0222 would otherwise leave an owner-unwritable 0400 file). It acts
//     on the descriptor THIS call just opened — no second path lookup, so it
//     cannot be aimed elsewhere.
//   * std::ofstream cannot carry a creation mode, which is why the append lives
//     on the descriptor. O_APPEND keeps the append-only law: history is never
//     edited.
//   * Windows has no group/world bits to set ("Windows has no 0600",
//     core/compat/win_posix.hpp:636-639); privacy there is the DACL law auth.cpp
//     applies to token files. The Windows branches therefore keep the behaviour
//     they had, and the 0600/0700 law is enforced where it is expressible:
//     Linux, the deployment target.
//
// tighten_umask() is the daemon-side belt: a memoryd boot states umask 0077 for
// its whole life, so even a creation path that forgot the seams above still
// lands owner-only. It returns the umask it replaced, so a caller can restore.
#ifndef FLEET_CORE_PRIVATE_FS_HPP
#define FLEET_CORE_PRIVATE_FS_HPP

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#include "core/compat/win_posix.hpp"
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fleet::private_fs {

// Opens `path` owner-only (0600 at creation) for append. -1 + errno on failure.
inline int open_private_append(const std::string& path) {
#if defined(_WIN32)
  return ::_open(path.c_str(), _O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (fd < 0)
    return fd;
  if (::fchmod(fd, 0600) != 0) {
    const int saved = errno; // the refusal is the chmod's, not close()'s
    ::close(fd);
    errno = saved;
    return -1;
  }
  return fd;
#endif
}

// Whole-buffer write on an already-open descriptor; false + errno on failure.
inline bool write_all(int fd, const char* data, std::size_t n) {
  while (n > 0) {
#if defined(_WIN32)
    const long w = ::_write(fd, data, static_cast<unsigned>(n));
#else
    const ssize_t w = ::write(fd, data, n);
#endif
    if (w > 0) {
      data += w;
      n -= static_cast<std::size_t>(w);
      continue;
    }
    if (w < 0 && errno == EINTR)
      continue;
    return false;
  }
  return true;
}

// close() whose answer matters: a failed close after an apparently complete
// write is how a networked filesystem reports lost bytes, and the store does not
// pretend otherwise.
inline int close_fd(int fd) {
#if defined(_WIN32)
  return ::_close(fd);
#else
  return ::close(fd);
#endif
}

// Creates `path`, and any missing ancestor, with mode 0700 stated AT creation
// (same reasoning as above: mkdir's mode argument cannot come out wider). ""
// when the directory exists/now exists, else a strerror-worded reason.
inline std::string create_private_dir(const std::string& path) {
  namespace fsx = std::filesystem;
  std::error_code ec;
  if (fsx::is_directory(path, ec))
    return {};
  const fsx::path parent = fsx::path(path).parent_path();
  if (!parent.empty() && !fsx::is_directory(parent, ec)) {
    const std::string why = create_private_dir(parent.string());
    if (!why.empty())
      return why;
  }
#if defined(_WIN32)
  const int rc = ::_mkdir(path.c_str());
#else
  const int rc = ::mkdir(path.c_str(), 0700);
#endif
  if (rc != 0 && errno != EEXIST)
    return std::strerror(errno);
#if !defined(_WIN32)
  // Belt, on a directory THIS call created — never one it merely found. The mode
  // argument cannot come out WIDER than 0700 (umask only subtracts), but an
  // owner-clearing umask would leave it narrower and the writer unable to
  // traverse its own directory. The re-statement goes through an
  // O_DIRECTORY|O_NOFOLLOW descriptor + fchmod, so the helper's no-path-follow
  // rule survives the belt; if even that open fails, what is on disk is already
  // no wider than stated and the honest thing is to keep the directory.
  if (rc == 0) {
    const int dfd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd >= 0) {
      if (::fchmod(dfd, 0700) != 0) {
        const int saved = errno;
        ::close(dfd);
        return std::strerror(saved);
      }
      ::close(dfd);
    }
  }
#endif
  if (!fsx::is_directory(path, ec))
    return "path exists and is not a directory";
  return {};
}

// States umask 0077 for the rest of the process and returns the umask it
// replaced. Windows has no umask; the call is a no-op returning 0 there.
inline int tighten_umask() {
#if defined(_WIN32)
  return 0;
#else
  return ::umask(0077);
#endif
}

} // namespace fleet::private_fs

#endif // FLEET_CORE_PRIVATE_FS_HPP