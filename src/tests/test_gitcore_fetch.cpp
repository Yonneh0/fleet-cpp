// src/tests/test_gitcore_fetch.cpp — the fetch road of the ported gitcore, with
// no network anywhere on it: the seam's own readers (the address split, the
// reply parser), the concrete adapter over fleet-cpp's transport and the two
// refusals it carries — the GET that carries a body, the ask that names no media type,
// a verb beyond GET/POST, and TLS — plus the POST ask that now REACHES the transport,
// then lsRemote and fetchRepo driven entirely by canned
// answers into the in-memory RepoAccess fake — including the pack stood up out
// of the answer, which is the region this port authored.

#include <cstdint>
#include <string>
#include <vector>

#include "core/test.hpp"
#include "gitcore/fetch.h"
#include "gitcore/fetch_http_fleet.hpp"
#include "gitcore/httpfetch.h"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"
#include "gitcore/wire.h"
#include "gitcore_fakes.hpp"

namespace {

using ols::gitcore::AdvertisedRef;
using ols::gitcore::fetchRepo;
using ols::gitcore::FetchRequest;
using ols::gitcore::lsRemote;
using ols::gitcore::MemoryObjectInfo;
using ols::gitcore::ObjectKind;
using ols::gitcore::ObjectId;
using ols::gitcore::pktFlush;
using ols::gitcore::pktWrite;
using ols::gitcore::fetchAnswer;
using ols::gitcore::LooseForPack;
using ols::gitcore::RecordKind;
using ols::gitcore::IndexEntry;
using ols::gitcore::writePack;
using ols::http::Headers;
using ols::http::parseReply;
using ols::http::Reply;
using ols::http::splitUrl;

const char kOidA[] = "1111111111111111111111111111111111111111";
const char kOidB[] = "2222222222222222222222222222222222222222";
const char kHello[] = "hello\n";


// A v0 advertisement body: the HEAD/first line with caps after the NUL, one line
// per ref, the flush.
std::string v0Advertisement(const std::vector<std::pair<std::string, std::string> > &refs)
{
    std::vector<std::uint8_t> bytes;
    std::string error;
    bool first = true;
    for (const std::pair<std::string, std::string> &ref : refs)
    {
        const std::string line = ref.first + " " + ref.second +
                                 (first ? std::string("\0multi_ack ofs-delta side-band-64k", 34)
                                        : std::string("\n"));
        pktWrite(line, bytes, error);
        first = false;
    }
    pktFlush(bytes);
    return std::string(bytes.begin(), bytes.end());
}

// The bytes of a small pack holding the hello blob and an empty tree.
std::vector<std::uint8_t> buildPack(std::string &helloOid)
{
    std::string error;
    std::string helloRaw;
    ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), helloRaw, error);
    helloOid = ols::gitcore::sha1Hex(helloRaw);

    std::vector<LooseForPack> objects;
    LooseForPack blob;
    blob.kind = RecordKind::Blob;
    const std::string helloContent = std::string(kHello);
    blob.content.assign(helloContent.begin(), helloContent.end());
    objects.push_back(blob);

    std::string treeRaw;
    ols::gitcore::objectBytes(ObjectKind::Tree, std::string(), treeRaw, error);
    LooseForPack tree;
    tree.kind = RecordKind::Tree;
    const std::string treeContent;
    tree.content.assign(treeContent.begin(), treeContent.end());
    objects.push_back(tree);

    std::vector<std::uint8_t> pack;
    std::vector<IndexEntry> entries;
    ols::gitcore::writePack(objects, pack, entries);
    return pack;
}

// A fetch answer body: the sideband frames the pack rides in, then the flush.
std::string fetchAnswerBody(const std::string &want, const std::vector<std::uint8_t> &pack)
{
    FetchRequest request;
    request.wants.push_back(want);
    request.done = true;
    // The server answers a want it holds; a want it does not hold is the road that
    // answers "cannot be found on the server", pinned on its own.
    MemoryObjectInfo holds{std::vector<std::string>{want}};
    std::vector<std::uint8_t> out;
    std::string error;
    const std::string packText(pack.begin(), pack.end());
    if (!fetchAnswer(request, holds, packText, out, error))
    {
        return std::string();
    }
    return std::string(out.begin(), out.end());
}

// ---- hand-made packs, for the stand-up refusals -------------------------------------
// The road under test is standUpPack (fetch.cpp:636 onward): it stands a pack the answer
// carried, record by record, and REFUSES it, naming the field that lies. These packs are
// built by hand on the shape the thin-pack case establishes at :406-509; writePack is
// deliberately not used, because a pack that lies about itself is exactly what it cannot
// produce. One lying field per case, and what is asserted is the refusal's WORDS.

// The record header git writes: kind in the top three bits, then the size of the
// UNCOMPRESSED body — the low four bits here, then 7-bit continuation bytes, least
// significant group first. Byte for byte the pattern of :455-468. Note it is NOT the same
// varint as an OFS delta's offset, which fetch.cpp:309-331 reads most-significant-byte
// first; the two are easy to confuse and only one of them is this function.
void handRecordHead(std::uint8_t kind, std::uint64_t bodySize, std::vector<std::uint8_t> &out)
{
    out.push_back(static_cast<std::uint8_t>(((kind & 7u) << 4u) | (bodySize & 0x0full)));
    std::uint64_t rest = bodySize >> 4;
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

// "PACK", a version, a record count, the record bytes, then git's own trailer: the sha1
// of everything before it (:478-483). The stated count is a PARAMETER separate from
// records.size(), because two of the cases below are about that number lying; and a
// record handed in but not counted is what the walk calls bytes no record claims.
bool handPack(std::uint32_t version, std::uint32_t statedCount,
              const std::vector<std::vector<std::uint8_t> > &records,
              std::vector<std::uint8_t> &pack)
{
    pack.assign(4u, static_cast<std::uint8_t>(0));
    pack[0] = static_cast<std::uint8_t>('P');
    pack[1] = static_cast<std::uint8_t>('A');
    pack[2] = static_cast<std::uint8_t>('C');
    pack[3] = static_cast<std::uint8_t>('K');
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        pack.push_back(static_cast<std::uint8_t>(
            (version >> static_cast<unsigned>(shift)) & 0xffu));
    }
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        pack.push_back(static_cast<std::uint8_t>(
            (statedCount >> static_cast<unsigned>(shift)) & 0xffu));
    }
    for (std::size_t i = 0u; i < records.size(); ++i)
    {
        pack.insert(pack.end(), records[i].begin(), records[i].end());
    }
    std::string trailer;
    if (!ols::gitcore::sha1Hex(pack.data(), pack.size(), trailer))
    {
        return false;
    }
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        pack.push_back(static_cast<std::uint8_t>(std::stoul(trailer.substr(i * 2u, 2u), nullptr, 16)));
    }
    return true;
}

// One whole non-delta record: its header, then the content as a stored deflate stream
// (packfile.h:159) — the same body shape :474-476 writes for a delta's ops.
bool handPlainRecord(std::uint8_t kind, const std::vector<std::uint8_t> &content,
                     std::vector<std::uint8_t> &out)
{
    handRecordHead(kind, content.size(), out);
    std::vector<std::uint8_t> deflated;
    if (!ols::gitcore::deflateStored(content, deflated))
    {
        return false;
    }
    out.insert(out.end(), deflated.begin(), deflated.end());
    return true;
}

