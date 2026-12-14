// src/tests/test_gitcore_receive.cpp — the receive door, the diff, and the merge
// of the ported gitcore, driven through the in-memory RepoAccess fake with packs
// this file builds out of the object layer's own framing.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/diff.h"
#include "gitcore/merge.h"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"
#include "gitcore/receive.h"
#include "gitcore_fakes.hpp"

namespace {

using ols::gitcore::CommitObject;
using ols::gitcore::detect_exact_renames;
using ols::gitcore::diff_blobs;
using ols::gitcore::diff_lines;
using ols::gitcore::DiffOptions;
using ols::gitcore::DiffResult;
using ols::gitcore::LineData;
using ols::gitcore::ListingEntry;
using ols::gitcore::LooseForPack;
using ols::gitcore::MergeOutcome;
using ols::gitcore::mergePull;
using ols::gitcore::MergeResolution;
using ols::gitcore::MergeStyle;
using ols::gitcore::ObjectId;
using ols::gitcore::parseCommands;
using ols::gitcore::receive;
using ols::gitcore::ReceiveCommand;
using ols::gitcore::ReceivePolicy;
using ols::gitcore::RecordKind;
using ols::gitcore::render_unified;
using ols::gitcore::reportStatus;
using ols::gitcore::split_lines;
using ols::gitcore::TreeEntry;
using ols::gitcore::TreeObject;
using ols::gitcore::UnifiedInput;
using ols::gitcore::word_spans;
using ols::gitcore::WordSpan;
using ols::gitcore::writePack;
using ols::gitcore::detail::gridFitsSpan;

const char kNull[] = "0000000000000000000000000000000000000000";

// An object added to the pack being built, and its id, from the object layer's
// own "type size NUL" framing.
// The bodies behind the ids this file writes into a pack. A fake repository the
// merge walks has to answer readObject with what the object IS — the content a
// commit or a tree carries — because that is what merge.cpp parses straight out
// of the port's own reader (merge.cpp:99-130); pack bytes and empty strings will
// not do.
struct SeedRow {
  std::string kind;
  std::string content;
};

std::map<std::string, SeedRow>& seedRows() {
  static std::map<std::string, SeedRow> rows;
  return rows;
}

void seedInto(gcfake::FakeRepo& repo) {
  for (const std::pair<const std::string, SeedRow>& row : seedRows()) {
    repo.putObject(row.first, row.second.kind, row.second.content);
  }
}

std::string packRecord(std::vector<LooseForPack>& into, RecordKind kind,
                       const std::string& content) {
  ols::gitcore::ObjectKind objectKind = ols::gitcore::ObjectKind::Blob;
  const char* word = "blob";
  if (kind == RecordKind::Tree) {
    objectKind = ols::gitcore::ObjectKind::Tree;
    word = "tree";
  } else if (kind == RecordKind::Commit) {
    objectKind = ols::gitcore::ObjectKind::Commit;
    word = "commit";
  } else if (kind == RecordKind::Tag) {
    objectKind = ols::gitcore::ObjectKind::Tag;
    word = "tag";
  }
  std::string raw;
  std::string error;
  ols::gitcore::objectBytes(objectKind, content, raw, error);
  LooseForPack record;
  record.kind = kind;
  // The CONTENT, not the framed bytes: writePack stands the record's own header
  // in front of what it is given (packfile.cpp:818-846).
  record.content.assign(content.begin(), content.end());
  into.push_back(record);
  const std::string hex = ols::gitcore::sha1Hex(raw);
  seedRows()[hex] = SeedRow{word, content};
  return hex;
}

std::string emptyTreeOid(std::vector<LooseForPack>& into) {
  return packRecord(into, RecordKind::Tree, std::string());
}

std::string makeTree(std::vector<LooseForPack>& into, const std::vector<TreeEntry>& entries) {
  TreeObject tree;
  tree.entries = entries;
  std::string content;
  std::string error;
  ols::gitcore::treeSerialize(tree, content, error);
  return packRecord(into, RecordKind::Tree, content);
}

std::string makeCommit(std::vector<LooseForPack>& into, const std::string& tree,
                       const std::vector<std::string>& parents, long long when = 1704067200) {
  CommitObject commit;
  commit.tree = ObjectId(tree);
  for (const std::string& parent : parents) {
    commit.parents.push_back(ObjectId(parent));
  }
  commit.author.name = "Test Person";
  commit.author.email = "test@example.invalid";
  commit.author.seconds = when;
  commit.author.zone = "+0000";
  commit.committer = commit.author;
  commit.message = "the message\n";
  std::string content;
  std::string error;
  ols::gitcore::commitSerialize(commit, content, error);
  return packRecord(into, RecordKind::Commit, content);
}

} // namespace

