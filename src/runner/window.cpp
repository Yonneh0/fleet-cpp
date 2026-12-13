// p4gold2 ck-3a - runner window POSIX side: monotonic clock, pgid ownership,
// reaper, census. NEVER a fleet-test input (spec 4: suite mirrors the pure
// functions from window.hpp only). Spec 4.7 kill-drill uses these primitives;
// honest partial law: a SIGKILL leaves no runner exit - the caller observes.
#include "runner/window.hpp"

#include "core/compat/win_posix.hpp" // fleet::net::clock_gettime — the seam; UCRT has no CLOCK_MONOTONIC

#include <cerrno>
#include <ctime>

// The process primitives below are POSIX-only; the Windows branch answers them
// without any of these headers (the memoryd_svc.cpp guard precedent).
#if !defined(_WIN32)
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fleet {
namespace runner {

std::int64_t nowMonoUs() {
  struct timespec ts{};
  fleet::net::clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<std::int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

#ifdef __linux__
// The three process primitives, POSIX only. Windows has no twin for them: setpgid has no
// process group to join, waitpid has no child to collect, and kill(-pgid,0) has no group to
// probe — the runner links its engine in-process (the Makefile's runner rule links
// libllama; nothing is forked on either side), so the honest Windows answers are below.
bool selfNewPgid() { return setpgid(0, 0) == 0; }

int reapChildren() {
  int reaped = 0;
  while (true) {
    const pid_t r = waitpid(-1, nullptr, WNOHANG);
    if (r > 0) {
      ++reaped;
      continue;
    }
    if (r == -1 && errno == EINTR)
      continue;
    break; // r == 0: live child still ours; -1 ECHILD: clean
  }
  return reaped;
}

bool pgidResident(std::int64_t pgid) { return kill(static_cast<pid_t>(-pgid), 0) == 0; }
#else
// Windows: no fork, no group, no child. Each answer is the truth of "what did this
// process do", not a stand-in for a syscall that does not exist — the caller that asks
// whether a group was owned or a child collected gets the same answer the design
// implies: nothing was ever started, so nothing can be signalled or collected.
bool selfNewPgid() { return false; }

int reapChildren() { return 0; }

bool pgidResident(std::int64_t /*pgid*/) { return false; }
#endif

} // namespace runner
} // namespace fleet
