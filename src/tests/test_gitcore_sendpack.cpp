// src/tests/test_gitcore_sendpack.cpp — the client half of the push wire:
// the command section the delta set's pack rides behind, and the walk that
// decides the set. Stood on the object layer's own framing and the pack
// writer's own bytes, so a round trip here is a round trip through the same
// primitives receive.cpp and objectstore.h stand on.

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "core/http_server.hpp"
#include "core/test.hpp"
#include "gitcore/fetch_http_fleet.hpp"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"
#include "gitcore/sendpack_ask.h"
#include "gitcore/sendpack_wire.h"
#include "gitcore/wire.h"

namespace {

using ols::gitcore::CommitObject;
using ols::gitcore::IndexEntry;
using ols::gitcore::LooseForPack;
using ols::gitcore::ObjectId;
using ols::gitcore::Person;
using ols::gitcore::RecordKind;
using ols::gitcore::SendPackMove;
using ols::gitcore::TreeEntry;
using ols::gitcore::TreeObject;

const std::string kNull = std::string(40, '0');

std::string oidOf(const std::string& kind, const std::string& content) {
  // The NUL is pushed a char at a time: a "\0" literal ends the string, so
  // kind + "\0" would silently drop the separator the hash is over.
  const std::string raw =
      kind + " " + std::to_string(content.size()) + std::string(1, '\0') + content;
  std::string hex;
  ols::gitcore::sha1Hex(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size(), hex);
  return hex;
}

std::string contentOf(const LooseForPack& p) {
  return std::string(p.content.begin(), p.content.end());
}

ObjectId idOf(const std::string& hex) {
  ObjectId id;
  ObjectId::parse(hex, id);
  return id;
}

// A store stood on disk the way a fetch leaves one: the pack and its idx in
// objects/pack/. Built from the writer's own bytes so the walk reads through
// the pack road, not a loose road this file would have to hand-roll.
class PackStore {
public:
  explicit PackStore(const std::string& tag) {
    root_ = std::filesystem::temp_directory_path() / ("fleet-gsend-" + tag);
    std::filesystem::remove_all(root_);
    pack_dir_ = root_ / "objects" / "pack";
    std::filesystem::create_directories(pack_dir_);
  }
  ~PackStore() { std::filesystem::remove_all(root_); }
  PackStore(const PackStore&) = delete;
  PackStore& operator=(const PackStore&) = delete;