FLEET_CASE(gitcore, gc_the_commands_parse_and_refuse) {
  std::vector<ReceiveCommand> cmds;
  std::string error;
  const std::string line = std::string(kNull) + " " + std::string(40, 'a') + " refs/heads/main";
  FLEET_CHECK(parseCommands(std::vector<std::string>{line}, cmds, error));
  FLEET_CHECK_EQ(cmds.size(), 1u);
  FLEET_CHECK_EQ(cmds[0].name, "refs/heads/main");
  FLEET_CHECK_EQ(cmds[0].oldOid, kNull);
  FLEET_CHECK_EQ(cmds[0].newOid, std::string(40, 'a'));

  // A delete is the null oid on the right of the space; two commands keep order.
  cmds.clear();
  const std::string del = std::string(40, 'b') + " " + kNull + " refs/heads/gone";
  FLEET_CHECK(parseCommands(std::vector<std::string>{line, del}, cmds, error));
  FLEET_CHECK_EQ(cmds.size(), 2u);
  FLEET_CHECK_EQ(cmds[1].name, "refs/heads/gone");

  // The wire shape real git sends: the command ends with a NUL before its
  // (possibly empty) capability list, so the name is what stands before it.
  cmds.clear();
  std::string capped = std::string(kNull) + " " + std::string(40, 'c') + " refs/heads/x";
  capped += '\0';
  capped += "report-status";
  FLEET_CHECK(parseCommands(std::vector<std::string>{capped}, cmds, error));
  FLEET_CHECK_EQ(cmds.size(), 1u);
  FLEET_CHECK_EQ(cmds[0].name, std::string("refs/heads/x"));
  cmds.clear();
  std::string bare = std::string(kNull) + " " + std::string(40, 'd') + " refs/heads/y";
  bare += '\0';
  FLEET_CHECK(parseCommands(std::vector<std::string>{bare}, cmds, error));
  FLEET_CHECK_EQ(cmds.size(), 1u);
  FLEET_CHECK_EQ(cmds[0].name, std::string("refs/heads/y"));

  // Refused: two fields, an id that is not one, a name that is not one.
  FLEET_CHECK(!parseCommands(std::vector<std::string>{"only two fields"}, cmds, error));
  FLEET_CHECK(!parseCommands(
      std::vector<std::string>{"nosuchid " + std::string(40, 'a') + " refs/heads/x"}, cmds, error));
  FLEET_CHECK(!parseCommands(
      std::vector<std::string>{std::string(kNull) + " " + std::string(40, 'a') + " not a ref name"},
      cmds, error));
}

FLEET_CASE(gitcore, gc_a_push_lands_its_objects_then_its_ref) {
  std::vector<LooseForPack> objects;
  const std::string tree = emptyTreeOid(objects);
  const std::string commit = makeCommit(objects, tree, std::vector<std::string>());

  std::vector<std::uint8_t> pack;
  std::vector<ols::gitcore::IndexEntry> entries;
  std::string error;
  FLEET_CHECK(writePack(objects, pack, entries));

  std::vector<ReceiveCommand> cmds;
  ReceiveCommand command;
  command.name = "refs/heads/new";
  command.oldOid = kNull;
  command.newOid = commit;
  cmds.push_back(command);

  gcfake::FakeRepo repo;
  ReceivePolicy policy;
  std::vector<std::pair<std::string, std::string>> results;
  bool packFailed = true;
  const bool pushed = receive(repo, pack, cmds, policy, results, packFailed, error);
  FLEET_CHECK_EQ(error, std::string()); // a push that lands says nothing on the way
  FLEET_CHECK(pushed);
  FLEET_CHECK(!packFailed);

  // The objects first: tree and commit both stand, written whole before the ref.
  FLEET_CHECK_EQ(repo.writes(), 2u);
  FLEET_CHECK(repo.hasObject(commit));
  FLEET_CHECK(repo.hasObject(tree));
  std::string kind;
  std::string content;
  FLEET_CHECK(repo.readObject(commit, kind, content));
  FLEET_CHECK_EQ(kind, "commit");

  // Then the ref, as one transaction; the row for a moved ref carries no words.
  FLEET_CHECK_EQ(results.size(), 1u);
  FLEET_CHECK_EQ(results[0].first, "refs/heads/new");
  FLEET_CHECK(results[0].second.empty());
  FLEET_CHECK_EQ(repo.commits(), 1u);
  std::string held;
  FLEET_CHECK(repo.refValue("refs/heads/new", held));
  FLEET_CHECK_EQ(held, commit);
}

