// src/tests/test_gitcore_packfile.cpp — the pack format of the ported gitcore:
// the crc-32 and sha-1 the format carries, the two varints, a pack written by
// this unit standing open again, the lookup of an object in it, and a delta
// record built here BY HAND — git's own record framing — so the reader's delta
// walk is pinned by bytes this test states, not by bytes the same file wrote.

#include <array>
#include <algorithm>  // std::sort below uses it without including it
#include <cstdint>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"

namespace {

using ols::gitcore::crc32Of;
using ols::gitcore::deflateStored;
using ols::gitcore::encodeOfsOffset;
using ols::gitcore::encodeSizeVarint;
using ols::gitcore::IndexEntry;
using ols::gitcore::inflateRaw;
using ols::gitcore::kMaxDeltaChain;   // the walk cap the chain case pins from both sides
using ols::gitcore::LooseForPack;
using ols::gitcore::ObjectKind;
using ols::gitcore::ObjectId;
using ols::gitcore::oidRaw;
using ols::gitcore::Packfile;
using ols::gitcore::PackObject;
using ols::gitcore::readIdx;
using ols::gitcore::RecordKind;
using ols::gitcore::writeIdx;
using ols::gitcore::writePack;

const char kHello[] = "hello\n";
// Appended to the base's content by the hand-built delta.
const char kTail[] = "abc";

// git's record header: kind in the high three bits, the low four bits of the
// size in the low four, then seven bits per byte with the high bit set while
// more follow (packfile.h:161-168 states the two varints this framing leans on).
void appendRecordHeader(std::vector<std::uint8_t> &out, RecordKind kind, std::uint64_t size)
{
    out.push_back(static_cast<std::uint8_t>((static_cast<unsigned>(kind) << 4) | (size & 0x0f)));
    std::uint64_t rest = size >> 4;
    while (rest != 0ull)
    {
        std::uint8_t byte = static_cast<std::uint8_t>(rest & 0x7full);
        rest >>= 7;
        if (rest != 0ull)
        {
            byte |= 0x80u;
        }
        out.push_back(byte);
    }
}

void appendBig32(std::vector<std::uint8_t> &out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

// A whole idx v2, byte by byte, from the names and offsets a case names: the v2 magic and
// version, a fanout that is CUMULATIVE over the first byte of each name (so an unsorted
// name still agrees with its fanout, which is what makes the strict-ascending refusal
// reachable at all), the names, crcs that nothing in readIdx tests, the offsets, twenty
// zero bytes for the pack checksum, and the index checksum of everything above it last.
//
// Computed last on purpose: a case that then breaks ONE byte is left with a file that is
// honest everywhere except the byte it meant to break, so the check under test is the one
// that fires — and the trailer refusal gets to be pinned by its own case, below, rather
// than swallowing the nine above it (readIdx checks the body before the trailer).
void buildIdxTable(const std::vector<std::string> &nameHex,
                   const std::vector<std::uint32_t> &offsets, std::vector<std::uint8_t> &idx)
{
    idx.clear();
    idx.push_back(0xff);
    idx.push_back(0x74);
    idx.push_back(0x4f);
    idx.push_back(0x63);
    appendBig32(idx, 2u);
    std::vector<std::uint32_t> bucket(256u, 0u);
    for (std::size_t i = 0; i < nameHex.size(); ++i)
    {
        ++bucket[std::stoul(nameHex[i].substr(0u, 2u), nullptr, 16)];
    }
    std::uint32_t running = 0;
    for (std::size_t b = 0; b < 256u; ++b)
    {
        running += bucket[b];
        appendBig32(idx, running);
    }
    for (std::size_t i = 0; i < nameHex.size(); ++i)
    {
        for (std::size_t j = 0; j < 20u; ++j)
        {
            idx.push_back(static_cast<std::uint8_t>(std::stoul(nameHex[i].substr(j * 2u, 2u), nullptr, 16)));
        }
    }
    for (std::size_t i = 0; i < nameHex.size(); ++i)
    {
        appendBig32(idx, 0x1234abcdu);   // the crc: readIdx carries it, never tests it
    }
    for (std::size_t i = 0; i < offsets.size(); ++i)
    {
        appendBig32(idx, offsets[i]);
    }
    for (std::size_t i = 0; i < 20u; ++i)
    {
        idx.push_back(0u);   // the pack checksum; only Packfile::open cross-checks it
    }
    std::string hex;
    FLEET_CHECK(ols::gitcore::sha1Hex(idx.data(), idx.size(), hex));
    for (std::size_t i = 0; i < 20u; ++i)
    {
        idx.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i * 2u, 2u), nullptr, 16)));
    }
}

// The names the table cases share: one in fanout bucket 0x40, one in bucket 0x80, both
// strictly ascending, so the fanout's own words are checkable by eye in a failure.
const char kNameLow[] = "4000000000000000000000000000000000000001";
const char kNameHigh[] = "8000000000000000000000000000000000000002";

// Where the parts of a two-name, sha1-named idx live: 8 header + 1024 fanout, then the
// names, crcs, offsets and the two checksums — 1128 bytes in all. A case that wants a
// byte says so with one of these rather than a bare number it has to re-derive.
const std::size_t kIdxNamesStart = 8u + 1024u;
const std::size_t kIdxSize2 = kIdxNamesStart + 2u * 20u + 2u * 4u + 2u * 4u + 40u;

} // namespace

