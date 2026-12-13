// src/tests/test_gitcore_bundle.cpp — the bundle format of SPEC.md#project-studio
// (studio-bundles, bundles-export): the bytes a git bundle is. The shape this
// file pins is git's own: a "# v1 git bundle" header line, one "<ref> <oid>"
// line per ref the pack carries, a blank line, then the pack verbatim. The
// parse side also reads v2 — the same lines with a prerequisites section before
// them — because a bundle written elsewhere may carry one.
//
// The pack underneath is a real one where a case needs an object (writePack over
// one blob), and stand-in bytes where the case is about the text in front of
// it: the bundle unit states the frame, and the frame is what is pinned here.

#include <cstdint>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/bundle.h"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"

namespace {

using ols::gitcore::bundleParse;
using ols::gitcore::BundleRef;
using ols::gitcore::bundleWrite;
using ols::gitcore::LooseForPack;

// A real pack of one blob, the smallest honest pack there is.
std::string blobPackBytes() {
  std::vector<LooseForPack> objects;
  LooseForPack blob;
  blob.kind = ols::gitcore::RecordKind::Blob;
  const std::string content = "hello\n";
  blob.content.assign(content.begin(), content.end());
  objects.push_back(std::move(blob));
  std::vector<std::uint8_t> pack;
  std::vector<ols::gitcore::IndexEntry> entries;
  FLEET_CHECK(ols::gitcore::writePack(objects, pack, entries));
  return std::string(reinterpret_cast<const char*>(pack.data()), pack.size());
}

// A 40-hex id that is well-formed without being anyone's commit: the bundle
// layer states ids, it does not hold objects.
const char kFakeOid[] = "0123456789abcdef0123456789abcdef01234567";
const char kFakeOid2[] = "ffffffffffffffffffffffffffffffffffffffff";

BundleRef makeRef(const std::string& name, const std::string& oid) {
  BundleRef r;
  r.name = name;
  r.oid = oid;
  return r;
}

} // namespace

FLEET_CASE(gbundle, the_written_bundle_states_the_git_shape_line_by_line) {
  const std::string pack = blobPackBytes();
  std::vector<BundleRef> refs;
  refs.push_back(makeRef("refs/heads/main", kFakeOid));
  std::string out;
  std::string why;
  FLEET_CHECK(bundleWrite(refs, std::vector<std::uint8_t>(pack.begin(), pack.end()), out, why));
  const std::string want = std::string("# v1 git bundle\n") + "refs/heads/main " + kFakeOid +
                           "\n"
                           "\n" +
                           pack;
  FLEET_CHECK_EQ(out, want);
}

FLEET_CASE(gbundle, a_bundle_round_trips_through_write_and_parse) {
  const std::string pack = blobPackBytes();
  std::vector<BundleRef> refs;
  refs.push_back(makeRef("refs/heads/main", kFakeOid));
  refs.push_back(makeRef("refs/tags/v1", kFakeOid2));
  std::string out;
  std::string why;
  FLEET_CHECK(bundleWrite(refs, std::vector<std::uint8_t>(pack.begin(), pack.end()), out, why));

  std::vector<BundleRef> back;
  std::vector<std::uint8_t> pack_back;
  FLEET_CHECK(bundleParse(out, back, pack_back, why));
  FLEET_CHECK_EQ(back.size(), 2u);
  FLEET_CHECK_EQ(back[0].name, std::string("refs/heads/main"));
  FLEET_CHECK_EQ(back[0].oid, std::string(kFakeOid));
  FLEET_CHECK_EQ(back[1].name, std::string("refs/tags/v1"));
  FLEET_CHECK_EQ(back[1].oid, std::string(kFakeOid2));
  const std::string pack_text(pack.begin(), pack.end());
  FLEET_CHECK_EQ(std::string(pack_back.begin(), pack_back.end()), pack_text);
}

