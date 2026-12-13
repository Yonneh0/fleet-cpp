// src/gitcore/serve.cpp — the read path of the studio's smart-HTTP git server.
//
// The wire work is not done here: it is done by wire.h (framing, the v2
// advertisement, ls-refs, fetch) and fetch_wire.h's readers are the mirror a
// test drives. What this file adds is the studio's own reach into the wire:
// opening a registered project's repository, reading its reference table for
// an ls-refs answer, walking the objects a fetch wants and standing a pack for
// them with packfile.h's writePack, and turning refusals into the house quartet.
//
// Nothing throws. A directory that is not a repository, a registry that does
// not parse, a request whose shape does not hold, and a want the store does not
// carry are each a refusal with words that say what was asked and what to do
// next.
#include "gitcore/serve.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "core/json.hpp"
#include "core/ops.hpp"
#include "gitcore/objects.h"
#include "gitcore/objectstore.h"
#include "gitcore/packfile.h"
#include "gitcore/refs.h"
#include "gitcore/wire.h"

namespace ols {
namespace gitcore {

namespace {

std::string toLower(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

// The caps this door stands on one upload-pack request: the want/have line
// count refuses an over-wide ask with words, and the answered-pack count names
// the cap instead of silently answering a whole repository's history.
constexpr std::size_t kMaxWantHaveLines = 4096u;
constexpr std::size_t kMaxAnsweredPackBytes = 256u * 1024u * 1024u;

// The git doors' body rung: SPEC.md#project-studio (request-bodies-stream-to-disk)
// stands 512 MiB on a request body under /git/ — the transport's twin is
// httpsrv's kGitMaxBodyBytes (src/core/http_server.cpp); the two must agree or
// the wire and the door refuse at different widths. A body over the rung is
// refused with the quartet at 413 before any byte of it is parsed.
constexpr std::size_t kGitDoorBodyCapBytes = 512ull * 1024ull * 1024ull;

// Whether an entry listing already carries HEAD itself.
bool repoHoldsHead(const std::vector<LsRefsEntry>& entries) {
  for (const LsRefsEntry& entry : entries) {
    if (entry.name == "HEAD") {
      return true;
    }
  }
  return false;
}

// The pack record a loose object's kind stands for.
RecordKind recordKindOf(ObjectKind kind) {
  switch (kind) {
  case ObjectKind::Blob:
    return RecordKind::Blob;
  case ObjectKind::Commit:
    return RecordKind::Commit;
  case ObjectKind::Tree:
    return RecordKind::Tree;
  case ObjectKind::Tag:
    return RecordKind::Tag;
  }
  return RecordKind::Blob;
}

// held() asks the disk honestly: loose first, then the packs — the law every
// history door walks, objectstore.cpp — and an id neither road stands is not
// held, which fetchAnswer turns into the ERR line.
class LooseHeldInfo : public ObjectInfo {
public:
  explicit LooseHeldInfo(std::string objectsDir) : dir_(std::move(objectsDir)) {}

  bool held(const std::string& oidHex) const override {
    ObjectId id;
    if (!ObjectId::parse(toLower(oidHex), id)) {
      return false;
    }
    LooseObject object;
    std::string error;
    return readObjectAny(dir_, id, object, error);
  }

private:
  std::string dir_;
};

// The objects reachable from the wants, collected for writePack. Pushed
// iteratively (a deep history should not be a deep call stack), each id
// settled once. A want that does not resolve is the caller's to report —
// fetchAnswer asks held() and answers the ERR line — so this walk only
// ever sees ids the caller already settled as held.
bool collectReachable(const std::string& objectsDir, const std::vector<std::string>& wants,
                      std::vector<LooseForPack>& out, std::string& error,
                      std::vector<std::string>* order = nullptr) {
  std::unordered_set<std::string> seen;
  std::vector<ObjectId> stack;
  for (const std::string& want : wants) {
    ObjectId id;
    if (!ObjectId::parse(toLower(want), id)) {
      error = "the walk was handed an id that is not one: " + want;
      return false;
    }
    stack.push_back(id);
  }
  while (!stack.empty()) {
    const ObjectId id = stack.back();
    stack.pop_back();
    if (!seen.insert(id.hex).second) {
      continue;
    }
    if (order != nullptr) {
      order->push_back(id.hex);
    }
    LooseObject object;
    std::string problem;
    if (!readObjectAny(objectsDir, id, object, problem)) {
      error = "an object the wants reach cannot be read: " + problem;
      return false;
    }
    LooseForPack record;
    record.kind = recordKindOf(object.kind);
    record.content.assign(object.content.begin(), object.content.end());
    out.push_back(std::move(record));

    if (object.kind == ObjectKind::Commit) {
      CommitObject commit;
      if (!commitParse(object.content, commit, problem)) {
        error = "a commit object does not parse: " + problem;
        return false;
      }
      stack.push_back(commit.tree);
      for (const ObjectId& parent : commit.parents) {
        stack.push_back(parent);
      }
    } else if (object.kind == ObjectKind::Tree) {
      TreeObject tree;
      if (!treeParse(object.content, tree, problem)) {
        error = "a tree object does not parse: " + problem;
        return false;
      }
      for (const TreeEntry& entry : tree.entries) {
        stack.push_back(entry.id);
      }
    } else if (object.kind == ObjectKind::Tag) {
      TagObject tag;
      if (!tagParse(object.content, tag, problem)) {
        error = "a tag object does not parse: " + problem;
        return false;
      }
      stack.push_back(tag.target);
    }
    // A blob carries nothing further.
  }
  return true;
}

} // namespace

bool loadRegistry(const std::string& registryPath, std::vector<ServeProject>& out,
                  std::string& why) {
  out.clear();
  std::ifstream file(registryPath, std::ios::binary);
  if (!file) {
    // No file yet: the registry is empty — a fact, not a failure
    // (projectsvc's own reading of the same file).
    return true;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  const std::string bytes = buffer.str();

  fleet::Json::ParseErr parseError;
  const std::optional<fleet::Json> parsed = fleet::Json::parse(bytes, &parseError);
  if (!parsed.has_value()) {
    why = "the project registry " + registryPath + " does not parse: offset " +
          std::to_string(parseError.offset) + ", " + parseError.message;
    return false;
  }
  const fleet::Json* projects = parsed->find("projects");
  if (projects == nullptr || !projects->is_array()) {
    why = "the project registry " + registryPath +
          " carries no \"projects\" array; this file is not the project table";
    return false;
  }
  for (const fleet::Json& entry : projects->as_array()) {
    const fleet::Json* id = entry.find("id");
    const fleet::Json* dir = entry.find("dir");
    if (id == nullptr || dir == nullptr || !id->is_string() || !dir->is_string()) {
      why = "the project registry " + registryPath +
            " carries an entry without an id or a dir; the file is refused whole";
      return false;
    }
    ServeProject project;
    project.id = id->as_string();
    project.dir = dir->as_string();
    const fleet::Json* branch = entry.find("branch");
    if (branch != nullptr && branch->is_string()) {
      project.branch = branch->as_string();
    }
    const fleet::Json* warned = entry.find("protected_branches");
    if (warned != nullptr && warned->is_array()) {
      for (const fleet::Json& one : warned->as_array()) {
        if (one.is_string()) {
          // The registry and the studio name branches short; the wire names
          // refs in full, so a short name becomes its ref here at the edge.
          const std::string named = one.as_string();
          project.protectedBranches.push_back(named.rfind("refs/", 0) == 0 ? named
                                                                           : "refs/heads/" + named);
        }
      }
    }
    out.push_back(project);
  }
  return true;
}

fleet::Result resolveSlug(const std::string& registryPath, const std::string& slug,
                          ServeProject& out) {
  std::vector<ServeProject> rows;
  std::string why;
  if (!loadRegistry(registryPath, rows, why)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, why,
                               "the studio's registry cannot be read; fix or remove it, "
                               "then ask again");
  }
  for (const ServeProject& project : rows) {
    if (project.id == slug) {
      out = project;
      return fleet::Result::success();
    }
  }
  return fleet::Result::fail(fleet::Code::BadArgs,
                             "no project carries the slug " + slug +
                                 "; this studio does not know it",
                             "check the slug against the project list, then clone again");
}

ServeLayout layoutOf(const std::string& dir) {
  ServeLayout layout;
  std::error_code ec;
  const std::filesystem::path base(dir);
  const std::filesystem::path gitSub = base / ".git" / "HEAD";
  const std::filesystem::path headTop = base / "HEAD";
  if (std::filesystem::is_regular_file(gitSub, ec)) {
    layout.readable = true;
    layout.bare = false;
    layout.gitdir = (base / ".git").string();
  } else if (std::filesystem::is_regular_file(headTop, ec) &&
             std::filesystem::is_directory(base / "objects", ec)) {
    layout.readable = true;
    layout.bare = true;
    layout.gitdir = base.string();
  } else {
    layout.why = "the directory " + dir +
                 " carries no git repository: neither .git/HEAD nor HEAD with objects/ "
                 "stand there";
    return layout;
  }
  layout.objectsDir = layout.gitdir + "/objects";
  return layout;
}

// The first pkt-line of a request body, for the dialect pick: a v2 request
// opens with a command line; a v0 request opens with its first want.
bool firstRequestLine(std::string_view body, std::string& line, std::string& error) {
  if (body.size() < 4u) {
    error = "the body carries no pkt-line header";
    return false;
  }
  unsigned len = 0;
  for (unsigned i = 0; i < 4u; ++i) {
    const char c = body[i];
    unsigned digit = 0;
    if (c >= '0' && c <= '9') {
      digit = static_cast<unsigned>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = 10u + static_cast<unsigned>(c - 'a');
    } else if (c >= 'A' && c <= 'F') {
      digit = 10u + static_cast<unsigned>(c - 'A');
    } else {
      error = "the pkt-line header is not hex";
      return false;
    }
    len = len * 16u + digit;
  }
  if (len < 4u || static_cast<std::size_t>(len) > body.size()) {
    error = "the pkt-line header does not stand inside the body";
    return false;
  }
  line.assign(body.data() + 4u, len - 4u);
  return true;
}

// A git object id: hex digits, 40 of them for sha1 or 64 for sha256. Anything
// else is not an id a client can mean.
bool isHexOid(const std::string& s) {
  if (s.size() != 40u && s.size() != 64u) {
    return false;
  }
  for (const char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

// The v0 upload-pack request: want lines — the first may carry capabilities
// after a NUL or after a space — then have lines, then done, closed by a
// flush. side-band-64k among the capabilities asks for the side-band answer.
bool parseV0UploadPack(std::string_view body, std::vector<std::string>& wants,
                       std::vector<std::string>& haves, bool& sideBand, std::string& error) {
  std::size_t at = 0u;
  bool firstWant = true;
  while (at < body.size()) {
    if (body.size() - at < 4u) {
      error = "the request ends mid-header";
      return false;
    }
    unsigned len = 0;
    for (unsigned i = 0; i < 4u; ++i) {
      const char c = body[at + i];
      unsigned digit = 0;
      if (c >= '0' && c <= '9') {
        digit = static_cast<unsigned>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        digit = 10u + static_cast<unsigned>(c - 'a');
      } else if (c >= 'A' && c <= 'F') {
        digit = 10u + static_cast<unsigned>(c - 'A');
      } else {
        error = "the pkt-line header is not hex";
        return false;
      }
      len = len * 16u + digit;
    }
    if (len == 0u) {
      break; // the flush ends the request
    }
    if (len < 4u || at + len > body.size()) {
      error = "the pkt-line does not stand inside the body";
      return false;
    }
    std::string line(body.data() + at + 4u, len - 4u);
    at += len;
    if (line.empty()) {
      break; // the flush ends the request
    }
    if (line.back() == '\n') {
      line.pop_back();
    }
    if (line.rfind("want ", 0) == 0) {
      const std::string rest = line.substr(5u);
      const std::size_t space = rest.find(' ');
      const std::size_t nul = rest.find('\0');
      // git sends a bare "want <oid>" when the advertisement carried no caps,
      // and "want <oid>\0<caps>" when it did: the id ends at whichever
      // delimiter comes first, or at the end of the line.
      std::size_t oidEnd = rest.size();
      if (space != std::string::npos && space < oidEnd)
        oidEnd = space;
      if (nul != std::string::npos && nul < oidEnd)
        oidEnd = nul;
      if (oidEnd == 0u) {
        error = "the want line states no object id";
        return false;
      }
      // The id is hex, and it is 40 or 64 characters: a client that sends
      // anything else is not speaking the wire, and echoing its raw bytes back
      // in a refusal would carry them into our logs unnamed.
      const std::string oid = rest.substr(0u, oidEnd);
      if (!isHexOid(oid)) {
        error = "the want line names " + std::to_string(oid.size()) +
                " characters that are not a hex object id";
        return false;
      }
      wants.push_back(oid);
      if (firstWant) {
        firstWant = false;
        const std::string caps =
            (nul != std::string::npos)
                ? rest.substr(nul + 1u)
                : ((space != std::string::npos) ? rest.substr(space + 1u) : std::string());
        std::size_t word = 0u;
        while (word < caps.size()) {
          const std::size_t end = caps.find(' ', word);
          const std::string carrier =
              caps.substr(word, (end == std::string::npos) ? std::string::npos : end - word);
          if (carrier == "side-band-64k") {
            sideBand = true;
          }
          word = (end == std::string::npos) ? caps.size() : end + 1u;
        }
      }
    } else if (line.rfind("have ", 0) == 0) {
      const std::string oid = line.substr(5u);
      if (!isHexOid(oid)) {
        error = "the have line names " + std::to_string(oid.size()) +
                " characters that are not a hex object id";
        return false;
      }
      haves.push_back(oid);
    } else if (line == "done" || line.rfind("done ", 0) == 0) {
      break; // the negotiation ends at done; the flush may follow
    } else {
      error = "the request carries a line this door does not read: " + line;
      return false;
    }
  }
  if (wants.empty()) {
    error = "the request carries no want";
    return false;
  }
  return true;
}

fleet::Result serveInfoRefs(const ServeLayout& layout, std::vector<std::uint8_t>& out) {
  if (!layout.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                               "point the slug at a directory that is a git repository, "
                               "or register one that is");
  }
  std::string error;
  // The v0 advertisement: one ref line per ref the store carries, then the
  // flush. No version line stands, so every client — git's included — reads
  // the dialect as v0. The v2 advertisement stood here until 2026-12-09 and
  // was withdrawn: git 2.55's v2 fetch client demands an acknowledgments
  // section before the pack segment, and this door's v2 fetch answer never
  // stood one up, so every fetch carrying haves died on the wire while clone
  // passed. The v2 request road below still answers clients that send a
  // command line; it is simply no longer advertised.
  Repository repo(layout.gitdir);
  std::vector<RefInfo> refs;
  if (!repo.allRefs(refs)) {
    return fleet::Result::fail(fleet::Code::StoreRejected, "the reference table does not read",
                               "repair the repository's refs, then ask again");
  }
  std::vector<std::uint8_t> local;
  // The smart-HTTP advertisement opens with the service marker and its flush:
  // remote-curl's check_smart_http reads the first packet and dies with
  // "invalid server response" on anything but "# service=<name>" or
  // "version 2". The ref lines follow that flush, then the closing flush.
  if (!pktWrite("# service=git-upload-pack\n", local, error)) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "the advertisement's marker line does not stand: " + error,
                               "this is a defect in the serve layer; report it");
  }
  pktFlush(local);
  for (const RefInfo& ref : refs) {
    // git's own advertisement names HEAD as a ref line carrying the oid its
    // target resolves to, and a clone picks its branch from that line: skipping
    // the symref leaves a real clone with no branch to check out. An unborn
    // HEAD resolves to no oid, and git's for-each-ref-shaped advertisement names
    // no unborn ref either, so an empty-hex line stays out: it is not a ref any
    // client can check out.
    if (ref.oid.hex.empty()) {
      continue;
    }
    if (!pktWrite(ref.oid.hex + " " + ref.name + "\n", local, error)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the advertisement's ref line does not stand: " + error,
                                 "this is a defect in the serve layer; report it");
    }
  }
  pktFlush(local);
  out.swap(local);
  return fleet::Result::success();
}

fleet::Result serveUploadPackV2(const ServeLayout& layout, std::string_view body,
                                std::vector<std::uint8_t>& out);
fleet::Result serveUploadPackV0(const ServeLayout& layout, std::string_view body,
                                std::vector<std::uint8_t>& out);

fleet::Result serveUploadPack(const ServeLayout& layout, std::string_view body,
                              std::vector<std::uint8_t>& out) {
  if (!layout.readable) {
    return fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                               "point the slug at a directory that is a git repository, "
                               "or register one that is");
  }
  std::string firstLine;
  std::string why;
  if (!firstRequestLine(body, firstLine, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the upload-pack request does not hold: " + why,
                               "send want and have lines, one pkt-line each, closed by a flush");
  }
  if (firstLine.rfind("command=", 0) == 0) {
    return serveUploadPackV2(layout, body, out);
  }
  return serveUploadPackV0(layout, body, out);
}