FLEET_CASE(gitcore, gc_the_crc_and_sha_the_format_carries)
{
    const std::string probe = "123456789";
    // The standard check value of the IEEE reflected crc-32 (packfile.h:148-150).
    FLEET_CHECK_EQ(crc32Of(reinterpret_cast<const std::uint8_t *>(probe.data()), probe.size()),
                   0xcbf43926u);
    FLEET_CHECK_EQ(crc32Of(reinterpret_cast<const std::uint8_t *>(""), 0u), 0u);

    std::string hex;
    FLEET_CHECK(ols::gitcore::sha1Hex(reinterpret_cast<const std::uint8_t *>(""), 0u, hex));
    FLEET_CHECK_EQ(hex, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const std::string abc = "abc";
    FLEET_CHECK(ols::gitcore::sha1Hex(reinterpret_cast<const std::uint8_t *>(abc.data()), abc.size(), hex));
    FLEET_CHECK_EQ(hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
    // No bytes at all — even standing behind no pointer — is the empty message
    // to this reader, not a refusal: the count is the bound, and it says zero.
    FLEET_CHECK(ols::gitcore::sha1Hex(nullptr, 0u, hex));
    FLEET_CHECK_EQ(hex, "da39a3ee5e6b4b0d3255bfef95601890afd80709");
}

FLEET_CASE(gitcore, gc_the_two_varints_state_their_exact_bytes)
{
    std::vector<std::uint8_t> v;
    FLEET_CHECK(encodeSizeVarint(0ull, v));
    FLEET_CHECK_EQ(v.size(), 1u);
    FLEET_CHECK_EQ(v[0], 0x00);
    v.clear();
    FLEET_CHECK(encodeSizeVarint(127ull, v));
    FLEET_CHECK(v == (std::vector<std::uint8_t>{0x7f}));
    v.clear();
    FLEET_CHECK(encodeSizeVarint(128ull, v));
    FLEET_CHECK(v == (std::vector<std::uint8_t>{0x80, 0x01}));
    v.clear();
    FLEET_CHECK(encodeSizeVarint(300ull, v));
    FLEET_CHECK(v == (std::vector<std::uint8_t>{0xac, 0x02}));

    // The ofs offset varint: high bit set in all but the last byte.
    v.clear();
    FLEET_CHECK(encodeOfsOffset(0ull, v));
    FLEET_CHECK_EQ(v.size(), 1u);
    FLEET_CHECK((v[0] & 0x80u) == 0u);
    FLEET_CHECK_EQ(v[0], 0x00);
    v.clear();
    FLEET_CHECK(encodeOfsOffset(127ull, v));
    FLEET_CHECK(v == (std::vector<std::uint8_t>{0x7f}));
    v.clear();
    FLEET_CHECK(encodeOfsOffset(128ull, v));
    FLEET_CHECK_EQ(v.size(), 2u);
    FLEET_CHECK((v[0] & 0x80u) != 0u);
    FLEET_CHECK((v[1] & 0x80u) == 0u);
}

FLEET_CASE(gitcore, gc_a_pack_written_here_stands_open_again)
{
    std::string helloRaw;
    std::string error;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), helloRaw, error));
    const ObjectId helloId(ols::gitcore::sha1Hex(helloRaw));

    // writePack takes the CONTENT of each object and frames it — the record's own
    // header, then the zlib'd bytes — so handing it the finished raw bytes would
    // pack an object whose header stands inside its content (packfile.cpp:818-846).
    std::vector<LooseForPack> objects;
    const std::string helloContent = std::string(kHello);
    LooseForPack one;
    one.kind = RecordKind::Blob;
    one.content.assign(helloContent.begin(), helloContent.end());
    objects.push_back(one);

    std::string treeContent; // an empty tree, the other id every repo has
    std::string treeRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Tree, treeContent, treeRaw, error));
    const ObjectId treeId(ols::gitcore::sha1Hex(treeRaw));
    LooseForPack two;
    two.kind = RecordKind::Tree;
    two.content.assign(treeContent.begin(), treeContent.end());
    objects.push_back(two);

    std::vector<std::uint8_t> pack;
    std::vector<IndexEntry> entries;
    FLEET_CHECK(writePack(objects, pack, entries));
    FLEET_CHECK_EQ(entries.size(), 2u);

    // The pack opens on its own bytes and its own index.
    std::vector<std::uint8_t> idx;
    std::array<std::uint8_t, 20> checksum{};
    // The index carries the pack's own checksum: the sha-1 of every byte before
    // the trailer. writePack closes the pack with that trailer (packfile.cpp), so
    // hashing the finished bytes would hash the trailer into its own checksum.
    std::string packHex;
    FLEET_CHECK(ols::gitcore::sha1Hex(pack.data(), pack.size() - 20u, packHex));
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        checksum[i] = static_cast<std::uint8_t>(std::stoul(packHex.substr(i * 2u, 2u), nullptr, 16));
    }
    std::vector<IndexEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(),
              [](const IndexEntry &a, const IndexEntry &b) { return a.oid.hex < b.oid.hex; });
    std::string writeWords;
    FLEET_CHECK(writeIdx(sorted, checksum, idx, writeWords));
    FLEET_CHECK_EQ(writeWords, std::string());   // a writer that wrote has nothing to say

    Packfile file;
    std::string openWords;
    FLEET_CHECK(file.open(pack, idx, openWords));
    FLEET_CHECK_EQ(openWords, std::string());
    FLEET_CHECK(file.isOpen());
    FLEET_CHECK_EQ(file.count(), 2u);

    std::vector<PackObject> listed;
    std::string listWords;
    FLEET_CHECK(file.list(listed, listWords));
    FLEET_CHECK_EQ(listWords, std::string());
    FLEET_CHECK_EQ(listed.size(), 2u);

    PackObject found;
    std::string lookWords;
    FLEET_CHECK(file.lookup(helloId, found, lookWords));
    FLEET_CHECK_EQ(lookWords, std::string());
    FLEET_CHECK(found.kind == RecordKind::Blob);
    FLEET_CHECK_EQ(found.size, 6ull);
    // Captured before the tree lookup below reuses `found`: the offset that belongs
    // to hello, the object resolveOid proves next.
    const std::uint64_t helloOffset = found.offset;
    FLEET_CHECK(file.lookup(treeId, found, lookWords));
    FLEET_CHECK(found.kind == RecordKind::Tree);

    // The bytes behind an id, read back whole.
    std::vector<std::uint8_t> raw;
    std::string rawWords;
    FLEET_CHECK(file.resolveOid(helloId, raw, rawWords));
    FLEET_CHECK_EQ(rawWords, std::string());
    FLEET_CHECK_EQ(std::string(raw.begin(), raw.end()), helloRaw);
    // The same bytes by recorded offset: resolveAt is the address-shaped door onto
    // the content resolveOid just proved — same words-free answer, same bytes.
    const std::string resolved = std::string(raw.begin(), raw.end());
    FLEET_CHECK(file.resolveAt(helloOffset, raw, rawWords));
    FLEET_CHECK_EQ(rawWords, std::string());
    FLEET_CHECK_EQ(std::string(raw.begin(), raw.end()), resolved);

    // The index reads back what it was written from — and says nothing while doing it.
    std::vector<IndexEntry> idxBack;
    std::string idxWords;
    FLEET_CHECK(readIdx(idx, idxBack, idxWords));
    FLEET_CHECK_EQ(idxWords, std::string());   // a reader that read has nothing to complain of
    FLEET_CHECK_EQ(idxBack.size(), 2u);
    FLEET_CHECK_EQ(idxBack[0].crc, sorted[0].crc);
    FLEET_CHECK_EQ(idxBack[0].offset, sorted[0].offset);

    // An id the pack does not carry is not found, and a pack that is not a pack
    // does not open — and now each of the two answers says which of the two it is.
    FLEET_CHECK(!file.lookup(ObjectId(std::string(40, '7')), found, lookWords));
    FLEET_CHECK(lookWords.find("does not carry") != std::string::npos);
    FLEET_CHECK(lookWords.find("holds 2 named objects") != std::string::npos);
    Packfile junk;
    std::vector<std::uint8_t> notAPack = std::vector<std::uint8_t>(64u, 0x5au);
    FLEET_CHECK(!junk.open(notAPack, idx, openWords));
    FLEET_CHECK(!junk.isOpen());
    // The anti-conflation pair, same shape as the fetch-layer cases: a file that is not a
    // pack is refused for its magic, and the answer must NOT be one of the later
    // complaints — a checksum or a pair disagreement it never reached would send whoever
    // reads it looking at the wrong file entirely.
    FLEET_CHECK(openWords.find("does not open with PACK") != std::string::npos);
    FLEET_CHECK(openWords.find("checksum") == std::string::npos);
    FLEET_CHECK(openWords.find("not a pair") == std::string::npos);
}

