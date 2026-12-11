// src/tests/test_gitcore_refs.cpp — the refs half of the ported gitcore: the
// name and id rules, packed-refs both ways, symrefs, the loose/packed read
// order, the commitRefs transaction, reflogs, and the bare layout initBare
// stands up. The Repository works on real files, in a scratch directory each
// case makes and removes.

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/refs.h"
#include "gitcore_fakes.hpp"

namespace {

using ols::gitcore::formatReflogLine;
using ols::gitcore::initBare;
using ols::gitcore::isValidOidHex;
using ols::gitcore::isValidRefName;
using ols::gitcore::looksLikeSymref;
using ols::gitcore::ObjectId;
using ols::gitcore::parsePackedRefs;
using ols::gitcore::parseReflogLine;
using ols::gitcore::PackedRefEntry;
using ols::gitcore::RefInfo;
using ols::gitcore::ReflogEntry;
using ols::gitcore::Repository;
using ols::gitcore::RefStatus;
using ols::gitcore::RefUpdate;
using ols::gitcore::serializePackedRefs;
using ols::gitcore::symrefTarget;

// One ref file read back and trimmed of the newline every loose ref line ends
// with (refs.h:220-221), for the claims about what stands on disk.
std::string readFile(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }
    return text;
}

const char kOidA[] = "1111111111111111111111111111111111111111";
const char kOidB[] = "2222222222222222222222222222222222222222";
const char kOidC[] = "3333333333333333333333333333333333333333";

} // namespace

FLEET_CASE(gitcore, gc_ref_names_follow_gits_rules)
{
    FLEET_CHECK(isValidRefName("refs/heads/main"));
    FLEET_CHECK(isValidRefName("HEAD"));
    FLEET_CHECK(isValidRefName("refs/tags/v1.0"));
    FLEET_CHECK(isValidRefName("refs/remotes/origin/feature/x"));

    // Each refusal is git's own: no "..", no leading or trailing slash, no empty
    // component, no control character or space, none of the magic set, no ".lock",
    // no component that begins or ends with a dot, no lone "@", no "@{".
    FLEET_CHECK(!isValidRefName("refs/heads/a..b"));
    FLEET_CHECK(!isValidRefName("/refs/heads/x"));
    FLEET_CHECK(!isValidRefName("refs/heads/x/"));
    FLEET_CHECK(!isValidRefName("refs//heads"));
    FLEET_CHECK(!isValidRefName("refs/heads/a b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a\nb"));
    FLEET_CHECK(!isValidRefName("refs/heads/a~b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a^b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a:b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a?b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a[b"));
    FLEET_CHECK(!isValidRefName("refs/heads/a\\b"));
    FLEET_CHECK(!isValidRefName("refs/heads/x.lock"));
    FLEET_CHECK(!isValidRefName("refs/.heads"));
    FLEET_CHECK(!isValidRefName("refs/heads/.x"));
    FLEET_CHECK(!isValidRefName("refs/heads/x."));
    FLEET_CHECK(!isValidRefName("@"));
    FLEET_CHECK(!isValidRefName("refs/heads/x@{0}"));
    FLEET_CHECK(!isValidRefName(""));
}

FLEET_CASE(gitcore, gc_oid_hex_is_one_of_two_widths)
{
    FLEET_CHECK(isValidOidHex(kOidA));
    FLEET_CHECK(isValidOidHex("A867EF798B215DB19EAF0C7B615C789792FE62B9"));
    FLEET_CHECK(isValidOidHex(std::string(64, 'f')));
    FLEET_CHECK(!isValidOidHex(std::string(39, 'a')));
    FLEET_CHECK(!isValidOidHex(std::string(41, 'a')));
    FLEET_CHECK(!isValidOidHex(std::string(63, 'a')));
    FLEET_CHECK(!isValidOidHex("g11111111111111111111111111111111111111"));
    FLEET_CHECK(!isValidOidHex(""));
}

