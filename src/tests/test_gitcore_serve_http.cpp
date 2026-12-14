// src/tests/test_gitcore_serve_http.cpp — the pins the READ path of the
// studio's smart-HTTP git server answers to (phase G, slice 1 of 3).
//
// THE LAW OF THIS FILE. Every pin asserts the bytes that go out on the wire,
// not the intention behind them: the advertisement is checked packet by packet,
// the ls-refs answer is checked for the reference line it must carry, and the
// fetch answer is checked by pulling the pack back out of its sideband framing
// and reading the object count the pack header states. A refusal is pinned by
// the words it returns, quoted as they stand.
//
// What is NOT here and is not stubbed (later slices own them, per the plan):
// receive-pack / push policy (slice 2) and the real-git clone/fetch interop
// witness (slice 3). This suite drives the door directly and twice over a real
// loopback socket; it never launches git.
//
// Suite root: gwire.

#include "gitcore/serve.h"

#include "core/honesty.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp"

#include "gitcore/objects.h"
#include "gitcore/packfile.h"
#include "gitcore/refs.h"
#include "gitcore/wire.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace gc = ols::gitcore;

// --------------------------------------------------------------- fixtures

struct Scratch {
  std::string base;
  explicit Scratch(const std::string& tag) : base(fleet::tmp_dir() + "/gwire-" + tag) {
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    FLEET_CHECK(!ec);
  }
  ~Scratch() {
    std::error_code ec;
    fs::remove_all(base, ec);
  }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
};

void write_file(const fs::path& p, const std::string& bytes) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  FLEET_CHECK(static_cast<bool>(out));
}

// A JSON string literal, escaped the way a path needs on either platform.
std::string jsonStr(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '\\' || c == '"') {
      out.push_back('\\');
    }
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

