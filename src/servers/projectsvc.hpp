// projectsvc.hpp — the project studio's server side (P16-D).
//
// THE PREDECESSOR, HONESTLY. open-local-services (this repo's own unfinished
// forerunner) had this surface already: `projectservice.cpp` 101,182 B,
// `projectgit.cpp` 105,862 B, `projectpulls.cpp` 30,640 B, `projectissues.cpp`
// 27,876 B, `gitsmarthttp.cpp` 44,853 B, with the `ols::gitcore` library ported
// into `src/gitcore` (22 files, real `lsRemote`/`fetchRepo` bodies). The P16-B
// review of that tree counted 36 of 43 spec
// sections implemented and named three seams. So this studio is NOT green-field
// and NOT a copy: it is the good parts crossing over into the fleet's law, and
// the flaws stopping at the border.
//
// WHAT CHANGES ON CROSSING, and why each change is forced rather than stylistic:
//
//   1. THE DOORS MOVE INTO THE gate. The predecessor served these as
//      `/project/api/*`. The P16-B review said a new TU hosting them "falls through
//      the `/api/` prefix gate for free", and repeated it ("/project/api/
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
// Routing is exact-path (`core/http_server.hpp:63-65`), so no door carries an
// identifier in its path — the identifier is in the query string or the body.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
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
//   GET  /api/project/log           {"rows":[…], newest first; +"words" when the walk hit its
//   ceiling} GET  /api/project/branches      local branches and what HEAD is POST
//   /api/project/branch        create/rename/delete a LOCAL branch POST /api/project/stash
//   push/pop/list a local stash GET  /api/project/file          one file's content at a rev, for
//   the diff view POST /api/project/patch         apply a UNIFIED DIFF (the text /api/project/diff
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
//   POST /api/project/pull          read the advertisement; answer parity or refuse the move
//   POST /api/project/push          push one branch
//
// Only an ask past the boundary refuses, and its sentence shape is fixed: what was
// asked, the wall named (chunked answers, TLS, any verb beyond GET/POST — note 4),
// and gitcore's own words reused, not paraphrased (`fetch_http_fleet.cpp:61-62`).
//
// The predecessor got one thing exactly right in this same place, and it is
// carried over: its remotes tab had a room with no door, and instead of rendering
// a dead button it printed "the machine has not been given a door to answer here
// yet" — quoted in that review (§5.7). So the rule here is stronger than "no
// control without a backend" — it is NAME THE MISSING DOOR OUT LOUD, in the page
// and in the door list. An empty space reads as a broken machine; a sentence reads
// as a known state, which is what it is.

struct DoorSpec {
  const char* path;
  const char* method;
  bool remote; // true = past-the-boundary case: refuses only beyond note 4's wall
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
  std::string branch; // "" when detached or unreadable — and the caller
                      // distinguishes those two in `words`, never by
                      // printing an empty string as if it meant "main"
  bool dirty = false;
  bool bare = false;      // bare repos are listed and are NOT diffable
  std::string words;      // the honest sentence when a field could not be read
  std::string created_at; // ISO-8601 UTC stamp of when the project was added;
                          // empty on rows written before the stamp existed, and
                          // the doors then answer nothing rather than a guess
  long long rev = 0; // the change stamp (SPEC#cache-change-stamps): monotonic per
                     // project, bumped by mutations, carried on door answers so
                     // the browser can compare what it holds against what stands
};

// A diff row. `patch` is the unified-diff text for one file; the studio renders
// it, and `/api/project/patch` is what puts it back.
struct FileDiff {
  std::string path;
  std::string old_path; // different on rename; empty otherwise
  std::int32_t added = 0;
  std::int32_t removed = 0;
  std::string patch;
  bool binary = false; // binary is a FACT stated here, not an empty patch
};

struct CommitRow {
  std::string sha; // 40 hex, as gitcore produced it
  std::string subject;
  std::string author;
  std::string when; // ISO-8601 UTC seconds (G17) — the committer date
                    // converted at the edge, never a raw epoch on the wire
  std::vector<std::string> parents;
};