FLEET_CASE(gitcore, gc_a_symref_states_itself_and_its_target)
{
    FLEET_CHECK(looksLikeSymref("ref: refs/heads/main"));
    FLEET_CHECK(!looksLikeSymref(kOidA));
    FLEET_CHECK(!looksLikeSymref("ref refs/heads/main"));
    FLEET_CHECK(!looksLikeSymref("ref:"));

    std::string target;
    FLEET_CHECK(symrefTarget("ref: refs/heads/main", target));
    FLEET_CHECK_EQ(target, "refs/heads/main");
    FLEET_CHECK(!symrefTarget("ref: ", target));
    FLEET_CHECK(!symrefTarget(kOidA, target));
}

FLEET_CASE(gitcore, gc_packed_refs_reads_and_writes_its_own_shape)
{
    const std::string text = "# pack-refs with: peeled fully-peeled sorted \n"
                             "1111111111111111111111111111111111111111 refs/heads/main\n"
                             "2222222222222222222222222222222222222222 refs/tags/v1\n"
                             "^3333333333333333333333333333333333333333\n";
    std::vector<PackedRefEntry> entries;
    FLEET_CHECK(parsePackedRefs(text, entries));
    FLEET_CHECK_EQ(entries.size(), 2u);
    FLEET_CHECK_EQ(entries[0].name, "refs/heads/main");
    FLEET_CHECK(!entries[0].peeled);
    FLEET_CHECK_EQ(entries[1].name, "refs/tags/v1");
    FLEET_CHECK(entries[1].peeled);
    FLEET_CHECK_EQ(entries[1].peeledOid, kOidC);

    std::string written;
    FLEET_CHECK(serializePackedRefs(entries, written));
    std::vector<PackedRefEntry> again;
    FLEET_CHECK(parsePackedRefs(written, again));
    FLEET_CHECK_EQ(again.size(), 2u);
    FLEET_CHECK_EQ(again[1].peeledOid, kOidC);

    // Junk is refused: a line with one field, an oid that is not one, and a
    // peel line with nothing in front of it.
    std::vector<PackedRefEntry> bad;
    FLEET_CHECK(!parsePackedRefs("refs/heads/main\n", bad));
    FLEET_CHECK(!parsePackedRefs("nosuchoid refs/heads/main\n", bad));
    FLEET_CHECK(!parsePackedRefs("^" + std::string(40, 'a') + "\n", bad));
}

FLEET_CASE(gitcore, gc_a_reflog_line_formats_and_parses)
{
    ReflogEntry entry;
    entry.oldOid = std::string(40, '0');
    entry.newOid = kOidA;
    entry.who = "Test Person <test@example.invalid>";
    entry.when = "1704067200 +0000";
    entry.msg = "commit: the first";

    std::string line;
    FLEET_CHECK(formatReflogLine(entry, line));
    // The formatter writes the line WITH its terminator (refs.cpp:formatReflogLine);
    // the parser takes one line at a time, terminator already cut, the way a reader
    // that split the file hands it over. Both halves pinned.
    FLEET_CHECK_EQ(line.back(), '\n');
    ReflogEntry unterminated;
    FLEET_CHECK(!parseReflogLine(line, unterminated));
    line.pop_back();
    ReflogEntry back;
    FLEET_CHECK(parseReflogLine(line, back));
    FLEET_CHECK_EQ(back.oldOid, entry.oldOid);
    FLEET_CHECK_EQ(back.newOid, entry.newOid);
    FLEET_CHECK_EQ(back.who, entry.who);
    FLEET_CHECK_EQ(back.when, entry.when);
    FLEET_CHECK_EQ(back.msg, entry.msg);

    ReflogEntry bad;
    FLEET_CHECK(!parseReflogLine("too few fields", bad));
    FLEET_CHECK(!parseReflogLine(std::string(40, '0') + " " + std::string(40, '1') +
                                 " no bracket\n", bad));
}