// A loose-object commit of one blob, returned as its hex id. The blob, the
// tree, and the commit are all written loose, which is exactly what the
// serve walk reads back.
std::string make_commit(const std::string& gitdir, const std::string& blobBody) {
  std::string why;
  gc::ObjectId blobId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Blob, blobBody, blobId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::TreeObject tree;
  gc::TreeEntry entry;
  entry.mode = "100644";
  entry.name = "file.txt";
  entry.id = blobId;
  tree.entries.push_back(entry);
  std::string treeBytes;
  if (!gc::treeSerialize(tree, treeBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId treeId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Tree, treeBytes, treeId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::CommitObject commit;
  commit.tree = treeId;
  commit.author = gc::Person{"Tester", "tester@fleet.invalid", 3000, "+0000"};
  commit.committer = commit.author;
  commit.message = "the one commit the read path is pinned on";
  std::string commitBytes;
  if (!gc::commitSerialize(commit, commitBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId commitId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Commit, commitBytes, commitId,
                            why)) {
    FLEET_CHECK(false);
    return {};
  }
  return commitId.to_hex();
}

// A second commit standing on the first, same shape as make_commit with a
// parent added, so a case can ask for the tip and hold the base.
std::string make_child_commit(const std::string& gitdir, const std::string& parent,
                              const std::string& blobBody) {
  std::string why;
  gc::ObjectId blobId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Blob, blobBody, blobId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::TreeObject tree;
  gc::TreeEntry entry;
  entry.mode = "100644";
  entry.name = "file.txt";
  entry.id = blobId;
  tree.entries.push_back(entry);
  std::string treeBytes;
  if (!gc::treeSerialize(tree, treeBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId treeId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Tree, treeBytes, treeId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::CommitObject commit;
  commit.tree = treeId;
  gc::ObjectId parentId;
  if (!gc::ObjectId::parse(parent, parentId)) {
    FLEET_CHECK(false);
    return {};
  }
  commit.parents.push_back(parentId);
  commit.author = gc::Person{"Tester", "tester@fleet.invalid", 3000, "+0000"};
  commit.committer = commit.author;
  commit.message = "the child commit the ack is pinned on";
  std::string commitBytes;
  if (!gc::commitSerialize(commit, commitBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId commitId;
  if (!gc::looseObjectWrite(gitdir + "/objects", gc::ObjectKind::Commit, commitBytes, commitId,
                            why)) {
    FLEET_CHECK(false);
    return {};
  }
  return commitId.to_hex();
}

// A bare repository with one commit on refs/heads/main, plus a registry
// entry under `slug` pointing at it. The caller owns `scratch`; the files
// live under it and are removed when the case leaves.
struct Repo {
  std::string dir;      // the directory a slug points at
  std::string gitdir;   // where HEAD/objects/refs stand
  std::string commit;   // the commit on refs/heads/main
  std::string registry; // the registry file path
};

Repo make_repo_under(Scratch& scratch, const std::string& slug) {
  Repo repo;
  repo.dir = scratch.base + "/repo.git";
  repo.gitdir = repo.dir;
  repo.registry = scratch.base + "/registry.json";
  FLEET_CHECK(gc::initBare(repo.dir, "main"));
  repo.commit = make_commit(repo.gitdir, "alpha\nbeta\ngamma\n");
  FLEET_CHECK(!repo.commit.empty());
  write_file(fs::path(repo.gitdir) / "refs" / "heads" / "main", repo.commit + "\n");
  write_file(repo.registry, std::string("{\n  \"projects\": [\n    {\"id\": ") + jsonStr(slug) +
                                ", \"name\": \"Demo\", \"dir\": " + jsonStr(repo.dir) +
                                "}\n  ]\n}\n");
  return repo;
}

// ---------------------------------------------------------- wire helpers

// Read one pkt's length from four hex digits at pos; false when not hex.
bool pktLen(const std::string& s, std::size_t pos, std::int32_t& out) {
  if (pos + 4 > s.size()) {
    return false;
  }
  out = 0;
  for (int i = 0; i < 4; ++i) {
    const char c = s[pos + static_cast<std::size_t>(i)];
    int v;
    if (c >= '0' && c <= '9')
      v = c - '0';
    else if (c >= 'a' && c <= 'f')
      v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      v = c - 'A' + 10;
    else
      return false;
    out = out * 16 + v;
  }
  return true;
}

// The payload of every pkt in order. Flush (0000) and delim (0001) carry no
// payload and are skipped, so this is the list of meaningful lines.
std::vector<std::string> pkt_payloads(const std::string& bytes) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos + 4 <= bytes.size()) {
    std::int32_t len;
    if (!pktLen(bytes, pos, len))
      break;
    if (len < 4) {
      pos += 4;
      continue;
    }
    if (pos + static_cast<std::size_t>(len) > bytes.size())
      break;
    out.push_back(bytes.substr(pos + 4, static_cast<std::size_t>(len) - 4));
    pos += static_cast<std::size_t>(len);
  }
  return out;
}

bool contains(const std::string& hay, const std::string& needle) {
  return hay.find(needle) != std::string::npos;
}

// Pull the pack back out of a fetch answer: walk the pkts, find the
// "packfile\n" line, then gather every sideband-channel-1 payload after it.
std::string sideband_pack(const std::string& answer) {
  std::string pack;
  std::size_t pos = 0;
  bool inPack = false;
  while (pos + 4 <= answer.size()) {
    std::int32_t len;
    if (!pktLen(answer, pos, len))
      break;
    if (len == 0) {
      pos += 4;
      if (inPack)
        break; // the flush ends the answer
      continue;
    }
    if (len == 1) {
      pos += 4; // the delimiter between sections
      continue;
    }
    if (len < 4 || pos + static_cast<std::size_t>(len) > answer.size())
      break;
    const std::string payload = answer.substr(pos + 4, static_cast<std::size_t>(len) - 4);
    pos += static_cast<std::size_t>(len);
    if (!inPack) {
      if (payload == "packfile\n")
        inPack = true;
    } else if (!payload.empty() && static_cast<std::uint8_t>(payload[0]) == 1u) {
      // v2Sideband prefixes the channel as a raw byte (0x01), not the ASCII '1'.
      pack.append(payload, 1, std::string::npos);
    }
  }
  return pack;
}

// The object count from a pack header: magic, version, then the count as a
// big-endian word. Zero when the bytes are not a pack.
std::uint32_t pack_object_count(const std::string& pack) {
  if (pack.size() < 12 || pack.compare(0, 4, "PACK", 4) != 0) {
    return 0;
  }
  return (static_cast<std::uint32_t>(static_cast<unsigned char>(pack[8])) << 24) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(pack[9])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(pack[10])) << 8) |
         static_cast<std::uint32_t>(static_cast<unsigned char>(pack[11]));
}

// Build a v2 request body with the repo's own builder, so a test sends the
// same bytes wire.cpp would.
std::string build_request(const std::string& command, const std::vector<std::string>& args) {
  std::vector<std::uint8_t> bytes;
  std::string error;
  FLEET_CHECK(gc::v2BuildRequest(command, std::vector<std::string>{}, args, bytes, error));
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace

// One pkt-line of exactly this payload.
std::string pkt(const std::string& payload) {
  char head[5];
  std::snprintf(head, sizeof head, "%04x", 4 + static_cast<unsigned>(payload.size()));
  return std::string(head, 4) + payload;
}

// A three-object pack (blob, tree, commit) with the given parents, written
// loose on the way so the ids exist the way the repository states them. The
// commit oid comes back for the command row.
std::string make_test_pack(const std::string& objectsDir, const std::vector<std::string>& parents,
                           const std::string& body, std::string& commitOid) {
  std::string why;
  gc::ObjectId blobId;
  if (!gc::looseObjectWrite(objectsDir, gc::ObjectKind::Blob, body, blobId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::TreeObject tree;
  gc::TreeEntry entry;
  entry.mode = "100644";
  entry.name = "file.txt";
  entry.id = blobId;
  tree.entries.push_back(entry);
  std::string treeBytes;
  if (!gc::treeSerialize(tree, treeBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId treeId;
  if (!gc::looseObjectWrite(objectsDir, gc::ObjectKind::Tree, treeBytes, treeId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::CommitObject commit;
  commit.tree = treeId;
  for (const std::string& parent : parents) {
    gc::ObjectId id;
    if (gc::ObjectId::parse(parent, id)) {
      commit.parents.push_back(id);
    }
  }
  commit.author = gc::Person{"Tester", "tester@fleet.invalid", 3000, "+0000"};
  commit.committer = commit.author;
  commit.message = "the push under test";
  std::string commitBytes;
  if (!gc::commitSerialize(commit, commitBytes, why)) {
    FLEET_CHECK(false);
    return {};
  }
  gc::ObjectId commitId;
  if (!gc::looseObjectWrite(objectsDir, gc::ObjectKind::Commit, commitBytes, commitId, why)) {
    FLEET_CHECK(false);
    return {};
  }
  commitOid = commitId.to_hex();
  std::vector<gc::LooseForPack> records;
  gc::LooseForPack blobRecord;
  blobRecord.kind = gc::RecordKind::Blob;
  blobRecord.content.assign(body.begin(), body.end());
  records.push_back(blobRecord);
  gc::LooseForPack treeRecord;
  treeRecord.kind = gc::RecordKind::Tree;
  treeRecord.content.assign(treeBytes.begin(), treeBytes.end());
  records.push_back(treeRecord);
  gc::LooseForPack commitRecord;
  commitRecord.kind = gc::RecordKind::Commit;
  commitRecord.content.assign(commitBytes.begin(), commitBytes.end());
  records.push_back(commitRecord);
  std::vector<std::uint8_t> packed;
  std::vector<gc::IndexEntry> entries;
  if (!gc::writePack(records, packed, entries)) {
    FLEET_CHECK(false);
    return {};
  }
  return std::string(reinterpret_cast<const char*>(packed.data()), packed.size());
}

// A receive-pack request body: one command row, its flush, then the pack.
std::string receive_body(const std::string& oldOid, const std::string& newOid,
                         const std::string& name, const std::string& pack) {
  return pkt(oldOid + " " + newOid + " " + name) + std::string("0000") + pack;
}

const std::string kZeroOid(40, '0');

// 1. The advertisement: v0 stands — service marker, flush, ref lines, flush.
// The v2 advertisement stood here until 2026-12-09 and was withdrawn: git's v2
// fetch client demands an acknowledgments section this door never stood up.
// The pin names the v0 shape and the absence of the withdrawn lines.
FLEET_CASE(gwire, advertisement_stands_v0_with_the_service_marker) {
  Scratch scratch("advert");
  const std::string repo = scratch.base + "/repo.git";
  FLEET_CHECK(gc::initBare(repo, "main"));
  const std::string commit = make_commit(repo, "hello\n");
  FLEET_CHECK(!commit.empty());
  write_file(fs::path(repo) / "refs" / "heads" / "main", commit + "\n");

  const gc::ServeLayout layout = gc::layoutOf(repo);
  FLEET_CHECK(layout.readable);
  FLEET_CHECK(layout.bare);

  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveInfoRefs(layout, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  const std::vector<std::string> pkts = pkt_payloads(text);
  // The real grammar git 2.55's client reads on a marker-only advertisement:
  // the service marker, a flush, one line per ref, a closing flush.
  FLEET_CHECK_EQ(pkts.size(), 3u);
  FLEET_CHECK_EQ(pkts[0], std::string("# service=git-upload-pack\n"));
  FLEET_CHECK_EQ(pkts[1], commit + " HEAD\n");
  FLEET_CHECK_EQ(pkts[2], commit + " refs/heads/main\n");
  // The withdrawn v2 lines never come back.
  FLEET_CHECK(text.find("version 2\n") == std::string::npos);
  FLEET_CHECK(text.find("agent=fleet-cpp\n") == std::string::npos);
  const std::size_t want =
      (4u + pkts[0].size()) + 4u + (4u + pkts[1].size()) + (4u + pkts[2].size()) + 4u;
  FLEET_CHECK_EQ(text.size(), want);
}

// 1b. An empty repository: the unborn HEAD resolves to no oid and git's own
// advertisement names no unborn ref, so this ad is the marker, the flush that
// ends the marker section, and the flush that ends the empty ref list — no
// empty-hex line a client could mistake for a ref. The empty clone in
// test_gitcore_interop.cpp witnesses that the operator's git accepts this shape.
FLEET_CASE(gwire, empty_repo_advertisement_carries_only_marker_and_flushes) {
  Scratch scratch("advert-empty");
  const std::string repo = scratch.base + "/repo.git";
  FLEET_CHECK(gc::initBare(repo, "main"));
  const gc::ServeLayout layout = gc::layoutOf(repo);
  FLEET_CHECK(layout.readable);
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveInfoRefs(layout, out);
  FLEET_CHECK(r.ok());
  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK_EQ(text, pkt("# service=git-upload-pack\n") + std::string("00000000"));
}

// 2. ls-refs answers the reference table with the oid the ref carries.
FLEET_CASE(gwire, lsrefs_answers_the_head_with_its_oid) {
  Scratch scratch("lsrefs");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);
  FLEET_CHECK(layout.readable);

  const std::string body = build_request("ls-refs", {"ref-prefix refs/heads/\n"});
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK(contains(text, repo.commit + " refs/heads/main"));
}

// 3. A fetch of the commit walks commit -> tree -> blob: the pack holds three.
FLEET_CASE(gwire, fetch_walks_commit_tree_and_blob) {
  Scratch scratch("fetchwalk");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body = build_request("fetch", {"want " + repo.commit + "\n", "done\n"});
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK(contains(text, "packfile\n"));
  FLEET_CHECK(!contains(text, "ERR want"));
  const std::string pack = sideband_pack(text);
  FLEET_CHECK(pack.size() >= 12u);
  FLEET_CHECK_EQ(pack.compare(0, 4, "PACK", 4), 0);
  // Version 2, then the count: commit + tree + blob.
  FLEET_CHECK(pack[4] == 0 && pack[5] == 0 && pack[6] == 0 && pack[7] == 2);
  FLEET_CHECK_EQ(pack_object_count(pack), 3u);
}

// 4. Every want also sent as a have: the empty-pack answer, no PACK bytes.
FLEET_CASE(gwire, fetch_all_haves_sends_the_empty_pack) {
  Scratch scratch("fetchhave");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body = build_request(
      "fetch", {"want " + repo.commit + "\n", "have " + repo.commit + "\n", "done\n"});
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK(contains(text, "packfile\n"));
  FLEET_CHECK(!contains(text, "ERR want"));
  FLEET_CHECK_EQ(sideband_pack(text).size(), 0u);
}

// 4b. A want the client also names as a have: the door owes nothing for it, so
// the answer is the marker and the flush, never an ERR line for an object the
// client already carries.
FLEET_CASE(gwire, v2_want_that_is_a_have_owes_no_err) {
  Scratch scratch("fetchhavev2");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);
  const std::string fake = "0123456789abcdef0123456789abcdef01234567";
  const std::string body =
      build_request("fetch", {"want " + fake + "\n", "have " + fake + "\n", "done\n"});
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());
  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK(contains(text, "packfile\n"));
  FLEET_CHECK(!contains(text, "ERR want"));
}

// 4c. An ask over the line cap is refused with words before anything is gathered.
FLEET_CASE(gwire, v0_ask_over_the_line_cap_is_refused) {
  Scratch scratch("fetchcapv0");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);
  std::string body;
  for (unsigned i = 0; i < 4097u; ++i) {
    body += pkt("want " + repo.commit + "\n");
  }
  body += pkt("done\n");
  body += "0000";
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(static_cast<int>(r.code), static_cast<int>(fleet::Code::BadArgs));
  FLEET_CHECK(contains(r.message, "4096"));
}

// 4d. The same cap on the v2 road, which parses the same ask a different way.
FLEET_CASE(gwire, v2_ask_over_the_line_cap_is_refused) {
  Scratch scratch("fetchcapv2");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);
  std::vector<std::string> args;
  for (unsigned i = 0; i < 4097u; ++i) {
    args.push_back("want " + repo.commit + "\n");
  }
  args.push_back("done\n");
  const std::string body = build_request("fetch", args);
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(static_cast<int>(r.code), static_cast<int>(fleet::Code::BadArgs));
  FLEET_CHECK(contains(r.message, "4096"));
}

// 5. A want the store does not carry: the ERR line, and no pack.
// The answered-pack cap (serve.cpp:49, enforced at :628) guards the RAM
// hazard its own comment at :696-700 names: no answer stands over 256 MiB.
// The pin drives a gather past the cap - one incompressible blob over the
// width, wanted by name - and the refusal must name the cap. Incompressible
// on purpose: a compressible body would pack down under the cap and test
// nothing. Cost, stated: ~257 MiB of random bytes, hashed and deflated
// twice (loose, then in the answer). This is the milestone pin the cap had
// never carried, and the price of naming it.
FLEET_CASE(gwire, an_answered_pack_over_the_cap_is_refused_naming_the_cap) {
  Scratch scratch("answercap");
  const Repo repo = make_repo_under(scratch, "demo");
  std::mt19937 rng(20261214u);
  std::string fat(257u * 1024u * 1024u, '\0');
  for (std::size_t i = 0; i + 4 <= fat.size(); i += 4) {
    const std::uint32_t w = rng();
    fat[i] = static_cast<char>(w & 0xff);
    fat[i + 1] = static_cast<char>((w >> 8) & 0xff);
    fat[i + 2] = static_cast<char>((w >> 16) & 0xff);
    fat[i + 3] = static_cast<char>((w >> 24) & 0xff);
  }
  gc::ObjectId blobId;
  std::string why;
  FLEET_CHECK(gc::looseObjectWrite(repo.gitdir + "/objects", gc::ObjectKind::Blob, fat, blobId, why));
  const std::string body = build_request("fetch", {"want " + blobId.to_hex() + "\n", "done\n"});
  gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-upload-pack", body, reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(contains(r.message, "answered-pack cap"));
}
FLEET_CASE(gwire, fetch_missing_want_answers_err) {
  Scratch scratch("fetchmiss");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);
  const std::string absent(40, 'a'); // a well-formed id nothing holds

  const std::string body = build_request("fetch", {"want " + absent + "\n", "done\n"});
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok()); // the answer stands; it simply says ERR

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK(contains(text, "ERR want " + absent));
  FLEET_CHECK(!contains(text, "packfile\n"));
}

// 5b. The v0 fetch answer opens with the NAK line the stateless client waits
// for before its packet reader will accept the pack: PACK as a pkt-line header
// is what kills a client that gets a bare pack.
FLEET_CASE(gwire, v0_fetch_answer_opens_with_the_nak_before_the_pack) {
  Scratch scratch("v0nak");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body = pkt("want " + repo.commit + "\n") + pkt("done\n");
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK_EQ(text.compare(0, 8, "0008NAK\n"), 0);
  FLEET_CHECK_EQ(text.compare(8, 4, "PACK", 4), 0);
}

// 5c. With the side-band carrier on the want line, the same opening NAK rides
// inside the first side-band frame instead of standing raw.
FLEET_CASE(gwire, v0_fetch_with_side_band_carrier_frames_the_nak) {
  Scratch scratch("v0nakframe");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body = pkt("want " + repo.commit + " side-band-64k\n") + pkt("done\n");
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  // The ack stands bare where git stands it; the side-band carries the pack
  // and its progress, never the ack.
  FLEET_CHECK_EQ(text.compare(0, 8, "0008NAK\n"), 0);
  FLEET_CHECK(out.size() > 17u);
  FLEET_CHECK_EQ(out[12], 1u); // the first pack frame's channel byte
  FLEET_CHECK_EQ(text.compare(13, 4, "PACK", 4), 0);
}

// 5e. The all-haves ask on the v0 road still owes its pack: the empty pack
// stands where a real pack would, so a reader never waits on an answer that
// ends after the ack.
FLEET_CASE(gwire, v0_fetch_all_haves_still_owes_a_pack) {
  Scratch scratch("v0allhaves");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body =
      pkt("want " + repo.commit + "\n") + pkt("have " + repo.commit + "\n") + pkt("done\n");
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK_EQ(text.compare(0, 8, "0008NAK\n"), 0);
  FLEET_CHECK_EQ(text.compare(8, 4, "PACK", 4), 0);
  // The empty pack: 12-byte header, no records, 20-byte trailer.
  FLEET_CHECK_EQ(out.size(), 8u + 32u);
}

// 5f. A have the server also holds is acknowledged, not Nak'd: the ack line
// carries the oid the walk met first, so a client that shares history never
// hears the NAK that reads as "nothing in common".
FLEET_CASE(gwire, v0_fetch_acks_the_common_base) {
  Scratch scratch("ackbase");
  const std::string dir = scratch.base + "/repo.git";
  FLEET_CHECK(gc::initBare(dir, "main"));
  const std::string first = make_commit(dir, "alpha\n");
  const std::string second = make_child_commit(dir, first, "beta\n");
  FLEET_CHECK(!first.empty());
  FLEET_CHECK(!second.empty());
  write_file(fs::path(dir) / "refs" / "heads" / "main", second + "\n");

  const std::string body =
      pkt("want " + second + "\n") + pkt("have " + first + "\n") + pkt("done\n");
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(gc::layoutOf(dir), body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  const std::string ackPkt = pkt("ACK " + first + "\n");
  FLEET_CHECK_EQ(text.compare(0, ackPkt.size(), ackPkt), 0);
  // The raw road: the pack stands right behind the ack line.
  FLEET_CHECK_EQ(text.compare(ackPkt.size(), 4, "PACK", 4), 0);
}

// 5d. git's real want line when the advertisement carried caps: "want <oid>"
// then NUL then a space-separated cap list. The id ends at the NUL, not at the
// first space inside the cap list; picking the space would swallow the NUL and
// the first cap into the id and refuse a real client by name.
FLEET_CASE(gwire, v0_fetch_want_with_nul_caps_stands) {
  Scratch scratch("v0nulcaps");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::ServeLayout layout = gc::layoutOf(repo.dir);

  const std::string body =
      pkt("want " + repo.commit + "\0agent=git/2.55.0 thin-pack\n") + pkt("done\n");
  std::vector<std::uint8_t> out;
  const fleet::Result r = gc::serveUploadPack(layout, body, out);
  FLEET_CHECK(r.ok());

  const std::string text(reinterpret_cast<const char*>(out.data()), out.size());
  FLEET_CHECK_EQ(text.compare(0, 8, "0008NAK\n"), 0);
  FLEET_CHECK_EQ(text.compare(8, 4, "PACK", 4), 0);
}

// 6. An unknown slug: the refusal names the slug and says what to check.
FLEET_CASE(gwire, unknown_slug_is_refused_with_words) {
  Scratch scratch("unknown");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("GET", "/git/nope/info/refs?service=git-upload-pack", "", reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(static_cast<int>(r.code), static_cast<int>(fleet::Code::BadArgs));
  FLEET_CHECK(contains(r.message, "nope"));
  FLEET_CHECK_EQ(reply.status, 400);
  FLEET_CHECK(contains(std::string(reply.bytes.begin(), reply.bytes.end()), "nope"));
}

// 7. A directory that is not a repository: refused with what is missing.
FLEET_CASE(gwire, non_repository_directory_is_refused) {
  Scratch scratch("nonrepo");
  const std::string bare = scratch.base + "/notarepo";
  fs::create_directories(bare);
  const std::string registry = scratch.base + "/registry.json";
  write_file(registry,
             std::string("{\n  \"projects\": [\n    {\"id\": \"x\", \"name\": \"X\", \"dir\": ") +
                 jsonStr(bare) + "}\n  ]\n}\n");
  const gc::Doors doors(registry);
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("GET", "/git/x/info/refs?service=git-upload-pack", "", reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(contains(r.message, "git repository"));
  FLEET_CHECK_EQ(reply.status, 500); // StoreRejected maps to 500
}

// 7b. The registry and the studio name protected branches short, as the UI
// carries them; the wire names refs in full, so the door normalizes at the
// edge and a short name arrives as the ref it stands for.
FLEET_CASE(gwire, registry_short_protected_names_become_full_refs) {
  Scratch scratch("regnorm");
  const fs::path reg = scratch.base + "/registry.json";
  write_file(
      reg, "{\n  \"projects\": [\n    {\"id\": \"demo\", \"name\": \"Demo\", \"dir\": \"/nowhere\","
           " \"protected_branches\": [\"main\", \"refs/heads/topic\"]}\n  ]\n}\n");
  std::vector<gc::ServeProject> rows;
  std::string why;
  FLEET_CHECK(gc::loadRegistry(reg.string(), rows, why));
  FLEET_CHECK_EQ(rows.size(), 1u);
  FLEET_CHECK_EQ(rows[0].protectedBranches.size(), 2u);
  FLEET_CHECK_EQ(rows[0].protectedBranches[0], std::string("refs/heads/main"));
  FLEET_CHECK_EQ(rows[0].protectedBranches[1], std::string("refs/heads/topic"));
}

// 8. The write service's advertisement: the v0 marker and its flush, then the
// ref lines. Slice 2 owns this door; slice 1 refused it.
FLEET_CASE(gwire, receive_service_advertises_v0) {
  Scratch scratch("recvadv");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("GET", "/git/demo/info/refs?service=git-receive-pack", "", reply);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(reply.status, 200);
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "# service=git-receive-pack"));
  FLEET_CHECK(contains(text, repo.commit + " refs/heads/main"));
  // The write service must advertise report-status on the first ref line, split
  // from the ref name by a NUL byte. A client that never sees the capability
  // cannot read the report-status reply and refuses the whole push.
  const std::string head = repo.commit + " refs/heads/main";
  const std::size_t at = text.find(head);
  FLEET_CHECK(at != std::string::npos);
  FLEET_CHECK(text.compare(at + head.size(), 14, std::string("\0report-status", 14)) == 0);
  // The caps end at the LF git's parser reads to; a line that runs past its pkt
  // without one is a line git drops, and a dropped ref is a ref a push cannot
  // name. Real git caught this the hard way (slice 3); the pin stands guard.
  FLEET_CHECK_EQ(text[at + head.size() + 14], '\n');
}

// 8c. Every ref line stands in the same shape: oid, name, NUL, caps-or-none,
// LF. A second ref with no caps of its own is the shape git expects to read.
FLEET_CASE(gwire, every_advertised_ref_line_ends_in_nul_caps_and_lf) {
  Scratch scratch("recvlines");
  const Repo repo = make_repo_under(scratch, "demo");
  write_file(fs::path(repo.gitdir) / "refs" / "heads" / "other", repo.commit + "\n");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("GET", "/git/demo/info/refs?service=git-receive-pack", "", reply);
  FLEET_CHECK(r.ok());
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  const std::string first = repo.commit + " refs/heads/main\0report-status\n";
  const std::string second = repo.commit + " refs/heads/other\0\n";
  FLEET_CHECK(text.find(first) != std::string::npos);
  FLEET_CHECK(text.find(second) != std::string::npos);
}

// 8b. A service this door does not serve: the refusal names both that it serves.
FLEET_CASE(gwire, unknown_service_is_refused) {
  Scratch scratch("svc");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("GET", "/git/demo/info/refs?service=git-calves-foot", "", reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(contains(r.message, "git-upload-pack"));
  FLEET_CHECK(contains(r.message, "git-receive-pack"));
}

// 9. A command this door does not answer: refused, naming the command.
FLEET_CASE(gwire, unknown_command_is_refused) {
  Scratch scratch("command");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  const std::string body = build_request("receive-pack", {});
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-upload-pack", body, reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(contains(r.message, "receive-pack"));
  FLEET_CHECK(contains(r.message, "ls-refs"));
}

// 10. The wrong method on the POST door: refused.
FLEET_CASE(gwire, wrong_method_is_refused) {
  Scratch scratch("method");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("GET", "/git/demo/git-upload-pack", "", reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(contains(r.message, "POST"));
}

// 11. Both layouts serve: a bare repo and a worktree-shaped one alike.
FLEET_CASE(gwire, bare_and_worktree_layouts_both_serve) {
  Scratch scratch("layouts");
  // A worktree-shaped layout: the git dir lives at .git/ inside the project dir.
  const std::string project = scratch.base + "/project";
  const std::string gitdir = project + "/.git";
  FLEET_CHECK(gc::initBare(gitdir, "main"));
  const std::string commit = make_commit(gitdir, "worktree body\n");
  FLEET_CHECK(!commit.empty());
  write_file(fs::path(gitdir) / "refs" / "heads" / "main", commit + "\n");
  const std::string registry = scratch.base + "/registry.json";
  write_file(registry,
             std::string("{\n  \"projects\": [\n    {\"id\": \"wt\", \"name\": \"Wt\", \"dir\": ") +
                 jsonStr(project) + "}\n  ]\n}\n");

  const gc::ServeLayout layout = gc::layoutOf(project);
  FLEET_CHECK(layout.readable);
  FLEET_CHECK(!layout.bare); // .git/HEAD stands: a worktree, not a bare repo
  // Path equality, not string equality: on Windows the layout hand-backs a
  // backslash path where this string was built with forward slashes. The pin
  // is "the gitdir IS the project's .git", which path comparison keeps exact.
  FLEET_CHECK(fs::path(layout.gitdir) == fs::path(gitdir));

  const gc::Doors doors(registry);
  const std::string body = build_request("ls-refs", {"ref-prefix refs/heads/\n"});
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/wt/git-upload-pack", body, reply);
  FLEET_CHECK(r.ok());
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, commit + " refs/heads/main"));
}

// 12. Over a real loopback socket: the GET advertisement.
FLEET_CASE(gwire, transport_get_info_refs_over_http) {
  Scratch scratch("transportget");
  const Repo repo = make_repo_under(scratch, "demo");
  fleet::httpsrv::Server srv;
  gc::Doors doors(repo.registry);
  doors.mount(srv);
  const fleet::Result started = srv.start(0);
  FLEET_CHECK(started.ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  fleet::httpclient::ClientResponse resp;
  const fleet::Result got = fleet::httpclient::get(
      "127.0.0.1", port, "/git/demo/info/refs?service=git-upload-pack", resp, 5000);
  FLEET_CHECK(got.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(contains(resp.body, "# service=git-upload-pack\n"));
  FLEET_CHECK(contains(resp.body, "refs/heads/main\n"));
  FLEET_CHECK(contains(resp.body, " HEAD\n"));
  // The withdrawn v2 advertisement never comes back, and the invented grammar
  // never comes back: git's own advertisement shape is the one and only.
  FLEET_CHECK(!contains(resp.body, "version 2\n"));
  FLEET_CHECK(!contains(resp.body, "command=ls-refs"));
}

// 13. Over a real loopback socket: the POST upload-pack ls-refs.
FLEET_CASE(gwire, transport_post_upload_pack_over_http) {
  Scratch scratch("transportpost");
  const Repo repo = make_repo_under(scratch, "demo");
  fleet::httpsrv::Server srv;
  gc::Doors doors(repo.registry);
  doors.mount(srv);
  const fleet::Result started = srv.start(0);
  FLEET_CHECK(started.ok());
  const int port = srv.chosen_port();

  const std::string body = build_request("ls-refs", {"ref-prefix refs/heads/\n"});
  fleet::httpclient::ClientResponse resp;
  const fleet::Result got =
      fleet::httpclient::post("127.0.0.1", port, "/git/demo/git-upload-pack", resp, 5000, body,
                              "application/x-git-upload-pack-request");
  FLEET_CHECK(got.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(contains(resp.body, repo.commit + " refs/heads/main"));
}

// 14. A clean push: the ref moves, the report says ok, and the bytes land.
FLEET_CASE(gwire, receive_clean_push_moves_the_ref) {
  Scratch scratch("recvpush");
  const Repo repo = make_repo_under(scratch, "demo");
  std::string commitOid;
  const std::string pack =
      make_test_pack(repo.gitdir + "/objects", {repo.commit}, "the second commit\n", commitOid);
  const std::string body = receive_body(kZeroOid, commitOid, "refs/heads/second", pack);
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-receive-pack", body, reply);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(reply.status, 200);
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "unpack ok"));
  FLEET_CHECK(contains(text, "ok refs/heads/second"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "second");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, commitOid + "\n");
}

// 15. A protected branch takes a fast-forward only: the rewrite is refused in
// words and the ref stands where it stood.
FLEET_CASE(gwire, receive_protected_branch_refuses_the_rewrite) {
  Scratch scratch("recvprot");
  const Repo repo = make_repo_under(scratch, "demo");
  std::string commitOid;
  const std::string pack = make_test_pack(repo.gitdir + "/objects", {}, "unrelated\n", commitOid);
  const std::string body = receive_body(repo.commit, commitOid, "refs/heads/main", pack);
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-receive-pack", body, reply);
  FLEET_CHECK(r.ok()); // the push was read and answered: a 200 with words inside
  FLEET_CHECK_EQ(reply.status, 200);
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "ng refs/heads/main"));
  FLEET_CHECK(contains(text, "protected"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "main");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, repo.commit + "\n");
}

// 16. An unprotected branch may be rewritten by its owner: the same push that
// is refused on main moves a branch the policy does not guard.
FLEET_CASE(gwire, receive_unprotected_branch_takes_the_rewrite) {
  Scratch scratch("recvunprot");
  const Repo repo = make_repo_under(scratch, "demo");
  std::string firstOid;
  const std::string firstPack = make_test_pack(repo.gitdir + "/objects", {}, "first\n", firstOid);
  std::string secondOid;
  const std::string secondPack =
      make_test_pack(repo.gitdir + "/objects", {}, "second\n", secondOid);
  const gc::Doors doors(repo.registry);
  {
    gc::GitReply reply;
    const fleet::Result r =
        doors.handle("POST", "/git/demo/git-receive-pack",
                     receive_body(kZeroOid, firstOid, "refs/heads/feature", firstPack), reply);
    FLEET_CHECK(r.ok());
  }
  gc::GitReply reply;
  const fleet::Result r =
      doors.handle("POST", "/git/demo/git-receive-pack",
                   receive_body(firstOid, secondOid, "refs/heads/feature", secondPack), reply);
  FLEET_CHECK(r.ok());
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "ok refs/heads/feature"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "feature");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, secondOid + "\n");
}

// 17. A protected branch is not deleted: the row says why and the ref stands.
FLEET_CASE(gwire, receive_protected_branch_refuses_delete) {
  Scratch scratch("recvdel");
  const Repo repo = make_repo_under(scratch, "demo");
  const std::string body = receive_body(repo.commit, kZeroOid, "refs/heads/main", "");
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-receive-pack", body, reply);
  FLEET_CHECK(r.ok());
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "ng refs/heads/main"));
  FLEET_CHECK(contains(text, "protected"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "main");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, repo.commit + "\n");
}