// B3-U3 build-door thread hygiene: the cross-project ceiling on builds in flight
// at once. build_run refuses with Code::QueueFull (HTTP 503) once this many runs
// stand, so no flood of build asks can spawn an unbounded thread pile. The test
// for that refusal reads THIS constant, so the ceiling has a single source of
// truth; it is a soft ceiling — concurrent asks that all pass the check before
// any reserves a slot can overshoot by that many, the accepted trade for not
// reserving across build_run's many failure paths.
inline constexpr std::int32_t kBuildsLiveCap = 8;

// ---------------------------------------------------------------------------
// Store. Owns the project table (a small JSON file, like the image studio's
// prefs) and drives `ols::gitcore` for everything else. No git subprocess: the
// library is the point (P16-C), and a shell-out would reintroduce the script law
// through the back door.
class Store {
public:
  struct Paths {
    std::filesystem::path registry; // the project table
    std::filesystem::path env_file; // the secrets file (fleet.env): the probe
                                    // door answers a credential's presence
                                    // from it, never the secret; empty when
                                    // the caller names no secrets file
  };

  explicit Store(Paths paths);

  Json list_json() const;

  // The change stamp (SPEC#cache-change-stamps): the held rev of a project, 0 when
  // the registry does not name it, and the bump every mutation carries. The
  // door chokepoint bumps on POST and stamps on GET; Store-level bumps pin
  // the tag mutations the suite can reach without a transport.
  long long rev_of(const std::string& id) const;
  void bump_rev(const std::string& id);
  Json status_json(const std::string& id, std::string& err) const;
  Json diff_json(const std::string& id, bool staged, const std::optional<std::string>& path,
                 std::string& err) const;
  Json log_json(const std::string& id, std::int32_t limit, const std::optional<std::string>& branch,
                std::string& err) const;
  Json branches_json(const std::string& id, std::string& err) const;
  Json tags_json(const std::string& id, std::string& err) const;
  Json remotes_json(const std::string& id, std::string& err) const;
  // The probe (SPEC.md#project-studio, remotes-green-checks): one real answer
  // per remote — http is asked for real, https and ssh name R-15, and the
  // credential ref is answered with the secret's presence, never the secret.
  Json remotes_probe_json(const std::string& id, const std::string& name, std::string& err) const;
  Json file_json(const std::string& id, const std::string& rel, const std::string& rev,
                 std::string& err) const;
  // The editor's save road (SPEC#editor-save-door): write one file's content into
  // the worktree, atomic and whole-file; recording it is the commit door's job.
  fleet::Result file_set(const std::string& id, const Json& body);
  Json tree_json(const std::string& id, const std::string& rev, const std::string& dir,
                 std::string& err) const;
  // The tree door (SPEC.md#branch-trees): materialize / refresh / remove a
  // branch's persistent tree. Birth is idempotent; remove refuses a dirty
  // tree in words naming what stands unless the ask names the discard.
  fleet::Result tree_op(const std::string& id, const Json& body);
  Json outline_json(const std::string& id, const std::string& rel, const std::string& rev,
                    std::string& err) const;
  Json history_json(const std::string& id, const std::string& path, const std::string& rev,
                    std::int32_t limit, std::string& err) const;
  Json blame_json(const std::string& id, const std::string& path, const std::string& rev,
                  std::string& err) const;
  Json rev_diff_json(const std::string& id, const std::string& base, const std::string& head,
                     const std::optional<std::string>& path, std::string& err) const;
  Json meta_json(const std::string& id, std::string& err) const;
  fleet::Result meta_write(const std::string& id, const Json& body);
  // Phase I-pre: the studio settings tab (spec §5.8). The reader half —
  // read_studio — has always answered pulls, merge and the branch list; these
  // two are its writer. Settings stand at <worktree>/ols/studio.json, riding the
  // one `ols/` exclude rider; a bare project refuses, for there is no worktree.
  Json settings_json(const std::string& id, std::string& err) const;
  fleet::Result settings_write(const std::string& id, const Json& body);
  // The settings tab's two facts and its one action (SPEC.md#project-studio,
  // settings-fields): the stats door answers what the objects directory holds;
  // the gc door packs the project's loose objects into one verified pack. Both
  // name their distance: no unreachable-object pruning, no reflog expiry.
  Json stats_json(const std::string& id, std::string& err) const;
  fleet::Result gc_run(const std::string& id);
  // Bundle export/import (SPEC.md#project-studio, studio-bundles): the portable
  // git bundle road. Export states every ref of the project's repo as one git
  // bundle; import lands one through the receive road — the same pack road a
  // push rides. The ols/ sidecar half of the requirement is not here: no zip
  // unit stands in the tree, and the register row names the distance.
  Json bundle_export_json(const std::string& id, const std::string& format, std::string& err) const;
  Json bundle_import_json(const std::string& id, const Json& body, std::string& err);
  // Search (register §A row "search (paths+issues)", SPEC.md#project-studio):
  // one query, two ranked answers — paths over the project's text at HEAD and
  // issues over their title and body — on fleet::bm25, the engine memoryd
  // rides. An empty or whitespace-only query and an unknown id refuse in the
  // house quartet; a bare project answers its paths and says in words that no
  // issues stand beside it to search.
  Json search_json(const std::string& id, const std::string& q, std::int32_t limit,
                   std::string& err) const;
  // The ssh identity family (register §A row "keys GET / new / trust-host";
  // SPEC.md#project-studio remotes-credstore-ssh and remotes-known-hosts): the
  // RECORD half of the family, and nothing else. The keys doors store the PUBLIC
  // half of a key for a named remote; the trust-host doors record a known-hosts
  // entry. Both stand under <worktree>/ols/ssh/ riding the one `ols/` exclude
  // rider, and both answers are redacted — fingerprint and metadata, never the
  // key bytes, and a private-key block refuses by name. No keypair generation
  // (crypto.cpp is sha256/hmac), no TOFU probe, no dialing, and nothing in the
  // tree reads a recorded entry: the git roads are plain-HTTP and sshx is the
  // control plane's executor, documented as not verifying host keys. The register
  // row names the distance.
  Json keys_json(const std::string& id, std::string& err) const;
  fleet::Result keys_op(const std::string& id, const std::string& verb, const Json& body);
  Json trust_hosts_json(const std::string& id, std::string& err) const;
  fleet::Result trust_host_op(const std::string& id, const std::string& verb, const Json& body);

