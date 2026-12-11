// src/gitcore/serve.h â€” the READ path of the studio's smart-HTTP git server
// (phase G, slice 1 of 3; spec Â§3.5, plan lines 69-75).
//
// This unit is the door's git core: it answers the two doors a read needs and
// nothing a write needs.
//
//   GET  /git/<slug>/info/refs?service=git-upload-pack
//       the protocol-v2 capability advertisement (spec Â§3.5: pkt-line framing,
//       v2 protocol). One "version 2" line, the command capability line, then
//       the flush. The references themselves are NOT carried here â€” a v2 client
//       asks for them with an ls-refs command on the POST door below. This is
//       the shape git's own clients read to learn the server speaks v2.
//
//   POST /git/<slug>/git-upload-pack
//       the streaming fetch service, framed by the same wire.h machinery the
//       client half already reads (fetch_wire.h): the request is a v2 command
//       request, and the answer it draws is ls-refs (the reference table) or
//       fetch (the pack). Both are assembled with wire.h's writers, never by
//       hand â€” the framing is not reinvented here.
//
// What lives behind it: the project registry the studio already keeps
// (<data_root>/projects/registry.json, the list projectsvc reads and this reads
// the same way, read-only and fresh from disk on every ask). Each registered
// project names a directory; that directory is a repository whether it stands
// bare or beside a worktree, and both are served â€” git's own servers do.
//
// REFUSALS carry the house quartet (code, message, detail, hint) as a fleet::
// Result: an unknown slug, a path that is not a git repository, a service or a
// command this door does not answer, and a malformed request each say what was
// asked, what was found, and what to do next. A success carries its did-sentence
// in the bytes the wire produced; the refusal is the only words.
//
// What is NOT here and is not stubbed (later slices own them, per the plan):
// receive-pack / push policy / protected branches / lease refusals (slice 2),
// and the real-git clone/fetch interop witness (slice 3). This unit is honest
// about that: it answers upload-pack and nothing else.
#ifndef OLS_GITCORE_SERVE_H
#define OLS_GITCORE_SERVE_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/honesty.hpp"     // fleet::Result
#include "core/http_server.hpp" // fleet::httpsrv::Server

namespace ols {
namespace gitcore {

// One project as the studio registry states it: the slug the wire names
// and the directory the door reaches. The registry is small and fresh
// from disk per ask; nothing here caches a stale view (projectsvc's
// own law, read the same way).
struct ServeProject {
  std::string id;     // the slug
  std::string dir;    // the repository directory, as the table spells it
  std::string branch; // the registry's "branch": the project's default branch
  std::vector<std::string> protectedBranches; // "protected_branches", full ref names
};

// Read the registry file. False with why when the file is unreadable or
// does not carry a "projects" array; true with rows (possibly none) when
// the file is a registry or does not exist yet.
bool loadRegistry(const std::string& registryPath, std::vector<ServeProject>& out,
                  std::string& why);

// Resolve a slug against the registry, fresh from disk. False with the
// refusal words when no project carries the id.
fleet::Result resolveSlug(const std::string& registryPath, const std::string& slug,
                          ServeProject& out);

// The layout answer a project's directory gives: readable or not, bare or
// not, and where HEAD/objects/refs stand. A directory that is not a git
// repository at all is refused with words that say what is missing.
struct ServeLayout {
  bool readable = false;
  bool bare = false;
  std::string gitdir;     // where HEAD, objects, refs stand
  std::string objectsDir; // gitdir + "/objects"
  std::string why;        // when not readable
};
ServeLayout layoutOf(const std::string& dir);

// ---------------------------------------------------------------- the two doors

// GET /git/<slug>/info/refs?service=git-upload-pack. The v2 capability
// advertisement: "version 2", the command line, the flush. Refusal words
// name a directory that is not a repository.
fleet::Result serveInfoRefs(const ServeLayout& layout, std::vector<std::uint8_t>& out);

// POST /git/<slug>/git-upload-pack. The body is the request: a v2 command
// request read by wire.h's v2ParseRequest, answered by an ls-refs table or
// a fetch pack, both framed by wire.h. A service this door does not
// answer is a refusal; so is a request whose shape does not hold.
fleet::Result serveUploadPack(const ServeLayout& layout, std::string_view body,
                              std::vector<std::uint8_t>& out);

// POST /git/<slug>/git-receive-pack (phase G slice 2). The body is the push:
// the command pkt lines, their flush, then the pack section. The answer is the
// report-status bytes â€” "unpack ok"/"unpack ng", one ok/ng line per command â€”
// for a push that was read and answered; a shape that does not hold, and a
// transaction that moved nothing, are refusals with words outside the body.
// protectedBranches is the registry's list; defaultBranch guards it when the
// list stands empty; HEAD guards both when the list is empty and the branch
// is not. The policy law is receive.h's, stated in the design outline.
fleet::Result serveReceivePack(const ServeLayout& layout, const std::string& defaultBranch,
                               const std::vector<std::string>& protectedBranches,
                               std::string_view body, std::vector<std::uint8_t>& out);

// GET /git/<slug>/info/refs?service=git-receive-pack: the v0 advertisement the
// write service announces with â€” the "# service=git-receive-pack" marker and
// its flush, then one ref line per ref with the capabilities on the first,
// then the flush.
fleet::Result serveReceiveAdvertisement(const ServeLayout& layout, std::vector<std::uint8_t>& out);

// ------------------------------------------------------------ the mounted door

// One answer, decoupled from the transport so a test can drive it directly.
struct GitReply {
  int status = 200;
  std::string contentType;         // "application/x-git-upload-pack-advertisement"
  std::vector<std::uint8_t> bytes; // for a success; quartet JSON for a refusal
};

// The doors, bound to one registry file. mount() registers the /git/ prefix
// on a server; handle() answers one request without a socket.
class Doors {
public:
  explicit Doors(std::string registryPath);

  const std::string& registryPath() const { return registryPath_; }

  // Register /git/<slug>/... on the server. The token gate is the caller's
  // (core/auth.cpp already gates the /git/ prefix); this attaches neither.
  void mount(fleet::httpsrv::Server& srv) const;

  // Answer one request: method, the path WITH its query ("a?b=c"), and the
  // request body bytes (copied out of the transport before this call, per
  // the handler lifetime law). A refusal returns the failed Result and
  // fills reply with the quartet JSON; a success returns fleet::Result::
  // success() and fills reply with the wire bytes.
  fleet::Result handle(std::string_view method, std::string_view pathWithQuery,
                       std::string_view body, GitReply& reply) const;

private:
  std::string registryPath_;
};

} // namespace gitcore
} // namespace ols

#endif // OLS_GITCORE_SERVE_H