FLEET_CASE(gitcore, gc_a_refusing_command_refuses_only_itself) {
  std::vector<LooseForPack> objects;
  const std::string tree = emptyTreeOid(objects);
  const std::string commit = makeCommit(objects, tree, std::vector<std::string>());
  std::vector<std::uint8_t> pack;
  std::vector<ols::gitcore::IndexEntry> entries;
  std::string error;
  FLEET_CHECK(writePack(objects, pack, entries));

  gcfake::FakeRepo repo;
  repo.setRef("refs/heads/held", std::string(40, '9')); // not the old id the command states

  std::vector<ReceiveCommand> cmds;
  ReceiveCommand wrongOld;
  wrongOld.name = "refs/heads/held";
  wrongOld.oldOid = std::string(40, '7');
  wrongOld.newOid = commit;
  cmds.push_back(wrongOld);

  ReceivePolicy policy;
  std::vector<std::pair<std::string, std::string>> results;
  const bool partial = receive(repo, pack, cmds, policy, results, error);
  FLEET_CHECK_EQ(error, std::string()); // the refusal is the row's, not the door's
  FLEET_CHECK(partial);
  FLEET_CHECK_EQ(results.size(), 1u);
  FLEET_CHECK(!results[0].second.empty()); // its own refusal, in words
  // The objects still stand — a push keeps what it received even when a ref
  // does not move (receive.h:132-134) — but the ref did not.
  FLEET_CHECK(repo.hasObject(commit));
  std::string held;
  FLEET_CHECK(repo.refValue("refs/heads/held", held));
  FLEET_CHECK_EQ(held, std::string(40, '9'));
}

FLEET_CASE(gitcore, gc_a_pack_over_the_bound_is_refused_before_it_is_read) {
  std::vector<LooseForPack> objects;
  emptyTreeOid(objects);
  std::vector<std::uint8_t> pack;
  std::vector<ols::gitcore::IndexEntry> entries;
  std::string error;
  FLEET_CHECK(writePack(objects, pack, entries));

  std::vector<ReceiveCommand> cmds;
  ReceiveCommand command;
  command.name = "refs/heads/new";
  command.oldOid = kNull;
  command.newOid = std::string(40, 'a');
  cmds.push_back(command);

  gcfake::FakeRepo repo;
  ReceivePolicy policy;
  policy.maxPackBytes = 8ull; // the pack above stands taller than this
  std::vector<std::pair<std::string, std::string>> results;
  bool packFailed = false;
  FLEET_CHECK(!receive(repo, pack, cmds, policy, results, packFailed, error));
  FLEET_CHECK(packFailed); // the answer may lead with "unpack ng"
  FLEET_CHECK_EQ(repo.writes(), 0u);
  FLEET_CHECK_EQ(repo.commits(), 0u);

  // A pack that is not a pack is the same kind of refusal.
  gcfake::FakeRepo other;
  bool otherFailed = false;
  std::vector<std::pair<std::string, std::string>> otherResults;
  FLEET_CHECK(!receive(other, std::vector<std::uint8_t>(64u, 0x5au), cmds, policy, otherResults,
                       otherFailed, error));
  FLEET_CHECK(otherFailed);
  FLEET_CHECK_EQ(other.writes(), 0u);
}

