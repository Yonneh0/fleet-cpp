// Runner-side extraction primitives — see extract.hpp for the law traces.
//
// Both halves here exist because the lead ruled them runner-side and pure:
// chunking decides what a window shows a model, and the quote gate decides what
// the runner is allowed to believe the model said. Neither may depend on a
// model, a socket, or a filesystem to be tested.

#include "core/extract.hpp"

#include <utility>

namespace fleet {
namespace extract {
namespace {

constexpr unsigned char kByteLt = 0x3c;   // less-than
constexpr unsigned char kByteVb = 0x7c;   // vertical bar
constexpr unsigned char kByteGt = 0x3e;   // greater-than

bool isTokChar(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
           c == ':' || c == '/';
}

// The bracket escape names, in one place so the decoder and its tests cannot
// drift apart. These are this lane's own inert names, not fuel vocabulary.
constexpr std::string_view kEscLt = "[lt]";
constexpr std::string_view kEscVert = "[vert]";
constexpr std::string_view kEscOpen = "[open]";
constexpr std::string_view kEscClose = "[close]";
constexpr std::string_view kEscTokHead = "[tok:";
constexpr std::string_view kEscVocab = "[vocab]";

} // namespace

std::string decodeNeutral(std::string_view escaped) {
    std::string out;
    out.reserve(escaped.size());
    const char* p = escaped.data();
    const std::size_t n = escaped.size();
    std::size_t i = 0;
    while (i < n) {
        if (p[i] != '[') {
            out.push_back(p[i]);
            ++i;
            continue;
        }
        const std::string_view rest = escaped.substr(i);
        if (rest.size() >= kEscLt.size() && rest.substr(0, kEscLt.size()) == kEscLt) {
            out.push_back(static_cast<char>(kByteLt));
            i += kEscLt.size();
            continue;
        }
        if (rest.size() >= kEscVert.size() && rest.substr(0, kEscVert.size()) == kEscVert) {
            out.push_back(static_cast<char>(kByteVb));
            i += kEscVert.size();
            continue;
        }
        if (rest.size() >= kEscOpen.size() && rest.substr(0, kEscOpen.size()) == kEscOpen) {
            out.push_back(static_cast<char>(kByteLt));
            out.push_back(static_cast<char>(kByteVb));
            i += kEscOpen.size();
            continue;
        }
        if (rest.size() >= kEscClose.size() &&
            rest.substr(0, kEscClose.size()) == kEscClose) {
            out.push_back(static_cast<char>(kByteVb));
            out.push_back(static_cast<char>(kByteGt));
            i += kEscClose.size();
            continue;
        }
        if (rest.size() >= kEscVocab.size() &&
            rest.substr(0, kEscVocab.size()) == kEscVocab) {
            // A vocabulary hit stands for bytes this side cannot know; leave the
            // escape visible rather than guess at what it was.
            out.append(kEscVocab);
            i += kEscVocab.size();
            continue;
        }
        if (rest.size() >= kEscTokHead.size() &&
            rest.substr(0, kEscTokHead.size()) == kEscTokHead) {
            std::size_t j = i + kEscTokHead.size();
            std::size_t run = 0;
            while (j < n && run < kMaxTokenRunName &&
                   isTokChar(static_cast<unsigned char>(p[j]))) {
                ++j;
                ++run;
            }
            if (run > 0 && j < n && p[j] == ']') {
                out.push_back(static_cast<char>(kByteLt));
                out.push_back(static_cast<char>(kByteVb));
                out.append(escaped.substr(i + kEscTokHead.size(), run));
                out.push_back(static_cast<char>(kByteVb));
                out.push_back(static_cast<char>(kByteGt));
                i = j + 1;
                continue;
            }
        }
        out.push_back(p[i]);
        ++i;
    }
    return out;
}

QuoteOrigin checkQuote(std::string_view quote, std::string_view chunk) {
    // An empty quote is never evidence: it is trivially a substring of every
    // chunk, and a claim without a quote is exactly the summary-only shape the
    // evidence law calls illegal.
    if (quote.empty() || chunk.empty()) return QuoteOrigin::kAbsent;

    if (chunk.find(quote) != std::string_view::npos) return QuoteOrigin::kRaw;

    const std::string decoded = decodeNeutral(quote);
    if (decoded == quote) return QuoteOrigin::kAbsent; // nothing was escaped
    if (decoded.empty()) return QuoteOrigin::kAbsent;
    if (chunk.find(decoded) != std::string_view::npos) return QuoteOrigin::kDecoded;
    return QuoteOrigin::kAbsent;
}

bool verifiedQuote(std::string_view quote, std::string_view chunk,
                   std::string& fuel_quote) {
    const QuoteOrigin origin = checkQuote(quote, chunk);
    if (origin == QuoteOrigin::kAbsent) {
        fuel_quote.clear();
        return false;
    }
    // Store the fuel's own bytes, never the model's escaped spelling: what lands
    // in the queue has to read as evidence to every later consumer.
    fuel_quote = (origin == QuoteOrigin::kRaw) ? std::string(quote)
                                               : decodeNeutral(quote);
    return true;
}

SplitResult splitLines(std::string_view fuel, const ChunkOptions& opt) {
    SplitResult r;
    // A zero cap would make every line oversized; treat it as "use the ruled
    // default" rather than refusing a caller who left the field unset.
    const std::size_t maxb = opt.max_bytes ? opt.max_bytes : kMaxChunkBytes;

    std::string cur;
    std::size_t i = 0;
    std::size_t line_index = 0;
    while (i < fuel.size()) {
        const std::size_t brk = fuel.find(kLineBreak, i);
        const std::size_t end = (brk == std::string_view::npos) ? fuel.size()
                                                                : brk + 1;
        const std::string_view line = fuel.substr(i, end - i);
        ++r.lines;

        if (line.size() > maxb) {
            // Line-boundary-only law: this cannot be honored. Refuse the whole
            // input rather than emit a chunk that breaks the ruling.
            r.chunks.clear();
            r.oversized_line = true;
            r.oversized_index = line_index;
            r.oversized_bytes = line.size();
            return r;
        }
        if (!cur.empty() && cur.size() + line.size() > maxb) {
            r.chunks.push_back(std::move(cur));
            cur.clear();
        }
        cur.append(line);
        i = end;
        ++line_index;
    }
    if (!cur.empty()) r.chunks.push_back(std::move(cur));
    return r;
}

std::string joinChunks(const std::vector<std::string>& chunks) {
    std::size_t total = 0;
    for (const std::string& c : chunks) total += c.size();
    std::string out;
    out.reserve(total);
    for (const std::string& c : chunks) out.append(c);
    return out;
}

} // namespace extract
} // namespace fleet
