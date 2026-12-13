// src/gitcore/zip_store.hpp — the zip container for the bundle sidecar.
// SPEC.md#project-studio (bundles-export) names the export as "a real git
// bundle + the ols/ sidecar as one zip". This unit is the container alone:
// store method (no compression), the shape zip readers expect, and nothing
// else — no git knowledge, no store knowledge. The bundle bytes and the
// sidecar files are the caller's; this layer packs and unpacks them.
//
// Failure is a return value, never a thrown exception: every call says false
// for input it refuses, and the reason stands in the string handed in. The
// same law bundle.h stands by.
//
// Store method only, on purpose: a bundle is already a packfile (compressed
// internally) and the sidecar is small JSON. A deflate member would buy size
// on one and cost a inflate TU on the other for no move either way.

#ifndef OLS_GITCORE_ZIP_STORE_H
#define OLS_GITCORE_ZIP_STORE_H

#include <cstdint>
#include <string>
#include <vector>

namespace ols {
namespace gitcore {

// One member of a zip: the name as central directory states it (forward
// slashes, no leading slash, no ".." segment) and the bytes it carries.
struct ZipEntry {
  std::string name;
  std::vector<std::uint8_t> bytes;
};

// One member a read hands back: same shape, plus the offset the local header
// sat at, so a caller can tell where a member began without re-walking.
struct ZipFile {
  std::string name;
  std::vector<std::uint8_t> bytes;
  std::uint64_t local_offset = 0;
};

// Writes the whole zip: local headers and member bytes in order, then the
// central directory, then the end-of-central-directory record. Refused, each
// in its own words: an empty name, a name carrying a backslash or a NUL, a
// name with a leading slash or a ".." segment, a second member of a name
// already written, and a count past what a 32-bit field can state. The
// timestamps are zero by law: a portable bundle moves between boxes whose
// clocks this layer never sees, and a stored mtime would be a lie of up to
// the whole skew between them.
bool zipWrite(const std::vector<ZipEntry>& entries, std::string& out, std::string& error);

// Reads a whole zip back. Refused, each in its own words: a missing or
// truncated end-of-central-directory record, a central directory whose count
// disagrees with the record beside it, a member whose local header does not
// stand at the offset the directory states, a member stored by any method
// other than store, and a zip64 record (named, not guessed past — this layer
// states 32-bit counts and this layer refuses what they cannot carry).
bool zipRead(const std::string& bytes, std::vector<ZipFile>& out, std::string& error);

} // namespace gitcore
} // namespace ols

#endif // OLS_GITCORE_ZIP_STORE_H