FLEET_CASE(gitcore, gc_a_tree_naming_a_banned_path_is_refused_by_name) {
  // pathBanned's law (receive.cpp:872-891): a segment that is "..", or a path
  // that starts with "/", is a path no repository may carry. This pack carries
  // one - in the tree of the very commit the ref names - and the refusal must
  // name the path, not merely fail: the ban is judged on the content the pack
  // brings (receive.cpp:1405-1413) and answered per command (receive.cpp:1471-1476).
  std::vector<LooseForPack> objects;
  const std::string blob = packRecord(objects, RecordKind::Blob, "the bytes\n");
  TreeEntry evil;
  evil.mode = "100644";
  evil.name = "..";
  evil.id = ols::gitcore::ObjectId(blob);
  const std::string tree = makeTree(objects, {evil});
  const std::string commit = makeCommit(objects, tree, std::vector<std::string>());

  std::vector<std::uint8_t> pack;
  std::vector<ols::gitcore::IndexEntry> entries;
  std::string error;
  FLEET_CHECK(writePack(objects, pack, entries));

  std::vector<ReceiveCommand> cmds;
  ReceiveCommand command;
  command.name = "refs/heads/new";
  command.oldOid = kNull;
  command.newOid = commit;
  cmds.push_back(command);

  gcfake::FakeRepo repo;
  ReceivePolicy policy;
  std::vector<std::pair<std::string, std::string>> results;
  const bool pushed = receive(repo, pack, cmds, policy, results, error);
  FLEET_CHECK(pushed);                    // the door answered; the command refused
  FLEET_CHECK_EQ(error, std::string());  // the refusal is the row's, not the door's
  FLEET_CHECK_EQ(results.size(), 1u);
  FLEET_CHECK(results[0].second.find("no repository may carry") != std::string::npos);
  FLEET_CHECK(results[0].second.find("'..'") != std::string::npos); // the path, named
  // The ref did not move: the ban stands before the write, not after it.
  std::string held;
  FLEET_CHECK(!repo.refValue("refs/heads/new", held));
}

FLEET_CASE(gitcore, gc_a_pack_over_the_default_cap_is_refused_with_the_cap_named) {
  // The shipped cap (receive.h:110: 64 MiB) gates the bytes AS HANDED, before
  // any of them is read (receive.cpp:1140-1146). A junk buffer one byte over
  // the cap is the cheapest honest traveler: if the door reads before it
  // measures, this case dies on a parse error instead - and that death is the
  // finding. The refusal must name the cap in bytes, so a widened cap cannot
  // pass silently.
  std::vector<std::uint8_t> over(64ull * 1024ull * 1024ull + 1u, 0x5au);
  std::vector<ReceiveCommand> cmds;
  ReceiveCommand command;
  command.name = "refs/heads/new";
  command.oldOid = kNull;
  command.newOid = std::string(40, 'a');
  cmds.push_back(command);

  gcfake::FakeRepo repo;
  ReceivePolicy policy; // the shipped default - the cap under test is ITS cap
  std::vector<std::pair<std::string, std::string>> results;
  bool packFailed = false;
  std::string error;
  FLEET_CHECK(!receive(repo, over, cmds, policy, results, packFailed, error));
  FLEET_CHECK(packFailed);
  FLEET_CHECK_EQ(repo.writes(), 0u);
  FLEET_CHECK(error.find("the pack is over the accepted size") != std::string::npos);
  FLEET_CHECK(error.find("67108864") != std::string::npos); // the cap, in bytes, named
}

FLEET_CASE(gitcore, gc_a_delete_lands_as_a_removal) {
  gcfake::FakeRepo repo;
  repo.setRef("refs/heads/gone", std::string(40, 'b'));

  std::vector<ReceiveCommand> cmds;
  ReceiveCommand del;
  del.name = "refs/heads/gone";
  del.oldOid = std::string(40, 'b');
  del.newOid = kNull;
  cmds.push_back(del);

  ReceivePolicy policy;
  std::vector<std::pair<std::string, std::string>> results;
  std::string error;
  // No pack at all: the delete-only push (receive.h:129-131).
  FLEET_CHECK(receive(repo, std::vector<std::uint8_t>(), cmds, policy, results, error));
  FLEET_CHECK_EQ(results.size(), 1u);
  FLEET_CHECK(results[0].second.empty());
  std::string held;
  FLEET_CHECK(!repo.refValue("refs/heads/gone", held));
}

