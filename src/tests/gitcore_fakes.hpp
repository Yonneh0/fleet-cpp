#pragma once
// src/tests/gitcore_fakes.hpp — the seams the gitcore gc_* cases drive.
//
// Three fakes, and the point of each is the same: gitcore never opens a socket
// and never opens a file except through the paths it is handed, so a test owns
// the whole conversation. Nothing here reaches the network, and nothing here
// writes outside the scratch directory the case makes for itself.
//
// PORT-IMPL: new to the port (upstream's tests stood their own harness,
// tests/gitcore/{main.cpp,scratch_root.h}, which this suite does not carry).

#include <cstdint>
#include <filesystem>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "core/test.hpp"
#include "gitcore/fetch.h"
#include "gitcore/httpfetch.h"
#include "gitcore/receive.h"

namespace gcfake {

// ---------------------------------------------------------------- the transport

// A transport that answers from a queue and remembers what it was asked. Every
// gitcore caller above the seam reads through ols::http::HttpFetch alone, so
// these canned answers are the whole of the network for a gc_* case.
class FakeHttp : public ols::http::HttpFetch
{
public:
    struct Ask
    {
        std::string method;
        std::string url;
        std::string body;
        std::uint64_t maxBytes = 0u;
        std::vector<std::pair<std::string, std::string> > headers;
    };

    // Queue one answer for the next request. `fail` makes the transport itself
    // refuse, which is a different road from an HTTP status that refuses.
    void enqueue(int status, const std::string &body, bool fail = false,
                 const std::string &words = "the door would not answer")
    {
        Answer a;
        a.status = status;
        a.body = body;
        a.fail = fail;
        a.words = words;
        answers_.push_back(a);
    }

    void enqueueHeader(int status, const std::string &name, const std::string &value,
                       const std::string &body)
    {
        Answer a;
        a.status = status;
        a.body = body;
        a.headerName = name;
        a.headerValue = value;
        answers_.push_back(a);
    }

    bool request(const std::string &method, const std::string &url,
                 const ols::http::Headers &headers, const std::string &body,
                 std::uint64_t maxReplyBytes, ols::http::Reply &replyOut,
                 std::string &error) override
    {
        Ask ask;
        ask.method = method;
        ask.url = url;
        ask.body = body;
        ask.maxBytes = maxReplyBytes;
        ask.headers = headers.lines;
        asks_.push_back(ask);

        if (answered_ >= answers_.size())
        {
            error = "the test queued no answer for request " +
                    std::to_string(answered_ + 1u) + " (" + method + " " + url + ")";
            return false;
        }
        const Answer &a = answers_[answered_++];
        if (a.fail)
        {
            error = a.words;
            return false;
        }
        replyOut = ols::http::Reply();
        replyOut.status = a.status;
        if (!a.headerName.empty())
        {
            replyOut.headers.set(a.headerName, a.headerValue);
        }
        replyOut.body = a.body;
        return true;
    }

    std::size_t asked() const { return asks_.size(); }
    const Ask &askAt(std::size_t i) const { return asks_.at(i); }
    bool sawHeader(std::size_t i, const std::string &name, const std::string &value) const
    {
        const Ask &a = asks_.at(i);
        for (std::vector<std::pair<std::string, std::string> >::const_iterator it = a.headers.begin();
             it != a.headers.end(); ++it)
        {
            if (it->first == name && it->second == value)
            {
                return true;
            }
        }
        return false;
    }
    std::string urlAt(std::size_t i) const { return asks_.at(i).url; }

private:
    struct Answer
    {
        int status = 200;
        std::string body;
        std::string headerName;
        std::string headerValue;
        bool fail = false;
        std::string words;
    };
    std::vector<Answer> answers_;
    std::vector<Ask> asks_;
    std::size_t answered_ = 0u;
};

// --------------------------------------------------------------- the repository

// The RepoAccess port, stood in memory. Objects are keyed by the id the caller
// writes them under; refs by name. This is the fake the brief asks for — the
// concrete RepoPort over a real repo dir is P16-D's, not this pack's.
class FakeRepo : public ols::gitcore::RepoAccess
{
public:
    struct Held
    {
        std::string kind;
        std::string content;
    };

    bool hasObject(const std::string &oidHex) const override
    {
        return objects_.count(oidHex) != 0u;
    }

    bool readObject(const std::string &oidHex, std::string &kindOut,
                    std::string &contentOut) const override
    {
        std::map<std::string, Held>::const_iterator at = objects_.find(oidHex);
        if (at == objects_.end())
        {
            return false;
        }
        kindOut = at->second.kind;
        contentOut = at->second.content;
        return true;
    }