// 18. The lease: an old id that is not what the ref holds refuses the row, and
// the ref stands. The new id is one the pack holds, so only the lease speaks.
FLEET_CASE(gwire, receive_lease_mismatch_refuses_the_row) {
  Scratch scratch("recvlease");
  const Repo repo = make_repo_under(scratch, "demo");
  std::string commitOid;
  const std::string pack =
      make_test_pack(repo.gitdir + "/objects", {repo.commit}, "the third\n", commitOid);
  // main holds repo.commit; the row's old id is a different well-formed id, so
  // the lease is the only thing that can speak.
  const std::string wrongOid(40, 'd');
  const std::string body = receive_body(wrongOid, commitOid, "refs/heads/main", pack);
  const gc::Doors doors(repo.registry);
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-receive-pack", body, reply);
  FLEET_CHECK(r.ok());
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "ng refs/heads/main"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "main");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, repo.commit + "\n");
}

// Incompressible bytes: xorshift64 output, so a pack built over them stays
// over the size it was asked to stand at (the simple zlib writer stores what
// it cannot shrink).
std::string noise(std::size_t n) {
  std::string s(n, '\0');
  std::uint64_t x = 0x9E3779B97F4A7C15ull;
  for (std::size_t i = 0; i < n; ++i) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    s[i] = static_cast<char>(x >> 24);
  }
  return s;
}