// One whole delta record: its header, then the ofs distance (SINGLE byte — every distance
// in these cases is under 128 bytes, and no case here claims the multi-byte ofs form
// works, because none here exercises it) or the 20-byte base id a REF_DELTA states
// (:469-473), then the delta ops deflated.
bool handDeltaRecord(std::uint8_t kind, std::uint8_t ofsBack, const std::string &baseOidHex,
                     const std::vector<std::uint8_t> &ops, std::vector<std::uint8_t> &out)
{
    handRecordHead(kind, ops.size(), out);
    if (kind == static_cast<std::uint8_t>(RecordKind::OfsDelta))
    {
        out.push_back(ofsBack);
    }
    else
    {
        for (std::size_t i = 0u; i < 20u; ++i)
        {
            out.push_back(static_cast<std::uint8_t>(std::stoul(baseOidHex.substr(i * 2u, 2u), nullptr, 16)));
        }
    }
    std::vector<std::uint8_t> deflated;
    if (!ols::gitcore::deflateStored(ops, deflated))
    {
        return false;
    }
    out.insert(out.end(), deflated.begin(), deflated.end());
    return true;
}

// The delta ops the thin-pack case writes (:437-453): base size, target size, a copy of
// `copyLen` bytes of the base from offset 0 (opcode 0x91 — one offset byte and one size
// byte follow), an insert opcode naming insert.size() bytes, then those bytes. A case
// that wants a LYING delta passes a promise it does not keep, and the road says so.
void handDeltaOps(std::uint64_t promiseBase, std::uint64_t promiseTarget,
                  std::uint64_t copyLen, const std::vector<std::uint8_t> &insert,
                  std::vector<std::uint8_t> &ops)
{
    std::vector<std::uint8_t> one;
    ols::gitcore::encodeSizeVarint(promiseBase, one); // encodeSizeVarint clears its out
    ops.insert(ops.end(), one.begin(), one.end());
    ols::gitcore::encodeSizeVarint(promiseTarget, one);
    ops.insert(ops.end(), one.begin(), one.end());
    ops.push_back(0x91u);
    ops.push_back(0u);                              // the copy starts at base offset 0
    ops.push_back(static_cast<std::uint8_t>(copyLen));
    ops.push_back(static_cast<std::uint8_t>(insert.size())); // the insert's opcode IS its length
    ops.insert(ops.end(), insert.begin(), insert.end());
}

// The road every stand-up case drives: advertise a ref at the oid a GOOD pack would
// bring, then answer with the pack under test. The advertisement is honest on purpose —
// the refusal must come from standing the pack up, not from a want nobody holds.
bool standUpRefusalRun(const std::string &goodOid, const std::vector<std::uint8_t> &pack,
                       gcfake::FakeRepo &repo, std::vector<std::string> &moved,
                       std::string &words)
{
    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {goodOid, "refs/heads/main"}}));
    http.enqueue(200, fetchAnswerBody(goodOid, pack));
    gcfake::FakeTarget target(repo);
    const std::vector<std::string> ask{std::string("refs/heads/main")};
    return fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words);
}

} // namespace

FLEET_CASE(gitcore, gc_the_address_split_refuses_what_this_tree_cannot_open)
{
    std::string host;
    std::uint16_t port = 0u;
    std::string target;
    std::string error;

    FLEET_CHECK(splitUrl("http://repo.example.invalid/git/fleet", host, port, target, error));
    FLEET_CHECK_EQ(host, "repo.example.invalid");
    FLEET_CHECK_EQ(port, 80u);
    FLEET_CHECK_EQ(target, "/git/fleet");

    FLEET_CHECK(splitUrl("http://127.0.0.1:8443/a/b?service=git-upload-pack", host, port, target, error));
    FLEET_CHECK_EQ(port, 8443u);
    FLEET_CHECK_EQ(target, "/a/b?service=git-upload-pack");

    // No path at all still states the root target.
    FLEET_CHECK(splitUrl("http://host", host, port, target, error));
    FLEET_CHECK_EQ(target, "/");

    // TLS and any other scheme are refused with words that name them; so is an
    // address that is not absolute.
    FLEET_CHECK(!splitUrl("https://repo.example.invalid/git", host, port, target, error));
    FLEET_CHECK(!error.empty());
    FLEET_CHECK(!splitUrl("git://repo.example.invalid/git", host, port, target, error));
    FLEET_CHECK(!splitUrl("repo.example.invalid/git", host, port, target, error));
    FLEET_CHECK(!splitUrl("http://", host, port, target, error));
    FLEET_CHECK(!splitUrl("http://host:99999/", host, port, target, error));
}

FLEET_CASE(gitcore, gc_the_reply_reader_walks_every_way_a_body_ends)
{
    Reply reply;
    bool needMore = false;
    std::string error;

    // Content-Length.
    const std::string closed = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                               "Content-Length: 5\r\n\r\nhello";
    FLEET_CHECK(parseReply(closed, 1024ull, false, reply, needMore, error));
    FLEET_CHECK_EQ(reply.status, 200);
    FLEET_CHECK_EQ(reply.body, "hello");
    std::string value;
    FLEET_CHECK(reply.headers.find("content-type", value)); // names are case-insensitive
    FLEET_CHECK_EQ(value, "text/plain");

    // Short by three body bytes: read on, not refuse.
    FLEET_CHECK(!parseReply(closed.substr(0u, closed.size() - 3u), 1024ull, false, reply, needMore, error));
    FLEET_CHECK(needMore);

    // chunked, whole.
    const std::string chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                                "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    FLEET_CHECK(parseReply(chunked, 1024ull, false, reply, needMore, error));
    FLEET_CHECK_EQ(reply.body, "hello world");

    // A chunked stream whose last chunk is not there yet.
    FLEET_CHECK(!parseReply(chunked.substr(0u, chunked.size() - 7u), 1024ull, false, reply, needMore, error));
    FLEET_CHECK(needMore);

    // Close-delimited: only whole when the stream has ended.
    const std::string toClose = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nbody text";
    FLEET_CHECK(!parseReply(toClose, 1024ull, false, reply, needMore, error));
    FLEET_CHECK(needMore);
    FLEET_CHECK(parseReply(toClose, 1024ull, true, reply, needMore, error));
    FLEET_CHECK_EQ(reply.body, "body text");

    // A declared body past the cap is refused before the body is held.
    const std::string big = "HTTP/1.1 200 OK\r\nContent-Length: 5000\r\n\r\n";
    FLEET_CHECK(!parseReply(big, 100ull, false, reply, needMore, error));
    FLEET_CHECK(!needMore);

    // Not a response at all.
    FLEET_CHECK(!parseReply("garbage at all\r\n\r\n", 1024ull, true, reply, needMore, error));
    FLEET_CHECK(!needMore);
}

FLEET_CASE(gitcore, gc_the_fleet_adapter_refuses_what_its_transport_lacks)
{
    // No socket is opened by any of these: each is refused on the words.
    ols::http::FleetHttpFetch transport(1000);
    Headers headers;
    Reply reply;
    std::string error;

    // The POST ask is NOT in this case any more: the upload-pack ask has a road
    // (fleet::httpclient::post), and the case that proves the ask goes out stands
    // directly below. What remains here is what the adapter still refuses on words.

    // A GET with a body: those bytes have no road, so the ask is refused rather
    // than sent short.
    FLEET_CHECK(!transport.request("GET", "http://127.0.0.1:1/x", headers, "body", 1024ull, reply, error));
    FLEET_CHECK(error.find("body") != std::string::npos);

    // TLS: refused by the address split, with the words the recovered seam states.
    FLEET_CHECK(!transport.request("GET", "https://example.invalid/x", headers, std::string(),
                                   1024ull, reply, error));
    FLEET_CHECK(!error.empty());

    // A GET to a door that is not there: the transport's own words come back, and
    // the case still ends green — no answer is an honest answer.
    FLEET_CHECK(!transport.request("GET", "http://127.0.0.1:1/x", headers, std::string(), 1024ull,
                                   reply, error));
    FLEET_CHECK(!error.empty());
}