fleet::Result serveUploadPackV2(const ServeLayout& layout, std::string_view body,
                                std::vector<std::uint8_t>& out) {
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(body.data());
  V2Request request;
  std::string error;
  if (!v2ParseRequest(bytes, body.size(), request, error)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the upload-pack request does not hold: " + error,
                               "send a v2 command request: a command line, its "
                               "capabilities, a delimiter, its arguments, a flush");
  }

  if (request.command == "ls-refs") {
    LsRefsRequest lsRequest;
    if (!v2ParseLsRefs(request, lsRequest, error)) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the ls-refs request does not hold: " + error,
                                 "send ls-refs with ref-prefix arguments this server "
                                 "can answer");
    }
    Repository repo(layout.gitdir);
    std::vector<RefInfo> infos;
    if (!repo.allRefs(infos)) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected,
          "the repository's references cannot be listed; a packed-refs that does not "
          "parse refuses the whole listing",
          "run git for-each-ref or repair packed-refs, then ask again");
    }
    std::vector<LsRefsEntry> entries;
    entries.reserve(infos.size());
    for (const auto& info : infos) {
      LsRefsEntry entry;
      entry.name = info.name;
      entry.oid = info.oid;
      entry.isSymref = info.is_symref;
      entry.symrefTarget = info.target;
      // Peeled tag targets are a named gap of this slice (the lead's
      // ruling): the entry is answered without a peeled line, and a
      // client that needs peels fetches the tag object itself.
      entries.push_back(entry);
    }
    // The unborn line, claimed by the capability line above: HEAD points at a
    // branch no commit stands on yet. Only a client that asked for it sees it,
    // and only when the listing above did not already carry HEAD.
    if (lsRequest.unborn && !repoHoldsHead(entries)) {
      ObjectId unborn;
      std::string target;
      if (!repo.readHead(unborn) && repo.isHeadSymref() && repo.headTarget(target)) {
        LsRefsEntry head;
        head.name = "HEAD";
        head.isSymref = true;
        head.symrefTarget = target;
        entries.push_back(head);
      }
    }
    if (!lsRefsAnswer(entries, lsRequest, out, error)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the ls-refs answer does not stand: " + error,
                                 "this is a defect in the serve layer; report it");
    }
    return fleet::Result::success();
  }

  if (request.command == "fetch") {
    FetchRequest fetch;
    if (!v2ParseFetch(request, fetch, error)) {
      return fleet::Result::fail(fleet::Code::BadArgs, "the fetch request does not hold: " + error,
                                 "send wants and haves as object ids of one width, "
                                 "and a done line when the negotiation is finished");
    }
    if (fetch.wants.size() > kMaxWantHaveLines || fetch.haves.size() > kMaxWantHaveLines) {
      return fleet::Result::fail(fleet::Code::BadArgs,
                                 "the fetch request carries more than 4096 want or have lines",
                                 "this door answers asks of 4096 want or have lines or fewer");
    }

    LooseHeldInfo held(layout.objectsDir);

    // What the client still needs: its wants minus the commits it already holds.
    // "Already held" is the client's have-set, never this server's store — an
    // empty have-set means every want is missing, and the pack carries the whole
    // reachable closure of those wants. The empty-pack answer belongs to
    // fetchAnswer, and it fires only when every want is also a have.
    std::vector<std::string> todo;
    for (const std::string& want : fetch.wants) {
      if (std::find(fetch.haves.begin(), fetch.haves.end(), want) == fetch.haves.end()) {
        todo.push_back(want);
      }
    }

    std::string packBytes;
    if (!todo.empty()) {
      // Only the wants this store can actually supply are walked; a want it
      // cannot supply is left to fetchAnswer's held() check, which answers the
      // ERR line for it rather than failing the whole fetch here.
      std::vector<std::string> walkable;
      for (const std::string& want : todo) {
        if (held.held(want)) {
          walkable.push_back(want);
        }
      }
      if (!walkable.empty()) {
        std::vector<LooseForPack> records;
        std::string walkError;
        if (!collectReachable(layout.objectsDir, walkable, records, walkError)) {
          return fleet::Result::fail(fleet::Code::StoreRejected,
                                     "the objects the wants name cannot be gathered: " + walkError,
                                     "repair the repository's objects, then fetch again");
        }
        std::vector<std::uint8_t> packed;
        std::vector<IndexEntry> entries;
        if (!writePack(records, packed, entries)) {
          return fleet::Result::fail(
              fleet::Code::Internal, "the pack of the wanted objects does not stand",
              "this is a defect in the pack writer; report it with the repository");
        }
        if (packed.size() > kMaxAnsweredPackBytes) {
          return fleet::Result::fail(
              fleet::Code::StoreRejected,
              "the gathered pack stands over the 256 MiB answered-pack cap",
              "this door answers packs of at most 256 MiB; fetch a narrower want");
        }
        packBytes.assign(reinterpret_cast<const char*>(packed.data()), packed.size());
      }
    }

    if (!fetchAnswer(fetch, held, packBytes, out, error)) {
      return fleet::Result::fail(fleet::Code::BadArgs, "the fetch could not be answered: " + error,
                                 "check the wants and haves, and that the repository "
                                 "holds the objects they name");
    }
    return fleet::Result::success();
  }

  return fleet::Result::fail(fleet::Code::BadArgs,
                             "the upload-pack door answers ls-refs and fetch; this request asks " +
                                 request.command,
                             "send a command this door answers: ls-refs or fetch");
}