FLEET_CASE(gitcore, gc_an_ofs_delta_record_built_by_hand_resolves)
{
    // Base: the hello blob, standing as a full record at the front of the pack.
    std::string baseRaw;
    std::string error;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), baseRaw, error));

    std::vector<std::uint8_t> pack;
    pack.push_back('P');
    pack.push_back('A');
    pack.push_back('C');
    pack.push_back('K');
    appendBig32(pack, 2u); // version 2
    appendBig32(pack, 2u); // two records

    std::vector<IndexEntry> entries;

    // Record 1: the base, deflate-stored body under a full-object header. The body is
    // the object's CONTENT: the framing the id is hashed over goes back on when the
    // record is resolved (packfile.cpp:1140-1152).
    const std::uint64_t baseOffset = pack.size();
    const std::string baseContent = std::string(kHello);
    appendRecordHeader(pack, RecordKind::Blob, baseContent.size());
    std::vector<std::uint8_t> baseBody;
    FLEET_CHECK(deflateStored(std::vector<std::uint8_t>(baseContent.begin(), baseContent.end()), baseBody));
    pack.insert(pack.end(), baseBody.begin(), baseBody.end());
    {
        IndexEntry e;
        e.oid = ObjectId(ols::gitcore::sha1Hex(baseRaw));
        e.crc = crc32Of(pack.data() + baseOffset, pack.size() - baseOffset);
        e.offset = baseOffset;
        entries.push_back(e);
    }

    // Record 2: an OFS_DELTA pointing back at record 1, its body the delta
    // instructions, its id the id of the object the delta makes.
    const std::string made = std::string(kHello) + kTail;
    std::string madeRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, made, madeRaw, error));
    const ObjectId madeId(ols::gitcore::sha1Hex(madeRaw));

    // The instructions, written out: the base's whole content copied, then the tail
    // inserted after it. A copy byte says which of the three bytes after it make the
    // offset (bits 0-2) and which make the size (bits 4-6), so 0x91 is "one byte of
    // offset, one byte of size" (packfile.cpp:377-392) - and a copy asking for no
    // size byte at all means 65536, which is not what is wanted here.
    const std::uint64_t deltaOffset = pack.size();
    // encodeSizeVarint clears the vector it is given (packfile.cpp:605-609), so each
    // varint is made on its own and appended.
    std::vector<std::uint8_t> ops;
    std::vector<std::uint8_t> one;
    FLEET_CHECK(encodeSizeVarint(baseContent.size(), one)); // the size of the base's content
    ops.insert(ops.end(), one.begin(), one.end());
    FLEET_CHECK(encodeSizeVarint(made.size(), one));        // the size of what it makes
    ops.insert(ops.end(), one.begin(), one.end());
    ops.push_back(0x91);                                     // copy: one offset byte, one size byte
    ops.push_back(0u);                                       // from the front of the base
    ops.push_back(static_cast<std::uint8_t>(baseContent.size())); // to its end
    ops.push_back(static_cast<std::uint8_t>(sizeof(kTail) - 1u)); // and the tail, inserted
    for (char c : std::string(kTail))
    {
        ops.push_back(static_cast<std::uint8_t>(c));
    }
    appendRecordHeader(pack, RecordKind::OfsDelta, ops.size());
    std::vector<std::uint8_t> back;
    FLEET_CHECK(encodeOfsOffset(deltaOffset - baseOffset, back));
    pack.insert(pack.end(), back.begin(), back.end());
    std::vector<std::uint8_t> deltaBody;
    FLEET_CHECK(deflateStored(ops, deltaBody));
    pack.insert(pack.end(), deltaBody.begin(), deltaBody.end());
    {
        IndexEntry e;
        e.oid = madeId;
        e.crc = crc32Of(pack.data() + deltaOffset, pack.size() - deltaOffset);
        e.offset = deltaOffset;
        entries.push_back(e);
    }

    // The trailer: sha-1 of everything written so far (packfile.h:152-155).
    std::string trailerHex;
    FLEET_CHECK(ols::gitcore::sha1Hex(pack.data(), pack.size(), trailerHex));
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        pack.push_back(static_cast<std::uint8_t>(std::stoul(trailerHex.substr(i * 2u, 2u), nullptr, 16)));
    }

    std::array<std::uint8_t, 20> checksum{};
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        checksum[i] = static_cast<std::uint8_t>(std::stoul(trailerHex.substr(i * 2u, 2u), nullptr, 16));
    }
    std::vector<IndexEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(),
              [](const IndexEntry &a, const IndexEntry &b) { return a.oid.hex < b.oid.hex; });
    std::vector<std::uint8_t> idx;
    std::string writeWords;
    FLEET_CHECK(writeIdx(sorted, checksum, idx, writeWords));
    FLEET_CHECK_EQ(writeWords, std::string());   // the writer's silence is the success signal

    Packfile file;
    std::string openWords;
    FLEET_CHECK(file.open(pack, idx, openWords));
    FLEET_CHECK_EQ(file.count(), 2u);

    PackObject record;
    std::string lookWords;
    FLEET_CHECK(file.lookup(madeId, record, lookWords));
    FLEET_CHECK_EQ(lookWords, std::string());
    FLEET_CHECK(record.kind == RecordKind::OfsDelta);

    // The walk: base record, delta applied, the object the id names.
    std::vector<std::uint8_t> raw;
    std::string rawWords;
    FLEET_CHECK(file.resolveOid(madeId, raw, rawWords));
    FLEET_CHECK_EQ(rawWords, std::string());
    FLEET_CHECK_EQ(std::string(raw.begin(), raw.end()), madeRaw);

    // And the base itself still resolves the direct way.
    FLEET_CHECK(file.resolveOid(entries[0].oid, raw, rawWords));
    FLEET_CHECK_EQ(std::string(raw.begin(), raw.end()), baseRaw);

    // A pack whose trailer lies does not open — and it is refused for its checksum, not
    // for anything upstream of it: the scan of this pack is sound, the pair is a pair, and
    // an answer naming either of those would send the reader to a different file.
    std::vector<std::uint8_t> lied = pack;
    lied[lied.size() - 1u] ^= 0xffu;
    Packfile closed;
    FLEET_CHECK(!closed.open(lied, idx, openWords));
    FLEET_CHECK(!closed.isOpen());
    FLEET_CHECK(openWords.find("the pack's own checksum does not match") != std::string::npos);
    FLEET_CHECK(openWords.find("does not open with PACK") == std::string::npos);
    FLEET_CHECK(openWords.find("not a pair") == std::string::npos);
}

