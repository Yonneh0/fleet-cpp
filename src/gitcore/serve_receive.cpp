// src/gitcore/serve_receive.cpp — the WRITE path of the studio's smart-HTTP
// git server (phase G, slice 2 of 3; spec §4, §8).
//
// serve.cpp owns the read doors; this file owns the write door and the v0
// advertisement the write service announces with. The wire work is the
// receive unit's: receive.h states the order of the answers and the words of
// the refusals, and what stands here is the port under it — a Repository and
// an objects dir — so receive.cpp never opens a file (receive.h:5-6). What is
// added is the studio's own reach: reading the request's command section,
// handing the pack section to receive, and turning the results into the
// report-status bytes the client reads.
//
// Nothing throws. A request whose shape does not hold is a quartet refusal;
// a push that was read and answered is always a 200 with its words in the
// body, because a refused ref is a line in the report, never a status.
#include "gitcore/serve.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>

#include "gitcore/packfile.h"
#include "gitcore/receive.h"
#include "gitcore/refs.h"
#include "gitcore/wire.h"

namespace ols {
namespace gitcore {

namespace {

// The packs of one objects dir, opened lazily and once per door call: a push
// asks whether an id is held, and an id the store holds in a pack is held.
class PackCache {
public:
  explicit PackCache(std::string objectsDir) : dir_(std::move(objectsDir)) {}

  // True when the id stands in a pack; the raw bytes ride along when wanted.
  bool find(const std::string& oidHex, bool wantContent, std::string& kindOut,
            std::string& contentOut) const {
    ObjectId id;
    if (!ObjectId::parse(oidHex, id)) {
      return false;
    }
    build();
    for (const std::unique_ptr<Packfile>& pack : packs_) {
      PackObject found;
      std::string error;
      if (!pack->lookup(id, found, error)) {
        continue;
      }
      if (!wantContent) {
        return true;
      }
      std::vector<std::uint8_t> raw;
      if (!pack->resolveOid(id, raw, error)) {
        return false;
      }
      // "type size NUL content": the header ends at its first NUL.
      std::size_t nul = raw.size();
      for (std::size_t at = 0; at < raw.size() && at < 64; ++at) {
        if (raw[at] == 0) {
          nul = at;
          break;
        }
      }
      if (nul == raw.size()) {
        return false;
      }
      kindOut.assign(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(nul));
      contentOut.assign(raw.begin() + static_cast<std::ptrdiff_t>(nul) + 1, raw.end());
      return true;
    }
    return false;
  }

private:
  std::string dir_;
  mutable std::vector<std::unique_ptr<Packfile>> packs_;
  mutable bool built_ = false;

  void build() const {
    if (built_) {
      return;
    }
    built_ = true;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir_, ec), end;
    if (ec || it == end) {
      return;
    }
    for (; it != end; it.increment(ec)) {
      if (ec) {
        break;
      }
      if (!it->is_regular_file()) {
        continue;
      }
      const std::filesystem::path path = it->path();
      if (path.extension() != ".pack") {
        continue;
      }
      const std::filesystem::path idxPath = path.parent_path() / (path.stem().string() + ".idx");
      if (!std::filesystem::is_regular_file(idxPath)) {
        continue;
      }
      std::ifstream packIn(path, std::ios::binary);
      std::ifstream idxIn(idxPath, std::ios::binary);
      if (!packIn || !idxIn) {
        continue;
      }
      const std::vector<std::uint8_t> packBytes((std::istreambuf_iterator<char>(packIn)),
                                                std::istreambuf_iterator<char>());
      const std::vector<std::uint8_t> idxBytes((std::istreambuf_iterator<char>(idxIn)),
                                               std::istreambuf_iterator<char>());
      std::unique_ptr<Packfile> pack = std::make_unique<Packfile>();
      std::string error;
      if (pack->open(packBytes, idxBytes, error)) {
        packs_.push_back(std::move(pack));
      }
    }
  }
};

ObjectKind objectKindOfWord(const std::string& word) {
  if (word == "commit") {
    return ObjectKind::Commit;
  }
  if (word == "tree") {
    return ObjectKind::Tree;
  }
  if (word == "tag") {
    return ObjectKind::Tag;
  }
  return ObjectKind::Blob;
}

// The port under receive(): the gitdir's Repository and objects dir, and the
// packs that may hold what the loose store does not.
class DiskAccess : public RepoAccess {
public:
  explicit DiskAccess(std::string gitdir)
      : repo_(std::move(gitdir)), objects_(repo_.dir() + "/objects"), packs_(objects_) {}