fleet::Result serveUploadPackV0(const ServeLayout& layout, std::string_view body,
                                std::vector<std::uint8_t>& out) {
  std::vector<std::string> wants;
  std::vector<std::string> haves;
  bool sideBand = false;
  std::string error;
  if (!parseV0UploadPack(body, wants, haves, sideBand, error)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the upload-pack request does not hold: " + error,
                               "send wants and haves as object ids, one per line, and close with "
                               "a flush");
  }
  if (wants.size() > kMaxWantHaveLines || haves.size() > kMaxWantHaveLines) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the upload-pack request carries more than 4096 want or have lines",
                               "this door answers asks of 4096 want or have lines or fewer");
  }
  LooseHeldInfo held(layout.objectsDir);
  std::vector<std::string> walkable;
  std::vector<std::string> missing;
  for (const std::string& want : wants) {
    const bool alreadyHeld = std::find(haves.begin(), haves.end(), want) != haves.end();
    if (alreadyHeld) {
      continue; // the client already carries it; nothing to walk
    }
    if (held.held(want)) {
      walkable.push_back(want);
    } else {
      missing.push_back(want);
    }
  }
  if (!missing.empty()) {
    std::vector<std::uint8_t> local;
    for (const std::string& oid : missing) {
      if (!pktWrite("ERR want " + oid + " cannot be found on the server\n", local, error)) {
        return fleet::Result::fail(fleet::Code::Internal,
                                   "the refusal line does not stand: " + error,
                                   "this is a defect in the serve layer; report it");
      }
    }
    pktFlush(local);
    out.swap(local);
    return fleet::Result::success();
  }
  // The whole reachable pack is gathered and buffered in RAM before the first
  // byte answers: records, packed bytes, and the answer string together run to
  // about three times the pack. A client-chosen want can therefore pull full
  // history into the daemon. Real git streams; this door does not yet, and the
  // gap is named here until a response-side cap or a streaming answer lands.
  std::string packBytes;
  std::vector<std::string> walkOrder;
  // An all-haves ask still owes a pack: the reader expects the pack after the
  // ack, and the empty pack is the honest answer to "I carry everything you
  // named". Skipping the write would end the answer after the NAK.
  {
    std::vector<LooseForPack> records;
    std::string walkError;
    if (!collectReachable(layout.objectsDir, walkable, records, walkError, &walkOrder)) {
      return fleet::Result::fail(fleet::Code::StoreRejected,
                                 "the objects the wants name cannot be gathered: " + walkError,
                                 "repair the repository's objects, then fetch again");
    }
    std::vector<std::uint8_t> packed;
    std::vector<IndexEntry> entries;
    if (!writePack(records, packed, entries)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the pack of the wanted objects does not stand",
                                 "this is a defect in the pack writer; report it with the "
                                 "repository");
    }
    if (packed.size() > kMaxAnsweredPackBytes) {
      return fleet::Result::fail(
          fleet::Code::StoreRejected, "the gathered pack stands over the 256 MiB answered-pack cap",
          "this door answers packs of at most 256 MiB; fetch a narrower want");
    }
    packBytes.assign(reinterpret_cast<const char*>(packed.data()), packed.size());
  }
  // The stateless client waits for one ack line after its done before it reads
  // the pack: without a leading ACK or NAK its packet reader takes the pack's
  // PACK signature for a pkt-line header and dies. A have the walk also meets
  // is acknowledged at its oid, because a NAK there reads as "nothing in
  // common" and a real client warns about it; with no shared history the NAK
  // stands. The ack line stands first, then the pack, raw or framed.
  std::string ackLine = "NAK\n";
  if (!haves.empty() && !walkOrder.empty()) {
    const std::unordered_set<std::string> haveSet(haves.begin(), haves.end());
    for (const std::string& oid : walkOrder) {
      if (haveSet.count(toLower(oid)) != 0) {
        ackLine = "ACK " + oid + "\n";
        break;
      }
    }
  }
  if (!sideBand) {
    std::string nakError;
    if (!pktWrite(ackLine, out, nakError)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the opening NAK does not stand: " + nakError,
                                 "this is a defect in the serve layer; report it");
    }
    out.insert(out.end(), packBytes.begin(), packBytes.end());
    return fleet::Result::success();
  }
  std::vector<std::uint8_t> local;
  std::string nakError;
  // The ack line stands bare where git stands it: the side-band carries the
  // pack and its progress, never the ack. Banding it would leave a real
  // client's ack reader staring at a channel byte.
  if (!pktWrite(ackLine, local, nakError)) {
    return fleet::Result::fail(fleet::Code::Internal, "the opening NAK does not stand: " + nakError,
                               "this is a defect in the serve layer; report it");
  }
  for (std::size_t at = 0; at < packBytes.size(); at += kMaxSidebandData) {
    const std::size_t left = packBytes.size() - at;
    const std::size_t take = (left < kMaxSidebandData) ? left : kMaxSidebandData;
    if (!v2Sideband(static_cast<std::uint8_t>(1u), packBytes.substr(at, take), local, error)) {
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the side-band frame does not stand: " + error,
                                 "this is a defect in the serve layer; report it");
    }
  }
  pktFlush(local);
  out.swap(local);
  return fleet::Result::success();
}