FLEET_CASE(gitcore, gc_report_status_frames_the_answer) {
  std::vector<std::pair<std::string, std::string>> results;
  results.push_back(std::make_pair("refs/heads/main", std::string()));
  results.push_back(std::make_pair("refs/heads/other", std::string("non-fast-forward")));
  std::vector<std::uint8_t> out;
  std::string error;
  FLEET_CHECK(reportStatus(results, out, error));
  const std::string text(out.begin(), out.end());
  FLEET_CHECK(text.find("unpack ok") != std::string::npos);
  FLEET_CHECK(text.find("ok refs/heads/main") != std::string::npos);
  FLEET_CHECK(text.find("ng refs/heads/other non-fast-forward") != std::string::npos);
  FLEET_CHECK(text.find("0000") != std::string::npos); // the flush closes it

  // The whole-body failure variant states that instead of per-ref rows.
  std::vector<std::uint8_t> body;
  FLEET_CHECK(reportStatus(results, "pack failed", body, error));
  const std::string bodyText(body.begin(), body.end());
  FLEET_CHECK(bodyText.find("unpack ng pack failed") != std::string::npos);
}

FLEET_CASE(gitcore, gc_the_diff_reports_what_changed_and_renders_it) {
  DiffOptions options;
  const DiffResult same = diff_blobs("one\ntwo\n", "one\ntwo\n", options);
  FLEET_CHECK_EQ(same.hunks.size(), 0u);

  const DiffResult added = diff_blobs("one\ntwo\n", "one\ntwo\nthree\n", options);
  FLEET_CHECK(!added.hunks.empty());
  UnifiedInput input;
  input.pathA = "a/f.txt";
  input.pathB = "a/f.txt";
  const std::string rendered = render_unified(added, input);
  FLEET_CHECK(rendered.find("+++ b/a/f.txt") != std::string::npos);
  FLEET_CHECK(rendered.find("+three") != std::string::npos);
  FLEET_CHECK(rendered.find("@@") != std::string::npos);

  const DiffResult removed = diff_blobs("one\ntwo\nthree\n", "one\nthree\n", options);
  FLEET_CHECK(render_unified(removed, input).find("-two") != std::string::npos);

  // The "no newline at end of file" marker rides on the line it belongs to.
  const DiffResult noNewline = diff_blobs("one\n", "one", options);
  FLEET_CHECK(render_unified(noNewline, input).find("No newline at end of file") !=
              std::string::npos);

  // diff_lines takes the lines already split.
  LineData a;
  a.lines = std::vector<std::string>{"x", "y"};
  LineData b;
  b.lines = std::vector<std::string>{"x", "z"};
  const DiffResult byLines = diff_lines(a, b, options);
  FLEET_CHECK(!byLines.hunks.empty());
  FLEET_CHECK_EQ(byLines.aLineCount, 2u);
  FLEET_CHECK_EQ(byLines.bLineCount, 2u);

  // The word spans inside a changed pair.
  const std::vector<WordSpan> spans = word_spans("hello world", "hello there");
  FLEET_CHECK(!spans.empty());
  bool sawChange = false;
  for (const WordSpan& span : spans) {
    if (span.bLen > 0) {
      sawChange = true;
    }
  }
  FLEET_CHECK(sawChange);

  // The quadratic guard answers before the grid is stood up: the walk is worth
  // taking while the two sides together stay under the span the search numbers
  // hold (diff.cpp:62,66 — kLineCountLimit - 1, that is 2^30 - 1).
  FLEET_CHECK(gridFitsSpan(10u, 10u));
  FLEET_CHECK(gridFitsSpan((1u << 29u), (1u << 29u) - 1u));
  FLEET_CHECK(!gridFitsSpan((1u << 29u) + 1u, (1u << 29u)));
}