FLEET_CASE(gitcore, gc_init_bare_stands_the_layout_up)
{
    gcfake::Scratch scratch("initbare");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    std::error_code ec;
    FLEET_CHECK(std::filesystem::is_directory(dir + "/objects", ec));
    FLEET_CHECK(std::filesystem::is_directory(dir + "/refs/heads", ec));
    FLEET_CHECK(std::filesystem::is_directory(dir + "/refs/tags", ec));
    FLEET_CHECK(std::filesystem::exists(dir + "/HEAD", ec));

    // HEAD is a symref to the branch the caller named.
    Repository repo(dir);
    FLEET_CHECK(repo.isHeadSymref());
    std::string target;
    FLEET_CHECK(repo.headTarget(target));
    FLEET_CHECK_EQ(target, "refs/heads/main");
    // And a fresh repo has no HEAD to resolve yet.
    ObjectId head;
    FLEET_CHECK(!repo.readHead(head));
}

FLEET_CASE(gitcore, gc_loose_refs_write_read_and_delete)
{
    gcfake::Scratch scratch("loose");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    Repository repo(dir);

    const ObjectId a{std::string(kOidA)};
    FLEET_CHECK(repo.writeLooseRef("refs/heads/main", a));
    std::string value;
    FLEET_CHECK(repo.readRawRef("refs/heads/main", value) == RefStatus::Ok);
    FLEET_CHECK_EQ(value, kOidA);
    FLEET_CHECK(std::filesystem::exists(dir + "/refs/heads/main"));

    ObjectId resolved;
    FLEET_CHECK(repo.resolveRef("refs/heads/main", resolved) == RefStatus::Ok);
    FLEET_CHECK_EQ(resolved.to_hex(), kOidA);

    // A ref that is not there is Missing. A file that holds words instead of an id
    // is still a ref file that was read: readRawRef answers Ok with the words it
    // found and leaves the judgement to the caller that needs an id (resolveRef).
    // Bad belongs to the two cases that cannot be read at all: an empty file, and
    // a name that is not a ref name (refs.cpp:readRawRef).
    FLEET_CHECK(repo.readRawRef("refs/heads/nope", value) == RefStatus::Missing);
    {
        std::ofstream junk(dir + "/refs/heads/junk", std::ios::binary);
        junk << "not a ref at all\n";
    }
    FLEET_CHECK(repo.readRawRef("refs/heads/junk", value) == RefStatus::Ok);
    FLEET_CHECK_EQ(value, "not a ref at all");
    {
        std::ofstream empty(dir + "/refs/heads/empty", std::ios::binary);
        empty << "\n";
    }
    FLEET_CHECK(repo.readRawRef("refs/heads/empty", value) == RefStatus::Bad);
    FLEET_CHECK(repo.readRawRef("refs/not a name", value) == RefStatus::Bad);

    // A symref file, and a chain that walks through it.
    FLEET_CHECK(repo.writeLooseSymref("refs/heads/next", "refs/heads/main"));
    FLEET_CHECK(repo.resolveRef("refs/heads/next", resolved) == RefStatus::Ok);
    FLEET_CHECK_EQ(resolved.to_hex(), kOidA);

    // A cycle is TooDeep, not an answer.
    FLEET_CHECK(repo.writeLooseSymref("refs/heads/loop1", "refs/heads/loop2"));
    FLEET_CHECK(repo.writeLooseSymref("refs/heads/loop2", "refs/heads/loop1"));
    FLEET_CHECK(repo.resolveRef("refs/heads/loop1", resolved) == RefStatus::TooDeep);

    // A ref whose name is not legal is refused, and deleting is the reverse.
    FLEET_CHECK(!repo.writeLooseRef("refs/heads/bad name", a));
    FLEET_CHECK(repo.deleteLooseRef("refs/heads/next"));
    FLEET_CHECK(repo.readRawRef("refs/heads/next", value) == RefStatus::Missing);
    FLEET_CHECK(!repo.deleteLooseRef("refs/heads/next")); // nothing loose there now
}

