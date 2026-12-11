// src/gitcore/blame.cpp — per-line attribution over the first-parent chain.
//
// The walk is a DFS over work items: (a commit, a line index inside that
// commit's copy of the path). A line index falling in an added range of the
// commit's diff against its parent attributes to that commit; every other
// index maps through the diff's unchanged spans to the parent's copy and
// rides the stack onward. The map for one parent/child pair is built by the
// same single pass over hunk lines the viewer reads: 'c' steps both cursors,
// 'd' steps only the old one, 'a' steps only the new one and marks the line
// added. Splice note: the map is built from joined lines, so a last line
// without a trailing newline compares equal to the same line with one — the
// attribution never moves on that difference alone.
//
// Nothing here throws and nothing here guesses: a path absent at the starting
// commit answers empty with a sentence, a walk past the commit cap answers
// incomplete with the cap named, and lines the cap left unreached carry the
// null id and say so in the result's why.
#include "gitcore/blame.h"

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "gitcore/diff.h"
#include "gitcore/objectstore.h"

namespace ols::gitcore {
namespace {

std::string joinLines(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& L : lines) {
    out += L;
    out += '\n';
  }
  return out;
}

struct Cache {
  std::unordered_map<std::string, CommitObject> commits;
  std::unordered_map<std::string, LineData> blobLines;
  std::unordered_map<std::string, std::string> blobText;

  const CommitObject* commit(const std::string& objectsDir, const ObjectId& id,
                             const std::string& hex,
                             std::unordered_map<std::string, std::string>& why) {
    auto it = commits.find(hex);
    if (it != commits.end())
      return &it->second;
    LooseObject lo;
    std::string w;
    if (!readObjectAny(objectsDir, id, lo, w) || lo.kind != ObjectKind::Commit) {
      why.emplace(hex, w.empty() ? "the object does not read as a commit" : w);
      return nullptr;
    }
    CommitObject co;
    std::string e;
    if (!commitParse(lo.content, co, e)) {
      why.emplace(hex, e);
      return nullptr;
    }
    return &commits.emplace(hex, std::move(co)).first->second;
  }

  // The blob's text and its lines, read once per id.
  bool blob(const std::string& objectsDir, const ObjectId& id, const std::string& hex,
            const std::string*& text, LineData& lines,
            std::unordered_map<std::string, std::string>& why) {
    auto it = blobLines.find(hex);
    if (it == blobLines.end()) {
      LooseObject lo;
      std::string w;
      if (!readObjectAny(objectsDir, id, lo, w) || lo.kind != ObjectKind::Blob) {
        why.emplace(hex, w.empty() ? "the object does not read as a blob" : w);
        return false;
      }
      auto tr = blobText.emplace(hex, std::move(lo.content));
      it = blobLines.emplace(hex, split_lines(tr.first->second)).first;
    }
    text = &blobText.at(hex);
    lines = it->second;
    return true;
  }
};

// The path's blob at one commit, walking the trees one component at a time.
bool blobAtCommit(const std::string& objectsDir, const ObjectId& commitId, const std::string& path,
                  ObjectId& out, std::unordered_map<std::string, std::string>& why) {
  LooseObject clo;
  std::string w;
  if (!readObjectAny(objectsDir, commitId, clo, w) || clo.kind != ObjectKind::Commit) {
    why.emplace(oidHex(commitId), "the starting object does not read as a commit");
    return false;
  }
  CommitObject co;
  if (!commitParse(clo.content, co, w)) {
    why.emplace(oidHex(commitId), w);
    return false;
  }
  ObjectId cur = co.tree;
  std::size_t b = 0;
  while (true) {
    const std::size_t slash = path.find('/', b);
    const std::string_view part = slash == std::string::npos
                                      ? std::string_view(path).substr(b)
                                      : std::string_view(path.data() + b, slash - b);
    const bool last = slash == std::string::npos;
    LooseObject tlo;
    if (!readObjectAny(objectsDir, cur, tlo, w) || tlo.kind != ObjectKind::Tree)
      return false;
    TreeObject tree;
    if (!treeParse(tlo.content, tree, w))
      return false;
    bool found = false;
    for (const TreeEntry& te : tree.entries) {
      if (te.name != part)
        continue;
      if (last) {
        out = te.id;
        return true;
      }
      if (treeModeDirectory(te.mode)) {
        cur = te.id;
        found = true;
        break;
      }
    }
    if (!found)
      return false;
    if (last)
      return false;
    b = slash + 1;
  }
}

// One parent/child pair's mapping: for every line index of the child's copy,
// the parent's index it came from, or -1 where the child's commit added it.
struct PairMap {
  std::vector<int> toParent;
  std::vector<bool> added;
};

PairMap buildPairMap(const LineData& parent, const LineData& child) {
  PairMap m;
  m.toParent.assign(child.lines.size(), -1);
  m.added.assign(child.lines.size(), false);
  const DiffResult d = diff_blobs(joinLines(parent.lines), joinLines(child.lines));
  int a = 0, b = 0;
  const std::size_t n = m.toParent.size();
  for (const Hunk& h : d.hunks) {
    const int hb = h.startB > 0 ? h.startB - 1 : 0;
    for (; b < hb && static_cast<std::size_t>(b) < n; ++b) {
      if (a < static_cast<int>(parent.lines.size()))
        m.toParent[static_cast<std::size_t>(b)] = a;
      ++a;
    }
    for (const HunkLine& L : h.lines) {
      if (static_cast<std::size_t>(b) >= n)
        break;
      if (L.kind == 'c') {
        if (a < static_cast<int>(parent.lines.size()))
          m.toParent[static_cast<std::size_t>(b)] = a;
        ++a;
        ++b;
      } else if (L.kind == 'd') {
        ++a;
      } else {
        m.added[static_cast<std::size_t>(b)] = true;
        ++b;
      }
    }
  }
  for (; b < static_cast<int>(n); ++b) {
    if (a < static_cast<int>(parent.lines.size()))
      m.toParent[static_cast<std::size_t>(b)] = a;
    ++a;
  }
  return m;
}

struct MapKey {
  std::string parent, child;
  bool operator==(const MapKey& o) const { return parent == o.parent && child == o.child; }
};
struct MapKeyHash {
  std::size_t operator()(const MapKey& k) const {
    return std::hash<std::string>()(k.parent) * 31u + std::hash<std::string>()(k.child);
  }
};

struct Work {
  ObjectId commit;
  std::int64_t line;   // index inside THIS commit's copy of the path
  std::int64_t origin; // index inside the STARTING copy — where the answer lands
};

} // namespace