  std::string stand(const std::vector<LooseForPack>& objects) {
    std::vector<std::uint8_t> pack;
    std::vector<IndexEntry> entries;
    std::string error;
    if (!ols::gitcore::writePack(objects, pack, entries)) {
      throw std::runtime_error(std::string("writePack refused: ") + error);
    }
    std::sort(entries.begin(), entries.end(),
              [](const IndexEntry& a, const IndexEntry& b) { return a.oid.hex < b.oid.hex; });
    std::array<std::uint8_t, 20> trail{};
    for (std::size_t i = 0; i < 20; ++i) {
      trail[i] = pack[pack.size() - 20 + i];
    }
    std::vector<std::uint8_t> idx;
    if (!ols::gitcore::writeIdx(entries, trail, idx, error)) {
      throw std::runtime_error(std::string("writeIdx refused: ") + error);
    }
    write_file(pack_dir_ / "sendpack-test.pack", pack);
    write_file(pack_dir_ / "sendpack-test.idx", idx);
    return (root_ / "objects").string();
  }

private:
  static void write_file(const std::filesystem::path& path,
                         const std::vector<std::uint8_t>& bytes) {
    std::FILE* f = std::fopen(path.string().c_str(), "wb");
    if (f == nullptr) {
      throw std::runtime_error("cannot write " + path.string());
    }
    if (!bytes.empty()) {
      std::fwrite(bytes.data(), 1, bytes.size(), f);
    }
    std::fclose(f);
  }
  std::filesystem::path root_, pack_dir_;
};

// The fixture graph: one blob, one tree holding it, two commits sharing the
// tree. C1 is the remote's tip; C2 the local one to push.
struct Graph {
  std::vector<LooseForPack> objects;
  std::string blob, tree, c1, c2;
};

Graph graph() {
  Graph g;
  const std::string blob_text = "hello";
  g.blob = oidOf("blob", blob_text);
  LooseForPack blob;
  blob.kind = RecordKind::Blob;
  blob.content.assign(blob_text.begin(), blob_text.end());
  g.objects.push_back(blob);

  TreeObject to;
  to.entries.push_back(TreeEntry{"100644", "a.txt", idOf(g.blob)});
  std::string tree_content;
  std::string error;
  if (!ols::gitcore::treeSerialize(to, tree_content, error)) {
    throw std::runtime_error("treeSerialize refused: " + error);
  }
  g.tree = oidOf("tree", tree_content);
  LooseForPack tree;
  tree.kind = RecordKind::Tree;
  tree.content.assign(tree_content.begin(), tree_content.end());
  g.objects.push_back(tree);

  const Person who{"t", "t@example", 0, "+0000"};
  CommitObject c1obj;
  c1obj.tree = idOf(g.tree);
  c1obj.author = who;
  c1obj.committer = who;
  c1obj.message = "one";
  std::string c1_content;
  if (!ols::gitcore::commitSerialize(c1obj, c1_content, error)) {
    throw std::runtime_error("commitSerialize refused: " + error);
  }
  g.c1 = oidOf("commit", c1_content);
  LooseForPack c1;
  c1.kind = RecordKind::Commit;
  c1.content.assign(c1_content.begin(), c1_content.end());
  g.objects.push_back(c1);

  CommitObject c2obj = c1obj;
  c2obj.message = "two";
  std::string c2_content;
  if (!ols::gitcore::commitSerialize(c2obj, c2_content, error)) {
    throw std::runtime_error("commitSerialize refused: " + error);
  }
  g.c2 = oidOf("commit", c2_content);
  LooseForPack c2;
  c2.kind = RecordKind::Commit;
  c2.content.assign(c2_content.begin(), c2_content.end());
  g.objects.push_back(c2);
  return g;
}

} // namespace

FLEET_CASE(gsend, command_section_frames_moves_then_flush) {
  std::vector<SendPackMove> moves;
  moves.push_back(SendPackMove{kNull, std::string(40, 'a'), "refs/heads/main"});
  moves.push_back(SendPackMove{std::string(40, 'a'), std::string(40, 'b'), "refs/heads/dev"});
  // An empty old id is the caller's way of saying the remote holds nothing;
  // the wire states it the way git states it — the null sha, forty zeros.
  // The oracle's receive-pack refused the empty form outright.
  moves.push_back(SendPackMove{std::string(), std::string(40, 'c'), "refs/heads/new"});
  std::vector<std::uint8_t> out;
  std::string error;
  FLEET_CHECK(ols::gitcore::sendPackCommandSection(moves, out, error));
  ols::gitcore::PktReader reader(out.data(), out.size());
  ols::gitcore::PktKind kind;
  std::string_view payload;
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Data);
  // The capabilities ride the first command line after a NUL, the shape the
  // oracle's trace showed and our receive side reads.
  FLEET_CHECK(payload == kNull + " " + std::string(40, 'a') + " refs/heads/main" +
                             std::string(1, '\0') + " report-status");
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Data);
  FLEET_CHECK(payload == std::string(40, 'a') + " " + std::string(40, 'b') + " refs/heads/dev");
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Data);
  FLEET_CHECK(payload == kNull + " " + std::string(40, 'c') + " refs/heads/new");
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Flush);
  const std::vector<SendPackMove> none;
  FLEET_CHECK(!ols::gitcore::sendPackCommandSection(none, out, error));
  FLEET_CHECK(!error.empty());
}