FLEET_CASE(gitcore, gc_exact_renames_pair_by_content_id) {
  std::vector<ListingEntry> from;
  from.push_back(ListingEntry{"old/name.txt", std::string(40, 'a')});
  from.push_back(ListingEntry{"keep.txt", std::string(40, 'b')});
  std::vector<ListingEntry> to;
  to.push_back(ListingEntry{"new/name.txt", std::string(40, 'a')});
  to.push_back(ListingEntry{"keep.txt", std::string(40, 'b')});

  const std::vector<ols::gitcore::RenamePair> renames = detect_exact_renames(from, to);
  FLEET_CHECK_EQ(renames.size(), 1u);
  if (!renames.empty()) {
    FLEET_CHECK_EQ(renames[0].from, "old/name.txt");
    FLEET_CHECK_EQ(renames[0].to, "new/name.txt");
  }

  // Content that could have come from either of two paths is paired
  // first-come-and-kept: the walk marks an arrived entry taken as it claims it,
  // so the second path holding the same content finds nothing left to claim
  // (diff.cpp, detect_exact_renames). One pair, and it is the first path's.
  std::vector<ListingEntry> twice;
  twice.push_back(ListingEntry{"x1", std::string(40, 'c')});
  twice.push_back(ListingEntry{"x2", std::string(40, 'c')});
  std::vector<ListingEntry> one;
  one.push_back(ListingEntry{"y", std::string(40, 'c')});
  const std::vector<ols::gitcore::RenamePair> ambiguous = detect_exact_renames(twice, one);
  FLEET_CHECK_EQ(ambiguous.size(), 1u);
  if (!ambiguous.empty()) {
    FLEET_CHECK_EQ(ambiguous[0].from, "x1");
    FLEET_CHECK_EQ(ambiguous[0].to, "y");
  }
}

FLEET_CASE(gitcore, gc_a_fast_forward_pull_writes_nothing) {
  std::vector<LooseForPack> objects;
  const std::string tree = emptyTreeOid(objects);
  const std::string first = makeCommit(objects, tree, std::vector<std::string>());
  const std::string second = makeCommit(objects, tree, std::vector<std::string>{first});

  gcfake::FakeRepo repo;
  seedInto(repo); // every object stands with the body the merge will parse

  MergeOutcome out;
  std::string error;
  FLEET_CHECK(mergePull(repo, first, second, MergeStyle::FastForward, out, error));
  FLEET_CHECK(out.clean);
  FLEET_CHECK_EQ(out.mergedCommitOid, second);
  FLEET_CHECK(out.conflicts.empty());
  FLEET_CHECK_EQ(repo.writes(), 0u); // the caller just moves the ref

  // The other direction is not a fast-forward, and says so.
  MergeOutcome back;
  FLEET_CHECK(!mergePull(repo, second, first, MergeStyle::FastForward, back, error));
  FLEET_CHECK(error.find("fast-forward") != std::string::npos);
}

