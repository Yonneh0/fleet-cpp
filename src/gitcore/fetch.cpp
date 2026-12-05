// src/gitcore/fetch.cpp — the ground fetch.h stands on.
//
// The definitions stand external and the file is named as a source beside the
// other units of this shape (receive.cpp:1-17, fetch_wire.cpp:1-9); nothing
// here is inline and no door unity-includes it. Only the headers of the wire
// unit are named here: its definitions are inline and land once, in the
// object that carries the ground — test_wire.cpp and the doors — and the
// calls below reach them from that object the same way receive.cpp's
// framing calls do. Naming wire.cpp here would land its anonymous namespace
// a second time into this object, which is exactly what that unit's own top
// comment forbids (wire.cpp:14-23).
//
// PORT (P16-C) — fetch.cpp arrived RECOVERED-PARTIAL: 543 of 1147 lines (0.4734
// coverage) in two hole runs, 121-129 and 250-844 (the archaeology excluded it at
// the 0.50 bar; see notes.md for the scanner paths searched and the numbers). The
// recovered text stands here verbatim where it exists. Each gap is authored in
// this port, carries a PORT-IMPL marker at its head, and is listed in PORT-GAP:
// the tail of advertises(), and the whole pack stand-up (the record head, the
// delta check and run, and standUpPack) — which is the one call fetchRepo makes
// below that the recovery did not carry.
// The include of the seam moved: upstream named "HttpFetch.h" at file scope; this
// port keeps the seam in this subdir and names it "gitcore/httpfetch.h".
#include "fetch.h"
#include "gitcore/fetch_wire.h"
#include "gitcore/objects.h"
#include "gitcore/packfile.h"
#include "gitcore/wire.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ols
{
    namespace gitcore
    {

        namespace
        {

            // The service address the advertisement and the commands share, the
            // way the smart-HTTP doors stand them (OpenLocalServices.cpp:3672,
            // OpenLocalServices.cpp:3762).
            std::string advertisementUrl(const std::string &url)
            {
                return url + "/info/refs?service=git-upload-pack";
            }
            std::string serviceUrl(const std::string &url)
            {
                return url + "/git-upload-pack";
            }

            // PORT-DEV: recovered verbatim. No caller of it stands in any recovered
            // region of this file, and the gap authored in this port does not ask it;
            // the attribute keeps the recovered text whole and -Wall quiet rather than
            // deleting a helper the upstream unit carried.
            [[maybe_unused]] bool hasPrefix(const std::string &text, const std::string &prefix)
            {
                return text.size() >= prefix.size() &&
                       text.compare(0u, prefix.size(), prefix) == 0;
            }

            // The request headers every ask carries: the two git names, and the
            // key when the caller holds one — the PeerService.cpp:241 shape, the
            // same header one open-local-services answers.
            ols::http::Headers askHeaders(const std::string &apiKey, bool forCommand, bool v2)
            {
                ols::http::Headers headers;
                if (forCommand)
                {
                    headers.set("Content-Type", "application/x-git-upload-pack-request");
                    headers.set("Accept", "application/x-git-upload-pack-result");
                    if (v2)
                    {
                        headers.set("Git-Protocol", "version=2");
                    }
                }
                else
                {
                    headers.set("Accept", "application/x-git-upload-pack-advertisement");
                }
                if (!apiKey.empty())
                {
                    headers.set("X-Api-Key", apiKey);
                }
                return headers;
            }

            std::vector<std::uint8_t> bytesOf(const std::string &text)
            {
                std::vector<std::uint8_t> bytes;
                bytes.reserve(text.size());
                for (char c : text)
                {
                    bytes.push_back(static_cast<std::uint8_t>(c));
                }
                return bytes;
            }

            bool statusStands(int status, std::string &error)
            {
                if (status == 200)
                {
                    return true;
                }
                error = "the door answered with status " + std::to_string(status);
                return false;
            }

            // Whether one capability line of a v2 advertisement offers the named
            // command: the "command=" line's value is a space-separated list.
            bool advertises(const std::vector<V2Capability> &caps, const std::string &command)
            {
                for (const V2Capability &cap : caps)
                {
                    if (cap.key != "command")
                    {
                        continue;
                    }
                    std::size_t at = 0u;
                    while (at < cap.value.size())
                    {
                        while (at < cap.value.size() && cap.value[at] == ' ')
                        {
                            ++at;
                        }
                        const std::size_t start = at;
                        while (at < cap.value.size() && cap.value[at] != ' ')
                        {
                            ++at;
                        }
            // PORT-IMPL: the last nine lines of the loop above, the gap the recovery
            // left at fetch.cpp:121-129. The token that just ended runs from `start`;
            // it is the command when it is exactly as wide and exactly the same words.
                        const std::size_t length = at - start;
                        if (length == command.size() &&
                            cap.value.compare(start, length, command) == 0)
                        {
                            return true;
                        }
                    }
                }
                return false;
            }
            // The advertisement of one url, read on either dialect. A v2 answer
            // is followed by one ls-refs command so its refs — with the unborn
            // line and the symref target — come back whole; a v0 advertisement
            // carries its refs itself.
            bool fetchAdvertisement(ols::http::HttpFetch &http, const std::string &url,
                                    const std::string &apiKey, bool wantFetch,
                                    bool &v2Out, std::vector<AdvertisedRef> &refsOut,
                                    std::string &error)
            {
                ols::http::Reply reply;
                if (!ols::http::get(http, advertisementUrl(url), askHeaders(apiKey, false, false),
                                    kMaxFetchAnswerBytes, reply, error))
                {
                    return false;
                }
                if (!statusStands(reply.status, error))
                {
                    return false;
                }
                const std::vector<std::uint8_t> bytes = bytesOf(reply.body);

                std::vector<V2Capability> caps;
                std::string v2Error;
                if (fetchReadV2Advertisement(bytes.data(), bytes.size(), caps, v2Error))
                {
                    v2Out = true;
                    if (!advertises(caps, "ls-refs"))
                    {
                        error = "the v2 advertisement names no ls-refs command, so its refs cannot be asked";
                        return false;
                    }
                    if (wantFetch && !advertises(caps, "fetch"))
                    {
                        error = "the v2 advertisement names no fetch command";
                        return false;
                    }
                    std::vector<std::uint8_t> request;
                    std::string built;
                    if (!v2BuildRequest("ls-refs", std::vector<std::string>{"peel\n", "symrefs\n", "unborn\n"},
                                        std::vector<std::string>(), request, built))
                    {
                        error = "the ls-refs command could not be framed: " + built;
                        return false;
                    }
                    ols::http::Reply answer;
                    const std::string body(request.begin(), request.end());
                    if (!ols::http::post(http, serviceUrl(url), askHeaders(apiKey, true, true), body,
                                         kMaxFetchAnswerBytes, answer, error))
                    {
                        return false;
                    }
                    if (!statusStands(answer.status, error))
                    {
                        return false;
                    }
                    const std::vector<std::uint8_t> answerBytes = bytesOf(answer.body);
                    std::vector<LsRefsEntry> entries;
                    std::string readError;
                    if (!fetchReadLsRefsAnswer(answerBytes.data(), answerBytes.size(), entries, readError))
                    {
                        error = "the ls-refs answer does not read: " + readError;
                        return false;
                    }
                    refsOut.clear();
                    for (const LsRefsEntry &entry : entries)
                    {
                        AdvertisedRef ref;
                        ref.name = entry.name;
                        ref.oid = entry.oid.hex;
                        ref.unborn = entry.oid.is_null();
                        ref.symrefTarget = entry.symrefTarget;
                        refsOut.push_back(ref);
                    }
                    return true;
                }

                v2Out = false;
                V0Advertisement advertisement;
                std::string readError;
                if (!fetchReadV0Advertisement(bytes.data(), bytes.size(), advertisement, readError))
                {
                    error = "the advertisement reads neither v2 nor v0: " + readError;
                    return false;
                }
                refsOut.clear();
                for (const V0RefEntry &entry : advertisement.entries)
                {
                    AdvertisedRef ref;
                    ref.name = entry.name;
                    ref.oid = entry.oid.hex;
                    ref.unborn = entry.unborn;
                    refsOut.push_back(ref);
                }
                return true;
            }

            // ---------------------------------------------------- the pack, stood up
            //
            // indexBarePack of the receive door (receive.cpp:581) stands inside that
            // unit's anonymous namespace, so it is not this file's to call; what it
            // calls the same objects do — the record head, the deflated body through
            // the object layer's span reader, the delta rounds, and the resolution
            // through the repository for a thin pack's borrowed base — stand here in
            // that unit's shape, mirrored from receive.cpp:189-856. The end is this
            // road's own: every resolved object goes through the port's writeLoose
            // with its bytes re-hashed, the pattern receive.cpp:1642-1655 keeps.

            struct StoodRecord
            {
                std::size_t offset = 0u;
                std::size_t dataEnd = 0u;
                RecordKind kind = RecordKind::Blob;
                std::vector<std::uint8_t> body;
                std::uint64_t back = 0ull;
                std::string baseOid;
            };

            // The least a record can stand for — the receive unit's number for the
            // same bound (receive.cpp:63).
            constexpr std::size_t kMinStoodRecordBytes = 8u;
            // PORT-IMPL: ---- the record head, the delta, and the stand-up. ----
            //
            // This region is the gap the recovery left (fetch.cpp:250-844 of the
            // recovered numbering, coverage 0.4734). Every body below is this
            // port's own and each one is listed in PORT-GAP. The algorithms are
            // not invented from nothing: the size varint and the ofs offset follow
            // receive.cpp:168-207, the record head follows receive.cpp:212-256,
            // and the delta check and run follow packfile.cpp:286-406 — all three
            // recovered complete — set down again here because those units keep
            // theirs inside their own anonymous namespaces, which is the shape the
            // recovered top comment of this file already describes (fetch.cpp:226-235).
            // What is this road's own is the span reader below and the port write
            // at the end.

            // The two varints a record header is made of.
            bool stoodReadSize(const std::vector<std::uint8_t> &bytes, std::size_t &pos,
                               std::uint64_t &value)
            {
                value = 0ull;
                int shift = 0;
                for (;;)
                {
                    if (pos >= bytes.size())
                    {
                        return false;
                    }
                    const std::uint8_t b = bytes[pos++];
                    value |= static_cast<std::uint64_t>(b & 0x7fu) << static_cast<unsigned>(shift);
                    if ((b & 0x80u) == 0u)
                    {
                        return true;
                    }
                    shift += 7;
                    if (shift > 63)
                    {
                        return false;
                    }
                }
            }

            bool stoodReadOfsOffset(const std::vector<std::uint8_t> &bytes, std::size_t &pos,
                                    std::uint64_t &value)
            {
                if (pos >= bytes.size())
                {
                    return false;
                }
                std::uint8_t b = bytes[pos++];
                value = b & 0x7fu;
                for (int count = 1;; ++count)
                {
                    if ((b & 0x80u) == 0u)
                    {
                        return true;
                    }
                    if (pos >= bytes.size() || count >= 10)
                    {
                        return false;
                    }
                    b = bytes[pos++];
                    value = ((value + 1ull) << 7) | (b & 0x7fu);
                }
            }

            // One record header at pos, leaving pos at the deflated body. The size the
            // header states comes back separately: StoodRecord keeps no size field, and
            // the number is only ever asked of the reader below.
            bool stoodRecordHead(const std::vector<std::uint8_t> &pack, std::size_t &pos,
                                 StoodRecord &rec, std::uint64_t &declared, std::string &error)
            {
                if (pos >= pack.size())
                {
                    error = "the pack ends where a record header was asked for";
                    return false;
                }
                const std::uint8_t first = pack[pos++];
                const std::uint8_t code = (first >> 4u) & 7u;
                if (code == 0u || code == 5u)
                {
                    error = "a pack record states a kind this layer does not read";
                    return false;
                }
                rec.kind = static_cast<RecordKind>(code);
                declared = first & 0x0fu;
                int shift = 4;
                std::uint8_t b = first;
                while ((b & 0x80u) != 0u)
                {
                    if (pos >= pack.size())
                    {
                        error = "a pack record's size runs off the end of the pack";
                        return false;
                    }
                    b = pack[pos++];
                    declared |= static_cast<std::uint64_t>(b & 0x7fu) << static_cast<unsigned>(shift);
                    shift += 7;
                    if (shift > 63)
                    {
                        error = "a pack record's size is wider than any object";
                        return false;
                    }
                }
                rec.back = 0ull;
                rec.baseOid.clear();
                if (rec.kind == RecordKind::OfsDelta)
                {
                    if (!stoodReadOfsOffset(pack, pos, rec.back))
                    {
                        error = "an ofs delta states no offset the pack can hold";
                        return false;
                    }
                }
                else if (rec.kind == RecordKind::RefDelta)
                {
                    if (pos + 20u > pack.size())
                    {
                        error = "a ref delta states no base id whole";
                        return false;
                    }
                    for (int i = 0; i < 20; ++i)
                    {
                        const std::uint8_t raw = pack[pos++];
                        rec.baseOid.push_back("0123456789abcdef"[raw >> 4u]);
                        rec.baseOid.push_back("0123456789abcdef"[raw & 0x0fu]);
                    }
                }
                return true;
            }

            // PORT-IMPL: The body of one record, and where that record ends. The pack
            // of a fetch answer comes with no index, so the walk cannot be told where a
            // record stops the way Packfile::open is; the stream says it. inflateZlibSpan
            // decodes to the final block, finds the adler32 the stream itself states, and
            // answers the first byte past it — so the walk steps by the record's own
            // length and the bytes behind it are never read as part of it (objects.h:183-192).
            bool stoodInflateBody(const std::vector<std::uint8_t> &pack, std::size_t dataStart,
                                  std::uint64_t declared, std::vector<std::uint8_t> &body,
                                  std::size_t &consumed, std::string &error)
            {
                if (dataStart >= pack.size())
                {
                    error = "a pack record states a body the pack does not carry";
                    return false;
                }
                if (declared > static_cast<std::uint64_t>(kMaxObjectBytes))
                {
                    error = "a pack record states " + std::to_string(declared) +
                            " bytes, past the largest object this layer stands up";
                    return false;
                }
                const std::string stream(reinterpret_cast<const char *>(pack.data()) + dataStart,
                                         pack.size() - dataStart);
                std::string text;
                if (!inflateZlibSpan(stream, static_cast<std::size_t>(declared), text, consumed,
                                     error))
                {
                    error = "a pack record's body does not inflate: " + error;
                    return false;
                }
                if (text.size() != static_cast<std::size_t>(declared))
                {
                    error = "a pack record inflates to " + std::to_string(text.size()) +
                            " bytes where its header states " + std::to_string(declared);
                    return false;
                }
                body.assign(text.begin(), text.end());
                return true;
            }

            // PORT-IMPL: A delta's own arithmetic, weighed before any of it is run —
            // the bound check of packfile.cpp:286-358. One copy opcode moves up to
            // 64 KiB for a handful of bytes, so the promise is refused here, where it
            // is still only a number.
            bool stoodCheckDelta(const std::vector<std::uint8_t> &delta, std::size_t baseSize,
                                 std::uint64_t &targetLen, std::string &error)
            {
                std::size_t pos = 0u;
                std::uint64_t baseDecl = 0ull;
                std::uint64_t target = 0ull;
                if (!stoodReadSize(delta, pos, baseDecl) || !stoodReadSize(delta, pos, target))
                {
                    error = "a delta states no sizes";
                    return false;
                }
                if (baseDecl != static_cast<std::uint64_t>(baseSize))
                {
                    error = "a delta names a base of " + std::to_string(baseDecl) +
                            " bytes and is handed one of " + std::to_string(baseSize);
                    return false;
                }
                if (target > static_cast<std::uint64_t>(kMaxObjectBytes))
                {
                    error = "a delta promises " + std::to_string(target) +
                            " bytes, past the largest object this layer stands up";
                    return false;
                }
                std::uint64_t total = 0ull;
                while (pos < delta.size())
                {
                    const std::uint8_t op = delta[pos++];
                    if ((op & 0x80u) != 0u)
                    {
                        std::uint64_t off = 0ull;
                        std::uint64_t len = 0ull;
                        for (int i = 0; i < 4; ++i)
                        {
                            if ((op & (1u << static_cast<unsigned>(i))) != 0u)
                            {
                                if (pos >= delta.size())
                                {
                                    error = "a delta's copy runs off its own bytes";
                                    return false;
                                }
                                off |= static_cast<std::uint64_t>(delta[pos])
                                       << static_cast<unsigned>(i * 8);
                                ++pos;
                            }
                        }
                        for (int i = 0; i < 3; ++i)
                        {
                            if ((op & (0x10u << static_cast<unsigned>(i))) != 0u)
                            {
                                if (pos >= delta.size())
                                {
                                    error = "a delta's copy runs off its own bytes";
                                    return false;
                                }
                                len |= static_cast<std::uint64_t>(delta[pos])
                                       << static_cast<unsigned>(i * 8);
                                ++pos;
                            }
                        }
                        if (len == 0ull)
                        {
                            len = 0x10000ull; // git's own exception: zero means 64 KiB
                        }
                        if (off > baseSize || len > baseSize - off)
                        {
                            error = "a delta copies bytes its base does not hold";
                            return false;
                        }
                        total += len;
                    }
                    else if (op != 0u)
                    {
                        const std::uint64_t n = op & 0x7fu;
                        total += n;
                        if (pos + n > delta.size())
                        {
                            error = "a delta inserts bytes it does not carry";
                            return false;
                        }
                        pos += static_cast<std::size_t>(n);
                    }
                    else
                    {
                        error = "a delta carries the reserved opcode";
                        return false;
                    }
                    if (total > target)
                    {
                        error = "a delta makes more bytes than it promised";
                        return false;
                    }
                }
                if (total != target)
                {
                    error = "a delta makes fewer bytes than it promised";
                    return false;
                }
                targetLen = target;
                return true;
            }

            // PORT-IMPL: The delta with its bounds proven above — packfile.cpp:362-406.
            bool stoodRunDelta(const std::vector<std::uint8_t> &base,
                               const std::vector<std::uint8_t> &delta, std::uint64_t targetLen,
                               std::vector<std::uint8_t> &out)
            {
                std::size_t pos = 0u;
                std::uint64_t skip = 0ull;
                if (!stoodReadSize(delta, pos, skip))
                {
                    return false;
                }
                if (!stoodReadSize(delta, pos, skip))
                {
                    return false;
                }
                out.clear();
                out.reserve(static_cast<std::size_t>(targetLen));
                while (pos < delta.size())
                {
                    const std::uint8_t op = delta[pos++];
                    if ((op & 0x80u) != 0u)
                    {
                        std::uint64_t off = 0ull;
                        std::uint64_t len = 0ull;
                        for (int i = 0; i < 4; ++i)
                        {
                            if ((op & (1u << static_cast<unsigned>(i))) != 0u)
                            {
                                off |= static_cast<std::uint64_t>(delta[pos])
                                       << static_cast<unsigned>(i * 8);
                                ++pos;
                            }
                        }
                        for (int i = 0; i < 3; ++i)
                        {
                            if ((op & (0x10u << static_cast<unsigned>(i))) != 0u)
                            {
                                len |= static_cast<std::uint64_t>(delta[pos])
                                       << static_cast<unsigned>(i * 8);
                                ++pos;
                            }
                        }
                        if (len == 0ull)
                        {
                            len = 0x10000ull;
                        }
                        out.insert(out.end(), base.begin() + static_cast<std::ptrdiff_t>(off),
                                   base.begin() + static_cast<std::ptrdiff_t>(off + len));
                    }
                    else if (op != 0u)
                    {
                        const std::size_t n = static_cast<std::size_t>(op & 0x7fu);
                        out.insert(out.end(), delta.begin() + static_cast<std::ptrdiff_t>(pos),
                                   delta.begin() + static_cast<std::ptrdiff_t>(pos + n));
                        pos += n;
                    }
                    else
                    {
                        return false;
                    }
                }
                return out.size() == static_cast<std::size_t>(targetLen);
            }

            // The kind word a record's object carries, or false for a delta record.
            bool stoodObjectKind(RecordKind kind, ObjectKind &out, std::string &error)
            {
                switch (kind)
                {
                case RecordKind::Commit:
                    out = ObjectKind::Commit;
                    return true;
                case RecordKind::Tree:
                    out = ObjectKind::Tree;
                    return true;
                case RecordKind::Blob:
                    out = ObjectKind::Blob;
                    return true;
                case RecordKind::Tag:
                    out = ObjectKind::Tag;
                    return true;
                default:
                    error = "a record of a delta kind carries no object type of its own";
                    return false;
                }
            }

            // PORT-IMPL: The pack the answer carried, stood up and written whole — every
            // resolved object through the port's writeLoose, its id re-hashed here and
            // compared, the pattern receive.cpp keeps when it writes what it indexed.
            // Nothing is written when the pack does not stand: the records are resolved
            // first, in rounds bounded by the chain this layer walks, and only a pack
            // whose every record came through reaches the write loop.
            bool standUpPack(RepoAccess &port, const std::vector<std::uint8_t> &pack,
                             std::vector<std::string> &writtenOut, std::string &error)
            {
                writtenOut.clear();
                if (pack.size() < 12u + 20u)
                {
                    error = "the answer's pack is too short to be one";
                    return false;
                }
                if (pack[0] != 'P' || pack[1] != 'A' || pack[2] != 'C' || pack[3] != 'K')
                {
                    error = "the answer's pack carries no PACK magic";
                    return false;
                }
                const std::uint32_t version =
                    (static_cast<std::uint32_t>(pack[4]) << 24) |
                    (static_cast<std::uint32_t>(pack[5]) << 16) |
                    (static_cast<std::uint32_t>(pack[6]) << 8) |
                    static_cast<std::uint32_t>(pack[7]);
                if (version != 2u && version != 3u)
                {
                    error = "the answer's pack is version " + std::to_string(version) +
                            ", and this layer reads 2 and 3";
                    return false;
                }
                const std::uint64_t count =
                    (static_cast<std::uint64_t>(pack[8]) << 24) |
                    (static_cast<std::uint64_t>(pack[9]) << 16) |
                    (static_cast<std::uint64_t>(pack[10]) << 8) |
                    static_cast<std::uint64_t>(pack[11]);
                // The least a record stands for bounds what the stated count may claim.
                if (count > (pack.size() - 12u - 20u) / kMinStoodRecordBytes)
                {
                    error = "the answer's pack states " + std::to_string(count) +
                            " records, more than its bytes can carry";
                    return false;
                }

                std::vector<StoodRecord> records;
                records.reserve(static_cast<std::size_t>(count));
                std::map<std::size_t, std::size_t> offsetToIndex;
                std::size_t pos = 12u;
                for (std::uint64_t i = 0ull; i < count; ++i)
                {
                    StoodRecord rec;
                    rec.offset = pos;
                    std::uint64_t declared = 0ull;
                    if (!stoodRecordHead(pack, pos, rec, declared, error))
                    {
                        return false;
                    }
                    if (pos + kMinStoodRecordBytes > pack.size())
                    {
                        error = "the pack ends inside one of its records";
                        return false;
                    }
                    std::size_t consumed = 0u;
                    if (!stoodInflateBody(pack, pos, declared, rec.body, consumed, error))
                    {
                        return false;
                    }
                    rec.dataEnd = pos + consumed;
                    pos = rec.dataEnd;
                    offsetToIndex[rec.offset] = static_cast<std::size_t>(records.size());
                    records.push_back(std::move(rec));
                }
                if (pos + 20u != pack.size())
                {
                    error = "the answer's pack holds bytes no record claims";
                    return false;
                }
                {
                    // The trailer: the sha1 of everything before it, as git writes it.
                    const std::string head(reinterpret_cast<const char *>(pack.data()), pos);
                    const std::string hashed = sha1Hex(head);
                    if (hashed.size() != 20u * 2u)
                    {
                        error = "the pack trailer cannot be checked";
                        return false;
                    }
                    for (std::size_t i = 0u; i < 20u; ++i)
                    {
                        const std::uint8_t want = static_cast<std::uint8_t>(
                            (hashed[i * 2u] >= 'a' ? hashed[i * 2u] - 'a' + 10 : hashed[i * 2u] - '0') *
                                16 +
                            (hashed[i * 2u + 1u] >= 'a' ? hashed[i * 2u + 1u] - 'a' + 10
                                                        : hashed[i * 2u + 1u] - '0'));
                        if (pack[pos + i] != want)
                        {
                            error = "the answer's pack does not hash to its own trailer";
                            return false;
                        }
                    }
                }

                // The content of each record once its deltas are run, and the walk that
                // gets there: rounds, each one resolving what its bases allow, bounded by
                // the chain length this layer walks.
                std::vector<std::vector<std::uint8_t> > content(records.size());
                std::vector<char> stood(records.size(), 0);
                // PORT-DEV: the kind of each record's object, carried from the record
                // that states it down the delta chain. A delta record names no kind of
                // its own, so the kind of what it makes is the kind of its base - and a
                // borrowed base states its kind as the word the port read it back as.
                std::vector<ObjectKind> kindOf(records.size(), ObjectKind::Blob);
                std::vector<char> kindStood(records.size(), 0);
                std::map<std::string, std::size_t> oidToIndex;
                std::size_t remaining = records.size();
                bool borrowedABase = false;
                for (std::size_t round = 0u; remaining != 0u && round < kMaxDeltaChain + 2u; ++round)
                {
                    bool progressed = false;
                    for (std::size_t i = 0u; i < records.size(); ++i)
                    {
                        if (stood[i] != 0)
                        {
                            continue;
                        }
                        const StoodRecord &rec = records[i];
                        if (rec.kind != RecordKind::OfsDelta && rec.kind != RecordKind::RefDelta)
                        {
                            content[i] = rec.body;
                            stood[i] = 1;
                            --remaining;
                            progressed = true;
                            std::string why;
                            if (stoodObjectKind(rec.kind, kindOf[i], why))
                            {
                                kindStood[i] = 1;
                                std::string raw;
                                std::string words;
                                if (objectBytes(kindOf[i],
                                                std::string(content[i].begin(), content[i].end()), raw, words))
                                {
                                    oidToIndex[detail::lower_hex(sha1Hex(raw))] = i;
                                }
                            }
                            continue;
                        }
                        const std::vector<std::uint8_t> *base = nullptr;
                        std::size_t baseAt = 0u;
                        bool baseAtKnown = false;
                        std::vector<std::uint8_t> held;
                        if (rec.kind == RecordKind::OfsDelta)
                        {
                            if (rec.back > rec.offset)
                            {
                                error = "an ofs delta names a base behind itself";
                                return false;
                            }
                            const std::map<std::size_t, std::size_t>::const_iterator at =
                                offsetToIndex.find(rec.offset - static_cast<std::size_t>(rec.back));
                            if (at == offsetToIndex.end())
                            {
                                error = "an ofs delta names a base the pack does not carry";
                                return false;
                            }
                            if (stood[at->second] == 0)
                            {
                                continue; // the base stands in a later round
                            }
                            base = &content[at->second];
                            baseAt = at->second;
                            baseAtKnown = true;
                        }
                        else
                        {
                            const std::map<std::string, std::size_t>::const_iterator inPack =
                                oidToIndex.find(rec.baseOid);
                            if (inPack != oidToIndex.end())
                            {
                                if (stood[inPack->second] == 0)
                                {
                                    continue;
                                }
                                base = &content[inPack->second];
                                baseAt = inPack->second;
                                baseAtKnown = true;
                            }
                            else
                            {
                                // A thin pack borrows its base from the repository. The port
                                // answers for the id, and the kind word comes back as text.
                                std::string kindWord;
                                std::string contentText;
                                if (!port.readObject(rec.baseOid, kindWord, contentText))
                                {
                                    error = "the answer's pack borrows the base " + rec.baseOid +
                                            " and neither the pack nor the repository holds it";
                                    return false;
                                }
                                held.assign(contentText.begin(), contentText.end());
                                base = &held;
                                borrowedABase = true;
                                if (kindWord == "tree")
                                {
                                    kindOf[i] = ObjectKind::Tree;
                                }
                                else if (kindWord == "commit")
                                {
                                    kindOf[i] = ObjectKind::Commit;
                                }
                                else if (kindWord == "tag")
                                {
                                    kindOf[i] = ObjectKind::Tag;
                                }
                                else if (kindWord == "blob")
                                {
                                    kindOf[i] = ObjectKind::Blob;
                                }
                                else
                                {
                                    error = "the borrowed base " + rec.baseOid + " stands as " + kindWord +
                                            ", which names no object kind";
                                    return false;
                                }
                                kindStood[i] = 1;
                            }
                        }
                        std::uint64_t targetLen = 0ull;
                        if (!stoodCheckDelta(rec.body, base->size(), targetLen, error))
                        {
                            return false;
                        }
                        std::vector<std::uint8_t> made;
                        if (!stoodRunDelta(*base, rec.body, targetLen, made))
                        {
                            error = "a delta of the answer's pack does not run";
                            return false;
                        }
                        content[i].swap(made);
                        if (baseAtKnown)
                        {
                            kindOf[i] = kindOf[baseAt];
                            kindStood[i] = kindStood[baseAt];
                        }
                        stood[i] = 1;
                        --remaining;
                        progressed = true;
                    }
                    if (!progressed)
                    {
                        break;
                    }
                }
                if (remaining != 0u)
                {
                    error = borrowedABase
                                ? std::string("a delta chain of the answer's pack runs past the ") +
                                      std::to_string(kMaxDeltaChain) + " links this layer walks"
                                : std::string("a delta in the answer's pack names a base the pack "
                                              "does not carry");
                    return false;
                }

                // Every object written, its id re-hashed against the id the bytes make.
                for (std::size_t i = 0u; i < records.size(); ++i)
                {
                    if (kindStood[i] == 0)
                    {
                        error = "an object of the answer's pack stands with no kind of its own";
                        return false;
                    }
                    const ObjectKind kind = kindOf[i];
                    const std::string text(content[i].begin(), content[i].end());
                    std::string raw;
                    if (!objectBytes(kind, text, raw, error))
                    {
                        return false;
                    }
                    const std::string expected = detail::lower_hex(sha1Hex(raw));
                    std::string written;
                    if (!port.writeLoose(kindName(kind), text, written))
                    {
                        error = std::string("the repository refused an object of the answer's pack (") +
                                kindName(kind) + ")";
                        return false;
                    }
                    written = detail::lower_hex(written);
                    if (written != expected)
                    {
                        error = "an object written came back as " + written +
                                " where its bytes say " + expected;
                        return false;
                    }
                    writtenOut.push_back(written);
                }
                return true;
            }

        } // anonymous namespace

        // ------------------------------------------------------------------ lsRemote

        bool lsRemote(ols::http::HttpFetch &http, const std::string &url,
                      const std::string &apiKey, std::vector<AdvertisedRef> &refsOut,
                      std::string &outWords)
        {
            refsOut.clear();
            outWords.clear();
            std::string targetUrl;
            std::uint16_t port = 0u;
            std::string path;
            if (!ols::http::splitUrl(url, targetUrl, port, path, outWords))
            {
                return false; // the words name the refusal, TLS among them
            }
            bool v2 = false;
            return fetchAdvertisement(http, url, apiKey, false, v2, refsOut, outWords);
        }

        // ----------------------------------------------------------------- fetchRepo

        bool fetchRepo(FetchTarget &target, ols::http::HttpFetch &http, const std::string &url,
                       const std::vector<std::string> &refsToFetch, const std::string &apiKey,
                       std::vector<std::string> &movedOut, std::string &outWords)
        {
            movedOut.clear();
            outWords.clear();
            std::string host;
            std::uint16_t urlPort = 0u;
            std::string path;
            if (!ols::http::splitUrl(url, host, urlPort, path, outWords))
            {
                return false; // the words name the refusal, TLS among them
            }
            if (refsToFetch.empty())
            {
                outWords = "the fetch names no ref";
                return false;
            }
            RepoAccess &port = target.repo();

            bool v2 = false;
            std::vector<AdvertisedRef> advertised;
            if (!fetchAdvertisement(http, url, apiKey, true, v2, advertised, outWords))
            {
                return false;
            }

            // The wants: every named ref, by the oid the advertisement states.
            std::vector<std::pair<std::string, std::string>> wanted; // name -> want oid
            std::set<std::string> wantOids;
            for (const std::string &name : refsToFetch)
            {
                std::string asked = name;
                if (asked == "HEAD")
                {
                    // HEAD travels to where the advertisement says it points.
                    bool found = false;
                    for (const AdvertisedRef &ref : advertised)
                    {
                        if (ref.name == "HEAD" && !ref.symrefTarget.empty())
                        {
                            asked = ref.symrefTarget;
                            found = true;
                            break;
                        }
                    }
                    if (!found)
                    {
                        outWords = "the fetch asks HEAD and the advertisement does not say where it points";
                        return false;
                    }
                }
                const AdvertisedRef *carried = nullptr;
                for (const AdvertisedRef &ref : advertised)
                {
                    if (ref.name == asked)
                    {
                        carried = &ref;
                        break;
                    }
                }
                if (carried == nullptr)
                {
                    outWords = "the advertisement does not carry " + asked;
                    return false;
                }
                if (carried->unborn)
                {
                    outWords = asked + " is stated with the id of nothing, so there is nothing to fetch for it";
                    return false;
                }
                wanted.push_back(std::make_pair(asked, carried->oid));
                wantOids.insert(carried->oid);
            }

            // The haves: the advertised tips the port already holds. The port
            // answers for an id, and the advertisement is the list of candidates.
            std::vector<std::string> haves;
            std::set<std::string> haveOids;
            for (const AdvertisedRef &ref : advertised)
            {
                if (ref.unborn || wantOids.count(ref.oid) != 0u || haveOids.count(ref.oid) != 0u)
                {
                    continue;
                }
                if (port.hasObject(ref.oid))
                {
                    haves.push_back(ref.oid);
                    haveOids.insert(ref.oid);
                }
            }

            // The request, on the dialect the advertisement spoke.
            std::string body;
            if (v2)
            {
                std::vector<std::string> arguments;
                for (const std::pair<std::string, std::string> &entry : wanted)
                {
                    arguments.push_back("want " + entry.second + "\n");
                }
                for (const std::string &have : haves)
                {
                    arguments.push_back("have " + have + "\n");
                }
                arguments.push_back("done\n");
                std::vector<std::uint8_t> framed;
                std::string words;
                if (!v2BuildRequest("fetch", std::vector<std::string>{"object-format=sha1\n"},
                                    arguments, framed, words))
                {
                    outWords = "the fetch command could not be framed: " + words;
                    return false;
                }
                body.assign(framed.begin(), framed.end());
            }
            else
            {
                V0UploadPackRequest request;
                for (const std::pair<std::string, std::string> &entry : wanted)
                {
                    request.wants.push_back(entry.second);
                }
                request.haves = haves;
                request.caps.push_back("side-band-64k");
                request.caps.push_back("ofs-delta");
                request.caps.push_back("agent=open-local-services/gitcore");
                request.done = true;
                std::vector<std::uint8_t> framed;
                std::string words;
                if (!v0BuildUploadPackRequest(request, framed, words))
                {
                    outWords = "the upload-pack request could not be framed: " + words;
                    return false;
                }
                body.assign(framed.begin(), framed.end());
            }

            ols::http::Reply answer;
            if (!ols::http::post(http, serviceUrl(url), askHeaders(apiKey, true, v2), body,
                                 kMaxFetchAnswerBytes, answer, outWords))
            {
                return false;
            }
            if (!statusStands(answer.status, outWords))
            {
                return false;
            }

            const std::vector<std::uint8_t> answerBytes = bytesOf(answer.body);
            FetchAnswerSections sections;
            std::string readError;
            if (!fetchReadAnswer(answerBytes.data(), answerBytes.size(), sections, readError))
            {
                outWords = sections.fatal.empty()
                               ? "the fetch answer does not read: " + readError
                               : "the server ended the fetch over the fatal channel: " + sections.fatal.front();
                return false; // nothing has been written and no ref has been asked about
            }
            if (!sections.fatal.empty())
            {
                outWords = "the server ended the fetch over the fatal channel: " + sections.fatal.front();
                return false;
            }
            if (!sections.errLines.empty())
            {
                outWords = "the server refused the fetch: " + sections.errLines.front();
                return false;
            }

            // The pack, stood up and written whole before any ref is asked about.
            if (!sections.packBytes.empty())
            {
                if (static_cast<std::uint64_t>(sections.packBytes.size()) > kMaxFetchPackBytes)
                {
                    outWords = "the answer carries a pack of " +
                               std::to_string(sections.packBytes.size()) +
                               " bytes, past the bound of " +
                               std::to_string(kMaxFetchPackBytes) +
                               "; no part of it is stood up";
                    return false;
                }
                std::vector<std::uint8_t> pack;
                pack.reserve(sections.packBytes.size());
                for (char c : sections.packBytes)
                {
                    pack.push_back(static_cast<std::uint8_t>(c));
                }
                std::vector<std::string> written;
                if (!standUpPack(port, pack, written, outWords))
                {
                    return false;
                }
            }
            for (const std::pair<std::string, std::string> &entry : wanted)
            {
                if (!port.hasObject(entry.second))
                {
                    outWords = "the answer did not bring " + entry.second +
                               ", the object " + entry.first + " is asked to hold";
                    return false;
                }
            }

            // The refs: one transaction, all of it or none of it (refs.h:247-254).
            std::vector<RefUpdate> updates;
            for (const std::pair<std::string, std::string> &entry : wanted)
            {
                std::string held;
                const bool have = port.refValue(entry.first, held);
                const std::string heldLower = detail::lower_hex(held);
                if (have && heldLower == entry.second)
                {
                    continue; // the ref already holds exactly this; it does not move
                }
                RefUpdate update;
                update.name = entry.first;
                update.newOid = ObjectId(entry.second);
                update.expectedOldOid = have ? ObjectId(heldLower) : ObjectId();
                updates.push_back(update);
            }
            if (!updates.empty() && !port.commitRefs(updates))
            {
                outWords = "the ref transaction refused; no ref moved";
                return false;
            }
            for (const RefUpdate &update : updates)
            {
                movedOut.push_back(update.name);
            }

            // HEAD, to the branch the advertisement named it pointing through —
            // only when that branch moved with this fetch, so the symref never
            // names a branch this repository does not hold.
            for (const AdvertisedRef &ref : advertised)
            {
                if (ref.name != "HEAD" || ref.symrefTarget.empty())
                {
                    continue;
                }
                bool fetchedBranch = false;
                for (const std::string &moved : movedOut)
                {
                    if (moved == ref.symrefTarget)
                    {
                        fetchedBranch = true;
                        break;
                    }
                }
                if (!fetchedBranch)
                {
                    for (const std::pair<std::string, std::string> &entry : wanted)
                    {
                        if (entry.first == ref.symrefTarget)
                        {
                            fetchedBranch = true; // already at the advertised value
                            break;
                        }
                    }
                }
                if (!fetchedBranch)
                {
                    break;
                }
                if (!target.setHeadSymref(ref.symrefTarget))
                {
                    outWords = "the refs moved; HEAD did not: " + ref.symrefTarget;
                    return false;
                }
                break;
            }
            return true;
        }

    } // namespace gitcore
} // namespace ols