FLEET_CASE(gitcore, gc_a_refused_reopen_leaves_no_pack_behind)
{
    // The state half of the same contract, pinned because the code used to break it: a
    // Packfile that had opened cleanly and was then handed a bad pair kept `open_ == true`
    // while the attempt cleared records_ and the offset tables and repainted them partway.
    // Every lookup after it answered out of a torn table, with isOpen() still saying the
    // pack was there. open() now closes and clears at entry, so a refusal leaves nothing
    // that looks usable. The species is the one packfile.cpp names twice: a false return
    // that lies about the state it leaves. Grep for that phrase and it lands in both
    // functions there and in this case.
    std::string error;
    std::string helloRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), helloRaw, error));
    std::vector<LooseForPack> objects;
    LooseForPack one;
    one.kind = RecordKind::Blob;
    const std::string helloContent = std::string(kHello);
    one.content.assign(helloContent.begin(), helloContent.end());
    objects.push_back(one);
    std::vector<std::uint8_t> pack;
    std::vector<IndexEntry> entries;
    FLEET_CHECK(writePack(objects, pack, entries));
    FLEET_CHECK_EQ(entries.size(), 1u);

    std::array<std::uint8_t, 20> checksum{};
    std::string packHex;
    FLEET_CHECK(ols::gitcore::sha1Hex(pack.data(), pack.size() - 20u, packHex));
    for (std::size_t i = 0u; i < 20u; ++i) {
        checksum[i] = static_cast<std::uint8_t>(std::stoul(packHex.substr(i * 2u, 2u), nullptr, 16));
    }
    std::vector<IndexEntry> sorted = entries;
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(writeIdx(sorted, checksum, idx, words));

    Packfile file;
    FLEET_CHECK(file.open(pack, idx, words));
    FLEET_CHECK_EQ(file.count(), 1u);

    std::vector<std::uint8_t> lied = pack;
    lied[lied.size() - 1u] ^= 0xffu;
    FLEET_CHECK(!file.open(lied, idx, words));
    FLEET_CHECK(!file.isOpen());
    FLEET_CHECK_EQ(file.count(), 0u);   // the attempt holds nothing back
    PackObject probe;
    FLEET_CHECK(!file.lookup(entries[0].oid, probe, words));
    FLEET_CHECK(words.find("no pack is open") != std::string::npos);
    std::vector<PackObject> listed;
    FLEET_CHECK(!file.list(listed, words));
    FLEET_CHECK(words.find("no pack is open") != std::string::npos);
    FLEET_CHECK(listed.empty());
    std::vector<std::uint8_t> raw;
    FLEET_CHECK(!file.resolveAt(12u, raw, words));
    FLEET_CHECK(words.find("no pack is open") != std::string::npos);
    FLEET_CHECK(raw.empty());
}