FLEET_CASE(gitcore, gc_head_moves_as_symref_and_detached)
{
    gcfake::Scratch scratch("head");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    Repository repo(dir);
    const ObjectId a{std::string(kOidA)};
    FLEET_CHECK(repo.writeLooseRef("refs/heads/main", a));

    ObjectId head;
    FLEET_CHECK(repo.readHead(head));
    FLEET_CHECK_EQ(head.to_hex(), kOidA);

    FLEET_CHECK(repo.setHeadSymref("refs/heads/main"));
    FLEET_CHECK(repo.isHeadSymref());

    FLEET_CHECK(repo.detachHead(ObjectId(std::string(kOidB))));
    FLEET_CHECK(!repo.isHeadSymref());
    FLEET_CHECK(repo.readHead(head));
    FLEET_CHECK_EQ(head.to_hex(), kOidB);
}

FLEET_CASE(gitcore, gc_packed_refs_and_loose_read_with_loose_winning)
{
    gcfake::Scratch scratch("packed");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    Repository repo(dir);

    std::vector<PackedRefEntry> packed;
    packed.push_back(PackedRefEntry{std::string(kOidA), "refs/heads/main", false, std::string()});
    packed.push_back(PackedRefEntry{std::string(kOidB), "refs/tags/v1", false, std::string()});
    FLEET_CHECK(repo.writePackedRefs(packed));

    std::vector<PackedRefEntry> read;
    FLEET_CHECK(repo.readPackedRefs(read));
    FLEET_CHECK_EQ(read.size(), 2u);

    std::string value;
    FLEET_CHECK(repo.readRawRef("refs/tags/v1", value) == RefStatus::Ok);
    FLEET_CHECK_EQ(value, kOidB);

    // Loose over packed for the same name.
    FLEET_CHECK(repo.writeLooseRef("refs/heads/main", ObjectId(std::string(kOidC))));
    FLEET_CHECK(repo.readRawRef("refs/heads/main", value) == RefStatus::Ok);
    FLEET_CHECK_EQ(value, kOidC);

    std::vector<RefInfo> all;
    FLEET_CHECK(repo.allRefs(all));
    bool sawTag = false;
    bool sawLooseWin = false;
    for (const RefInfo &info : all)
    {
        if (info.name == "refs/tags/v1")
        {
            sawTag = true;
            FLEET_CHECK_EQ(info.oid.to_hex(), kOidB);
        }
        if (info.name == "refs/heads/main")
        {
            sawLooseWin = true;
            FLEET_CHECK_EQ(info.oid.to_hex(), kOidC);
        }
    }
    FLEET_CHECK(sawTag);
    FLEET_CHECK(sawLooseWin);
    // Sorted by name.
    for (std::size_t i = 1u; i < all.size(); ++i)
    {
        FLEET_CHECK(all[i - 1u].name < all[i].name);
    }
}

