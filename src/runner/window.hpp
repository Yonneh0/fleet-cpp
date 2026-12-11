#ifndef FLEET_RUNNER_WINDOW_HPP
#define FLEET_RUNNER_WINDOW_HPP
// p4gold2 ck-3a - runner self-enforced window, PURE surface (header-only; the
// syscalls live in window.cpp, which is NEVER a fleet-test input). Spec 4:
// wall deadline + max-tokens + fixed stop list + repetition watchdog; breach
// exit class 1 internal (OQ-G3 ruling). The suite reproduces all pure math
// with an injected clock - never sleeps.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fleet {
namespace runner {

// Monotonic wall deadline. `now` is ALWAYS injected so the suite drives breach
// arithmetic without clocks.
struct Deadline {
    std::int64_t start_us = 0;
    std::int64_t budget_us = 0;

    void set(std::int64_t now_us, std::int64_t budget_us_) {
        start_us = now_us;
        budget_us = budget_us_;
    }
    bool breached(std::int64_t now_us) const {
        return budget_us > 0 && now_us - start_us >= budget_us;
    }
    std::int64_t remainingUs(std::int64_t now_us) const {
        if (budget_us <= 0) return 0;
        const std::int64_t r = budget_us - (now_us - start_us);
        return r > 0 ? r : 0;
    }
};

// OQ-G2 pinned shape: an 8-token n-gram occurring >= 3 times within the
// current generation trips the watchdog. Pure over the token feed.
class RepetitionWatchdog {
  public:
    explicit RepetitionWatchdog(std::size_t n = 8, std::size_t k = 3)
        : n_(n), k_(k) {}

    void feed(std::int32_t token) {
        toks_.push_back(token);
        if (toks_.size() < n_) return;
        const std::size_t tail = toks_.size() - n_;
        std::size_t hits = 0;
        for (std::size_t i = 0; i + n_ <= toks_.size(); ++i) {
            bool eq = true;
            for (std::size_t j = 0; j < n_; ++j) {
                if (toks_[i + j] != toks_[tail + j]) { eq = false; break; }
            }
            if (eq) ++hits;
        }
        occurrences_ = hits;
        if (hits >= k_) tripped_ = true;
    }
    bool tripped() const { return tripped_; }
    std::size_t occurrences() const { return occurrences_; }

  private:
    std::size_t n_;
    std::size_t k_;
    std::vector<std::int32_t> toks_;
    std::size_t occurrences_ = 0;
    bool tripped_ = false;
};

// window.cpp side (POSIX; never a fleet-test input):
std::int64_t nowMonoUs();
bool selfNewPgid();                    // setpgid(0,0): own the runner's pgid
int reapChildren();                    // waitpid(-1,,WNOHANG) loop; count collected
bool pgidResident(std::int64_t pgid);  // true iff ANY member of the pgid is alive

}  // namespace runner
}  // namespace fleet

#endif  // FLEET_RUNNER_WINDOW_HPP