FLEET_CASE(gsend, delta_walk_excludes_what_the_remote_holds) {
  const Graph g = graph();
  PackStore store("excl");
  const std::string dir = store.stand(g.objects);
  std::vector<LooseForPack> out;
  std::string error;
  FLEET_CHECK(ols::gitcore::sendPackDelta(dir, {g.c2}, {g.c1}, out, error));
  FLEET_CHECK_EQ(out.size(), std::size_t{1});
  FLEET_CHECK(out[0].kind == RecordKind::Commit);
  FLEET_CHECK(contentOf(out[0]).find("\n\ntwo") != std::string::npos);
  std::vector<LooseForPack> whole;
  FLEET_CHECK(ols::gitcore::sendPackDelta(dir, {g.c1}, {}, whole, error));
  FLEET_CHECK_EQ(whole.size(), std::size_t{3});
}

FLEET_CASE(gsend, body_stands_section_then_pack) {
  const Graph g = graph();
  PackStore store("body");
  const std::string dir = store.stand(g.objects);
  std::vector<SendPackMove> moves;
  moves.push_back(SendPackMove{kNull, g.c1, "refs/heads/main"});
  std::vector<std::uint8_t> body;
  std::string error;
  FLEET_CHECK(ols::gitcore::sendPackBody(dir, moves, {g.c1}, {}, body, error));
  ols::gitcore::PktReader reader(body.data(), body.size());
  ols::gitcore::PktKind kind;
  std::string_view payload;
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Data);
  FLEET_CHECK(payload ==
              kNull + " " + g.c1 + " refs/heads/main" + std::string(1, '\0') + " report-status");
  FLEET_CHECK(reader.next(kind, payload, error));
  FLEET_CHECK(kind == ols::gitcore::PktKind::Flush);
  const std::size_t pack_at = reader.position();
  FLEET_CHECK(body.size() > pack_at + 4);
  const std::uint8_t head = body[pack_at];
  FLEET_CHECK(head == 'P');
  std::vector<LooseForPack> delta;
  FLEET_CHECK(ols::gitcore::sendPackDelta(dir, {g.c1}, {}, delta, error));
  std::vector<std::uint8_t> pack;
  std::vector<IndexEntry> entries;
  FLEET_CHECK(ols::gitcore::writePack(delta, pack, entries));
  FLEET_CHECK(body.size() - pack_at == pack.size());
  FLEET_CHECK_EQ(std::memcmp(body.data() + pack_at, pack.data(), pack.size()), 0);
}

FLEET_CASE(gsend, report_reads_unpack_and_ref_lines) {
  std::vector<std::uint8_t> bytes;
  std::string error;
  FLEET_CHECK(ols::gitcore::pktWrite("unpack ok\n", bytes, error));
  FLEET_CHECK(ols::gitcore::pktWrite("ok refs/heads/main\n", bytes, error));
  FLEET_CHECK(ols::gitcore::pktWrite("ng refs/heads/dev pre-receive declined\n", bytes, error));
  ols::gitcore::pktFlush(bytes);
  ols::gitcore::SendPackReport report;
  FLEET_CHECK(ols::gitcore::readSendPackReport(bytes.data(), bytes.size(), report, error));
  FLEET_CHECK(report.unpack_ok);
  FLEET_CHECK(report.unpack_reason.empty());
  FLEET_CHECK_EQ(report.refs.size(), std::size_t{2});
  FLEET_CHECK(report.refs[0].first == "refs/heads/main");
  FLEET_CHECK(report.refs[0].second == "ok");
  FLEET_CHECK(report.refs[1].first == "refs/heads/dev");
  FLEET_CHECK(report.refs[1].second == "ng pre-receive declined");

  ols::gitcore::SendPackReport failed_report;
  std::vector<std::uint8_t> failed;
  FLEET_CHECK(ols::gitcore::pktWrite("unpack ng pre-receive declined\n", failed, error));
  FLEET_CHECK(ols::gitcore::readSendPackReport(failed.data(), failed.size(), failed_report, error));
  FLEET_CHECK(!failed_report.unpack_ok);
  FLEET_CHECK(failed_report.unpack_reason == "pre-receive declined");
  FLEET_CHECK_EQ(failed_report.refs.size(), std::size_t{0});

  ols::gitcore::SendPackReport empty_report;
  const std::vector<std::uint8_t> empty;
  FLEET_CHECK(!ols::gitcore::readSendPackReport(empty.data(), empty.size(), empty_report, error));
  FLEET_CHECK(!error.empty());
  ols::gitcore::SendPackReport junk_report;
  std::vector<std::uint8_t> junk;
  FLEET_CHECK(ols::gitcore::pktWrite("hello\n", junk, error));
  FLEET_CHECK(!ols::gitcore::readSendPackReport(junk.data(), junk.size(), junk_report, error));
  FLEET_CHECK(error.find("not the unpack line") != std::string::npos);
}