FLEET_CASE(gitcore, gc_upload_pack_post_ask_reaches_the_transport)
{
    // The half of a fetch that used to be refused on words here. The adapter does NOT
    // refuse it any more: the ask goes through fleet::httpclient::post, so the words
    // that come back belong to the transport, and they name a socket outcome —
    // "the transport did not answer: connect 127.0.0.1:1 ..." — because nothing listens
    // on port 1. No capability is named in them: an attempted ask that got no answer is
    // the honest answer, and the body that would have travelled is the one post() frames
    // (Content-Type moved out of the caller's headers into the frame it owns).
    ols::http::FleetHttpFetch transport(1000);
    Headers headers;
    headers.set("Content-Type", "application/x-git-upload-pack-request");
    Reply reply;
    std::string error;
    const std::string wantLine =
        "want 0000000000000000000000000000000000000000 refs/heads/x\n";
    FLEET_CHECK(!transport.request("POST", "http://127.0.0.1:1/git-upload-pack", headers,
                                   wantLine, 1024ull, reply, error));
    FLEET_CHECK(error.find("did not answer") != std::string::npos);
    FLEET_CHECK(error.find("no Content-Type") == std::string::npos);

    // The ask that names no media type is still refused, and BEFORE any socket: this
    // transport states the type of the bytes it sends, so a caller that skipped the
    // framing is a caller bug. git's own builder sets that header (fetch.cpp:75), which
    // is why this refusal reaches a hand-built ask and never the fetch road.
    Headers bare;
    FLEET_CHECK(!transport.request("POST", "http://127.0.0.1:1/git-upload-pack", bare,
                                   wantLine, 1024ull, reply, error));
    FLEET_CHECK(error.find("no Content-Type") != std::string::npos);
}

FLEET_CASE(gitcore, gc_ls_remote_reads_a_v0_advertisement)
{
    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {kOidA, "HEAD"}, {kOidA, "refs/heads/main"}, {kOidB, "refs/tags/v1"}}));

    std::vector<AdvertisedRef> refs;
    std::string words;
    FLEET_CHECK(lsRemote(http, "http://peer.example.invalid/repo", "sekrit", refs, words));
    FLEET_CHECK_EQ(refs.size(), 3u);
    FLEET_CHECK_EQ(refs[0].name, "HEAD");
    FLEET_CHECK_EQ(refs[0].oid, kOidA);
    FLEET_CHECK(!refs[0].unborn);
    FLEET_CHECK_EQ(refs[2].name, "refs/tags/v1");
    FLEET_CHECK_EQ(refs[2].oid, kOidB);

    // The one GET that went out, to the info/refs url, with the api key aboard.
    FLEET_CHECK_EQ(http.asked(), 1u);
    FLEET_CHECK_EQ(http.askAt(0).method, "GET");
    FLEET_CHECK_EQ(http.urlAt(0), "http://peer.example.invalid/repo/info/refs?service=git-upload-pack");
    FLEET_CHECK(http.sawHeader(0, "X-Api-Key", "sekrit"));
}

FLEET_CASE(gitcore, gc_ls_remote_follows_a_v2_advertisement_with_ls_refs)
{
    // The advertisement: v2, naming ls-refs and fetch.
    std::vector<std::uint8_t> advBytes;
    std::string error;
    FLEET_CHECK(ols::gitcore::v2Advertise(std::vector<std::string>{"command=ls-refs fetch\n"}, advBytes,
                                          error));

    // The ls-refs answer it is followed with.
    std::vector<ols::gitcore::LsRefsEntry> entries;
    ols::gitcore::LsRefsEntry head;
    head.name = "HEAD";
    head.isSymref = true;
    head.symrefTarget = "refs/heads/main";
    head.oid = ObjectId(std::string(kOidA));
    entries.push_back(head);
    ols::gitcore::LsRefsEntry branch;
    branch.name = "refs/heads/main";
    branch.oid = ObjectId(std::string(kOidA));
    entries.push_back(branch);
    ols::gitcore::LsRefsRequest request;
    request.symrefs = true;
    request.unborn = true;
    std::vector<std::uint8_t> answerBytes;
    FLEET_CHECK(ols::gitcore::lsRefsAnswer(entries, request, answerBytes, error));

    gcfake::FakeHttp http;
    http.enqueue(200, std::string(advBytes.begin(), advBytes.end()));
    http.enqueue(200, std::string(answerBytes.begin(), answerBytes.end()));

    std::vector<AdvertisedRef> refs;
    std::string words;
    FLEET_CHECK(lsRemote(http, "http://peer.example.invalid/repo", std::string(), refs, words));
    FLEET_CHECK_EQ(refs.size(), 2u);
    FLEET_CHECK_EQ(refs[0].name, "HEAD");
    FLEET_CHECK_EQ(refs[0].symrefTarget, "refs/heads/main");
    FLEET_CHECK_EQ(refs[1].oid, kOidA);

    // Two asks: the GET advertisement, then the POST of the ls-refs command.
    FLEET_CHECK_EQ(http.asked(), 2u);
    FLEET_CHECK_EQ(http.askAt(1).method, "POST");
    FLEET_CHECK_EQ(http.urlAt(1), "http://peer.example.invalid/repo/git-upload-pack");
    FLEET_CHECK(http.sawHeader(1, "Content-Type", "application/x-git-upload-pack-request"));
}

FLEET_CASE(gitcore, gc_a_door_that_does_not_answer_or_answers_badly)
{
    std::vector<AdvertisedRef> refs;
    std::string words;

    // The transport itself refusing.
    gcfake::FakeHttp dead;
    dead.enqueue(200, std::string(), true, "the door would not answer");
    FLEET_CHECK(!lsRemote(dead, "http://peer.invalid/r", std::string(), refs, words));
    FLEET_CHECK_EQ(words, "the door would not answer");

    // A status that is not 200.
    gcfake::FakeHttp notFound;
    notFound.enqueue(404, "no such repository");
    FLEET_CHECK(!lsRemote(notFound, "http://peer.invalid/r", std::string(), refs, words));
    FLEET_CHECK(words.find("404") != std::string::npos);

    // A body that reads as neither dialect.
    gcfake::FakeHttp junk;
    junk.enqueue(200, "this is not an advertisement");
    FLEET_CHECK(!lsRemote(junk, "http://peer.invalid/r", std::string(), refs, words));
    FLEET_CHECK(words.find("neither v2 nor v0") != std::string::npos);

    // A v2 advertisement that names no ls-refs: its refs cannot be asked.
    std::vector<std::uint8_t> adv;
    std::string error;
    FLEET_CHECK(ols::gitcore::v2Advertise(std::vector<std::string>{"agent=x\n"}, adv, error));
    gcfake::FakeHttp noLsRefs;
    noLsRefs.enqueue(200, std::string(adv.begin(), adv.end()));
    FLEET_CHECK(!lsRemote(noLsRefs, "http://peer.invalid/r", std::string(), refs, words));
    FLEET_CHECK(words.find("ls-refs") != std::string::npos);

    // An https address is refused before the transport is asked anything.
    gcfake::FakeHttp quiet;
    FLEET_CHECK(!lsRemote(quiet, "https://peer.invalid/r", std::string(), refs, words));
    FLEET_CHECK_EQ(quiet.asked(), 0u);
}

