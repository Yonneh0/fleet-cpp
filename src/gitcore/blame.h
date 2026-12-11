// src/gitcore/blame.h — per-line attribution, the piece the studio's viewer was
// missing when it had to name its blame control disabled.
//
// The shape git keeps: for every line of one path at one commit, the commit
// that last changed that line. The walk is the first-parent chain from the
// starting commit — merges are stated, not silently averaged: a line that
// arrived on a side branch rides the commit that introduced it here, and the
// chain this walk follows is the first parent's, which is what the history
// door already reads.
//
// Failure is a return value, never a thrown exception: a path that does not
// stand at the starting commit answers with an empty result and a sentence
// saying so, and a walk that outruns its commit cap answers incomplete with
// the cap named. Nothing here asks for a library it does not already carry.
#ifndef OLS_GITCORE_BLAME_H
#define OLS_GITCORE_BLAME_H

#include <cstdint>
#include <string>
#include <vector>

#include "gitcore/objects.h"

namespace ols::gitcore {

// One line of the answered file: the commit that last touched it and the
// 1-based line that line held inside that commit's own copy of the path.
struct BlameLine {
  ObjectId commit;
  std::int64_t lineInCommit = 0;
};

// The answer as a whole: the lines of the starting commit's copy of the path,
// the commits they attribute to oldest-first, and the honest state of the
// walk when it stopped early.
struct BlameResult {
  std::vector<BlameLine> lines;
  std::vector<ObjectId> commits; // unique, oldest first, only those attributed
  bool complete = true;
  std::string why; // empty when complete; names the stop otherwise
};

// Blame one path at one commit. The objects directory is the one every read
// walks; the path is written the way git writes it. The commit cap bounds the
// walk, not the file: a long history is the cap's business, a long file is
// not.
BlameResult blame_path(const std::string& objectsDir, const ObjectId& start,
                       const std::string& path, std::uint64_t maxCommits = 4096);

} // namespace ols::gitcore

#endif // OLS_GITCORE_BLAME_H