FLEET_CASE(gitcore, gc_commit_refs_is_a_transaction)
{
    gcfake::Scratch scratch("commit");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    Repository repo(dir);
    const ObjectId a{std::string(kOidA)};
    const ObjectId b{std::string(kOidB)};
    const ObjectId c{std::string(kOidC)};
    FLEET_CHECK(repo.writeLooseRef("refs/heads/main", a));
    FLEET_CHECK(repo.writeLooseRef("refs/heads/other", a));

    std::vector<RefUpdate> good;
    good.push_back(RefUpdate{"refs/heads/main", b, ObjectId(std::string(kOidA))});
    good.push_back(RefUpdate{"refs/heads/other", c, ObjectId(std::string(kOidA))});
    FLEET_CHECK(repo.commitRefs(good));
    std::string value;
    FLEET_CHECK(repo.readRawRef("refs/heads/main", value) == RefStatus::Ok);
    FLEET_CHECK_EQ(value, kOidB);
    FLEET_CHECK_EQ(readFile(dir + "/refs/heads/other"), std::string(kOidC));

    // One expectation that does not hold moves NOTHING — not the failing ref,
    // not the one that would have gone with it.
    std::vector<RefUpdate> bad;
    bad.push_back(RefUpdate{"refs/heads/main", ObjectId(std::string(40, '9')), ObjectId(std::string(kOidA))});
    bad.push_back(RefUpdate{"refs/heads/other", ObjectId(std::string(40, '8')), ObjectId(std::string(kOidA))});
    FLEET_CHECK(!repo.commitRefs(bad));
    FLEET_CHECK_EQ(readFile(dir + "/refs/heads/main"), std::string(kOidB));
    FLEET_CHECK_EQ(readFile(dir + "/refs/heads/other"), std::string(kOidC));

    // A create states the null oid as its expectation; the null oid is never a
    // new value; a symref is never moved here.
    std::vector<RefUpdate> create;
    create.push_back(RefUpdate{"refs/heads/fresh", b, ObjectId(std::string(40, '0'))});
    FLEET_CHECK(repo.commitRefs(create));
    std::vector<RefUpdate> toNull;
    toNull.push_back(RefUpdate{"refs/heads/fresh", ObjectId(std::string(40, '0')), std::nullopt});
    FLEET_CHECK(!repo.commitRefs(toNull));
    FLEET_CHECK(repo.writeLooseSymref("refs/heads/point", "refs/heads/main"));
    std::vector<RefUpdate> ontoSymref;
    ontoSymref.push_back(RefUpdate{"refs/heads/point", c, std::nullopt});
    FLEET_CHECK(!repo.commitRefs(ontoSymref));

    // A duplicate name inside one transaction is refused.
    std::vector<RefUpdate> twice;
    twice.push_back(RefUpdate{"refs/heads/main", b, std::nullopt});
    twice.push_back(RefUpdate{"refs/heads/main", c, std::nullopt});
    FLEET_CHECK(!repo.commitRefs(twice));

    // And no ".new" temp survives either outcome.
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(dir, ec), end; it != end; ++it)
    {
        FLEET_CHECK(it->path().extension() != ".new");
    }
}

FLEET_CASE(gitcore, gc_reflogs_append_read_and_prune)
{
    gcfake::Scratch scratch("reflog");
    const std::string dir = scratch.path().string();
    FLEET_CHECK(initBare(dir, "main"));
    Repository repo(dir);

    ReflogEntry entry;
    entry.oldOid = std::string(40, '0');
    entry.newOid = kOidA;
    entry.who = "T <t@example.invalid>";
    entry.when = "1704067200 +0000";
    entry.msg = "commit: one";
    FLEET_CHECK(repo.reflogAppend("refs/heads/main", entry));
    entry.oldOid = kOidA;
    entry.newOid = kOidB;
    entry.msg = "commit: two";
    FLEET_CHECK(repo.reflogAppend("refs/heads/main", entry));
    FLEET_CHECK(std::filesystem::exists(dir + "/logs/refs/heads/main"));

    std::vector<ReflogEntry> lines;
    FLEET_CHECK(repo.reflogRead("refs/heads/main", lines));
    FLEET_CHECK_EQ(lines.size(), 2u);
    FLEET_CHECK_EQ(lines[1].msg, "commit: two");

    // A log that is not there reads back empty: no history is a fact (refs.h:259).
    std::vector<ReflogEntry> none;
    FLEET_CHECK(repo.reflogRead("refs/heads/unheard", none));
    FLEET_CHECK_EQ(none.size(), 0u);

    // Prune keeps the last N.
    entry.msg = "commit: three";
    FLEET_CHECK(repo.reflogAppend("refs/heads/main", entry));
    repo.setReflogKeep(2u);
    FLEET_CHECK_EQ(repo.reflogKeep(), 2u);
    FLEET_CHECK(repo.reflogPrune("refs/heads/main"));
    FLEET_CHECK(repo.reflogRead("refs/heads/main", lines));
    FLEET_CHECK_EQ(lines.size(), 2u);
    FLEET_CHECK_EQ(lines[0].msg, "commit: two");
}