FLEET_CASE(gitcore, gc_a_diverged_pull_makes_the_merged_commit) {
  // base: empty tree. ours: adds a.txt. theirs: adds b.txt.
  std::vector<LooseForPack> objects;
  const std::string emptyTree = emptyTreeOid(objects);

  TreeEntry entryA;
  entryA.mode = "100644";
  entryA.name = "a.txt";
  entryA.id = ObjectId(std::string(40, 'a'));
  TreeEntry entryB;
  entryB.mode = "100644";
  entryB.name = "b.txt";
  entryB.id = ObjectId(std::string(40, 'b'));

  const std::string treeA = makeTree(objects, std::vector<TreeEntry>{entryA});
  const std::string treeB = makeTree(objects, std::vector<TreeEntry>{entryB});
  const std::string base = makeCommit(objects, emptyTree, std::vector<std::string>());
  const std::string ours = makeCommit(objects, treeA, std::vector<std::string>{base});
  const std::string theirs = makeCommit(objects, treeB, std::vector<std::string>{base});

  gcfake::FakeRepo repo;
  seedInto(repo); // base, ours, theirs and their trees, bodies and all
  repo.putObject(std::string(40, 'a'), "blob", "the a body\n");
  repo.putObject(std::string(40, 'b'), "blob", "the b body\n");

  MergeOutcome out;
  std::string error;
  FLEET_CHECK(mergePull(repo, ours, theirs, MergeStyle::MergeCommit, out, error));
  FLEET_CHECK(out.clean);
  FLEET_CHECK_EQ(out.conflicts.size(), 0u);
  FLEET_CHECK_EQ(out.baseCommitOid, base);
  FLEET_CHECK(!out.mergedTreeOid.empty());
  FLEET_CHECK(!out.mergedCommitOid.empty());
  FLEET_CHECK(!out.multipleBases);
  FLEET_CHECK(!out.truncated);

  // The merged commit and its tree were written through the port.
  FLEET_CHECK(repo.hasObject(out.mergedCommitOid));
  FLEET_CHECK(repo.hasObject(out.mergedTreeOid));
  std::string kind;
  std::string content;
  FLEET_CHECK(repo.readObject(out.mergedCommitOid, kind, content));
  FLEET_CHECK_EQ(kind, "commit");
  CommitObject merged;
  FLEET_CHECK(ols::gitcore::commitParse(content, merged, error));
  FLEET_CHECK_EQ(merged.parents.size(), 2u); // target then head (merge.h:143-144)
  if (merged.parents.size() == 2u) {
    FLEET_CHECK_EQ(merged.parents[0].to_hex(), ours);
    FLEET_CHECK_EQ(merged.parents[1].to_hex(), theirs);
  }

  // Squash: one parent, the target.
  MergeOutcome squashed;
  FLEET_CHECK(mergePull(repo, ours, theirs, MergeStyle::Squash, squashed, error));
  FLEET_CHECK(squashed.clean);
  std::string squashContent;
  FLEET_CHECK(repo.readObject(squashed.mergedCommitOid, kind, squashContent));
  CommitObject squashCommit;
  FLEET_CHECK(ols::gitcore::commitParse(squashContent, squashCommit, error));
  FLEET_CHECK_EQ(squashCommit.parents.size(), 1u);
  if (!squashCommit.parents.empty()) {
    FLEET_CHECK_EQ(squashCommit.parents[0].to_hex(), ours);
  }
}

FLEET_CASE(gitcore, gc_a_conflicting_merge_says_which_paths) {
  // Both sides change the same path differently: that path conflicts.
  std::vector<LooseForPack> objects;
  const std::string emptyTree = emptyTreeOid(objects);
  TreeEntry oursEntry;
  oursEntry.mode = "100644";
  oursEntry.name = "both.txt";
  oursEntry.id = ObjectId(std::string(40, '1'));
  TreeEntry theirsEntry;
  theirsEntry.mode = "100644";
  theirsEntry.name = "both.txt";
  theirsEntry.id = ObjectId(std::string(40, '2'));
  const std::string treeOurs = makeTree(objects, std::vector<TreeEntry>{oursEntry});
  const std::string treeTheirs = makeTree(objects, std::vector<TreeEntry>{theirsEntry});
  const std::string base = makeCommit(objects, emptyTree, std::vector<std::string>());
  const std::string ours = makeCommit(objects, treeOurs, std::vector<std::string>{base});
  const std::string theirs = makeCommit(objects, treeTheirs, std::vector<std::string>{base});

  gcfake::FakeRepo repo;
  seedInto(repo); // base, ours, theirs and their trees, bodies and all
  repo.putObject(std::string(40, '1'), "blob", "our side\n");
  repo.putObject(std::string(40, '2'), "blob", "their side\n");

  MergeOutcome out;
  std::string error;
  FLEET_CHECK(mergePull(repo, ours, theirs, MergeStyle::MergeCommit, out, error));
  FLEET_CHECK(!out.clean);
  FLEET_CHECK_EQ(out.conflicts.size(), 1u);
  if (!out.conflicts.empty()) {
    FLEET_CHECK_EQ(out.conflicts[0].path, "both.txt");
    FLEET_CHECK(!out.conflicts[0].oursOid.empty());
    FLEET_CHECK(!out.conflicts[0].theirsOid.empty());
  }

  // Settling that path carries the merge to clean: the resolution answers the
  // path that conflicted, and out.took names it (merge.h:162-167).
  MergeResolution settle;
  settle.path = "both.txt";
  settle.content = "settled body\n";
  settle.deleteFile = false;
  MergeOutcome settled;
  FLEET_CHECK(mergePull(repo, ours, theirs, MergeStyle::MergeCommit,
                        std::vector<MergeResolution>{settle}, settled, error));
  FLEET_CHECK(settled.clean);
  FLEET_CHECK(!settled.mergedCommitOid.empty());

  // A resolution for a path that never conflicted is answered as unused.
  MergeResolution unrelated;
  unrelated.path = "not/there.txt";
  unrelated.content = "x";
  MergeOutcome withUnused;
  FLEET_CHECK(mergePull(repo, ours, theirs, MergeStyle::MergeCommit,
                        std::vector<MergeResolution>{unrelated}, withUnused, error));
  FLEET_CHECK_EQ(withUnused.unused.size(), 1u);

  // Two histories with no common ancestor have no base to merge on. The stranger
  // root has to differ FROM the base somewhere - same tree, same parents, same
  // author, same stamp and same message is one object, not two (objects.cpp).
  const std::string otherRoot =
      makeCommit(objects, emptyTree, std::vector<std::string>(), 1704067260);
  // A repository holding only these two histories and the trees they name: there
  // is no common ancestor in it to merge on. Seeded row by row, not wholesale --
  // the rest of this file's objects would hand it one.
  gcfake::FakeRepo alone;
  const std::string only[] = {ours, otherRoot, treeOurs, emptyTree};
  for (const std::string& oid : only) {
    const std::map<std::string, SeedRow>::const_iterator row = seedRows().find(oid);
    FLEET_CHECK(row != seedRows().end());
    if (row != seedRows().end()) {
      alone.putObject(row->first, row->second.kind, row->second.content);
    }
  }
  MergeOutcome orphan;
  FLEET_CHECK(!mergePull(alone, ours, otherRoot, MergeStyle::MergeCommit, orphan, error));
  FLEET_CHECK(error.find("no common ancestor") != std::string::npos);

  // An id that is not hex is refused at the door.
  MergeOutcome junk;
  FLEET_CHECK(!mergePull(repo, "nosuchid", theirs, MergeStyle::MergeCommit, junk, error));
  FLEET_CHECK(!error.empty());
}