// 19. The git rung: a git door asked with a body over its cap is refused with
// the house quartet at 413 — SPEC.md#project-studio stands 512 MiB on a git
// door's request body, and a body past it is a refusal with words, not a
// parse. The body stands one byte over the rung so the boundary is the rung
// itself, not a rounding near it.
FLEET_CASE(gwire, receive_a_body_over_the_git_rung_is_refused_with_the_quartet) {
  Scratch scratch("recvrung");
  const Repo repo = make_repo_under(scratch, "demo");
  const gc::Doors doors(repo.registry);
  const std::size_t rung = 512ull * 1024ull * 1024ull;
  const std::string over(rung + 1, 'x');
  gc::GitReply reply;
  const fleet::Result r = doors.handle("POST", "/git/demo/git-receive-pack", over, reply);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK_EQ(reply.status, 413);
  const std::string text(reply.bytes.begin(), reply.bytes.end());
  FLEET_CHECK(contains(text, "\"code\":\"PAYLOAD_TOO_LARGE\""));
  FLEET_CHECK(contains(text, "\"message\":"));
  FLEET_CHECK(contains(text, "\"detail\":"));
  FLEET_CHECK(contains(text, "\"hint\":"));
}

// 20. The rungs differ: a push whose body stands between the general cap and
// the git cap lands over the wire — over the transport the door used to refuse
// at 1 MiB before the git rung existed, and the report says unpack ok with the
// ref moved. The pack is built over incompressible bytes so it stays over the
// general rung; the case is the crossing, not the pack.
FLEET_CASE(gwire, a_push_between_the_rungs_lands_over_the_wire) {
  Scratch scratch("rungcross");
  const Repo repo = make_repo_under(scratch, "demo");
  std::string commitOid;
  const std::string pack =
      make_test_pack(repo.gitdir + "/objects", {}, noise(2ull * 1024 * 1024), commitOid);
  FLEET_CHECK(pack.size() > 1024 * 1024); // the crossing is real
  const std::string body = receive_body(kZeroOid, commitOid, "refs/heads/second", pack);
  fleet::httpsrv::Server srv;
  gc::Doors doors(repo.registry);
  doors.mount(srv);
  const fleet::Result started = srv.start(0);
  FLEET_CHECK(started.ok());
  fleet::httpclient::ClientResponse resp;
  const fleet::Result got =
      fleet::httpclient::post("127.0.0.1", srv.chosen_port(), "/git/demo/git-receive-pack", resp,
                              5000, body, "application/x-git-receive-pack-request");
  FLEET_CHECK(got.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const std::string text(resp.body.begin(), resp.body.end());
  FLEET_CHECK(contains(text, "unpack ok"));
  FLEET_CHECK(contains(text, "ok refs/heads/second"));
  std::ifstream refFile(fs::path(repo.gitdir) / "refs" / "heads" / "second");
  std::string held((std::istreambuf_iterator<char>(refFile)), std::istreambuf_iterator<char>());
  FLEET_CHECK_EQ(held, commitOid + "\n");
}

// 21. No other door's limit moves: the same body that lands at a git door is
// refused at a non-git door over its own cap — the general rung stands where
// it stood (1 MiB, pinned by webhygiene's client/body-cap parity case), and
// the refusal keeps the transport's own answer shape. Wire-level and
// timing-sensitive: a server that answers and closes while the peer's body is
// still in flight has its refusal reset away unread — the Linux gate measured
// exactly that on 2026-12-12 while a Windows run saw a clean 413 — so the
// Linux run is the verdict for this case, and a Windows-only green proves
// nothing.
FLEET_CASE(gwire, a_non_git_door_still_refuses_over_its_own_cap) {
  fleet::httpsrv::Server srv;
  srv.route("/echo-cap",
            [](const fleet::http::Request&, fleet::http::Response& res) { res.body = "ok\n"; });
  const fleet::Result started = srv.start(0);
  FLEET_CHECK(started.ok());
  const std::string body(2ull * 1024 * 1024, 'x'); // over the general rung, under the git rung
  fleet::httpclient::ClientResponse resp;
  const fleet::Result got = fleet::httpclient::post("127.0.0.1", srv.chosen_port(), "/echo-cap",
                                                    resp, 5000, body, "application/octet-stream");
  FLEET_CHECK(got.ok());
  FLEET_CHECK_EQ(resp.status, 413);
}
