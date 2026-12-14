// version.hpp — the fleet-cpp version law, in one header.
//
// There are no version numbers. The version a binary carries is the commit its
// code stands on, stamped with the moment of the build that made it. The commit
// hash is embedded in the executable at build time and is the version, full
// stop: nothing downstream invents a second scheme, and a binary that cannot
// say its commit says "unknown" out loud rather than borrowing a neighbour's.
//
// The stamp itself is not in the tree: it is a generated translation unit
// (build/version_stamp.cpp) written by each build door — the Makefile rule
// `version-stamp`, and the release doors build-rel.bat / build-rel.sh, which
// write the same file the same way. The stamp edge is deliberately always
// fresh: the moment moves on every build, so a no-change run recompiles the
// one stamp TU and relinks — never the rest of the tree. A door that cannot
// reach git (no repository, no git) stamps "unknown" and the binary states it.
//
// probe is the one binary the law does not reach: it is one self-contained TU
// with no fleet headers by its own design (SPEC entry-points), copied to hosts
// that hold none of this tree. Its version is the tree it was copied from,
// which the release record (build-info) states, not the binary.
#pragma once

#include <string>

namespace fleet::version {

// The full commit hash this binary's code stands on, or "unknown" when the
// build door could not read one.
std::string commit();

// The moment of the build that made this binary, ISO-8601 UTC seconds
// (the fleet's wire time), or "unknown".
std::string moment();

// The version itself: "<commit> <moment>". This is what a binary states as
// its version — startup lines, the /api/system door, release records.
std::string version_string();

// False when the build carried no commit: a release is refused on an unstamped
// tree by the release doors, but a development build may stand unstamped and
// must still tell the truth about it.
bool stamped();

} // namespace fleet::version