FLEET_CASE(gitcore, gc_fetch_repo_stands_the_pack_up_and_moves_the_refs)
{
    std::string helloOid;
    const std::vector<std::uint8_t> pack = buildPack(helloOid);

    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {helloOid, "refs/heads/main"}}));
    http.enqueue(200, fetchAnswerBody(helloOid, pack));

    gcfake::FakeRepo repo;
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("refs/heads/main")};
        const bool answered1 = fetchRepo(target, http, "http://peer.example.invalid/repo", ask, std::string(), moved,
                          words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(answered1);

    // The pack's objects stand in the port: the blob and the tree it came with.
    FLEET_CHECK_EQ(repo.writes(), 2u);
    FLEET_CHECK(repo.hasObject(helloOid));
    std::string kind;
    std::string content;
    FLEET_CHECK(repo.readObject(helloOid, kind, content));
    FLEET_CHECK_EQ(kind, "blob");
    FLEET_CHECK_EQ(content, std::string(kHello));
    FLEET_CHECK(repo.hasObject(ols::gitcore::sha1Hex(std::string("tree 0\0", 7u))));

    // Then the refs: one transaction, main now holds the fetched oid.
    FLEET_CHECK_EQ(moved.size(), 1u);
    FLEET_CHECK_EQ(moved[0], "refs/heads/main");
    std::string held;
    FLEET_CHECK(repo.refValue("refs/heads/main", held));
    FLEET_CHECK_EQ(held, helloOid);
    FLEET_CHECK_EQ(repo.commits(), 1u);

    // And the asks that went out: the GET, then the v0 upload-pack POST.
    FLEET_CHECK_EQ(http.asked(), 2u);
    FLEET_CHECK_EQ(http.askAt(1).method, "POST");
    FLEET_CHECK(http.askAt(1).body.find("want " + helloOid) != std::string::npos);
    FLEET_CHECK(http.askAt(1).body.find("done") != std::string::npos);
}

FLEET_CASE(gitcore, gc_a_thin_pack_borrows_the_base_it_already_holds)
{
    // The base: the hello blob, already in the port.
    std::string error;
    std::string baseRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), baseRaw, error));
    const std::string baseOid = ols::gitcore::sha1Hex(baseRaw);

    // A pack of ONE record: a REF_DELTA onto that base, its base not carried.
    std::string made = std::string(kHello) + " and more";
    std::string madeRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, made, madeRaw, error));
    const std::string madeOid = ols::gitcore::sha1Hex(madeRaw);

    std::vector<std::uint8_t> pack;
    const char tag[6] = {'P', 'A', 'C', 'K', 0, 0};
    pack.assign(tag, tag + 4);
    // PACK, then the version, then the record count — the order the header states
    // them in (packfile.h:146-150).
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        pack.push_back(static_cast<std::uint8_t>((3u << shift))); // version 3
    }
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        pack.push_back(static_cast<std::uint8_t>((1u << shift))); // one record
    }

    // The delta: copy the base's whole CONTENT, then insert the rest. A record body
    // is content, and a copy byte says which of its next three bytes are offset
    // (bits 0-2) and which are size (bits 4-6), so 0x91 here (packfile.cpp:377-392).
    const std::string baseContent = std::string(kHello);
    std::vector<std::uint8_t> ops;
    // encodeSizeVarint clears what it is handed (packfile.cpp:605-609): each varint
    // is made on its own and appended to the instructions.
    std::vector<std::uint8_t> one;
    FLEET_CHECK(ols::gitcore::encodeSizeVarint(baseContent.size(), one));
    ops.insert(ops.end(), one.begin(), one.end());
    FLEET_CHECK(ols::gitcore::encodeSizeVarint(made.size(), one));
    ops.insert(ops.end(), one.begin(), one.end());
    ops.push_back(0x91);
    ops.push_back(0u);
    ops.push_back(static_cast<std::uint8_t>(baseContent.size()));
    ops.push_back(static_cast<std::uint8_t>(made.size() - baseContent.size()));
    for (std::size_t i = baseContent.size(); i < made.size(); ++i)
    {
        ops.push_back(static_cast<std::uint8_t>(made[i]));
    }

    std::uint8_t head = static_cast<std::uint8_t>((static_cast<unsigned>(RecordKind::RefDelta) << 4) |
                                                  (ops.size() & 0x0f));
    pack.push_back(head);
    std::uint64_t rest = ops.size() >> 4;
    while (rest != 0ull)
    {
        std::uint8_t byte = static_cast<std::uint8_t>(rest & 0x7full);
        rest >>= 7;
        if (rest != 0ull)
        {
            byte |= 0x80u;
        }
        pack.push_back(byte);
    }
    const std::string baseHex = baseOid;
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        pack.push_back(static_cast<std::uint8_t>(std::stoul(baseHex.substr(i * 2u, 2u), nullptr, 16)));
    }
    std::vector<std::uint8_t> body;
    FLEET_CHECK(ols::gitcore::deflateStored(ops, body));
    pack.insert(pack.end(), body.begin(), body.end());

    std::string trailer;
    FLEET_CHECK(ols::gitcore::sha1Hex(pack.data(), pack.size(), trailer));
    for (std::size_t i = 0u; i < 20u; ++i)
    {
        pack.push_back(static_cast<std::uint8_t>(std::stoul(trailer.substr(i * 2u, 2u), nullptr, 16)));
    }

    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {madeOid, "refs/heads/main"}}));
    http.enqueue(200, fetchAnswerBody(madeOid, pack));

    gcfake::FakeRepo repo;
    repo.putObject(baseOid, "blob", std::string(kHello)); // the base it already holds
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("refs/heads/main")};
        const bool answered2 = fetchRepo(target, http, "http://peer.example.invalid/repo", ask, std::string(), moved,
                          words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(answered2);

    // The delta stood on the borrowed base and the result was written.
    FLEET_CHECK(repo.hasObject(madeOid));
    std::string kind;
    std::string content;
    FLEET_CHECK(repo.readObject(madeOid, kind, content));
    FLEET_CHECK_EQ(kind, "blob");
    FLEET_CHECK_EQ(content, made);
    FLEET_CHECK_EQ(moved.size(), 1u);
}

