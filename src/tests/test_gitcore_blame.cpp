// src/tests/test_gitcore_blame.cpp — the blame kernel pinned on loose-object
// repositories this file builds: whole-file attribution, one-line change, an
// insertion that shifts the chain, a path added later, deletion survivors, and
// the commit cap naming itself. The repositories are real: blobs, trees and
// commits written through the object layer's own door and read back through
// the path the kernel walks.

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "core/test.hpp"
#include "gitcore/blame.h"
#include "gitcore/objects.h"

namespace {

using ols::gitcore::blame_path;
using ols::gitcore::BlameResult;
using ols::gitcore::CommitObject;
using ols::gitcore::commitSerialize;
using ols::gitcore::looseObjectWrite;
using ols::gitcore::ObjectId;
using ols::gitcore::ObjectKind;
using ols::gitcore::TreeEntry;
using ols::gitcore::treeEntryCompare;
using ols::gitcore::TreeObject;
using ols::gitcore::treeSerialize;

// The blame repo stands in the system temp dir, never the working tree: a bare
// relative path landed it in the project root, and nothing removed it after the
// last case, so every run left t_blame_repo behind in the tree. The exit guard
// takes it down so a run leaves nothing (the scratch law the wire fixtures keep,
// test_gitcore_interop.cpp:85 / test_gitcore_serve_http.cpp:46).
const std::string kRepoPath = fleet::tmp_dir() + "/t_blame_repo";
const char* kRepo = kRepoPath.c_str();

void freshRepo() { std::filesystem::remove_all(kRepo); }

struct RepoExitCleanup {
  ~RepoExitCleanup() {
    std::error_code ec;
    std::filesystem::remove_all(kRepo, ec);
  }
};
[[maybe_unused]] const RepoExitCleanup kRepoExitCleanup{};

std::string putBlob(const std::string& text) {
  ObjectId id;
  std::string err;
  const bool ok = looseObjectWrite(kRepo, ObjectKind::Blob, text, id, err);
  FLEET_CHECK(ok);
  if (!ok)
    FLEET_CHECK(err.empty());
  return id.to_hex();
}

std::string putTree(const std::vector<TreeEntry>& entries) {
  TreeObject tree;
  tree.entries = entries;
  std::sort(tree.entries.begin(), tree.entries.end(), treeEntryCompare);
  std::string content, err;
  const bool ok = treeSerialize(tree, content, err);
  FLEET_CHECK(ok);
  ObjectId id;
  const bool wok = looseObjectWrite(kRepo, ObjectKind::Tree, content, id, err);
  FLEET_CHECK(wok);
  return id.to_hex();
}

std::string putCommit(const std::string& treeHex, const std::vector<std::string>& parents,
                      long long when) {
  CommitObject commit;
  commit.tree = ObjectId(treeHex);
  for (const std::string& p : parents)
    commit.parents.push_back(ObjectId(p));
  commit.author.name = "Test Person";
  commit.author.email = "test@example.invalid";
  commit.author.seconds = when;
  commit.author.zone = "+0000";
  commit.committer = commit.author;
  commit.message = "the message\n";
  std::string content, err;
  const bool ok = commitSerialize(commit, content, err);
  FLEET_CHECK(ok);
  ObjectId id;
  const bool wok = looseObjectWrite(kRepo, ObjectKind::Commit, content, id, err);
  FLEET_CHECK(wok);
  return id.to_hex();
}

// One file in the tree, named path.
std::string commitWithFile(const std::string& path, const std::string& text,
                           const std::vector<std::string>& parents, long long when) {
  const std::string blob = putBlob(text);
  const std::string tree = putTree({TreeEntry{"100644", path, ObjectId(blob)}});
  return putCommit(tree, parents, when);
}

bool hexEq(const ObjectId& a, const std::string& hex) { return a.to_hex() == hex; }

} // namespace

FLEET_CASE(gitcore, blame_a_single_commit_carries_every_line) {
  freshRepo();
  const std::string c1 = commitWithFile("notes.txt", "alpha\nbeta\ngamma\n", {}, 1704067200);
  const BlameResult r = blame_path(kRepo, ObjectId(c1), "notes.txt");
  FLEET_CHECK(r.complete);
  FLEET_CHECK_EQ(r.lines.size(), 3u);
  for (std::size_t i = 0; i < r.lines.size(); ++i) {
    FLEET_CHECK(hexEq(r.lines[i].commit, c1));
    FLEET_CHECK_EQ(r.lines[i].lineInCommit, static_cast<std::int64_t>(i) + 1);
  }
  FLEET_CHECK_EQ(r.commits.size(), 1u);
  FLEET_CHECK(hexEq(r.commits[0], c1));
}

