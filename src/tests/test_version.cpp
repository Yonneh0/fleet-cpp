// test_version.cpp — the version law pinned at the API level: the stamp states
// the commit the binary stands on and the moment of its build, and the two
// never disagree with what version_string() assembles from them.
#include "core/test.hpp"
#include "core/version.hpp"

FLEET_CASE(version, the_stamp_states_the_commit_and_the_moment) {
  const std::string c = fleet::version::commit();
  const std::string m = fleet::version::moment();
  const std::string v = fleet::version::version_string();
  // stamped() and the commit word are one fact, not two.
  FLEET_CHECK(fleet::version::stamped() == (c != "unknown"));
  // version_string is "<commit> <moment>" — the law in one line.
  FLEET_CHECK(v == c + " " + m);
  if (c != "unknown") {
    // A real stamp is a full commit hash: 40 hex characters, lower or upper.
    FLEET_CHECK_EQ(c.size(), static_cast<std::size_t>(40));
    bool hex = true;
    for (const char ch : c)
      if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
        hex = false;
    FLEET_CHECK(hex);
  }
  if (m != "unknown") {
    // The moment is ISO-8601 UTC seconds, the fleet's wire time:
    // 2026-12-13T21:04:05Z — twenty characters, fixed shape.
    FLEET_CHECK_EQ(m.size(), static_cast<std::size_t>(20));
    FLEET_CHECK(m[4] == '-' && m[7] == '-' && m[10] == 'T' && m[13] == ':' &&
                m[16] == ':' && m[19] == 'Z');
  }
}