FLEET_CASE(gitcore, gc_an_answer_that_fails_writes_nothing_and_moves_no_ref)
{
    std::string helloOid;
    const std::vector<std::uint8_t> pack = buildPack(helloOid);

    // A fatal on channel 3: the fetch is over before a byte is stood up.
    {
        std::vector<std::uint8_t> frames;
        std::string error;
        ols::gitcore::pktWrite(std::string(1u, '\x03') + "server out of memory", frames, error);
        pktFlush(frames);
        gcfake::FakeHttp http;
        http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
            {helloOid, "refs/heads/main"}}));
        http.enqueue(200, std::string(frames.begin(), frames.end()));
        gcfake::FakeRepo repo;
        gcfake::FakeTarget target(repo);
        std::vector<std::string> moved;
        std::string words;
        const std::vector<std::string> ask{std::string("refs/heads/main")};
        FLEET_CHECK(!fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words));
        FLEET_CHECK(words.find("server out of memory") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK_EQ(repo.commits(), 0u);
        FLEET_CHECK(moved.empty());
    }

    // A pack that does not stand (the trailer torn): same answer.
    {
        std::vector<std::uint8_t> torn = pack;
        torn[torn.size() - 1u] ^= 0xffu;
        gcfake::FakeHttp http;
        http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
            {helloOid, "refs/heads/main"}}));
        http.enqueue(200, fetchAnswerBody(helloOid, torn));
        gcfake::FakeRepo repo;
        gcfake::FakeTarget target(repo);
        std::vector<std::string> moved;
        std::string words;
        const std::vector<std::string> ask{std::string("refs/heads/main")};
        FLEET_CHECK(!fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words));
        FLEET_CHECK(!words.empty());
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK_EQ(repo.commits(), 0u);
    }

    // A want the advertisement does not carry: the request is never even framed.
    {
        gcfake::FakeHttp http;
        http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
            {kOidA, "refs/heads/main"}}));
        gcfake::FakeRepo repo;
        gcfake::FakeTarget target(repo);
        std::vector<std::string> moved;
        std::string words;
        const std::vector<std::string> ask{std::string("refs/heads/unheard")};
        FLEET_CHECK(!fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words));
        FLEET_CHECK(words.find("does not carry") != std::string::npos);
        FLEET_CHECK_EQ(http.asked(), 1u);
    }

    // A fetch that names nothing is refused before the door is knocked on.
    {
        gcfake::FakeHttp http;
        gcfake::FakeRepo repo;
        gcfake::FakeTarget target(repo);
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!fetchRepo(target, http, "http://peer.invalid/r", std::vector<std::string>(),
                               std::string(), moved, words));
        FLEET_CHECK(words.find("no ref") != std::string::npos);
        FLEET_CHECK_EQ(http.asked(), 0u);
    }
}

FLEET_CASE(gitcore, gc_an_empty_answer_still_moves_the_refs)
{
    // The port already holds the want: the answer carries no packfile section,
    // and the ref still comes to the advertised value (fetch.h:100-102).
    std::string error;
    std::string helloRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, std::string(kHello), helloRaw, error));
    const std::string helloOid = ols::gitcore::sha1Hex(helloRaw);

    FetchRequest request;
    request.wants.push_back(helloOid);
    // The want is also a have: the road on the other side of this call is a target
    // that already holds the object, and it says so in its request (wire.cpp:878-886
    // answers such a request with the empty packfile section rather than a pack).
    request.haves.push_back(helloOid);
    request.done = true;
    // The server answers a want it holds; a want it does not hold is the road that
    // answers "cannot be found on the server", pinned on its own.
    MemoryObjectInfo holds{std::vector<std::string>{helloOid}};
    std::vector<std::uint8_t> answerBytes;
    FLEET_CHECK(fetchAnswer(request, holds, std::string(), answerBytes, error));

    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {helloOid, "refs/heads/main"}}));
    http.enqueue(200, std::string(answerBytes.begin(), answerBytes.end()));

    gcfake::FakeRepo repo;
    repo.putObject(helloOid, "blob", std::string(kHello));
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("refs/heads/main")};
        const bool answered3 = fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(answered3);
    FLEET_CHECK_EQ(moved.size(), 1u);
    FLEET_CHECK_EQ(repo.writes(), 0u); // nothing new stood up
    std::string held;
    FLEET_CHECK(repo.refValue("refs/heads/main", held));
    FLEET_CHECK_EQ(held, helloOid);

    // A ref that already holds exactly the advertised value is not in movedOut.
    gcfake::FakeHttp again;
    again.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {helloOid, "refs/heads/main"}}));
    again.enqueue(200, std::string(answerBytes.begin(), answerBytes.end()));
    std::vector<std::string> againMoved;
        const bool answered5 = fetchRepo(target, again, "http://peer.invalid/r", ask, std::string(), againMoved, words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(answered5);
    FLEET_CHECK_EQ(againMoved.size(), 0u);
}

FLEET_CASE(gitcore, gc_head_follows_its_branch_and_only_its_branch)
{
    std::string helloOid;
    const std::vector<std::uint8_t> pack = buildPack(helloOid);

    // A v2 advertisement whose HEAD states the branch it points through.
    std::string error;
    std::vector<std::uint8_t> advBytes;
    FLEET_CHECK(ols::gitcore::v2Advertise(std::vector<std::string>{"command=ls-refs fetch\n"}, advBytes,
                                          error));
    std::vector<ols::gitcore::LsRefsEntry> entries;
    ols::gitcore::LsRefsEntry head;
    head.name = "HEAD";
    head.isSymref = true;
    head.symrefTarget = "refs/heads/main";
    head.oid = ObjectId(std::string(helloOid));
    entries.push_back(head);
    ols::gitcore::LsRefsEntry branch;
    branch.name = "refs/heads/main";
    branch.oid = ObjectId(std::string(helloOid));
    entries.push_back(branch);
    ols::gitcore::LsRefsRequest lsRequest;
    lsRequest.symrefs = true;
    std::vector<std::uint8_t> lsBytes;
    FLEET_CHECK(ols::gitcore::lsRefsAnswer(entries, lsRequest, lsBytes, error));

    gcfake::FakeHttp http;
    http.enqueue(200, std::string(advBytes.begin(), advBytes.end()));
    http.enqueue(200, std::string(lsBytes.begin(), lsBytes.end()));
    http.enqueue(200, fetchAnswerBody(helloOid, pack));

    gcfake::FakeRepo repo;
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("HEAD")};
        const bool answered4 = fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(answered4);
    // HEAD asked, the branch fetched, and HEAD brought to it.
    FLEET_CHECK_EQ(moved.size(), 1u);
    FLEET_CHECK_EQ(moved[0], "refs/heads/main");
    FLEET_CHECK_EQ(target.headMoves(), 1u);
    FLEET_CHECK_EQ(target.head(), "refs/heads/main");

    // When HEAD cannot be set, the words say the refs moved and HEAD did not.
    gcfake::FakeHttp second;
    second.enqueue(200, std::string(advBytes.begin(), advBytes.end()));
    second.enqueue(200, std::string(lsBytes.begin(), lsBytes.end()));
    second.enqueue(200, fetchAnswerBody(helloOid, pack));
    gcfake::FakeRepo other;
    gcfake::FakeTarget stubborn(other);
    stubborn.refuseHead();
    std::vector<std::string> otherMoved;
    FLEET_CHECK(!fetchRepo(stubborn, second, "http://peer.invalid/r", ask, std::string(), otherMoved,
                           words));
    FLEET_CHECK(words.find("HEAD did not") != std::string::npos);
}

FLEET_CASE(gitcore, gc_a_pack_the_answer_cannot_have_is_refused_before_any_record)
{
    // The three header roads of standUpPack: too short to be one (fetch.cpp:640-644), no
    // PACK magic (:645-649), a version this layer does not read (:650-660). None of them
    // reaches a record, so none of them can write a byte or move a ref.
    std::string helloOid;
    buildPack(helloOid); // the oid the advertisement names; the packs below are not it
    const std::string hello = std::string(kHello);
    std::vector<std::uint8_t> helloBytes(hello.begin(), hello.end());
    std::vector<std::uint8_t> rec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob), helloBytes, rec));

    {
        // Sixteen bytes: under the twelve of header plus the twenty of trailer.
        const std::vector<std::uint8_t> stub(16u, static_cast<std::uint8_t>(0));
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, stub, repo, moved, words));
        FLEET_CHECK(words.find("too short to be one") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK_EQ(repo.commits(), 0u);
        FLEET_CHECK(moved.empty());
    }
    {
        // A whole pack in every other byte, with the magic broken: the road can only
        // complain about the first four bytes, and it says which.
        std::vector<std::uint8_t> broken;
        FLEET_CHECK(handPack(2u, 1u, std::vector<std::vector<std::uint8_t> >{rec}, broken));
        broken[0] = static_cast<std::uint8_t>('p'); // lowercase: git would never send this
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, broken, repo, moved, words));
        FLEET_CHECK(words.find("no PACK magic") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK(moved.empty());
    }
    {
        // Version 9: stated honestly wide, and refused because the answer is a number
        // this layer has no reader for — not because the bytes are corrupt.
        std::vector<std::uint8_t> nine;
        FLEET_CHECK(handPack(9u, 1u, std::vector<std::vector<std::uint8_t> >{rec}, nine));
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, nine, repo, moved, words));
        FLEET_CHECK(words.find("version 9") != std::string::npos);
        FLEET_CHECK(words.find("reads 2 and 3") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK(moved.empty());
    }
}