Doors::Doors(std::string registryPath) : registryPath_(std::move(registryPath)) {}

fleet::Result Doors::handle(std::string_view method, std::string_view pathWithQuery,
                            std::string_view body, GitReply& reply) const {
  // A refusal is the quartet as JSON, at the status the code names.
  auto refuse = [&reply](const fleet::Result& result) {
    reply.status = fleet::ops::status_for(result.code);
    reply.contentType = "application/json";
    std::vector<fleet::Json::Pair> members;
    members.push_back({"code", fleet::Json::make_string(fleet::to_string(result.code))});
    members.push_back({"message", fleet::Json::make_string(result.message)});
    members.push_back({"detail", fleet::Json::make_string(result.detail)});
    members.push_back({"hint", fleet::Json::make_string(result.hint)});
    const std::string text = fleet::Json::make_object(std::move(members)).dump();
    reply.bytes.assign(text.begin(), text.end());
    return result;
  };

  // The rung first: a body over the git doors' cap is a refusal with words,
  // whatever else the ask is — the cap names the door, not the slug, and no
  // byte of an over-rung body is parsed. The words are the transport's twin
  // (httpsrv's git_body_too_large_response, src/core/http_server.cpp): a body
  // over the rung hears one voice whether the transport or the door answers.
  if (body.size() > kGitDoorBodyCapBytes) {
    return refuse(fleet::Result::fail(
        fleet::Code::PayloadTooLarge, "the body of this ask is over the git doors' cap: 512 MiB",
        "send a push whose body stands under the cap, or split the history"));
  }

  // Split the path from its query.
  std::string path(pathWithQuery);
  std::string query;
  const std::size_t mark = path.find('?');
  if (mark != std::string::npos) {
    query = path.substr(mark + 1);
    path = path.substr(0, mark);
  }

  // /git/<slug>/<tail>
  if (path.rfind("/git/", 0) != 0) {
    return refuse(fleet::Result::fail(
        fleet::Code::BadArgs, "the git doors answer under /git/<slug>/, and this path is " + path,
        "ask /git/<slug>/info/refs?service=git-upload-pack or "
        "/git/<slug>/git-upload-pack"));
  }
  const std::string rest = path.substr(5);
  const std::size_t slash = rest.find('/');
  if (slash == std::string::npos) {
    return refuse(fleet::Result::fail(
        fleet::Code::BadArgs,
        "the git doors answer under /git/<slug>/, and this path stops at /git/" + rest,
        "name a slug and a door: /git/<slug>/info/refs or /git/<slug>/git-upload-pack"));
  }
  const std::string slug = rest.substr(0, slash);
  const std::string tail = rest.substr(slash + 1);

  if (tail == "info/refs") {
    if (method != "GET") {
      return refuse(fleet::Result::fail(
          fleet::Code::BadArgs, "info/refs answers GET; this ask is a " + std::string(method),
          "read the advertisement with GET /git/<slug>/info/refs?service="
          "git-upload-pack"));
    }
    std::string service;
    std::size_t at = 0;
    while (at <= query.size()) {
      const std::size_t amp = query.find('&', at);
      const std::string pair =
          query.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
      const std::size_t eq = pair.find('=');
      if (eq != std::string::npos && pair.substr(0, eq) == "service") {
        service = pair.substr(eq + 1);
      }
      if (amp == std::string::npos) {
        break;
      }
      at = amp + 1;
    }
    if (service == "git-receive-pack") {
      ServeProject project;
      fleet::Result found = resolveSlug(registryPath_, slug, project);
      if (!found.ok()) {
        return refuse(found);
      }
      const ServeLayout layout = layoutOf(project.dir);
      fleet::Result served = serveReceiveAdvertisement(layout, reply.bytes);
      if (!served.ok()) {
        return refuse(served);
      }
      reply.status = 200;
      reply.contentType = "application/x-git-receive-pack-advertisement";
      return fleet::Result::success();
    }
    if (service != "git-upload-pack") {
      return refuse(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "info/refs was asked for the service \"" + service +
                                  "\"; this door serves git-upload-pack and git-receive-pack",
                              "ask for service=git-upload-pack or service=git-receive-pack"));
    }
    ServeProject project;
    fleet::Result found = resolveSlug(registryPath_, slug, project);
    if (!found.ok()) {
      return refuse(found);
    }
    const ServeLayout layout = layoutOf(project.dir);
    if (!layout.readable) {
      return refuse(fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                                        "the registered directory must be a git "
                                        "repository; repair it or register one that "
                                        "is"));
    }
    fleet::Result served = serveInfoRefs(layout, reply.bytes);
    if (!served.ok()) {
      return refuse(served);
    }
    reply.status = 200;
    reply.contentType = "application/x-git-upload-pack-advertisement";
    return fleet::Result::success();
  }

  if (tail == "git-upload-pack") {
    if (method != "POST") {
      return refuse(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "git-upload-pack answers POST; this ask is a " + std::string(method),
                              "send the fetch command request as a POST body to "
                              "/git/<slug>/git-upload-pack"));
    }
    ServeProject project;
    fleet::Result found = resolveSlug(registryPath_, slug, project);
    if (!found.ok()) {
      return refuse(found);
    }
    const ServeLayout layout = layoutOf(project.dir);
    if (!layout.readable) {
      return refuse(fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                                        "the registered directory must be a git "
                                        "repository; repair it or register one that "
                                        "is"));
    }
    fleet::Result served = serveUploadPack(layout, body, reply.bytes);
    if (!served.ok()) {
      return refuse(served);
    }
    reply.status = 200;
    reply.contentType = "application/x-git-upload-pack-result";
    return fleet::Result::success();
  }

  if (tail == "git-receive-pack") {
    if (method != "POST") {
      return refuse(
          fleet::Result::fail(fleet::Code::BadArgs,
                              "git-receive-pack answers POST; this ask is a " + std::string(method),
                              "send the push as a POST body to /git/<slug>/git-receive-pack"));
    }
    ServeProject project;
    fleet::Result found = resolveSlug(registryPath_, slug, project);
    if (!found.ok()) {
      return refuse(found);
    }
    const ServeLayout layout = layoutOf(project.dir);
    if (!layout.readable) {
      return refuse(fleet::Result::fail(fleet::Code::StoreRejected, layout.why,
                                        "the registered directory must be a git "
                                        "repository; repair it or register one that "
                                        "is"));
    }
    fleet::Result served =
        serveReceivePack(layout, project.branch, project.protectedBranches, body, reply.bytes);
    if (!served.ok()) {
      return refuse(served);
    }
    reply.status = 200;
    reply.contentType = "application/x-git-receive-pack-result";
    return fleet::Result::success();
  }

  return refuse(
      fleet::Result::fail(fleet::Code::BadArgs,
                          "the git doors are info/refs, git-upload-pack and git-receive-pack; "
                          "this path asks " +
                              tail,
                          "ask /git/<slug>/info/refs?service=git-upload-pack or "
                          "/git/<slug>/git-upload-pack or "
                          "/git/<slug>/git-receive-pack"));
}

void Doors::mount(fleet::httpsrv::Server& srv) const {
  srv.route_prefix("/git/", [this](const fleet::http::Request& req, fleet::http::Response& res) {
    std::string pathWithQuery = req.path;
    if (!req.raw_query.empty()) {
      pathWithQuery += "?" + req.raw_query;
    }
    // The handler lifetime law: copy the body out before it is a
    // view into the connection buffer.
    const std::string body(req.body);
    GitReply reply;
    (void)handle(req.method, pathWithQuery, body, reply);
    res.set_status(reply.status);
    res.set_header("Content-Type", reply.contentType);
    res.body.assign(reply.bytes.begin(), reply.bytes.end());
  });
}

} // namespace gitcore
} // namespace ols