  bool hasObject(const std::string& oidHex) const override {
    ObjectId id;
    if (!ObjectId::parse(oidHex, id)) {
      return false;
    }
    LooseObject object;
    std::string error;
    if (looseObjectReadAt(objects_, id, object, error)) {
      return true;
    }
    std::string kind;
    std::string content;
    return packs_.find(oidHex, false, kind, content);
  }

  bool readObject(const std::string& oidHex, std::string& kindOut,
                  std::string& contentOut) const override {
    ObjectId id;
    if (!ObjectId::parse(oidHex, id)) {
      return false;
    }
    LooseObject object;
    std::string error;
    if (looseObjectReadAt(objects_, id, object, error)) {
      kindOut = kindName(object.kind);
      contentOut.assign(object.content.begin(), object.content.end());
      return true;
    }
    return packs_.find(oidHex, true, kindOut, contentOut);
  }

  bool writeLoose(const std::string& kind, const std::string& content,
                  std::string& oidHex) override {
    const ObjectKind objectKind = objectKindOfWord(kind);
    if (kind != "commit" && kind != "tree" && kind != "blob" && kind != "tag") {
      return false;
    }
    ObjectId id;
    std::string why;
    if (!looseObjectWrite(objects_, objectKind, content, id, why)) {
      return false;
    }
    oidHex = id.to_hex();
    return true;
  }

  bool refValue(const std::string& name, std::string& oidHex) const override {
    ObjectId id;
    if (repo_.resolveRef(name, id) != RefStatus::Ok) {
      return false;
    }
    oidHex = id.to_hex();
    return true;
  }

  bool commitRefs(const std::vector<RefUpdate>& updates) override {
    return repo_.commitRefs(updates);
  }

  bool deleteRefs(const std::vector<std::string>& names) override {
    for (const std::string& name : names) {
      repo_.deleteLooseRef(name);
    }
    // A ref that stood in packed-refs leaves it the same way: one rewrite of
    // the file, entries kept in the order they stand.
    std::error_code ec;
    if (!std::filesystem::exists(repo_.dir() + "/packed-refs", ec)) {
      return true;
    }
    std::vector<PackedRefEntry> entries;
    if (!repo_.readPackedRefs(entries)) {
      return false;
    }
    std::vector<PackedRefEntry> kept;
    kept.reserve(entries.size());
    for (const PackedRefEntry& entry : entries) {
      bool named = false;
      for (const std::string& name : names) {
        if (entry.name == name) {
          named = true;
          break;
        }
      }
      if (!named) {
        kept.push_back(entry);
      }
    }
    if (kept.size() == entries.size()) {
      return true; // nothing packed stood in the way
    }
    return repo_.writePackedRefs(kept);
  }

private:
  Repository repo_;
  std::string objects_;
  PackCache packs_;
};

} // namespace

fleet::Result serveReceiveAdvertisement(const ServeLayout& layout, std::vector<std::uint8_t>& out) {
  if (!layout.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                               "point the slug at a directory that is a git repository, "
                               "or register one that is");
  }
  Repository repo(layout.gitdir);
  std::vector<std::uint8_t> bytes;
  std::string error;
  if (!pktWrite("# service=git-receive-pack\n", bytes, error)) {
    return fleet::Result::fail(fleet::Code::Internal, "the service marker does not stand: " + error,
                               "this is a defect in the serve layer; report it");
  }
  pktFlush(bytes);
  std::vector<RefInfo> infos;
  if (!repo.allRefs(infos)) {
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               "the repository's references cannot be listed; a packed-refs "
                               "that does not parse refuses the whole advertisement",
                               "run git for-each-ref or repair packed-refs, then push again");
  }
  bool first = true;
  for (const RefInfo& info : infos) {
    if (info.is_symref) {
      // a symref is not a ref a push may name: git's own receive-pack
      // advertisement carries no HEAD either, while the upload door names HEAD
      // as a ref line so a clone can pick a branch out of it; the two doors
      // differ on purpose and neither copies the other.
      continue;
    }
    std::string line = info.oid.to_hex() + " " + info.name;
    line.append(1, char(0)); // every ref line splits at a NUL, caps or none
    if (first) {
      line.append("report-status"); // the capabilities stand on the first ref line
      first = false;
    }
    line.append(1, '\n'); // git's parser reads to the LF; without it the line dies
    if (!pktWrite(line, bytes, error)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the advertisement's ref line does not stand: " + error,
                                 "this is a defect in the serve layer; report it");
    }
  }
  pktFlush(bytes);
  out = bytes;
  return fleet::Result::success();
}

