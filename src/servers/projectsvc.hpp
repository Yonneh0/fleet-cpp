// projectsvc.hpp — the project studio's server side (P16-D).
//
// THE PREDECESSOR, HONESTLY. open-local-services (this repo's own unfinished
// forerunner) had this surface already: `projectservice.cpp` 101,182 B,
// `projectgit.cpp` 105,862 B, `projectpulls.cpp` 30,640 B, `projectissues.cpp`
// 27,876 B, `gitsmarthttp.cpp` 44,853 B, with the `ols::gitcore` library ported
// into `src/gitcore` (22 files, real `lsRemote`/`fetchRepo` bodies). REVIEW.md
// (_archive\2026-12-04-closed\p16breview\REVIEW.md) counted 36 of 43 spec
// sections implemented and named three seams. So this studio is NOT green-field
// and NOT a copy: it is the good parts crossing over into the fleet's law, and
// the flaws stopping at the border.
//
// WHAT CHANGES ON CROSSING, and why each change is forced rather than stylistic:
//
//   1. THE DOORS MOVE INTO THE GATE. The predecessor served these as
//      `/project/api/*`. REVIEW.md:199 said a new TU hosting them "falls through
//      the `/api/` prefix gate for free", and :202 repeated it ("/project/api/
//      prefix is compatible with the `/api/` gate"). **That is false, and it is
//      the reason this row exists:** `auth.cpp`'s `needs_token(path)` admits exact
//      `/mcp` or `path.rfind("/api/", 0) == 0` — and since 2026-12-03 also
//      `path.rfind("/git/", 0) == 0` (core/auth.cpp:187-191) — a prefix test on the
//      START of the path, so `/project/api/…` matches NONE of them and would be EXEMPT:
//      repository
//      content behind an open door, shipped with a review note next to it saying
//      the gate covered it. REVIEW is design input here, not authority, and this is
//      what checking it bought. Every door below is `/api/project/…` so the gate
//      sees it by construction. This is the single most important difference
//      between the two incarnations.
//
//   2. NO IN-BROWSER CODE EDITOR. The recovered tree's editor was CodeMirror 6
//      plus beautify, loaded through `editorAskBundle`, and the bundles are
//      ABSENT from every recovered copy (REVIEW §ck-2, and honest-limit 4: the
//      addresses are built at runtime, so the absence is inferred from
//      `vendor/readme.md` plus the artifacts being missing in all trees, not from
//      one trace). Nothing is downloaded to fill that hole and no prebuilt JS
//      bundle is vendored. What ships instead is what the fleet can prove: a
//      **diff** surface and a **patch** surface, over gitcore, with edits made on
//      disk by the operator's own tools. If an editor is wanted later it is
//      written, not fetched.
//
//   3. THE REMOTE DOORS EXIST. The predecessor had a remotes TAB with no doors
//      behind it (REVIEW's named seam). A control with nothing behind it is the
//      failure mode this ledger keeps hitting, so the doors are declared here and
//      land WITH their buttons or not at all.
//
//   4. PHASED BY WHAT THE TRANSPORT CAN DO. `ols::gitcore` HAS a POST
//      transport now — `src/gitcore/fetch_http_fleet.cpp` carries GET and POST
//      (its PORT-GAP header names the real boundary: chunked answers, TLS on
//      either verb, any other verb are what it refuses; `upload-pack`'s framed
//      POST is exactly the frame `post()` writes — V31c landed). This studio
//      therefore inherits that boundary, not a missing transport: the LOCAL
//      surface (status, diff, log, branch, stash, patch-apply) and the
//      plain-HTTP REMOTE roads work; a REMOTE ask past the boundary refuses
//      with the boundary named. A door that answers "not past here, and here
//      is the wall" is a working door; a door that pretends is not.
//
// ERROR MODEL as everywhere in the fleet: `fleet::Result` (`core/honesty.hpp:28-39`),
// message AND hint on every refusal, no exception expected to escape a handler.
// Routing is exact-path (`core/http_server.hpp:64-66`), so no door carries an
// identifier in its path — the identifier is in the query string or the body.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/honesty.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"

