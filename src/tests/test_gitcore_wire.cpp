// src/tests/test_gitcore_wire.cpp — the pkt-line framing and the two dialects of
// the ported gitcore: the reader and writer of framed lines, the v2 command and
// advertisement shapes, the ls-refs answer written and read back, the fetch
// answer's sections, the sideband demux, and the v0 advertisement and request.

#include <cstdint>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/fetch_wire.h"
#include "gitcore/objects.h"
#include "gitcore/wire.h"

namespace {

using ols::gitcore::assembleResponse;
using ols::gitcore::fetchDemuxSideband;
using ols::gitcore::fetchReadAnswer;
using ols::gitcore::fetchReadLsRefsAnswer;
using ols::gitcore::fetchReadV0Advertisement;
using ols::gitcore::fetchReadV2Advertisement;
using ols::gitcore::FetchAnswerSections;
using ols::gitcore::FetchRequest;
using ols::gitcore::LsRefsEntry;
using ols::gitcore::LsRefsRequest;
using ols::gitcore::lsRefsAnswer;
using ols::gitcore::MemoryObjectInfo;
using ols::gitcore::ObjectId;
using ols::gitcore::PktKind;
using ols::gitcore::PktReader;
using ols::gitcore::pktDelim;
using ols::gitcore::pktFlush;
using ols::gitcore::pktRead;
using ols::gitcore::pktWrite;
using ols::gitcore::SidebandStream;
using ols::gitcore::V0Advertisement;
using ols::gitcore::V0UploadPackRequest;
using ols::gitcore::v0BuildUploadPackRequest;
using ols::gitcore::V2Capability;
using ols::gitcore::V2Request;
using ols::gitcore::v2Advertise;
using ols::gitcore::v2BuildRequest;
using ols::gitcore::v2CapabilityOf;
using ols::gitcore::v2CommandCapabilityLine;
using ols::gitcore::v2ParseFetch;
using ols::gitcore::v2ParseLsRefs;
using ols::gitcore::v2ParseRequest;
using ols::gitcore::v2Sideband;
using ols::gitcore::fetchAnswer;

std::string asText(const std::vector<std::uint8_t> &bytes)
{
    return std::string(bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> bytesOf(const std::string &text)
{
    return std::vector<std::uint8_t>(text.begin(), text.end());
}

const char kOidA[] = "1111111111111111111111111111111111111111";
const char kOidB[] = "2222222222222222222222222222222222222222";

} // namespace

FLEET_CASE(gitcore, gc_a_pkt_line_carries_its_own_length)
{
    std::vector<std::uint8_t> out;
    std::string error;
    FLEET_CHECK(pktWrite("hello", out, error));
    FLEET_CHECK_EQ(out.size(), 9u);
    FLEET_CHECK_EQ(asText(out), "0009hello");

    FLEET_CHECK(pktWrite(std::string(), out, error));
    FLEET_CHECK_EQ(asText(std::vector<std::uint8_t>(out.begin() + 9, out.end())), "0004");

    // The payload is bytes, not text: a NUL rides through, and the length counts it.
    std::vector<std::uint8_t> withNul;
    FLEET_CHECK(pktWrite(std::string("a\0b", 3), withNul, error));
    FLEET_CHECK_EQ(withNul.size(), 7u);
    FLEET_CHECK_EQ(withNul[4], 'a');
    FLEET_CHECK_EQ(withNul[5], 0u);

    // The reach belongs to the payload alone: 65516 bytes fit -- with the four
    // length bytes on top that is the 65520 a pkt-line is framed in -- and one byte
    // more is a refusal, never a truncation (wire.h:57).
    // pktWrite writes at the back of what it is handed, so this goes to a fresh one.
    std::vector<std::uint8_t> big;
    FLEET_CHECK(pktWrite(std::string(ols::gitcore::kMaxPktPayload, 'x'), big, error));
    FLEET_CHECK_EQ(big.size(), ols::gitcore::kMaxPktPayload + 4u);
    FLEET_CHECK(!pktWrite(std::string(ols::gitcore::kMaxPktPayload + 1u, 'x'), big, error));
    FLEET_CHECK_EQ(big.size(), ols::gitcore::kMaxPktPayload + 4u); // a refusal writes nothing

    std::vector<std::uint8_t> marks;
    pktFlush(marks);
    pktDelim(marks);
    FLEET_CHECK_EQ(asText(marks), "00000001");
}

FLEET_CASE(gitcore, gc_the_pkt_reader_walks_flush_delim_and_truncation)
{
    std::vector<std::uint8_t> bytes;
    std::string error;
    pktWrite("want " + std::string(kOidA), bytes, error);
    pktFlush(bytes);
    pktDelim(bytes);
    pktWrite("tail", bytes, error);

    std::size_t pos = 0u;
    PktKind kind = PktKind::Data;
    std::string payload;
    FLEET_CHECK(pktRead(bytes.data(), bytes.size(), pos, kind, payload, error));
    FLEET_CHECK(kind == PktKind::Data);
    FLEET_CHECK_EQ(payload, std::string("want ") + kOidA);
    FLEET_CHECK(pktRead(bytes.data(), bytes.size(), pos, kind, payload, error));
    FLEET_CHECK(kind == PktKind::Flush);
    FLEET_CHECK(pktRead(bytes.data(), bytes.size(), pos, kind, payload, error));
    FLEET_CHECK(kind == PktKind::Delim);
    FLEET_CHECK(pktRead(bytes.data(), bytes.size(), pos, kind, payload, error));
    FLEET_CHECK_EQ(payload, "tail");

    // The same bytes through the reader object, which states where it stands.
    PktReader reader(bytes.data(), bytes.size());
    std::string_view view;
    int seen = 0;
    while (reader.next(kind, view, error))
    {
        ++seen;
    }
    FLEET_CHECK(reader.exhausted());
    FLEET_CHECK_EQ(seen, 4);
    FLEET_CHECK_EQ(reader.position(), bytes.size());

    // A length that runs past the bytes is a refusal, and a length below the
    // four it takes to state itself is too.
    std::vector<std::uint8_t> shortBytes = bytesOf("0012ab");
    pos = 0u;
    FLEET_CHECK(!pktRead(shortBytes.data(), shortBytes.size(), pos, kind, payload, error));
    std::vector<std::uint8_t> tiny = bytesOf("0002x");
    pos = 0u;
    FLEET_CHECK(!pktRead(tiny.data(), tiny.size(), pos, kind, payload, error));
    std::vector<std::uint8_t> notHex = bytesOf("wxyzab");
    pos = 0u;
    FLEET_CHECK(!pktRead(notHex.data(), notHex.size(), pos, kind, payload, error));
}

FLEET_CASE(gitcore, gc_a_response_is_lines_and_a_flush)
{
    std::vector<std::uint8_t> out;
    std::string error;
    FLEET_CHECK(assembleResponse(std::vector<std::string>{"one", "two"}, out, error));
    FLEET_CHECK_EQ(asText(out), "0007one0007two0000");

    FLEET_CHECK(assembleResponse(std::vector<std::string>{}, out, error));
    FLEET_CHECK_EQ(asText(out), "0000");
}

FLEET_CASE(gitcore, gc_the_v2_advertisement_and_command_line)
{
    std::string line;
    std::string error;
    // The line the advertisement ends with: "command=" and the commands a space
    // apart, closed by the line feed every capability line carries (wire.cpp).
    FLEET_CHECK(v2CommandCapabilityLine(std::vector<std::string>{"ls-refs", "fetch"}, line, error));
    FLEET_CHECK_EQ(line, "command=ls-refs fetch\n");

    std::vector<std::uint8_t> bytes;
    FLEET_CHECK(v2Advertise(std::vector<std::string>{"agent=git/gitcore\n", line}, bytes, error));
    std::vector<V2Capability> caps;
    FLEET_CHECK(fetchReadV2Advertisement(bytes.data(), bytes.size(), caps, error));
    FLEET_CHECK_EQ(caps.size(), 2u);
    FLEET_CHECK_EQ(caps[0].key, "agent");
    FLEET_CHECK_EQ(caps[0].value, "git/gitcore");
    FLEET_CHECK_EQ(caps[1].key, "command");
    FLEET_CHECK_EQ(caps[1].value, "ls-refs fetch");

    V2Capability one;
    FLEET_CHECK(v2CapabilityOf("command=fetch\n", one, error)); // every capability line ends its line
    FLEET_CHECK_EQ(one.key, "command");
    FLEET_CHECK_EQ(one.value, "fetch");
    FLEET_CHECK(v2CapabilityOf("object-info\n", one, error)); // a capability line ends its line
    FLEET_CHECK_EQ(one.key, "object-info");
    FLEET_CHECK(one.value.empty());
    FLEET_CHECK(!v2CapabilityOf("", one, error));
    FLEET_CHECK(!v2CapabilityOf("=value", one, error));

    // The sideband frame: channel byte in front of the payload, inside one line.
    std::vector<std::uint8_t> framed;
    FLEET_CHECK(v2Sideband(1u, "packbytes", framed, error));
    FLEET_CHECK_EQ(framed.size(), 14u); // four of length, the channel, the nine bytes
    FLEET_CHECK_EQ(framed[4], 1u);
    FLEET_CHECK_EQ(asText(framed).substr(5, 9), "packbytes");
    // The reach: the channel byte plus the data fit inside one line, so a frame
    // carrying kMaxSidebandData bytes is the last one that does — and a refusal
    // writes nothing (wire.h:57-60).
    std::vector<std::uint8_t> fullest;
    FLEET_CHECK(v2Sideband(1u, std::string(ols::gitcore::kMaxSidebandData, 'y'), fullest, error));
    FLEET_CHECK_EQ(fullest.size(), ols::gitcore::kMaxPktPayload + 4u);
    FLEET_CHECK(!v2Sideband(1u, std::string(ols::gitcore::kMaxSidebandData + 1u, 'y'), fullest, error));
    FLEET_CHECK_EQ(fullest.size(), ols::gitcore::kMaxPktPayload + 4u);
}

FLEET_CASE(gitcore, gc_a_v2_request_parses_and_builds)
{
    std::vector<std::uint8_t> bytes;
    std::string error;
    FLEET_CHECK(v2BuildRequest("ls-refs", std::vector<std::string>{},
                               std::vector<std::string>{"unborn\n", "symrefs\n", "ref-prefix refs/heads/\n"},
                               bytes, error));
    // A v2 request opens by naming its command as a capability line: twenty bytes,
    // "command=ls-refs" and the feed, under its own length (wire.cpp:v2BuildRequest).
    FLEET_CHECK_EQ(asText(bytes).substr(0, 20), std::string("0014command=ls-refs\n"));

    V2Request request;
    FLEET_CHECK(v2ParseRequest(bytes.data(), bytes.size(), request, error));
    FLEET_CHECK_EQ(request.command, "ls-refs");
    FLEET_CHECK_EQ(request.argumentLines.size(), 3u);
        // The lines come back as they were written, terminator and all: it is
    // v2ParseLsRefs that cuts the feed off after checking the line ends with one.
    FLEET_CHECK_EQ(request.argumentLines[2], "ref-prefix refs/heads/\n");

    LsRefsRequest lsRefs;
    FLEET_CHECK(v2ParseLsRefs(request, lsRefs, error));
    FLEET_CHECK(lsRefs.unborn);
    FLEET_CHECK(lsRefs.symrefs);
    FLEET_CHECK(!lsRefs.peel);
    FLEET_CHECK_EQ(lsRefs.prefixes.size(), 1u);
    FLEET_CHECK_EQ(lsRefs.prefixes[0], "refs/heads/");

    // A command the reader does not carry, and a request with no command at all.
    std::vector<std::uint8_t> junk;
    pktWrite("nonsense", junk, error);
    pktFlush(junk);
    V2Request bad;
    FLEET_CHECK(!v2ParseRequest(junk.data(), junk.size(), bad, error));

    std::vector<std::uint8_t> empty;
    FLEET_CHECK(!v2ParseRequest(empty.data(), 0u, bad, error));

    // fetch's own arguments, read out of a request the same builder made.
    std::vector<std::uint8_t> fetchBytes;
    FLEET_CHECK(v2BuildRequest("fetch", std::vector<std::string>{},
                               std::vector<std::string>{"thin-pack\n", "no-progress\n",
                                                        "want " + std::string(kOidA) + "\n",
                                                        "have " + std::string(kOidB) + "\n", "done\n"},
                               fetchBytes, error));
    V2Request fetchRequest;
    FLEET_CHECK(v2ParseRequest(fetchBytes.data(), fetchBytes.size(), fetchRequest, error));
    FetchRequest fetch;
    FLEET_CHECK(v2ParseFetch(fetchRequest, fetch, error));
    FLEET_CHECK(fetch.thinPack);
    FLEET_CHECK(fetch.noProgress);
    FLEET_CHECK(!fetch.ofsDelta);
    FLEET_CHECK_EQ(fetch.wants.size(), 1u);
    FLEET_CHECK_EQ(fetch.wants[0], kOidA);
    FLEET_CHECK_EQ(fetch.haves.size(), 1u);
    FLEET_CHECK(fetch.done);

    // A want that is not an id is a refusal, not a want.
    std::vector<std::uint8_t> bogus;
    FLEET_CHECK(v2BuildRequest("fetch", std::vector<std::string>{},
                               std::vector<std::string>{"want nosuchid"}, bogus, error));
    V2Request bogusRequest;
    FLEET_CHECK(v2ParseRequest(bogus.data(), bogus.size(), bogusRequest, error));
    FetchRequest bogusFetch;
    FLEET_CHECK(!v2ParseFetch(bogusRequest, bogusFetch, error));
}

FLEET_CASE(gitcore, gc_the_ls_refs_answer_is_written_and_read_back)
{
    std::vector<LsRefsEntry> entries;
    LsRefsEntry branch;
    branch.name = "refs/heads/main";
    branch.oid = ObjectId(std::string(kOidA));
    entries.push_back(branch);

    LsRefsEntry tag;
    tag.name = "refs/tags/v1";
    tag.oid = ObjectId(std::string(kOidB));
    tag.peeled = true;
    tag.peeledOid = ObjectId(std::string(kOidA));
    entries.push_back(tag);

    LsRefsEntry head;
    head.name = "HEAD";
    head.isSymref = true;
    head.symrefTarget = "refs/heads/main";
    head.oid = ObjectId(std::string(kOidA));
    entries.push_back(head);

    LsRefsRequest request;
    request.unborn = true;
    request.symrefs = true;
    // The peeled value rides the answer only when the request asked for peeling;
    // lsRefsAnswer refuses a peeled entry with no id, and writes nothing of it
    // for a request that never asked (wire.cpp:600-640).
    request.peel = true;

    std::vector<std::uint8_t> bytes;
    std::string error;
    FLEET_CHECK(lsRefsAnswer(entries, request, bytes, error));

    std::vector<LsRefsEntry> back;
    FLEET_CHECK(fetchReadLsRefsAnswer(bytes.data(), bytes.size(), back, error));
    FLEET_CHECK_EQ(back.size(), 3u);
    FLEET_CHECK_EQ(back[0].name, "refs/heads/main");
    FLEET_CHECK_EQ(back[0].oid.to_hex(), kOidA);
    FLEET_CHECK_EQ(back[1].name, "refs/tags/v1");
    FLEET_CHECK(back[1].peeled);
    FLEET_CHECK_EQ(back[1].peeledOid.to_hex(), kOidA);
    FLEET_CHECK_EQ(back[2].name, "HEAD");
    FLEET_CHECK(back[2].isSymref);
    FLEET_CHECK_EQ(back[2].symrefTarget, "refs/heads/main");

    // The prefixes of the request filter the answer.
    LsRefsRequest filtered;
    filtered.prefixes.push_back("refs/tags/");
    std::vector<std::uint8_t> onlyTags;
    FLEET_CHECK(lsRefsAnswer(entries, filtered, onlyTags, error));
    std::vector<LsRefsEntry> tagsBack;
    FLEET_CHECK(fetchReadLsRefsAnswer(onlyTags.data(), onlyTags.size(), tagsBack, error));
    FLEET_CHECK_EQ(tagsBack.size(), 1u);
    FLEET_CHECK_EQ(tagsBack[0].name, "refs/tags/v1");
}

FLEET_CASE(gitcore, gc_the_fetch_answer_keeps_its_sections)
{
    // A want the server holds is answered with the packfile section and the
    // pack inside it; "done" means no acknowledgments section at all.
    FetchRequest request;
    request.wants.push_back(kOidB);
    request.done = true;
    const std::string packBytes = "PACKDATA";

    MemoryObjectInfo held(std::vector<std::string>{kOidB});
    FLEET_CHECK(held.held(kOidB));
    FLEET_CHECK(!held.held(kOidA));

    std::vector<std::uint8_t> bytes;
    std::string error;
    FLEET_CHECK(fetchAnswer(request, held, packBytes, bytes, error));

    FetchAnswerSections sections;
    FLEET_CHECK(fetchReadAnswer(bytes.data(), bytes.size(), sections, error));
    FLEET_CHECK(sections.packfile);
    FLEET_CHECK_EQ(sections.packBytes, packBytes);
    FLEET_CHECK(!sections.acknowledgments);

    // A want the server cannot find is the ERR road: the words, and no packfile
    // section standing behind them.
    FetchRequest missing;
    missing.wants.push_back(kOidA);
    missing.done = true;
    std::vector<std::uint8_t> errBytes;
    FLEET_CHECK(fetchAnswer(missing, held, std::string(), errBytes, error));
    FetchAnswerSections errs;
    FLEET_CHECK(fetchReadAnswer(errBytes.data(), errBytes.size(), errs, error));
    FLEET_CHECK(!errs.packfile);
    FLEET_CHECK_EQ(errs.errLines.size(), 1u);
    if (!errs.errLines.empty())
    {
        FLEET_CHECK(errs.errLines[0].find("cannot be found") != std::string::npos);
    }

    // Every want named as a have: the pack carries nothing, and the section
    // still stands — empty.
    FetchRequest allHeld;
    allHeld.wants.push_back(kOidB);
    allHeld.haves.push_back(kOidB);
    allHeld.done = true;
    std::vector<std::uint8_t> noneBytes;
    FLEET_CHECK(fetchAnswer(allHeld, held, std::string(), noneBytes, error));
    FetchAnswerSections none;
    FLEET_CHECK(fetchReadAnswer(noneBytes.data(), noneBytes.size(), none, error));
    FLEET_CHECK(none.packfile);
    FLEET_CHECK(none.packBytes.empty());

    // Without "done" the round is answered: the haves the server holds come back
    // as ACK lines under an acknowledgments section.
    FetchRequest round;
    round.wants.push_back(kOidB);
    round.haves.push_back(kOidB);
    round.done = false;
    std::vector<std::uint8_t> roundBytes;
    FLEET_CHECK(fetchAnswer(round, held, std::string(), roundBytes, error));
    FetchAnswerSections acked;
    FLEET_CHECK(fetchReadAnswer(roundBytes.data(), roundBytes.size(), acked, error));
    FLEET_CHECK(acked.acknowledgments);
    FLEET_CHECK_EQ(acked.acks.size(), 1u);
    FLEET_CHECK(!acked.nak);

}

FLEET_CASE(gitcore, gc_the_sideband_demux_sorts_its_channels)
{
    std::vector<std::uint8_t> bytes;
    std::string error;
    pktWrite(std::string(1u, '\x01') + "pack one", bytes, error);
    pktWrite(std::string(1u, '\x02') + "counting objects", bytes, error);
    pktWrite(std::string(1u, '\x01') + "pack two", bytes, error);
    pktFlush(bytes);

    SidebandStream stream;
    FLEET_CHECK(fetchDemuxSideband(bytes.data(), bytes.size(), stream, error));
    FLEET_CHECK_EQ(stream.packBytes, "pack onepack two");
    FLEET_CHECK_EQ(stream.progress.size(), 1u);
    FLEET_CHECK_EQ(stream.progress[0], "counting objects");
    FLEET_CHECK(stream.fatal.empty());

    // A channel-3 frame stops the walk; what came before it is kept.
    std::vector<std::uint8_t> died;
    pktWrite(std::string(1u, '\x01') + "first", died, error);
    pktWrite(std::string(1u, '\x03') + "server said no", died, error);
    pktWrite(std::string(1u, '\x01') + "never read", died, error);
    SidebandStream after;
    FLEET_CHECK(!fetchDemuxSideband(died.data(), died.size(), after, error));
    FLEET_CHECK_EQ(after.packBytes, "first");
    FLEET_CHECK_EQ(after.fatal, "server said no");

    // A channel this layer does not carry is refused.
    std::vector<std::uint8_t> odd;
    pktWrite(std::string(1u, '\x07') + "what", odd, error);
    SidebandStream oddStream;
    FLEET_CHECK(!fetchDemuxSideband(odd.data(), odd.size(), oddStream, error));
}

FLEET_CASE(gitcore, gc_a_v0_advertisement_reads_and_a_v0_request_builds)
{
    // "<oid> HEAD\0<caps>" then one line per ref then the flush, as git states it.
    std::vector<std::uint8_t> bytes;
    std::string error;
        // The capabilities ride the first ref line after a NUL. operator+ with a literal
    // would stop AT that NUL, so the byte is put in on its own.
    std::string headLine = std::string(kOidA) + " HEAD";
    headLine.push_back('\0');
    headLine += "multi_ack_detailed ofs-delta agent=git/gitcore\n";
    pktWrite(headLine, bytes, error);
    pktWrite(std::string(kOidA) + " refs/heads/main\n", bytes, error);
    pktWrite(std::string(kOidB) + " refs/tags/v1\n", bytes, error);
    pktFlush(bytes);

    V0Advertisement adv;
    FLEET_CHECK(fetchReadV0Advertisement(bytes.data(), bytes.size(), adv, error));
    FLEET_CHECK(adv.hasHead);
    FLEET_CHECK_EQ(adv.head.name, "HEAD");
    FLEET_CHECK_EQ(adv.head.oid.to_hex(), kOidA);
    // Every ref line is listed, the HEAD line among them; HEAD is also stated on
    // its own, so a caller that only wants the head never walks the list.
    FLEET_CHECK_EQ(adv.entries.size(), 3u);
    bool sawMain = false;
    bool sawTag = false;
    for (const ols::gitcore::V0RefEntry &entry : adv.entries)
    {
        if (entry.name == "refs/heads/main")
        {
            sawMain = true;
        }
        if (entry.name == "refs/tags/v1")
        {
            sawTag = true;
            FLEET_CHECK_EQ(entry.oid.to_hex(), kOidB);
        }
    }
    FLEET_CHECK(sawMain);
    FLEET_CHECK(sawTag);
    FLEET_CHECK(adv.caps.size() >= 3u);
    bool sawAgent = false;
    for (const std::string &cap : adv.caps)
    {
        if (cap == "agent=git/gitcore")
        {
            sawAgent = true;
        }
    }
    FLEET_CHECK(sawAgent);

    // An advertisement with no HEAD line, and one that is not an advertisement.
    std::vector<std::uint8_t> noHead;
    pktWrite(std::string(kOidA) + " refs/heads/main\0ofs-delta", noHead, error);
    pktFlush(noHead);
    V0Advertisement bare;
    FLEET_CHECK(fetchReadV0Advertisement(noHead.data(), noHead.size(), bare, error));
    FLEET_CHECK(!bare.hasHead);

    std::vector<std::uint8_t> junk;
    pktWrite("not an advertisement", junk, error);
    pktFlush(junk);
    V0Advertisement bad;
    FLEET_CHECK(!fetchReadV0Advertisement(junk.data(), junk.size(), bad, error));

    // The v0 request the client sends back.
    V0UploadPackRequest ask;
    ask.wants.push_back(kOidA);
    ask.haves.push_back(kOidB);
    ask.caps.push_back("ofs-delta");
    ask.done = true;
    std::vector<std::uint8_t> out;
    FLEET_CHECK(v0BuildUploadPackRequest(ask, out, error));
    const std::string text = asText(out);
    FLEET_CHECK(text.find(std::string("want ") + kOidA) != std::string::npos);
    FLEET_CHECK(text.find(std::string(1u, '\0')) != std::string::npos); // caps after that NUL
    FLEET_CHECK(text.find("ofs-delta") != std::string::npos);
    FLEET_CHECK(text.find(std::string("have ") + kOidB) != std::string::npos);
    FLEET_CHECK(text.find("done") != std::string::npos);
    FLEET_CHECK(text.find("0000") != std::string::npos); // the flush closes it

    // The builder does not judge the ids it is handed -- that judgement belongs to
    // the fetch road, made before any request is framed (fetch.cpp:1038). Its own
    // refusals: no want at all, and a capability word that is empty or split.
    std::vector<std::uint8_t> nowhere;
    V0UploadPackRequest noWants;
    FLEET_CHECK(!v0BuildUploadPackRequest(noWants, nowhere, error));
    V0UploadPackRequest splitCap;
    splitCap.wants.push_back(kOidA);
    splitCap.caps.push_back("not one word");
    FLEET_CHECK(!v0BuildUploadPackRequest(splitCap, nowhere, error));
    V0UploadPackRequest asFramed;
    asFramed.wants.push_back(kOidA);
    asFramed.caps.push_back("side-band-64k");
    FLEET_CHECK(v0BuildUploadPackRequest(asFramed, nowhere, error));
}