FLEET_CASE(gsend, delta_walk_refuses_what_is_not_there) {
  const Graph g = graph();
  PackStore store("refuse");
  const std::string dir = store.stand(g.objects);
  std::vector<LooseForPack> out;
  std::string error;
  FLEET_CHECK(!ols::gitcore::sendPackDelta(dir, {std::string(40, 'a')}, {}, out, error));
  FLEET_CHECK(error.find("neither road holds") != std::string::npos);
  FLEET_CHECK(!ols::gitcore::sendPackDelta(dir, {"zz"}, {}, out, error));
  FLEET_CHECK(error.find("not an id") != std::string::npos);
}

FLEET_CASE(gsend, ask_posts_receive_pack_and_reads_report) {
  const Graph g = graph();
  PackStore store("ask");
  const std::string dir = store.stand(g.objects);

  // The remote end of the wire: one route that captures the ask and answers
  // with the report shape receive.cpp writes. A 500 stands in for a door
  // that refuses at the status line.
  struct Captured {
    std::string method;
    std::string path;
    std::string content_type;
    std::string body;
    int status = 200;
  } cap;
  fleet::httpsrv::Server srv;
  srv.route("/probe/git-receive-pack",
            [&cap](const fleet::http::Request& req, fleet::http::Response& res) {
              cap.method = req.method;
              cap.path = req.path;
              if (const std::string* ct = req.header("content-type")) {
                cap.content_type = *ct;
              }
              cap.body.assign(req.body);
              if (cap.status != 200) {
                res.set_status(cap.status);
                return;
              }
              std::string error;
              std::vector<std::uint8_t> bytes;
              ols::gitcore::pktWrite("unpack ok\n", bytes, error);
              ols::gitcore::pktWrite("ok refs/heads/main\n", bytes, error);
              ols::gitcore::pktFlush(bytes);
              res.body.assign(bytes.begin(), bytes.end());
            });
  FLEET_CHECK(srv.start(9391, "127.0.0.1").ok());

  ols::http::FleetHttpFetch http(5000);
  std::vector<SendPackMove> moves;
  moves.push_back(SendPackMove{kNull, g.c1, "refs/heads/main"});
  const std::string root = "http://127.0.0.1:9391/probe";

  ols::gitcore::SendPackReport report;
  std::string error;
  FLEET_CHECK(ols::gitcore::sendPackAsk(http, root, moves, dir, {g.c1}, {}, "", report, error));
  FLEET_CHECK_EQ(cap.method, std::string("POST"));
  FLEET_CHECK_EQ(cap.path, std::string("/probe/git-receive-pack"));
  FLEET_CHECK_EQ(cap.content_type, std::string("application/x-git-receive-pack-request"));
  FLEET_CHECK(report.unpack_ok);
  FLEET_CHECK_EQ(report.refs.size(), std::size_t{1});
  FLEET_CHECK(report.refs[0].first == "refs/heads/main");
  FLEET_CHECK(report.refs[0].second == "ok");

  // The bytes on the wire are exactly what sendPackBody frames.
  std::vector<std::uint8_t> expected;
  FLEET_CHECK(ols::gitcore::sendPackBody(dir, moves, {g.c1}, {}, expected, error));
  FLEET_CHECK_EQ(cap.body.size(), expected.size());
  FLEET_CHECK(cap.body == std::string(expected.begin(), expected.end()));

  // A door that answers a refusal status is a refusal, not a report.
  cap.status = 500;
  ols::gitcore::SendPackReport refused;
  FLEET_CHECK(!ols::gitcore::sendPackAsk(http, root, moves, dir, {g.c1}, {}, "", refused, error));
  FLEET_CHECK(error.find("status 500") != std::string::npos);
}