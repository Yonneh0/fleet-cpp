// Harness-law sanity: cases register and run; FLEET_CHECK / FLEET_CHECK_EQ pass
// paths hold. The failure laws (failing case -> exit 1 with file:line in the
// JSON; zero-match filter -> exit 1) are verified at run level, not from inside
// the suite — see the chain log for the measured probe runs.
#include "core/test.hpp"

#include <string>

FLEET_CASE(harness, registration_runs_cases) {
  FLEET_CHECK(1 + 1 == 2);
}

FLEET_CASE(harness, check_eq_string_pass) {
  const std::string a = "ab";
  FLEET_CHECK_EQ(a, std::string("a") + "b");
}

FLEET_CASE(harness, check_eq_int_pass) {
  int n = 42;
  FLEET_CHECK_EQ(n, 42);
}