fleet::Result serveReceivePack(const ServeLayout& layout, const std::string& defaultBranch,
                               const std::vector<std::string>& protectedBranches,
                               std::string_view body, std::vector<std::uint8_t>& out) {
  if (!layout.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                               "point the slug at a directory that is a git repository, "
                               "or register one that is");
  }
  const std::uint8_t* bytes = reinterpret_cast<const std::uint8_t*>(body.data());

  // The command section: pkt lines until the flush. The pack section is
  // everything after it, handed to receive as it stands (receive.h:12-21).
  PktReader reader(bytes, body.size());
  std::vector<std::string> commandPayloads;
  PktKind kind;
  std::string_view payload;
  std::string error;
  for (;;) {
    if (!reader.next(kind, payload, error)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the receive-pack command section does not stand: " + error,
                                 "send the command lines, then a flush, then the pack");
    }
    if (kind == PktKind::Flush) {
      break;
    }
    if (kind != PktKind::Data) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "a section separator stands in the command section; the "
                                 "request does not hold",
                                 "send command lines, then a flush, then the pack");
    }
    commandPayloads.emplace_back(payload);
  }
  if (commandPayloads.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the receive-pack request opens with a flush: no commands to "
                               "answer",
                               "send one command line per ref move, then a flush, then the "
                               "pack");
  }
  std::vector<ReceiveCommand> commands;
  if (!parseCommands(commandPayloads, commands, error)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the commands of the receive-pack do not stand: " + error,
                               "send each command as \"old new ref\", ids of one width");
  }

  // The policy: the protected list as the registry states it, else the
  // project's default branch, else whatever HEAD points at. allowNonFastForward
  // stands true per the 2026-12-06 ruling: the protection lives in the
  // protected list (receive.cpp:1508-1512), and a false flag would refuse
  // every rewrite, protected or not — which is not the spec's law.
  ReceivePolicy policy;
  policy.protectedBranches = protectedBranches;
  policy.allowNonFastForward = true;
  if (policy.protectedBranches.empty() && !defaultBranch.empty()) {
    policy.protectedBranches.push_back("refs/heads/" + defaultBranch);
  }
  if (policy.protectedBranches.empty()) {
    Repository repo(layout.gitdir);
    std::string target;
    if (repo.isHeadSymref() && repo.headTarget(target)) {
      policy.protectedBranches.push_back(target);
    }
  }

  std::vector<std::uint8_t> packBytes(bytes + reader.position(), bytes + body.size());
  DiskAccess access(layout.gitdir);
  std::vector<std::pair<std::string, std::string>> results;
  bool packFailed = false;
  const bool received = receive(access, packBytes, commands, policy, results, packFailed, error);
  if (!received && !packFailed) {
    // A transaction that does not hold moves nothing: the words are the whole
    // answer, and they are the store's words, not a paraphrase.
    return fleet::Result::fail(fleet::Code::StoreRejected,
                               "the receive moved nothing and the refs stand as they were: " +
                                   error,
                               "read the words, fix the push, and push again");
  }
  if (packFailed) {
    if (!reportStatus(results, error, out, error)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the report-status answer does not stand: " + error,
                                 "this is a defect in the serve layer; report it");
    }
    return fleet::Result::success();
  }
  if (!reportStatus(results, out, error)) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "the report-status answer does not stand: " + error,
                               "this is a defect in the serve layer; report it");
  }
  return fleet::Result::success();
}

} // namespace gitcore
} // namespace ols