FLEET_CASE(gitcore, gc_bytes_split_into_lines_and_say_whether_the_last_one_had_a_feed) {
  // The bytes-to-lines behind every diff road in this file (diff.h:43): the empty
  // text names no line at all, a text that ends with a feed ends without saying so,
  // and a text that does not says so on its behalf (diff.cpp:split_lines).
  const LineData nothing = split_lines(std::string());
  FLEET_CHECK_EQ(nothing.lines.size(), 0u);
  FLEET_CHECK(!nothing.noNewline);

  const LineData fed = split_lines("one\ntwo\n");
  FLEET_CHECK_EQ(fed.lines.size(), 2u);
  FLEET_CHECK_EQ(fed.lines[0], "one");
  FLEET_CHECK_EQ(fed.lines[1], "two");
  FLEET_CHECK(!fed.noNewline);

  const LineData bare = split_lines("one\ntwo");
  FLEET_CHECK_EQ(bare.lines.size(), 2u);
  FLEET_CHECK_EQ(bare.lines[1], "two");
  FLEET_CHECK(bare.noNewline);

  // A feed with nothing before it is a line: the empty one.
  const LineData justFeed = split_lines("\n");
  FLEET_CHECK_EQ(justFeed.lines.size(), 1u);
  FLEET_CHECK_EQ(justFeed.lines[0], "");
  FLEET_CHECK(!justFeed.noNewline);

  const LineData blankInside = split_lines("a\n\n");
  FLEET_CHECK_EQ(blankInside.lines.size(), 2u);
  FLEET_CHECK_EQ(blankInside.lines[1], "");

  // A NUL is a byte like any other: the line is carried whole, length and all.
  // (The literal is given with its length - `std::string("x\0y")` would stop at the NUL
  //  and the case would be pinning its own constructor instead of the library.)
  const LineData withNul = split_lines(std::string("x\0y", 3u));
  FLEET_CHECK_EQ(withNul.lines.size(), 1u);
  FLEET_CHECK_EQ(withNul.lines[0].size(), 3u);
  FLEET_CHECK(withNul.noNewline);
}