FLEET_CASE(gitcore, gc_the_raw_inflander_reads_what_the_writer_stored)
{
    const std::string text(300u, 'p');
    std::vector<std::uint8_t> raw(text.begin(), text.end());
    std::vector<std::uint8_t> deflated;
    FLEET_CHECK(ols::gitcore::deflateStored(raw, deflated));
    std::vector<std::uint8_t> back;
    // inflateRaw is the one symbol packfile.h names for the day the object layer
    // is not in the tree, and zlibwrap.cpp binds it: a whole zlib stream goes in,
    // read through the span reader, which is exactly the shape a pack record's
    // body has — a stream that ends before the bytes handed over end (zlibwrap.cpp:38-67).
    FLEET_CHECK(inflateRaw(deflated.data(), deflated.size(), back));
    FLEET_CHECK_EQ(std::string(back.begin(), back.end()), text);

    // Refused: the same stream with its trailer torn off. Nothing was written
    // into `nowhere` on the way out.
    std::vector<std::uint8_t> truncated(deflated.begin(), deflated.end() - 3u);
    std::vector<std::uint8_t> nowhere(3u, 'x');
    FLEET_CHECK(!inflateRaw(truncated.data(), truncated.size(), nowhere));
    FLEET_CHECK_EQ(nowhere.size(), 3u);
}

// ---- writeIdx's refusal table, and the large-offset path ------------------------------
//
// The writer's three refusals, each provoked on its own, each pinned by the entry it
// names — and one round-trip the suite did not have: an idx whose offsets need the
// large-offset table, written by this unit and read back by this unit, since every other
// case here fits its pack in 31 bits and so never writes a table row at all.

FLEET_CASE(gitcore, gc_writeIdx_refuses_an_oid_that_is_not_one)
{
    std::vector<IndexEntry> ents(2u);
    ents[0].oid = ObjectId(std::string(kNameLow));
    ents[0].offset = 12u;
    ents[1].oid = ObjectId(std::string("zz00000000000000000000000000000000000001"));
    ents[1].offset = 40u;
    std::array<std::uint8_t, 20> checksum{};
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(!writeIdx(ents, checksum, idx, words));
    FLEET_CHECK(words.find("entry at 1") != std::string::npos);
    FLEET_CHECK(words.find("not a hex object id") != std::string::npos);
    FLEET_CHECK(idx.empty());   // refused before a byte of the file was laid down
}

FLEET_CASE(gitcore, gc_writeIdx_refuses_entries_of_two_name_widths)
{
    // A sha1 name and a sha256 name in one set: the idx format has no way to say which
    // width a reader should expect per entry, so a set that mixes them is refused by
    // name, with both widths in the words.
    std::vector<IndexEntry> ents(2u);
    ents[0].oid = ObjectId(std::string(kNameLow));
    ents[0].offset = 12u;
    ents[1].oid = ObjectId(std::string(64u, 'a'));
    ents[1].offset = 40u;
    std::array<std::uint8_t, 20> checksum{};
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(!writeIdx(ents, checksum, idx, words));
    FLEET_CHECK(words.find("mix name widths") != std::string::npos);
    FLEET_CHECK(words.find("entry 1 is 32 bytes where entry 0 is 20") != std::string::npos);
    FLEET_CHECK(idx.empty());
}

FLEET_CASE(gitcore, gc_writeIdx_refuses_entries_that_are_not_strictly_sorted)
{
    // Descending order is what a caller that forgot to sort hands over — and a v2 idx
    // written in that order is not merely ugly: every lookup in it answers "absent", so
    // the writer refuses and says which pair is out of order.
    std::vector<IndexEntry> ents(2u);
    ents[0].oid = ObjectId(std::string(kNameHigh));   // the higher name FIRST
    ents[0].offset = 12u;
    ents[1].oid = ObjectId(std::string(kNameLow));
    ents[1].offset = 40u;
    std::array<std::uint8_t, 20> checksum{};
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(!writeIdx(ents, checksum, idx, words));
    FLEET_CHECK(words.find("not strictly sorted") != std::string::npos);
    FLEET_CHECK(words.find(std::string(kNameLow)) != std::string::npos);
    FLEET_CHECK(words.find(std::string(kNameHigh)) != std::string::npos);
    FLEET_CHECK(idx.empty());
}