  // Phase E (issues). Storage law: <repo>/ols/issues/issue-<12hex>-<8hex>.json, and
  // `ols/` is written into the repo's .git/info/exclude on first write so the studio
  // never dirties the worktree it files into (untracked files are dirty in git's
  // meaning, projectsvc.cpp dirty_of). Bare projects refuse: no worktree, no home.
  Json issues_json(const std::string& id, const std::string& state, const std::string& file,
                   bool compact, std::int32_t limit, std::string& err) const;
  Json issue_json(const std::string& id, const std::string& issue_id, std::string& err) const;
  fleet::Result issue_new(const std::string& id, const Json& body);
  fleet::Result issue_edit(const std::string& id, const std::string& issue_id, const Json& body);
  fleet::Result issue_comment(const std::string& id, const std::string& issue_id, const Json& body);
  fleet::Result issue_state(const std::string& id, const std::string& issue_id, bool open);
  fleet::Result issue_link(const std::string& id, const std::string& issue_id, const Json& body);

  // Phase F (pull requests, spec §5.5). Storage law: <repo>/ols/pulls/<n>/record.json with
  // <n> the pull's integer number, minted as one past the highest number that stands (a
  // corrupt directory still reserves its number — none is ever reused); the same `ols/`
  // exclude rider the issues ride under covers these files (untracked files are dirty in
  // git's meaning). Bare projects refuse: no worktree, no home. Merges run on gitcore's
  // three-way merge (gitcore/merge.h) and move the base ref through a CAS on the oid the
  // merge read, so a branch that moved under the ask refuses instead of being overwritten —
  // forward only, no rewrite, and the worktree is never rewritten by a merge.
  Json pulls_json(const std::string& id, const std::string& state, bool compact, std::int32_t limit,
                  std::string& err) const;
  Json pull_json(const std::string& id, std::int32_t pull, std::string& err) const;
  fleet::Result pull_new(const std::string& id, const Json& body);
  fleet::Result pull_comment(const std::string& id, std::int32_t pull, const Json& body);
  fleet::Result pull_approve(const std::string& id, std::int32_t pull, const Json& body,
                             bool approving);
  fleet::Result pull_close(const std::string& id, std::int32_t pull);
  // Reopen is close's other half (spec §5.5 "close|reopen"): it takes a CLOSED pull
  // back to open and refuses an open one, a merged one, and one whose head or base
  // branch no longer stands — a record that can never merge is not written.
  fleet::Result pull_reopen(const std::string& id, std::int32_t pull);
  // Settle one path the merge could not settle (spec §3.4). {file, content} stands
  // the settled bytes; {file, delete:true} says the path does not stand. The settle
  // rides on the pull's record and the merge's next ask carries it into gitcore's
  // resolution overload (merge.h:155-163); a re-settle of the same path replaces.
  fleet::Result pull_resolve(const std::string& id, std::int32_t pull, const Json& body);
  // The merge answers a payload, not a plain quartet: a conflict is an answered state with
  // the three sides of every unsettled path in it (spec §3.4), so the body carries
  // `conflict:true` and `files:[{path,kind,base,ours,theirs,baseText,oursText,theirsText}]`
  // beside the quartet's four words. `err` is the refusal channel: empty when the door
  // answered, set when it refused — and then the body IS the quartet.
  Json pull_merge_json(const std::string& id, std::int32_t pull, const Json& body,
                       std::string& err);