    bool writeLoose(const std::string &kind, const std::string &content,
                    std::string &oidHex) override
    {
        ++writes_;
        if (failNextWrite_)
        {
            failNextWrite_ = false;
            return false;
        }
        // The id is the hash of the object's bytes, and the port hands it back
        // through this very reference (receive.h:77-104) — so the fake stands the
        // id the same way the object layer does, by asking the object layer.
        ols::gitcore::ObjectKind objectKind = ols::gitcore::ObjectKind::Blob;
        if (kind == "tree")
        {
            objectKind = ols::gitcore::ObjectKind::Tree;
        }
        else if (kind == "commit")
        {
            objectKind = ols::gitcore::ObjectKind::Commit;
        }
        else if (kind == "tag")
        {
            objectKind = ols::gitcore::ObjectKind::Tag;
        }
        std::string raw;
        std::string hashError;
        if (!ols::gitcore::objectBytes(objectKind, content, raw, hashError))
        {
            return false;
        }
        oidHex = ols::gitcore::sha1Hex(raw);
        objects_[oidHex] = Held{kind, content};
        return true;
    }

    bool refValue(const std::string &name, std::string &oidHex) const override
    {
        std::map<std::string, std::string>::const_iterator at = refs_.find(name);
        if (at == refs_.end())
        {
            return false;
        }
        oidHex = at->second;
        return true;
    }

    bool commitRefs(const std::vector<ols::gitcore::RefUpdate> &updates) override
    {
        // The transaction law: every expectation checked before any move.
        for (std::vector<ols::gitcore::RefUpdate>::const_iterator it = updates.begin();
             it != updates.end(); ++it)
        {
            if (it->expectedOldOid)
            {
                std::map<std::string, std::string>::const_iterator now = refs_.find(it->name);
                // A ref that is not there is held as the id of nothing, at the width
                // the expectation states: expecting null creates it, expecting any
                // other id does not (receive.h:77-104).
                const std::string held = now == refs_.end()
                    ? std::string(it->expectedOldOid->hex.size(), '0')
                    : now->second;
                if (held != it->expectedOldOid->hex)
                {
                    return false;
                }
            }
        }
        for (std::vector<ols::gitcore::RefUpdate>::const_iterator it = updates.begin();
             it != updates.end(); ++it)
        {
            refs_[it->name] = it->newOid.hex;
        }
        ++commits_;
        return true;
    }

    bool deleteRefs(const std::vector<std::string> &names) override
    {
        for (std::vector<std::string>::const_iterator it = names.begin(); it != names.end(); ++it)
        {
            if (refs_.erase(*it) == 0u)
            {
                return false;
            }
        }
        return true;
    }

    // Test-side helpers.
    void putObject(const std::string &oid, const std::string &kind, const std::string &content)
    {
        objects_[oid] = Held{kind, content};
    }
    void setRef(const std::string &name, const std::string &oid) { refs_[name] = oid; }
    std::size_t writes() const { return writes_; }
    std::size_t commits() const { return commits_; }
    void failNextWrite() { failNextWrite_ = true; }
    std::size_t objectCount() const { return objects_.size(); }
    const std::map<std::string, Held> &objects() const { return objects_; }

private:
    std::map<std::string, Held> objects_;
    std::map<std::string, std::string> refs_;
    std::size_t writes_ = 0u;
    std::size_t commits_ = 0u;
    bool failNextWrite_ = false;
};

// The FetchTarget port: the repository plus the one move a client adds.
class FakeTarget : public ols::gitcore::FetchTarget
{
public:
    explicit FakeTarget(FakeRepo &repo) : repo_(repo) {}

    ols::gitcore::RepoAccess &repo() override { return repo_; }

    bool setHeadSymref(const std::string &target) override
    {
        if (refuseHead_)
        {
            return false;
        }
        head_ = target;
        ++headMoves_;
        return true;
    }

    const std::string &head() const { return head_; }
    std::size_t headMoves() const { return headMoves_; }
    void refuseHead() { refuseHead_ = true; }

private:
    FakeRepo &repo_;
    std::string head_;
    std::size_t headMoves_ = 0u;
    bool refuseHead_ = false;
};

// ------------------------------------------------------------ the scratch dir

// One directory per case, removed when the case leaves. The object layer's
// loose files and refs.h's Repository both live here during a test.
class Scratch
{
public:
    explicit Scratch(const std::string &tag)
    {
        std::error_code ec;
        // A name no other case or run collides with, without leaning on POSIX: a
        // per-translation-unit counter and a draw from the device.
        static std::random_device device;
        base_ = std::filesystem::temp_directory_path(ec) /
                ("fleet_gc_" + tag + "_" + std::to_string(counter_++) + "_" +
                 std::to_string(device()));
        std::filesystem::remove_all(base_, ec);
        std::filesystem::create_directories(base_, ec);
    }

    ~Scratch()
    {
        std::error_code ec;
        std::filesystem::remove_all(base_, ec);
    }

    const std::filesystem::path &path() const { return base_; }

    Scratch(const Scratch &) = delete;
    Scratch &operator=(const Scratch &) = delete;

private:
    std::filesystem::path base_;
    static inline int counter_ = 0;
};

} // namespace gcfake