FLEET_CASE(gbundle, the_parse_reads_a_v2_bundle_and_drops_its_prerequisite_section) {
  const std::string pack = blobPackBytes();
  // A v2 bundle: the header, one prerequisite line, the blank line that ends
  // the prerequisites, the ref line, the blank line that ends the refs.
  const std::string v2 = std::string("# v2 git bundle\n") + kFakeOid2 + "\n" + "\n" +
                         "refs/heads/main " + kFakeOid + "\n" + "\n" + pack;
  std::vector<BundleRef> refs;
  std::vector<std::uint8_t> pack_back;
  std::string why;
  FLEET_CHECK(bundleParse(v2, refs, pack_back, why));
  FLEET_CHECK_EQ(refs.size(), 1u);
  FLEET_CHECK_EQ(refs[0].name, std::string("refs/heads/main"));
  FLEET_CHECK_EQ(refs[0].oid, std::string(kFakeOid));
  const std::string pack_text(pack.begin(), pack.end());
  FLEET_CHECK_EQ(std::string(pack_back.begin(), pack_back.end()), pack_text);
}

FLEET_CASE(gbundle, the_parse_refuses_what_is_not_a_bundle_in_each_its_own_words) {
  std::vector<BundleRef> refs;
  std::vector<std::uint8_t> pack;
  std::string why;

  // Not a bundle at all: the first line is not a header.
  FLEET_CHECK(!bundleParse("hello\nworld\n", refs, pack, why));
  FLEET_CHECK(why.find("header") != std::string::npos);

  // A version this layer does not read.
  FLEET_CHECK(!bundleParse("# v3 git bundle\nrefs/heads/main " + std::string(kFakeOid) + "\n\n",
                           refs, pack, why));
  FLEET_CHECK(why.find("version 3") != std::string::npos);

  // A line in the ref section that is neither a ref line nor the blank line.
  FLEET_CHECK(!bundleParse("# v1 git bundle\njust a line\n\n", refs, pack, why));
  FLEET_CHECK(why.find("line") != std::string::npos);

  // A ref line whose id is not an id.
  FLEET_CHECK(!bundleParse("# v1 git bundle\nrefs/heads/main not-an-oid\n\n", refs, pack, why));
  FLEET_CHECK(why.find("not-an-oid") != std::string::npos);

  // A line ended with a carriage return: git's bundles end lines in a newline.
  FLEET_CHECK(!bundleParse(std::string("# v1 git bundle\nrefs/heads/main ") + kFakeOid + "\r\n\n",
                           refs, pack, why));
  FLEET_CHECK(why.find("carriage return") != std::string::npos);

  // No blank line ending the section: the pack has nowhere to begin.
  FLEET_CHECK(!bundleParse(std::string("# v1 git bundle\nrefs/heads/main ") + kFakeOid + "\n", refs,
                           pack, why));
  FLEET_CHECK(!why.empty());
}

FLEET_CASE(gbundle, the_write_refuses_a_bundle_it_cannot_state) {
  const std::string pack = blobPackBytes();
  const std::vector<std::uint8_t> pack_bytes(pack.begin(), pack.end());
  std::string out;
  std::string why;

  // A bundle that carries no ref carries no move.
  std::vector<BundleRef> empty;
  FLEET_CHECK(!bundleWrite(empty, pack_bytes, out, why));
  FLEET_CHECK(why.find("no ref") != std::string::npos);

  // A ref name this layer refuses.
  std::vector<BundleRef> bad_name;
  bad_name.push_back(makeRef("refs/heads/bad name", kFakeOid));
  FLEET_CHECK(!bundleWrite(bad_name, pack_bytes, out, why));
  FLEET_CHECK(why.find("bad name") != std::string::npos);

  // An id that is not an id.
  std::vector<BundleRef> bad_oid;
  bad_oid.push_back(makeRef("refs/heads/main", "nothex"));
  FLEET_CHECK(!bundleWrite(bad_oid, pack_bytes, out, why));
  FLEET_CHECK(why.find("nothex") != std::string::npos);

  // One name stated twice.
  std::vector<BundleRef> twice;
  twice.push_back(makeRef("refs/heads/main", kFakeOid));
  twice.push_back(makeRef("refs/heads/main", kFakeOid2));
  FLEET_CHECK(!bundleWrite(twice, pack_bytes, out, why));
  FLEET_CHECK(why.find("twice") != std::string::npos);
}