  // Phase H (builds, spec §5.6 + §7). Storage law, all under the repo's own
  // sidecar so the existing `ols/` exclude entry covers every byte written:
  //   <repo>/ols/builds.json              definitions + run records, newest
  //                                       first, runs capped ~200 (spec §2);
  //   <repo>/ols/builds-logs/<runid>.log  full transcripts, appended live;
  //   <repo>/ols/worktrees/build-<runid>/ fresh-policy worktrees, disposable;
  //   <repo>/ols/worktrees/build-<name>/  reuse-policy worktrees, kept;
  //   <repo>/ols/builds-artifacts/<runid>/ fresh runs' artifact files, copied
  //                                       out before the worktree is deleted.
  // Bare projects STAND: the run materializes its worktree under
  // ols/worktrees/ through gitcore (spec D-4 — the studio's repos are bare by
  // design, and the pulls doors proved the ols home reads on a bare repo).
  //
  // NAMED GAP (house law: a missing door is named out loud, hpp:113-119): the
  // spec's live-log road is SSE at /api/jobs/<id>/events, and this transport
  // HAS no SSE — http_server v1 is one request per connection with no chunked
  // encoding (http_server.hpp:5-7), Response carries no streaming primitive
  // (imagesvc.hpp:27-31), and the house's own jobs answer by polling
  // (imagesvc.cpp:1465 "No SSE: the page polls /api/image/jobs"). So the
  // builds log ring is a pollable read — GET builds/run/get?since=<bytes> —
  // and the SSE door is named here as missing, not faked.
  Json builds_json(const std::string& id, bool compact, std::string& err) const;
  Json build_get_json(const std::string& id, const std::string& name, std::string& err) const;
  fleet::Result builds_op(const std::string& id, const std::string& verb, const Json& body);
  // The run door answers the house shape — 202 + job_id (spec §5.6) — so it
  // answers a payload, not a plain quartet: out_payload carries the 202 body
  // (job_id, head_oid, state, def, log) and serve_post sends it with status
  // 202; a refusal is the quartet through err, as everywhere.
  fleet::Result build_run(const std::string& id, const Json& body, Json& out_payload,
                          std::string& err);
  // The status surface keyed by head-commit oid: every run record carries the
  // head_oid it materialized from, and ?head_oid=<oid> answers the runs of
  // one commit — the road a PR chip auto-posts over later.
  Json builds_runs_json(const std::string& id, const std::string& def, const std::string& head_oid,
                        const std::string& state, std::int32_t limit, std::string& err) const;
  Json build_run_get_json(const std::string& id, const std::string& run_id, std::int64_t since,
                          std::string& err) const;
  fleet::Result build_run_kill(const std::string& id, const std::string& run_id);

  // Phase H: stops starting new runs and waits (bounded) for the in-flight
  // ones. The wait is capped on purpose: a stuck child must not hold the
  // studio down, and a detached runner dies with the process anyway.
  ~Store();