FLEET_CASE(gitcore, gc_an_idx_with_offsets_past_31_bits_round_trips)
{
    // The large-offset table, both directions, in one case: two objects whose offsets
    // need more than 31 bits (one just past the 2^31 line the high bit reserves, one past
    // 2^32) write their real offsets into the table and read back exactly. Nothing else
    // in this suite has ever written a table row, so the pair of them — the writer's
    // row numbering and the reader's row lookup — was pinned only by each other's
    // absence of a complaint.
    std::vector<IndexEntry> ents(2u);
    ents[0].oid = ObjectId(std::string(kNameLow));
    ents[0].crc = 0x1111u;
    ents[0].offset = 0x80000010ull;
    ents[1].oid = ObjectId(std::string(kNameHigh));
    ents[1].crc = 0x2222u;
    ents[1].offset = 0x120000000ull;   // past 32 bits entirely: only the table carries this
    std::array<std::uint8_t, 20> checksum{};
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(writeIdx(ents, checksum, idx, words));
    FLEET_CHECK_EQ(words, std::string());
    // 1072 + two sha1 entries at 28 + two 8-byte table rows: the size proves the table
    // was written, rather than the offsets being silently truncated into 4-byte slots.
    FLEET_CHECK_EQ(idx.size(), 1072u + 2u * 28u + 2u * 8u);

    std::vector<IndexEntry> back;
    FLEET_CHECK(readIdx(idx, back, words));
    FLEET_CHECK_EQ(words, std::string());
    FLEET_CHECK_EQ(back.size(), 2u);
    FLEET_CHECK_EQ(back[0].offset, 0x80000010ull);
    FLEET_CHECK_EQ(back[1].offset, 0x120000000ull);
    FLEET_CHECK_EQ(back[0].crc, 0x1111u);
    FLEET_CHECK_EQ(back[1].crc, 0x2222u);
    FLEET_CHECK_EQ(back[0].oid.hex, std::string(kNameLow));
    FLEET_CHECK_EQ(back[1].oid.hex, std::string(kNameHigh));
}

// ---- readIdx's refusal table ---------------------------------------------------------------
//
// One case per way an idx can be wrong, each provoked by breaking ONE region of a file
// that buildIdxTable made honest, and each pinned by the WORDS the reader answers with.
// These cases exist because readIdx used to answer every one of them with the same bare
// `false`, which made a truncated transfer, a v1 file, a fanout that disagrees with its
// names and a trailer copied from another idx look identical to whoever had to fix them.
// A refusal that cannot be told apart is a refusal that cannot be acted on.