FLEET_CASE(gitcore, blame_one_changed_line_attaches_to_the_changer) {
  freshRepo();
  const std::string c1 = commitWithFile("notes.txt", "alpha\nbeta\ngamma\n", {}, 1704067200);
  const std::string c2 = commitWithFile("notes.txt", "alpha\nBETA\ngamma\n", {c1}, 1704067201);
  const BlameResult r = blame_path(kRepo, ObjectId(c2), "notes.txt");
  FLEET_CHECK(r.complete);
  FLEET_CHECK_EQ(r.lines.size(), 3u);
  FLEET_CHECK(hexEq(r.lines[0].commit, c1));
  FLEET_CHECK(hexEq(r.lines[1].commit, c2));
  FLEET_CHECK(hexEq(r.lines[2].commit, c1));
  // Oldest first: the parent's commit stands before the child's.
  FLEET_CHECK_EQ(r.commits.size(), 2u);
  FLEET_CHECK(hexEq(r.commits[0], c1));
  FLEET_CHECK(hexEq(r.commits[1], c2));
}

FLEET_CASE(gitcore, blame_an_insertion_shifts_the_chain_without_breaking_it) {
  freshRepo();
  const std::string c1 = commitWithFile("notes.txt", "alpha\nbeta\ngamma\n", {}, 1704067200);
  const std::string c2 =
      commitWithFile("notes.txt", "zero\nalpha\nbeta\ngamma\n", {c1}, 1704067201);
  const BlameResult r = blame_path(kRepo, ObjectId(c2), "notes.txt");
  FLEET_CHECK(r.complete);
  FLEET_CHECK_EQ(r.lines.size(), 4u);
  FLEET_CHECK(hexEq(r.lines[0].commit, c2));
  FLEET_CHECK(hexEq(r.lines[1].commit, c1));
  FLEET_CHECK(hexEq(r.lines[2].commit, c1));
  FLEET_CHECK(hexEq(r.lines[3].commit, c1));
  // The survivors keep their place inside the parent's copy.
  FLEET_CHECK_EQ(r.lines[1].lineInCommit, 1);
  FLEET_CHECK_EQ(r.lines[3].lineInCommit, 3);
}

FLEET_CASE(gitcore, blame_a_path_added_later_is_absent_at_the_root_and_whole_at_its_birth) {
  freshRepo();
  const std::string c1 = commitWithFile("notes.txt", "alpha\n", {}, 1704067200);
  const std::string c2 = commitWithFile("extra.txt", "one\ntwo\n", {c1}, 1704067201);
  const BlameResult atRoot = blame_path(kRepo, ObjectId(c1), "extra.txt");
  FLEET_CHECK(atRoot.complete);
  FLEET_CHECK_EQ(atRoot.lines.size(), 0u);
  FLEET_CHECK(atRoot.why.find("does not stand") != std::string::npos);
  const BlameResult atBirth = blame_path(kRepo, ObjectId(c2), "extra.txt");
  FLEET_CHECK(atBirth.complete);
  FLEET_CHECK_EQ(atBirth.lines.size(), 2u);
  FLEET_CHECK(hexEq(atBirth.lines[0].commit, c2));
  FLEET_CHECK(hexEq(atBirth.lines[1].commit, c2));
}

FLEET_CASE(gitcore, blame_survivors_of_a_deletion_keep_their_true_places) {
  freshRepo();
  const std::string c1 = commitWithFile("notes.txt", "alpha\nbeta\ngamma\n", {}, 1704067200);
  const std::string c2 = commitWithFile("notes.txt", "alpha\ngamma\n", {c1}, 1704067201);
  const BlameResult r = blame_path(kRepo, ObjectId(c2), "notes.txt");
  FLEET_CHECK(r.complete);
  FLEET_CHECK_EQ(r.lines.size(), 2u);
  FLEET_CHECK(hexEq(r.lines[0].commit, c1));
  FLEET_CHECK(hexEq(r.lines[1].commit, c1));
  FLEET_CHECK_EQ(r.lines[0].lineInCommit, 1);
  FLEET_CHECK_EQ(r.lines[1].lineInCommit, 3);
}

FLEET_CASE(gitcore, blame_a_capped_walk_names_the_cap_and_leaves_nulls) {
  freshRepo();
  std::string parent;
  for (int i = 0; i < 4; ++i) {
    parent = commitWithFile("notes.txt", "line" + std::to_string(i) + "\nrest\n",
                            parent.empty() ? std::vector<std::string>{}
                                           : std::vector<std::string>{parent},
                            1704067200 + i);
  }
  const BlameResult r = blame_path(kRepo, ObjectId(parent), "notes.txt", 2);
  FLEET_CHECK(!r.complete);
  FLEET_CHECK(r.why.find("commit cap") != std::string::npos);
  bool sawNull = false;
  for (const auto& L : r.lines)
    sawNull = sawNull || L.commit.is_null();
  FLEET_CHECK(sawNull);
}