  fleet::Result add(const std::string& name, const std::filesystem::path& dir);
  fleet::Result forget(const std::string& id); // drops the REGISTRY entry only;
                                               // the repo on disk is never touched
  fleet::Result rename(const std::string& id, const std::string& name);
  // display name only: the id is the wire
  // key every door names by, so it never
  // changes here (phase D lifecycle)
  fleet::Result create(const std::string& name, const std::optional<std::string>& dir, bool readme,
                       const std::string& license);
  // the new-project door (phase D1d, spec
  // §5.2 "create new"): a directory that
  // does not stand yet (or stands empty),
  // its first commit through gitcore's
  // object layer, its registry entry
  fleet::Result commit(const std::string& id, const std::string& message);
  // records the whole worktree as one commit
  // on HEAD's branch: this studio keeps no
  // index, so what stands is what commits
  // (phase D1f)
  // The branch road of the save (SPEC.md#branch-trees, tree-birth): the commit
  // lands the branch's tree and moves that branch's ref; HEAD never moves.
  fleet::Result commit_branch(const std::string& id, const std::string& message,
                              const std::string& branch);
  // The migrate door (SPEC.md#branch-trees): a legacy shape restructures into
  // the canonical one — objects and refs copied into repo/, every branch's tree
  // materialized and verified against its HEAD, and only then the old shape
  // renamed aside (never deleted). Idempotent: canonical stands canonical.
  fleet::Result migrate(const std::string& id);
  fleet::Result branch_op(const std::string& id, const Json& body);
  // The tag roads: a tag is a ref under refs/tags/, light or annotated. The
  // create door writes a tag object when the body carries a message and a
  // light ref when it does not; both refuse in words what they will not do.
  fleet::Result tag_create(const std::string& id, const Json& body);
  fleet::Result tag_delete(const std::string& id, const Json& body);
  fleet::Result stash_op(const std::string& id, const Json& body);
  fleet::Result apply_patch(const std::string& id, const std::string& patch, bool check_only);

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
  // Outline cache (phase D1c): blob oid -> symbols array. Object content is
  // immutable, so the cache never expires; the mutex guards the map only,
  // never the scan (the http server runs one worker thread per connection).
  mutable std::mutex outline_mu_;
  mutable std::unordered_map<std::string, Json> outline_cache_;
  std::vector<Project> projects_; // loaded once; add/forget rewrite the file
  // the gitcore port-access objects live in the .cpp; no other TU needs them

  // Phase H live-run state. The RUN RECORDS persist in ols/builds.json; what
  // lives here is per-boot: the log ring, the child handle, and the kill
  // state of runs in flight. builds_root_mu_ guards builds_proj_ (project id
  // -> its runner state); each project's mu serializes its non-parallel runs
  // (spec §7 — parallel:true with a fresh worktree is the one build that may
  // run beside others). The destructor stops starting new runs and waits for
  // the in-flight ones: a build in flight finishes or dies on its wall
  // timeout before the Store leaves.
  struct LiveRun;
  struct ProjRuns;
  mutable std::mutex builds_root_mu_;
  std::unordered_map<std::string, std::shared_ptr<ProjRuns>> builds_proj_;
  // B7f (D3): atomic, not a plain bool. It was written under builds_root_mu_
  // (~Store) and read under builds_done_mu_ (build_run) — one flag guarded by two
  // different mutexes is a data race on the flag itself. Atomic makes the read and
  // write well-defined regardless of which mutex (if any) is held; the mutexes
  // still guard the surrounding state (builds_live_, builds_threads_).
  std::atomic<bool> builds_stopping_{false};
  std::mutex builds_done_mu_;
  std::condition_variable builds_done_cv_;
  int builds_live_ = 0;
  // B3-U3 thread hygiene: spawned build runners are TRACKED, not detached, so
  // ~Store can join them instead of abandoning them mid-flight. Each runner
  // carries a done flag so finished runners are reaped (joined + erased) as new
  // ones spawn — otherwise the vector would grow once per build for the life of
  // the process, which is the very leak this unit exists to remove.
  // builds_threads_mu_ guards the vector; builds_done_mu_ still guards
  // builds_live_ and the join/detach decision at shutdown.
  struct RunningBuild {
    std::thread t;
    std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
  };
  std::mutex builds_threads_mu_;
  std::vector<RunningBuild> builds_threads_;
};

// Register every door in doors() on `srv`, bound to `store`. The caller owns the
// token gate and the static root; this attaches neither.
void register_doors(fleet::httpsrv::Server& srv, Store& store);

} // namespace fleet::projsvc