FLEET_CASE(gitcore, gc_a_pack_naming_more_records_than_its_bytes_carry_is_refused)
{
    // fetch.cpp:667-672. The count a pack states may not claim more records than its
    // bytes could hold at the smallest a record stands for; the refusal QUOTES the
    // number, because an operator staring at a truncated transfer needs the claim, not a
    // shrug. One real record, one hundred thousand claimed.
    std::string helloOid;
    buildPack(helloOid);
    const std::string hello = std::string(kHello);
    std::vector<std::uint8_t> rec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(hello.begin(), hello.end()), rec));
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 100000u, std::vector<std::vector<std::uint8_t> >{rec}, pack));
    gcfake::FakeRepo repo;
    std::vector<std::string> moved;
    std::string words;
    FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
    FLEET_CHECK(words.find("states 100000 records, more than its bytes can carry") != std::string::npos);
    FLEET_CHECK_EQ(repo.writes(), 0u);
    FLEET_CHECK_EQ(repo.commits(), 0u);
    FLEET_CHECK(moved.empty());
}

FLEET_CASE(gitcore, gc_bytes_no_record_claims_end_a_pack_refusal)
{
    // fetch.cpp:702-706. After walking the records it was told about, the pack must end
    // exactly where its trailer starts. A second record that the count never mentioned is
    // a pack with bytes nobody owns — the shape of a transfer that was cut and rejoined,
    // or of two answers poured into one frame. Standing it up would write the first
    // record's objects and silently drop the rest.
    std::string helloOid;
    buildPack(helloOid);
    const std::string hello = std::string(kHello);
    std::vector<std::vector<std::uint8_t> > records;
    std::vector<std::uint8_t> rec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(hello.begin(), hello.end()), rec));
    records.push_back(rec);
    records.push_back(rec); // present in the bytes, absent from the count
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 1u, records, pack));
    gcfake::FakeRepo repo;
    std::vector<std::string> moved;
    std::string words;
    FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
    FLEET_CHECK(words.find("holds bytes no record claims") != std::string::npos);
    FLEET_CHECK_EQ(repo.writes(), 0u);
    FLEET_CHECK(moved.empty());
}

FLEET_CASE(gitcore, gc_a_delta_that_lies_about_its_base_or_its_bytes_is_refused)
{
    // The four refusals of stoodCheckDelta (fetch.cpp:442-541), each on an OFS delta cut
    // against a base the SAME pack carries — so the delta really is attempted, and the
    // refusal is the delta's own lie rather than a missing base.
    std::string helloOid;
    buildPack(helloOid);
    const std::string baseContent = std::string(kHello); // 6 bytes; the lies below are about this
    std::vector<std::uint8_t> baseRec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(baseContent.begin(), baseContent.end()), baseRec));
    const std::uint8_t back = static_cast<std::uint8_t>(baseRec.size()); // base record start to here
    const std::string extra = " and more";

    struct Refusal
    {
        const char *phrase;
        std::vector<std::uint8_t> ops;
    };
    std::vector<Refusal> refusals;
    {
        // (1) The base the delta describes is not the base it was handed (:453-458).
        Refusal r{"names a base of 99 bytes", std::vector<std::uint8_t>()};
        handDeltaOps(99u, 15u, baseContent.size(),
                     std::vector<std::uint8_t>(extra.begin(), extra.end()), r.ops);
        refusals.push_back(r);
    }
    {
        // (2) The reserved opcode 0x00, which git never writes (:523-527).
        Refusal r{"carries the reserved opcode", std::vector<std::uint8_t>()};
        std::vector<std::uint8_t> v;
        ols::gitcore::encodeSizeVarint(6ull, v);
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        ols::gitcore::encodeSizeVarint(15ull, v);
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        r.ops.push_back(0x91u);
        r.ops.push_back(0u);
        r.ops.push_back(static_cast<std::uint8_t>(baseContent.size()));
        r.ops.push_back(0u); // the reserved one
        refusals.push_back(r);
    }
    {
        // (3) More bytes made than promised — the buffer a caller reserved would be
        // overrun if this were allowed to run (:528-532).
        Refusal r{"makes more bytes than it promised", std::vector<std::uint8_t>()};
        std::vector<std::uint8_t> v;
        ols::gitcore::encodeSizeVarint(6ull, v);
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        ols::gitcore::encodeSizeVarint(4ull, v); // promises four, the copy below makes six
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        r.ops.push_back(0x91u);
        r.ops.push_back(0u);
        r.ops.push_back(static_cast<std::uint8_t>(baseContent.size()));
        refusals.push_back(r);
    }
    {
        // (4) Fewer than promised: the output would be short and the object id of the
        // result would match nothing the answer claimed (:534-538).
        Refusal r{"makes fewer bytes than it promised", std::vector<std::uint8_t>()};
        std::vector<std::uint8_t> v;
        ols::gitcore::encodeSizeVarint(6ull, v);
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        ols::gitcore::encodeSizeVarint(200ull, v); // promises two hundred, makes six
        r.ops.insert(r.ops.end(), v.begin(), v.end());
        r.ops.push_back(0x91u);
        r.ops.push_back(0u);
        r.ops.push_back(static_cast<std::uint8_t>(baseContent.size()));
        refusals.push_back(r);
    }

    for (std::size_t i = 0u; i < refusals.size(); ++i)
    {
        std::vector<std::uint8_t> deltaRec;
        FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta), back,
                                    std::string(), refusals[i].ops, deltaRec));
        std::vector<std::uint8_t> pack;
        std::vector<std::vector<std::uint8_t> > records;
        records.push_back(baseRec);
        records.push_back(deltaRec);
        FLEET_CHECK(handPack(2u, 2u, records, pack));
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
        FLEET_CHECK(words.find(refusals[i].phrase) != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK_EQ(repo.commits(), 0u);
        FLEET_CHECK(moved.empty());
    }
}

