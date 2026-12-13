// src/gitcore/bundle.h — the git bundle: the portability format
// SPEC.md#project-studio (studio-bundles, bundles-export) names. A bundle is a
// packfile behind a small text header: a "# v1 git bundle" line, one
// "<ref> <oid>" line per ref the pack carries, a blank line, then the pack
// itself. This layer writes v1 — the version git reads — and reads v2 too, the
// same lines with a prerequisites section before them, because a bundle
// written elsewhere may carry one; the prerequisites are read as ids and
// dropped, because the store that imports checks what it holds for itself.
//
// Failure is a return value, never a thrown exception: every call says false
// for input it refuses, and the reason stands in the string handed in.

#ifndef OLS_GITCORE_BUNDLE_H
#define OLS_GITCORE_BUNDLE_H

#include <cstdint>
#include <string>
#include <vector>

namespace ols {
namespace gitcore {

// One ref a bundle carries: the full ref name and the lowercase hex
// id the ref stands on.
struct BundleRef {
  std::string name;
  std::string oid;
};

// The bundle as git states it: "# v1 git bundle\n", then one
// "<name> <oid>\n" line per ref, then a blank line, then the pack
// bytes verbatim. Refused, each in its own words: an empty ref list
// (a bundle that carries no move is not a bundle), a name refs.h
// would not keep as a ref, an id that is not hex of one of the two
// widths, and one name stated twice. The pack is the caller's: this
// call states that it is carried, and checks nothing of what it holds.
bool bundleWrite(const std::vector<BundleRef>& refs, const std::vector<std::uint8_t>& pack,
                 std::string& out, std::string& error);

// The read side. v1 and v2 both stand; any other version is refused
// by naming it. The prerequisites of a v2 are read, checked as ids,
// and dropped. A line that is neither a ref line nor the blank line
// that ends the section, a line ended with a carriage return, a
// missing blank line where the pack should begin, and an id that is
// not an id are refusals, each naming the line it stands on.
bool bundleParse(const std::string& bytes, std::vector<BundleRef>& refs,
                 std::vector<std::uint8_t>& pack, std::string& error);

} // namespace gitcore
} // namespace ols

#endif // OLS_GITCORE_BUNDLE_H