// p4gold2 ck-3a - window PURE-surface cases (7): injected-clock deadline math
// + repetition watchdog (OQ-G2 8/3 shape). Spec 4: the suite reproduces ALL of
// it WITHOUT models and WITHOUT sleeping; pgid/reaper syscalls live in
// window.cpp (never linked here) and are drilled live in ck-3c.
#include "runner/window.hpp"

#include "core/job.hpp"
#include "core/test.hpp"

#include <cstdint>

FLEET_CASE(runner_window, deadline_not_breached_before_budget) {
    fleet::runner::Deadline d;
    d.set(1000, 500);
    FLEET_CHECK(!d.breached(1000));
    FLEET_CHECK(!d.breached(1499));
}

FLEET_CASE(runner_window, deadline_breached_at_and_after_budget) {
    fleet::runner::Deadline d;
    d.set(1000, 500);
    FLEET_CHECK(d.breached(1500));
    FLEET_CHECK(d.breached(1000000));
}

FLEET_CASE(runner_window, deadline_zero_budget_never_breaches) {
    fleet::runner::Deadline d;
    d.set(0, 0);
    FLEET_CHECK(!d.breached(999999999));
}

FLEET_CASE(runner_window, deadline_remaining_clamps_at_zero) {
    fleet::runner::Deadline d;
    d.set(1000, 500);
    FLEET_CHECK_EQ(d.remainingUs(1000), 500);
    FLEET_CHECK_EQ(d.remainingUs(1400), 100);
    FLEET_CHECK_EQ(d.remainingUs(2000), 0);
}

FLEET_CASE(runner_window, watchdog_under_k_does_not_trip) {
    fleet::runner::RepetitionWatchdog wd(8, 3);
    for (int pass = 0; pass < 2; ++pass) {
        for (int t = 100; t < 108; ++t) wd.feed(t);
    }
    FLEET_CHECK(!wd.tripped());
    FLEET_CHECK_EQ(wd.occurrences(), 2u);
}

FLEET_CASE(runner_window, watchdog_trips_at_k_repeats) {
    fleet::runner::RepetitionWatchdog wd(8, 3);
    for (int pass = 0; pass < 3; ++pass) {
        for (int t = 100; t < 108; ++t) wd.feed(t);
    }
    FLEET_CHECK(wd.tripped());
    FLEET_CHECK(wd.occurrences() >= 3u);
}

FLEET_CASE(runner_window, watchdog_shifted_windows_do_not_trip) {
    fleet::runner::RepetitionWatchdog wd(8, 3);
    for (int shift = 0; shift < 5; ++shift) {
        for (int t = 0; t < 8; ++t) wd.feed(200 + shift + t);
    }
    FLEET_CHECK(!wd.tripped());
}
