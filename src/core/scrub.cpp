// G16 fuel-to-prompt neutralizer — see scrub.hpp for the law, the design
// rationale, and the three properties this file is written to satisfy
// (output invariant, concat-closed, idempotent).
//
// Deliberately contains no literal marker pair and no literal delimiter pair
// anywhere, comments included; the code compares numeric codepoints instead.

#include "core/scrub.hpp"

#include <cstring>

namespace fleet {
namespace scrub {
namespace {

constexpr unsigned char kGt = 0x3e; // ASCII greater-than

bool isLt(unsigned char c) { return c == kCodepointLt; }
bool isVert(unsigned char c) { return c == kCodepointVert; }

// Characters a real vocabulary token may be spelled from between the two
// delimiters. Anything else ends the run and makes the pair stray halves.
bool isTokenChar(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
           c == ':' || c == '/';
}

void appendToken(std::string& out, std::string_view tok) { out.append(tok); }

} // namespace

Outcome neutralize(std::string_view in) {
    Outcome o;
    o.text.clear();
    o.text.reserve(in.size() + 16);

    const unsigned char* p = reinterpret_cast<const unsigned char*>(in.data());
    const std::size_t n = in.size();
    std::size_t i = 0;

    while (i < n) {
        const unsigned char c = p[i];

        // An ASCII less-than is either the head of a full marker, the head of a
        // stray open pair, or a bare comparison operator in prose.
        if (isLt(c) && i + 1 < n && isVert(p[i + 1])) {
            std::size_t j = i + 2;
            std::size_t run = 0;
            while (j < n && run < kMaxTokenRun && isTokenChar(p[j])) {
                ++j;
                ++run;
            }
            const bool closed = run > 0 && j + 1 < n && isVert(p[j]) &&
                                p[j + 1] == kGt;
            if (closed) {
                appendToken(o.text, "[tok:");
                o.text.append(in.substr(i + 2, run));
                appendToken(o.text, "]");
                ++o.markers;
                i = j + 2;
            } else {
                appendToken(o.text, "[open]");
                ++o.halves;
                i += 2;
            }
            continue;
        }

        // A vertical bar is either the head of a stray close pair or a plain
        // table/column separator in prose.
        if (isVert(c) && i + 1 < n && p[i + 1] == kGt) {
            appendToken(o.text, "[close]");
            ++o.halves;
            i += 2;
            continue;
        }

        if (isLt(c)) {
            appendToken(o.text, "[lt]");
            ++o.chars;
            ++i;
            continue;
        }
        if (isVert(c)) {
            appendToken(o.text, "[vert]");
            ++o.chars;
            ++i;
            continue;
        }

        o.text.push_back(static_cast<char>(c));
        ++i;
    }

    return o;
}

std::string escape(std::string_view in) { return neutralize(in).text; }

bool isNeutral(std::string_view text) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(text.data());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (isLt(p[i]) || isVert(p[i])) return false;
    }
    return true;
}

bool escapeVocab(std::string_view in, const std::vector<std::string>& vocab,
                 std::string& out) {
    std::string scratch;
    if (!scratchVocab(in, vocab, scratch)) {
        out.clear(); // refusal carries no result
        return false;
    }
    out = neutralize(scratch).text;
    return true;
}

bool scratchVocab(std::string_view in, const std::vector<std::string>& vocab,
                  std::string& out) {
    out.clear();

    // Contract validation: a bogus entry must be a loud refusal, not a silent
    // no-op scrub.
    for (const std::string& v : vocab) {
        if (v.empty() || v.size() > kMaxTokenRun) return false;
    }
    for (std::size_t a = 0; a < vocab.size(); ++a) {
        for (std::size_t b = a + 1; b < vocab.size(); ++b) {
            if (vocab[a] == vocab[b]) return false;
        }
    }

    if (vocab.empty()) {
        out.assign(in);
        return true;
    }

    out.reserve(in.size());
    const char* p = in.data();
    const std::size_t n = in.size();
    std::size_t i = 0;
    while (i < n) {
        std::size_t best = 0;
        for (const std::string& v : vocab) {
            if (v.size() <= best) continue;
            if (i + v.size() <= n &&
                std::char_traits<char>::compare(p + i, v.data(), v.size()) == 0) {
                best = v.size();
            }
        }
        if (best) {
            out.append(kVocabToken);
            i += best;
        } else {
            out.push_back(p[i]);
            ++i;
        }
    }
    return true;
}

} // namespace scrub
} // namespace fleet