BlameResult blame_path(const std::string& objectsDir, const ObjectId& start,
                       const std::string& path, std::uint64_t maxCommits) {
  BlameResult result;
  std::unordered_map<std::string, std::string> why;
  Cache cache;

  ObjectId startBlob;
  if (!blobAtCommit(objectsDir, start, path, startBlob, why)) {
    result.complete = true;
    result.why = "the path does not stand at the starting commit";
    return result;
  }
  const std::string startHex = oidHex(startBlob);
  const std::string* startText = nullptr;
  LineData startLines;
  if (!cache.blob(objectsDir, startBlob, startHex, startText, startLines, why)) {
    result.complete = true;
    result.why = why.count(startHex) ? why[startHex] : "the starting blob does not read";
    return result;
  }

  std::vector<Work> stack;
  stack.reserve(startLines.lines.size());
  for (std::int64_t i = 0; i < static_cast<std::int64_t>(startLines.lines.size()); ++i)
    stack.push_back(Work{start, i, i});
  std::unordered_map<std::string, std::uint64_t> depthOf;
  depthOf.emplace(oidHex(start), 0);
  std::unordered_set<std::string> seenCommits;
  std::unordered_map<MapKey, PairMap, MapKeyHash> maps;

  std::vector<BlameLine> lines(startLines.lines.size());
  bool capped = false;
  while (!stack.empty()) {
    const Work w = stack.back();
    stack.pop_back();
    const std::string chw = oidHex(w.commit);
    // The cap counts commits walked, not work items: every line of one commit
    // is one commit's business, and skipping the second line would leave it
    // null-headed for no reason the result could name.
    if (seenCommits.insert(chw).second && seenCommits.size() > maxCommits) {
      capped = true;
      break;
    }
    const CommitObject* co = cache.commit(objectsDir, w.commit, chw, why);
    if (co == nullptr)
      continue; // the object layer named why; the line keeps its null id
    ObjectId blob;
    if (!blobAtCommit(objectsDir, w.commit, path, blob, why)) {
      continue;
    }
    const std::string bh = oidHex(blob);
    const std::string* text = nullptr;
    LineData data;
    if (!cache.blob(objectsDir, blob, bh, text, data, why))
      continue;
    if (co->parents.empty()) {
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    const ObjectId parent = co->parents.front();
    ObjectId pblob;
    LineData pdata;
    const std::string* ptext = nullptr;
    if (!blobAtCommit(objectsDir, parent, path, pblob, why)) {
      // The parent does not carry the path: this commit is what introduced it.
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    const std::string pbh = oidHex(pblob);
    if (!cache.blob(objectsDir, pblob, pbh, ptext, pdata, why)) {
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    const MapKey key{pbh, bh};
    auto mIt = maps.find(key);
    if (mIt == maps.end())
      mIt = maps.emplace(key, buildPairMap(pdata, data)).first;
    const PairMap& pm = mIt->second;
    const std::size_t idx = static_cast<std::size_t>(w.line);
    if (idx >= pm.added.size()) {
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    if (pm.added[idx]) {
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    const int mapped = pm.toParent[idx];
    if (mapped < 0) {
      lines[static_cast<std::size_t>(w.origin)] = BlameLine{w.commit, w.line + 1};
      continue;
    }
    const std::string ph = oidHex(parent);
    if (!depthOf.count(ph))
      depthOf[ph] = depthOf[chw] + 1;
    stack.push_back(Work{parent, mapped, w.origin});
  }

  if (capped) {
    result.complete = false;
    result.why = "the walk outran the commit cap of " + std::to_string(maxCommits);
  }

  // Oldest first: the deepest first-parent step stands first, ties by hex.
  std::vector<std::pair<std::uint64_t, std::string>> order;
  for (const BlameLine& L : lines) {
    if (L.commit.is_null() || L.commit.hex.empty())
      continue;
    const std::string h = oidHex(L.commit);
    std::uint64_t d = 0;
    auto it = depthOf.find(h);
    if (it != depthOf.end())
      d = it->second;
    order.emplace_back(d, h);
  }
  std::sort(order.begin(), order.end(), [](const auto& x, const auto& y) {
    if (x.first != y.first)
      return x.first > y.first;
    return x.second < y.second;
  });
  for (const auto& entry : order) {
    bool dup = false;
    for (const ObjectId& e : result.commits) {
      if (oidHex(e) == entry.second) {
        dup = true;
        break;
      }
    }
    if (!dup)
      result.commits.push_back(ObjectId(entry.second));
  }
  result.lines = std::move(lines);
  return result;
}

} // namespace ols::gitcore