FLEET_CASE(gitcore, gc_a_delta_chain_past_the_walk_cap_is_refused_where_the_cap_binds)
{
    // The 1024 link cap, pinned in the function that enforces it. This matters because the
    // two layers look alike and are not: fetch's stand-up loop counts ROUNDS, and an ofs
    // chain resolves inside a single round because the bases are walked in offset order —
    // measured, 1,026 ofs links stood there with the round counter never leaving zero. The
    // real guard is this walk's link stack, one link at a time, with no offset ordering to
    // lean on. A reader who pins the cap in the wrong layer pins a number that cannot fire.
    //
    // Both boundaries are pinned on the same builder, so the refusal is shown to be the
    // cap and not the shape of what was built: at 1,024 links the identical construction
    // resolves to the object it encodes; at 1,025 it is refused, by name, with nothing
    // handed back.
    const std::string seed = "seed\n\n";   // six bytes, the base every link copies whole

    auto buildChain = [&seed](std::size_t links, std::vector<std::uint64_t>& offsetsOut,
                         std::vector<std::uint8_t>& packOut,
                         std::vector<std::uint8_t>& idxOut) -> bool {
        std::vector<std::uint8_t> pack;
        pack.push_back('P');
        pack.push_back('A');
        pack.push_back('C');
        pack.push_back('K');
        appendBig32(pack, 2u);                              // version 2
        appendBig32(pack, static_cast<std::uint32_t>(links + 1u));   // base + links
        std::vector<IndexEntry> entries;
        std::vector<std::uint64_t> offsets;

        offsets.push_back(pack.size());
        appendRecordHeader(pack, RecordKind::Blob, seed.size());
        const std::vector<std::uint8_t> seedBytes(seed.begin(), seed.end());
        std::vector<std::uint8_t> seedBody;
        if (!deflateStored(seedBytes, seedBody)) {
            return false;
        }
        pack.insert(pack.end(), seedBody.begin(), seedBody.end());
        {
            IndexEntry e;
            e.oid = ObjectId(ols::gitcore::sha1Hex(seed));
            e.crc = crc32Of(pack.data() + offsets.back(), pack.size() - offsets.back());
            e.offset = offsets.back();
            entries.push_back(e);
        }

        // The delta instructions, once, and then reused for every link: base size, target
        // size, one copy of the whole base. Six bytes in, six bytes out, all the way down.
        std::vector<std::uint8_t> ops;
        std::vector<std::uint8_t> one;
        if (!encodeSizeVarint(seed.size(), one)) { return false; }
        ops.insert(ops.end(), one.begin(), one.end());
        if (!encodeSizeVarint(seed.size(), one)) { return false; }
        ops.insert(ops.end(), one.begin(), one.end());
        ops.push_back(0x91);                        // copy: one offset byte, one size byte
        ops.push_back(0u);                          // from the front of the base
        ops.push_back(static_cast<std::uint8_t>(seed.size()));
        std::vector<std::uint8_t> deltaBody;
        if (!deflateStored(ops, deltaBody)) { return false; }

        for (std::size_t i = 0; i < links; ++i) {
            const std::uint64_t prev = offsets.back();
            offsets.push_back(pack.size());
            appendRecordHeader(pack, RecordKind::OfsDelta, ops.size());
            std::vector<std::uint8_t> back;
            if (!encodeOfsOffset(offsets.back() - prev, back)) { return false; }
            pack.insert(pack.end(), back.begin(), back.end());
            pack.insert(pack.end(), deltaBody.begin(), deltaBody.end());
            IndexEntry e;
            // The names are arbitrary-but-distinct: open() matches the idx to the pack by
            // offset and crc, not by re-hashing content, so what matters here is that each
            // link is reachable by a name of its own.
            e.oid = ObjectId(ols::gitcore::sha1Hex(std::string("chain-link-") +
                                                   std::to_string(i)));
            e.crc = crc32Of(pack.data() + offsets.back(), pack.size() - offsets.back());
            e.offset = offsets.back();
            entries.push_back(e);
        }

        std::string trailerHex;
        if (!ols::gitcore::sha1Hex(pack.data(), pack.size(), trailerHex)) { return false; }
        std::array<std::uint8_t, 20> checksum{};
        for (std::size_t i = 0u; i < 20u; ++i) {
            checksum[i] = static_cast<std::uint8_t>(
                std::stoul(trailerHex.substr(i * 2u, 2u), nullptr, 16));
            pack.push_back(checksum[i]);
        }
        std::vector<IndexEntry> sorted = entries;
        std::sort(sorted.begin(), sorted.end(),
                  [](const IndexEntry& a, const IndexEntry& b) { return a.oid.hex < b.oid.hex; });
        std::string ignored;
        if (!writeIdx(sorted, checksum, idxOut, ignored)) { return false; }
        offsetsOut.swap(offsets);
        packOut.swap(pack);
        return true;
    };

    std::vector<std::uint64_t> offsets;
    std::vector<std::uint8_t> pack;
    std::vector<std::uint8_t> idx;
    std::string words;
    FLEET_CHECK(buildChain(kMaxDeltaChain, offsets, pack, idx));   // 1,024 links: the last one stands
    Packfile stands;
    FLEET_CHECK(stands.open(pack, idx, words));
    FLEET_CHECK_EQ(words, std::string());
    FLEET_CHECK_EQ(stands.count(), kMaxDeltaChain + 1u);
    std::vector<std::uint8_t> raw;
    FLEET_CHECK(stands.resolveAt(offsets.back(), raw, words));
    FLEET_CHECK_EQ(words, std::string());
    FLEET_CHECK_EQ(std::string(raw.begin(), raw.end()), "blob " + std::to_string(seed.size()) +
                                                            std::string("\0", 1) + seed);

    FLEET_CHECK(buildChain(kMaxDeltaChain + 1u, offsets, pack, idx));   // one past it
    Packfile refuses;
    FLEET_CHECK(refuses.open(pack, idx, words));
    FLEET_CHECK_EQ(refuses.count(), kMaxDeltaChain + 2u);
    FLEET_CHECK(!refuses.resolveAt(offsets.back(), raw, words));
    // The words, and the byte the walk was asked for, so the answer says which object in a
    // pack of a thousand it gave up on.
    FLEET_CHECK(words.find("runs past the 1024 links") != std::string::npos);
    FLEET_CHECK(words.find("byte " + std::to_string(offsets.back())) != std::string::npos);
    // No partial progress: not the half-applied content, not even a length.
    FLEET_CHECK(raw.empty());
    // And the pack itself is sound — the refusal is the walk's, not the pair's: the same
    // bytes open, count, and resolve a link nearer the base.
    FLEET_CHECK(refuses.isOpen());
    // The 1023-link side of the boundary the case header promises: in the very pack that
    // refused the thousand-and-fifth link, the link beneath it still resolves, words-free,
    // so the refusal above is the cap and not a broken pair.
    FLEET_CHECK(refuses.resolveAt(offsets[offsets.size() - 2u], raw, words));
    FLEET_CHECK_EQ(words, std::string());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_file_shorter_than_its_own_header)
{
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    FLEET_CHECK_EQ(idx.size(), kIdxSize2);
    idx.resize(1000u);   // under the 1072 even an idx with no names occupies
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("under the 1072") != std::string::npos);
    FLEET_CHECK(words.find("1000 bytes") != std::string::npos);
    FLEET_CHECK(back.empty());   // a refusal hands nothing half-read back
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_file_that_is_not_an_idx)
{
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    idx[3] = 0x00;   // ff 74 4f 00: everything else is a well-formed v2 idx
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("does not open with the v2 magic ff744f63") != std::string::npos);
    FLEET_CHECK(words.find("it opens with ff744f00") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_v1_idx_by_its_version)
{
    // A v1 idx has no fanout table and no checksums at all, so "version 1" is not a
    // preference — the bytes a v2 reader wants are simply not in the file.
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    idx[7] = 0x01;
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("version 1") != std::string::npos);
    FLEET_CHECK(words.find("reads v2") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_name_count_the_file_cannot_carry)
{
    // The count lives in the fanout's last word. Raised to a thousand, it is refused
    // before any of it reaches arithmetic — and the refusal quotes both numbers, because
    // the pair is what says "this file was truncated" rather than "this file lies".
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    const std::size_t lastFanoutWord = 8u + 255u * 4u;
    idx[lastFanoutWord] = 0x00;
    idx[lastFanoutWord + 1u] = 0x00;
    idx[lastFanoutWord + 2u] = 0x03;
    idx[lastFanoutWord + 3u] = 0xe8;   // 1000 names in a 1128-byte file
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("counts 1000 names") != std::string::npos);
    FLEET_CHECK(words.find("28 bytes a sha1-named entry costs") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_file_cut_short_or_padded_past_its_entries)
{
    // Two ways a transfer goes wrong at the boundary, and they are NOT the same refusal —
    // which is the point of pinning both here rather than calling this "a bad size".
    {
        // Eight bytes off the end: the file now carries 48 bytes of body, and two names
        // cost at least 56. The physical-carry bound fires before anything reads a name,
        // because a count the bytes cannot hold is not a count at all.
        std::vector<std::uint8_t> idx;
        buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
        idx.resize(idx.size() - 8u);
        std::vector<IndexEntry> back;
        std::string words;
        FLEET_CHECK(!readIdx(idx, back, words));
        FLEET_CHECK(words.find("counts 2 names") != std::string::npos);
        FLEET_CHECK(words.find("cannot carry") != std::string::npos);
        FLEET_CHECK(back.empty());
    }
    {
        // Four bytes ON THE END: the count still fits, but the body length is now a shape
        // neither a sha1-named nor a sha256-named idx has, and the refusal says both
        // readings were attempted. This is what a rejoined stream or a padded write looks
        // like, and it is a different repair from the truncation above.
        std::vector<std::uint8_t> idx;
        buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
        idx.push_back(0u);
        idx.push_back(0u);
        idx.push_back(0u);
        idx.push_back(0u);
        std::vector<IndexEntry> back;
        std::string words;
        FLEET_CHECK(!readIdx(idx, back, words));
        FLEET_CHECK(words.find("agrees with neither a sha1-named nor a sha256-named body") !=
                    std::string::npos);
        FLEET_CHECK(back.empty());
    }
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_fanout_that_shrinks_or_overshoots)
{
    // Bucket 0x40's word is raised to 5: a cumulative fanout never exceeds the number of
    // names, so the overshoot is caught on the bucket itself rather than at the names.
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    idx[8u + 0x40u * 4u + 3u] = 0x05;
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("fanout bucket 64") != std::string::npos);
    FLEET_CHECK(words.find("past the 2 names") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_fanout_its_names_do_not_answer)
{
    // Bucket 0x80's word lowered to 1: still cumulative, still within the count, and now
    // a file whose fanout says one name ran through bucket 0x80 when its own name table
    // says it never entered it. The refusal states the claim and the answer.
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    idx[8u + 0x80u * 4u + 3u] = 0x01;
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("fanout bucket 128") != std::string::npos);
    FLEET_CHECK(words.find("the names themselves answer 1") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_names_that_are_not_strictly_ascending)
{
    // Both names in bucket 0x40, in descending order. The fanout cannot see this at all —
    // it counts by first byte, and both names agree with theirs — which is exactly why a
    // name-by-name check stands after the fanout's: a v2 idx is a BINARY SEARCH over the
    // names, and an unordered name table answers lookups with "absent" forever.
    std::vector<std::uint8_t> idx;
    const std::string first = "4000000000000000000000000000000000000002";
    const std::string second = "4000000000000000000000000000000000000001";
    buildIdxTable({first, second}, {12u, 40u}, idx);
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("not strictly ascending") != std::string::npos);
    FLEET_CHECK(words.find("name 1 is " + second) != std::string::npos);
    FLEET_CHECK(words.find("the name before it is " + first) != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_an_offset_pointing_past_the_large_table)
{
    // The high bit of an offset word means "the real offset is in the large-offset
    // table, at this row". This file has no table at all, and the refusal says which slot
    // lied and how many rows there were to lie into.
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {0x80000003u, 40u}, idx);
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("offset slot 0 names large-offset row 3") != std::string::npos);
    FLEET_CHECK(words.find("past the table's 0 rows") != std::string::npos);
    FLEET_CHECK(back.empty());
}

FLEET_CASE(gitcore, gc_readIdx_refuses_a_trailer_that_is_not_the_hash_of_its_body)
{
    // One crc byte, broken. Nothing in the index's own structure cares about crcs, so
    // every structural check passes and the trailer is the only thing left to catch it —
    // which is why the trailer is read LAST and not as a precondition. Both hashes are
    // quoted: computed-versus-stored is the pair that tells a copied trailer from a
    // byte edited below the checksum, and those two need different repairs.
    std::vector<std::uint8_t> idx;
    buildIdxTable({std::string(kNameLow), std::string(kNameHigh)}, {12u, 40u}, idx);
    idx[kIdxNamesStart + 2u * 20u] ^= 0xffu;   // the first name's crc, not its name
    std::vector<IndexEntry> back;
    std::string words;
    FLEET_CHECK(!readIdx(idx, back, words));
    FLEET_CHECK(words.find("index checksum does not match") != std::string::npos);
    FLEET_CHECK(words.find("bytes hash to ") != std::string::npos);
    FLEET_CHECK(words.find("the trailer states ") != std::string::npos);
    // The names still read clean: the file is structurally sound and cryptographically
    // not, and the refusal is the only thing that says so.
    FLEET_CHECK(back.empty());
}