FLEET_CASE(gitcore, gc_an_ofs_delta_naming_a_base_it_cannot_reach_is_refused)
{
    // The two ofs roads (fetch.cpp:779-792). An ofs delta names its base by DISTANCE
    // backwards, so it can point behind itself, or into the middle of some other record.
    // Both are refusals; and both must be refusals RATHER than reads of whatever bytes
    // happen to sit where the number lands.
    std::string helloOid;
    buildPack(helloOid);
    const std::string baseContent = std::string(kHello);
    const std::string extra = " and more";
    std::vector<std::uint8_t> baseRec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(baseContent.begin(), baseContent.end()), baseRec));
    std::vector<std::uint8_t> ops;
    handDeltaOps(baseContent.size(), baseContent.size() + extra.size(), baseContent.size(),
                 std::vector<std::uint8_t>(extra.begin(), extra.end()), ops);

    {
        // A distance larger than the record's own offset: the base would be behind the
        // start of the pack.
        std::vector<std::uint8_t> deltaRec;
        FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta), 0x7fu,
                                    std::string(), ops, deltaRec));
        std::vector<std::vector<std::uint8_t> > records;
        records.push_back(baseRec);
        records.push_back(deltaRec);
        std::vector<std::uint8_t> pack;
        FLEET_CHECK(handPack(2u, 2u, records, pack));
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
        FLEET_CHECK(words.find("names a base behind itself") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK(moved.empty());
    }
    {
        // A distance that lands inside the base record rather than at its start: the pack
        // carries no record THERE, and guessing from a near miss is how a corrupt pack
        // would be written into the store as if it were sound.
        std::vector<std::uint8_t> deltaRec;
        FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta), 3u,
                                    std::string(), ops, deltaRec));
        std::vector<std::vector<std::uint8_t> > records;
        records.push_back(baseRec);
        records.push_back(deltaRec);
        std::vector<std::uint8_t> pack;
        FLEET_CHECK(handPack(2u, 2u, records, pack));
        gcfake::FakeRepo repo;
        std::vector<std::string> moved;
        std::string words;
        FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
        FLEET_CHECK(words.find("an ofs delta names a base the pack does not carry") != std::string::npos);
        FLEET_CHECK_EQ(repo.writes(), 0u);
        FLEET_CHECK(moved.empty());
    }
}

FLEET_CASE(gitcore, gc_a_ref_delta_borrowing_a_base_nothing_holds_is_refused_by_name)
{
    // fetch.cpp:815-826. A thin pack borrows its base from the repository; when neither
    // the pack nor the port can answer for the id, the refusal is IMMEDIATE — it names
    // the oid it could not find, which is the one piece of information an operator needs
    // to fetch the missing base. This case was first written expecting the round loop's
    // exhaustion text instead; lane-01's red is what found that the loop is never
    // reached from here, and the two cases that follow pin what actually reaches it.
    std::string helloOid;
    buildPack(helloOid);
    const std::string baseContent = std::string(kHello);
    const std::string extra = " and more";
    std::vector<std::uint8_t> ops;
    handDeltaOps(baseContent.size(), baseContent.size() + extra.size(), baseContent.size(),
                 std::vector<std::uint8_t>(extra.begin(), extra.end()), ops);
    std::vector<std::uint8_t> deltaRec;
    FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::RefDelta), 0u,
                                std::string(kOidA), ops, deltaRec)); // kOidA: nowhere in sight
    std::vector<std::vector<std::uint8_t> > records;
    records.push_back(deltaRec);
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 1u, records, pack));
    gcfake::FakeRepo repo; // holds NOTHING: neither the base nor anything else
    std::vector<std::string> moved;
    std::string words;
    FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
    FLEET_CHECK(words.find("borrows the base") != std::string::npos);
    FLEET_CHECK(words.find("neither the pack nor the repository holds it") != std::string::npos);
    FLEET_CHECK(words.find(kOidA) != std::string::npos); // it says WHICH base is missing
    FLEET_CHECK(words.find("links this layer walks") == std::string::npos); // the other ending
    FLEET_CHECK_EQ(repo.writes(), 0u);
    FLEET_CHECK_EQ(repo.commits(), 0u);
    FLEET_CHECK(moved.empty());
}

FLEET_CASE(gitcore, gc_an_ofs_delta_pointing_at_itself_ends_the_rounds)
{
    // The exhaustion ending of the round loop (:876-889), and the only shape that reaches
    // it: a distance of ZERO, which makes a delta name ITSELF as its base. The walk finds
    // a record at that offset — itself — sees that it has not stood, defers (:793-796),
    // the round ends with no progress, the loop breaks, and the refusal says the base is
    // not carried. That wording is loose (the base IS in the pack, at this very offset)
    // and it is pinned here as written; what matters is that the pack is refused, nothing
    // is written, and the OTHER ending's words are provably absent.
    std::string helloOid;
    buildPack(helloOid);
    const std::string baseContent = std::string(kHello);
    const std::string extra = " and more";
    std::vector<std::uint8_t> ops;
    handDeltaOps(baseContent.size(), baseContent.size() + extra.size(), baseContent.size(),
                 std::vector<std::uint8_t>(extra.begin(), extra.end()), ops);
    std::vector<std::uint8_t> deltaRec;
    FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta), 0u,
                                std::string(), ops, deltaRec)); // zero: the base is this record
    std::vector<std::vector<std::uint8_t> > records;
    records.push_back(deltaRec);
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 1u, records, pack));
    gcfake::FakeRepo repo;
    std::vector<std::string> moved;
    std::string words;
    FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
    FLEET_CHECK(words.find("a delta in the answer's pack names a base the pack does not carry") !=
                std::string::npos);
    FLEET_CHECK(words.find("links this layer walks") == std::string::npos);
    FLEET_CHECK_EQ(repo.writes(), 0u);
    FLEET_CHECK_EQ(repo.commits(), 0u);
    FLEET_CHECK(moved.empty());
}

FLEET_CASE(gitcore, gc_the_long_chain_refusal_speaks_when_a_base_was_borrowed)
{
    // fetch.cpp:881-889's OTHER ending: "a delta chain of the answer's pack runs past the
    // 1024 links this layer walks" — the kMaxDeltaChain bound of packfile.h:105. Read the
    // branch before believing the sentence it prints: the choice is made on `borrowedABase`
    // — whether ANY base anywhere in this pack came from the repository (:829) — NOT on
    // why progress actually stopped. So the pack that reaches these words is one that
    // borrowed a base AND still had a record left unstood when the rounds gave up: here,
    // a ref delta borrowing the port's blob next to an ofs delta pointing at itself.
    //
    // Pinned as written, with both halves of the condition the ruling asked for: the words
    // AND the absence of partial state. If the diagnosis is ever made honest — naming the
    // record that never stood instead of a chain length nobody counted — this case changes
    // on purpose, and only in its strings.
    std::string helloOid;
    buildPack(helloOid);
    const std::string baseContent = std::string(kHello);
    std::string baseRaw;
    std::string error;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, baseContent, baseRaw, error));
    const std::string baseOid = ols::gitcore::sha1Hex(baseRaw);

    std::vector<std::uint8_t> ops;
    handDeltaOps(baseContent.size(), baseContent.size() + 1u, baseContent.size(),
                 std::vector<std::uint8_t>(1u, static_cast<std::uint8_t>('x')), ops);

    std::vector<std::uint8_t> borrowed;
    FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::RefDelta), 0u, baseOid, ops,
                                borrowed));
    std::vector<std::uint8_t> selfRef;
    FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta), 0u, std::string(),
                                ops, selfRef)); // never stands: its base is itself
    std::vector<std::vector<std::uint8_t> > records;
    records.push_back(borrowed);
    records.push_back(selfRef);
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 2u, records, pack));

    gcfake::FakeRepo repo;
    repo.putObject(baseOid, "blob", baseContent); // the base the FIRST record borrows
    std::vector<std::string> moved;
    std::string words;
    FLEET_CHECK(!standUpRefusalRun(helloOid, pack, repo, moved, words));
    FLEET_CHECK(words.find("runs past the 1024 links this layer walks") != std::string::npos);
    FLEET_CHECK(words.find("names a base the pack does not carry") == std::string::npos);
    // The half-stood pack reaches NOTHING: the record that borrowed its base stood in the
    // walk, and still no byte of it is in the store and no ref moved.
    FLEET_CHECK_EQ(repo.writes(), 0u);
    FLEET_CHECK_EQ(repo.commits(), 0u);
    FLEET_CHECK(moved.empty());
}