namespace fleet::projsvc {

// ---------------------------------------------------------------------------
// Doors. `/api/project/*` is inside the token gate by prefix; nothing here
// authenticates itself, because a door that authenticates itself is invisible to
// the board's gate.
//
// LOCAL (work now, over `ols::gitcore` and the filesystem):
//   GET  /api/project/list          the registered projects, each with its state
//   GET  /api/project/status        one project: branch, ahead/behind if known,
//                                   dirty files, in-flight operations
//   GET  /api/project/diff          unified diff, staged or worktree, path-scoped
//   GET  /api/project/log           {"rows":[…], newest first; +"words" when the walk hit its ceiling}
//   GET  /api/project/branches      local branches and what HEAD is
//   POST /api/project/branch        create/rename/delete a LOCAL branch
//   POST /api/project/stash         push/pop/list a local stash
//   GET  /api/project/file          one file's content at a rev, for the diff view
//   POST /api/project/patch         apply a UNIFIED DIFF (the text /api/project/diff
//                                   produced), optionally check-only. This is NOT the
//                                   spec's §9.4 `/file/patch` door, which is an
//                                   rsync-style rolling-checksum transfer of large
//                                   files. The recovery found BOTH never built
//                                   (REVIEW §2.3#3: `/file/patch`, `/diff`, `/search`,
//                                   `/gc` absent). Only the diff-apply is claimed
//                                   here; the rolling-checksum door stays a named gap
//                                   instead of being quietly renamed into this one.
//
// REMOTE (declared now; they land WITH their buttons — plain-HTTP roads, note 4 bounds them):
//   GET  /api/project/remotes       the remotes of a project
//   POST /api/project/remote        add/rename/remove a remote
//   POST /api/project/fetch         fetch one remote
//   POST /api/project/pull          fetch + merge into the current branch
//   POST /api/project/push          push one branch
//
// Only an ask past the boundary refuses, and its sentence shape is fixed: what was
// asked, the wall named (chunked answers, TLS, any verb beyond GET/POST — note 4),
// and gitcore's own words reused, not paraphrased (`fetch_http_fleet.cpp:61-62`).
//
// The predecessor got one thing exactly right in this same place, and it is
// carried over: its remotes tab had a room with no door, and instead of rendering
// a dead button it printed "the machine has not been given a door to answer here
// yet" (project.js:90, per REVIEW §5.7). So the rule here is stronger than "no
// control without a backend" — it is NAME THE MISSING DOOR OUT LOUD, in the page
// and in the door list. An empty space reads as a broken machine; a sentence reads
// as a known state, which is what it is.

struct DoorSpec {
  const char* path;
  const char* method;
  bool remote;      // true = past-the-boundary case: refuses only beyond note 4's wall
  const char* purpose;
};
const std::vector<DoorSpec>& doors();

// ---------------------------------------------------------------------------
// One registered project. The path is stored server-side; the client names a
// project by ID, never by path, so no door takes a filesystem path from the wire.
struct Project {
  std::string id;
  std::string name;
  std::filesystem::path dir;
  std::string branch;          // "" when detached or unreadable — and the caller
                               // distinguishes those two in `words`, never by
                               // printing an empty string as if it meant "main"
  bool dirty = false;
  bool bare = false;           // bare repos are listed and are NOT diffable
  std::string words;           // the honest sentence when a field could not be read
};

// A diff row. `patch` is the unified-diff text for one file; the studio renders
// it, and `/api/project/patch` is what puts it back.
struct FileDiff {
  std::string path;
  std::string old_path;        // different on rename; empty otherwise
  std::int32_t added = 0;
  std::int32_t removed = 0;
  std::string patch;
  bool binary = false;         // binary is a FACT stated here, not an empty patch
};

struct CommitRow {
  std::string sha;             // 40 hex, as gitcore produced it
  std::string subject;
  std::string author;
  std::string when;            // ISO-8601 UTC seconds (G17) — the committer date
                               // converted at the edge, never a raw epoch on the wire
  std::vector<std::string> parents;
};

// ---------------------------------------------------------------------------
// Store. Owns the project table (a small JSON file, like the image studio's
// prefs) and drives `ols::gitcore` for everything else. No git subprocess: the
// library is the point (P16-C), and a shell-out would reintroduce the script law
// through the back door.
class Store {
 public:
  struct Paths {
    std::filesystem::path registry;  // the project table
  };

  explicit Store(Paths paths);

  Json list_json() const;
  Json status_json(const std::string& id, std::string& err) const;
  Json diff_json(const std::string& id, bool staged,
                 const std::optional<std::string>& path, std::string& err) const;
  Json log_json(const std::string& id, std::int32_t limit,
                const std::optional<std::string>& branch, std::string& err) const;
  Json branches_json(const std::string& id, std::string& err) const;
  Json remotes_json(const std::string& id, std::string& err) const;
  Json file_json(const std::string& id, const std::string& rel,
                 const std::string& rev, std::string& err) const;

  fleet::Result add(const std::string& name, const std::filesystem::path& dir);
  fleet::Result forget(const std::string& id);  // drops the REGISTRY entry only;
                                                // the repo on disk is never touched
  fleet::Result branch_op(const std::string& id, const Json& body);
  fleet::Result stash_op(const std::string& id, const Json& body);
  fleet::Result apply_patch(const std::string& id, const std::string& patch,
                            bool check_only);

  // The five remote doors in one place: the ask sentence (add/fetch/pull/push) cannot drift;
  // remote verbs (add/rename/remove) too; GET /api/project/remotes is a local read — [] is DATA.
  fleet::Result remote_op(const std::string& id, const std::string& verb, const Json& body);

  // RELATIVE-PATH LAW for /api/project/file and /api/project/diff's path filter:
  // the name comes from the wire, so it must be a repo-relative path with no
  // leading separator, no `..`, no drive letter, no NUL, and it must resolve
  // INSIDE the project's directory after normalisation. Illegal and absent are
  // reported as different facts, exactly as the image studio's traversal law.
  fleet::Result resolve_rel(const std::string& id, const std::string& rel,
                            std::filesystem::path& out) const;

 private:
  Paths paths_;
  std::vector<Project> projects_;  // loaded once; add/forget rewrite the file
  // the gitcore port-access objects live in the .cpp; no other TU needs them
};

// Register every door in doors() on `srv`, bound to `store`. The caller owns the
// token gate and the static root; this attaches neither.
void register_doors(fleet::httpsrv::Server& srv, Store& store);

}  // namespace fleet::projsvc