FLEET_CASE(gitcore, gc_an_ofs_chain_deeper_than_the_walk_limit_stands_anyway)
{
    // The measurement behind the two cases above, stated as a case so it cannot be lost:
    // the round bound is NOT a limit on how deep a pack's deltas may nest. An ofs base
    // always lies at a lower offset, and the walk goes in offset order (:748), so a whole
    // chain resolves inside the FIRST round — 1,026 links here, deeper than the
    // kMaxDeltaChain bound of 1024 — and the fetch succeeds. Each link copies what its
    // base holds and appends one byte, so every object in the chain is distinct and the
    // last one is the oid the advertisement named.
    //
    // What this pins, then, is that depth through OFS deltas is bounded by the object-size
    // and pack-size caps, not by the walk's round count; the 1024 in those words is about
    // something else, and the case above pins the only way it ever gets said.
    const std::string baseContent = std::string(kHello);
    std::string helloOid;
    buildPack(helloOid); // built first: it must not be the oid advertised below

    std::vector<std::vector<std::uint8_t> > records;
    std::vector<std::uint8_t> prev;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(baseContent.begin(), baseContent.end()),
                                prev));
    records.push_back(prev);
    std::string content = baseContent;
    for (int link = 0; link < 1026; ++link)
    {
        const std::uint64_t baseLen = content.size();
        std::vector<std::uint8_t> ops;
        std::vector<std::uint8_t> v;
        ols::gitcore::encodeSizeVarint(baseLen, v);
        ops.insert(ops.end(), v.begin(), v.end());
        ols::gitcore::encodeSizeVarint(baseLen + 1ull, v);
        ops.insert(ops.end(), v.begin(), v.end());
        std::uint8_t opcode = 0x81u; // copy, with one offset byte (the offset is always 0)
        opcode |= (baseLen < 0x100ull) ? 0x10u : 0x30u; // and one or two length bytes
        ops.push_back(opcode);
        ops.push_back(0u);
        ops.push_back(static_cast<std::uint8_t>(baseLen & 0xffull));
        if (baseLen >= 0x100ull)
        {
            ops.push_back(static_cast<std::uint8_t>((baseLen >> 8) & 0xffull));
        }
        ops.push_back(1u); // insert one byte: the link's own contribution
        ops.push_back(static_cast<std::uint8_t>('x'));
        std::vector<std::uint8_t> deltaRec;
        FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta),
                                    static_cast<std::uint8_t>(prev.size()), std::string(), ops,
                                    deltaRec));
        records.push_back(deltaRec);
        prev.swap(deltaRec);
        content.push_back('x');
    }
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, static_cast<std::uint32_t>(records.size()), records, pack));
    FLEET_CHECK_EQ(records.size(), 1027u); // one plain object and 1,026 links

    std::string raw;
    std::string error;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, content, raw, error));
    const std::string finalOid = ols::gitcore::sha1Hex(raw);
    FLEET_CHECK_EQ(content.size(), baseContent.size() + 1026ull);

    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {finalOid, "refs/heads/main"}}));
    http.enqueue(200, fetchAnswerBody(finalOid, pack));
    gcfake::FakeRepo repo; // empty: every object in the chain comes from the pack
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("refs/heads/main")};
    const bool stood = fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(stood);
    FLEET_CHECK_EQ(repo.writes(), 1027u);
    FLEET_CHECK(repo.hasObject(finalOid));
    std::string kind;
    std::string read;
    FLEET_CHECK(repo.readObject(finalOid, kind, read));
    FLEET_CHECK_EQ(kind, "blob");
    FLEET_CHECK_EQ(read, content); // every one of the 1,026 links ran, in order, correctly
    FLEET_CHECK_EQ(moved.size(), 1u);
    FLEET_CHECK_EQ(moved[0], "refs/heads/main");
}

FLEET_CASE(gitcore, gc_an_ofs_delta_stands_on_the_base_the_pack_brought)
{
    // The positive ofs road (:779-800), end to end through fetchRepo. The base is NOT
    // borrowed from the port — it is the record ahead of the delta in the same pack —
    // which is the shape git's own pack files most often arrive in. Until now this file
    // had only ever stood up a REF_DELTA (:406+), so the ofs resolution, the kind it
    // inherits from its base (:867-871) and the write of BOTH objects had never run.
    const std::string baseContent = std::string(kHello);
    const std::string made = baseContent + " and more";
    std::string error;
    std::string baseRaw;
    std::string madeRaw;
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, baseContent, baseRaw, error));
    FLEET_CHECK(ols::gitcore::objectBytes(ObjectKind::Blob, made, madeRaw, error));
    const std::string madeOid = ols::gitcore::sha1Hex(madeRaw);
    const std::string baseOid = ols::gitcore::sha1Hex(baseRaw);

    std::vector<std::uint8_t> baseRec;
    FLEET_CHECK(handPlainRecord(static_cast<std::uint8_t>(RecordKind::Blob),
                                std::vector<std::uint8_t>(baseContent.begin(), baseContent.end()), baseRec));
    const std::string extra = made.substr(baseContent.size());
    std::vector<std::uint8_t> ops;
    handDeltaOps(baseContent.size(), made.size(), baseContent.size(),
                 std::vector<std::uint8_t>(extra.begin(), extra.end()), ops);
    std::vector<std::uint8_t> deltaRec;
    FLEET_CHECK(handDeltaRecord(static_cast<std::uint8_t>(RecordKind::OfsDelta),
                                static_cast<std::uint8_t>(baseRec.size()), std::string(), ops, deltaRec));
    std::vector<std::vector<std::uint8_t> > records;
    records.push_back(baseRec);
    records.push_back(deltaRec);
    std::vector<std::uint8_t> pack;
    FLEET_CHECK(handPack(2u, 2u, records, pack));

    gcfake::FakeHttp http;
    http.enqueue(200, v0Advertisement(std::vector<std::pair<std::string, std::string> >{
        {madeOid, "refs/heads/main"}}));
    http.enqueue(200, fetchAnswerBody(madeOid, pack));
    gcfake::FakeRepo repo; // empty on purpose: the base arrives IN the pack
    gcfake::FakeTarget target(repo);
    std::vector<std::string> moved;
    std::string words;
    const std::vector<std::string> ask{std::string("refs/heads/main")};
    const bool stood = fetchRepo(target, http, "http://peer.invalid/r", ask, std::string(), moved, words);
    FLEET_CHECK_EQ(words, std::string()); // a road that fetched says nothing
    FLEET_CHECK(stood);

    // Two objects stand: the base, and the object the delta makes on it. And the delta
    // came out a BLOB because its base was one — an ofs delta carries no kind of its own.
    FLEET_CHECK_EQ(repo.writes(), 2u);
    FLEET_CHECK(repo.hasObject(baseOid));
    FLEET_CHECK(repo.hasObject(madeOid));
    std::string kind;
    std::string content;
    FLEET_CHECK(repo.readObject(madeOid, kind, content));
    FLEET_CHECK_EQ(kind, "blob");
    FLEET_CHECK_EQ(content, made);
    FLEET_CHECK_EQ(moved.size(), 1u);
    FLEET_CHECK_EQ(moved[0], "refs/heads/main");
    std::string held;
    FLEET_CHECK(repo.refValue("refs/heads/main", held));
    FLEET_CHECK_EQ(held, madeOid);
}
