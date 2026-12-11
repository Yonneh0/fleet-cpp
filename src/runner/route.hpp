#ifndef FLEET_RUNNER_ROUTE_HPP
#define FLEET_RUNNER_ROUTE_HPP
// p4gold2 ck-3a - runner route PURE surface (lead ruling: no llama types here;
// fleet-test links zero llama). Templating + generation live in route.cpp
// (engine.hpp home), which is NEVER a fleet-test input. Everything below is
// deterministic pure string logic: the extract/1B question bodies, model-output
// claim parsing with OQ-46 quote verification against the shown chunk, and the
// JSONL claim line posted as the ingest payload text.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/extract.hpp"

namespace fleet {
namespace runner {

struct Claim {
    std::string claim;
    std::string quote;  // RAW fuel substring once verified (never the model spelling)
    std::string scope;
};

struct ParseReport {
    std::vector<Claim> claims;
    std::size_t lines = 0;          // non-empty output lines seen
    std::size_t malformed = 0;      // lines not parseable as the flat object
    std::size_t missing_field = 0;  // object without a non-empty claim or quote
    std::size_t rejected_quote = 0; // OQ-46: quote not verifiable in shown chunk
};

// --- minimal flat JSON object codec ({"key":"string",...}; no nesting) ------
inline void jsonEscapeTo(std::string& out, std::string_view s) {
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    static const char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[(static_cast<unsigned char>(c) >> 4) & 0xF];
                    out += kHex[static_cast<unsigned char>(c) & 0xF];
                } else {
                    out += c;
                }
        }
    }
}

inline std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    jsonEscapeTo(out, s);
    return out;
}

namespace detail {
inline bool skipWs(std::string_view s, std::size_t& i) {
    while (i < s.size() &&
           (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) {
        ++i;
    }
    return i < s.size();
}
// Parse one JSON string literal starting at s[i] (must be a quote char).
// Decodes the JSON escape set incl. \uXXXX (BMP to UTF-8). Advances past the
// closing quote. Total: never overruns, returns false on any violation.
inline bool parseStr(std::string_view s, std::size_t& i, std::string& val) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    val.clear();
    while (i < s.size()) {
        char c = s[i];
        if (c == '"') { ++i; return true; }
        if (c != '\\') { val += c; ++i; continue; }
        if (++i >= s.size()) return false;
        const char e = s[i];
        switch (e) {
            case '"': val += '"'; break;
            case '\\': val += '\\'; break;
            case '/': val += '/'; break;
            case 'n': val += '\n'; break;
            case 'r': val += '\r'; break;
            case 't': val += '\t'; break;
            case 'b': val += '\b'; break;
            case 'f': val += '\f'; break;
            case 'u': {
                if (i + 4 >= s.size()) return false;
                unsigned cp = 0;
                for (int k = 1; k <= 4; ++k) {
                    const char h = s[i + k];
                    unsigned d;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    else return false;
                    cp = cp * 16 + d;
                }
                i += 4;
                if (cp < 0x80) {
                    val += static_cast<char>(cp);
                } else if (cp < 0x800) {
                    val += static_cast<char>(0xC0 | (cp >> 6));
                    val += static_cast<char>(0x80 | (cp & 0x3F));
                } else {
                    val += static_cast<char>(0xE0 | (cp >> 12));
                    val += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    val += static_cast<char>(0x80 | (cp & 0x3F));
                }
                break;
            }
            default: return false;
        }
        ++i;
    }
    return false;
}
}  // namespace detail

// Parse one flat claim object line. Keys claim and quote are required
// non-... validated by the caller; scope optional. String values only.
inline bool parseClaimLine(std::string_view line, Claim& out) {
    Claim tmp;
    std::size_t i = 0;
    if (!detail::skipWs(line, i) || line[i] != '{') return false;
    ++i;
    bool have_claim = false, have_quote = false;
    if (detail::skipWs(line, i) && line[i] == '}') return false;  // empty object
    while (true) {
        if (!detail::skipWs(line, i)) return false;
        std::string key;
        if (!detail::parseStr(line, i, key)) return false;
        if (!detail::skipWs(line, i) || line[i] != ':') return false;
        ++i;
        if (!detail::skipWs(line, i) || line[i] != '"') return false;  // strings only
        std::string val;
        if (!detail::parseStr(line, i, val)) return false;
        if (key == "claim")       { tmp.claim = std::move(val); have_claim = true; }
        else if (key == "quote")  { tmp.quote = std::move(val); have_quote = true; }
        else if (key == "scope")  { tmp.scope = std::move(val); }
        if (!detail::skipWs(line, i)) break;
        if (line[i] == ',') { ++i; continue; }
        if (line[i] == '}') { ++i; break; }
        return false;
    }
    for (; i < line.size(); ++i) {
        const char c = line[i];
        if (c != ' ' && c != '\t' && c != '\r') return false;  // trailing junk
    }
    out = std::move(tmp);
    return have_claim && have_quote;
}

// Full pass over model output text (JSONL, LF or CRLF). Each parsed object's
// quote is verified against the shown chunk (the neutralized bytes the model
// was actually given) via extract::verifiedQuote - OQ-46 rejects unverifiable
// quotes BEFORE ingest. accepted claims carry the raw fuel substring.
inline ParseReport parseClaims(std::string_view model_out,
                               std::string_view shown_chunk) {
    ParseReport rep;
    std::size_t start = 0;
    while (start <= model_out.size()) {
        const std::size_t nl = model_out.find('\n', start);
        std::string_view line = model_out.substr(
            start, (nl == std::string_view::npos ? model_out.size() : nl) - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        bool any = false;
        for (char c : line) {
            if (c != ' ' && c != '\t') { any = true; break; }
        }
        if (any) {
            ++rep.lines;
            Claim raw;
            if (!parseClaimLine(line, raw)) {
                ++rep.malformed;
            } else if (raw.claim.empty() || raw.quote.empty()) {
                ++rep.missing_field;
            } else {
                std::string fuel_quote;
                if (extract::verifiedQuote(raw.quote, shown_chunk, fuel_quote)) {
                    rep.claims.push_back(
                        {std::move(raw.claim), std::move(fuel_quote), std::move(raw.scope)});
                } else {
                    ++rep.rejected_quote;
                }
            }
        }
        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }
    return rep;
}

// Claim JSONL line posted as ingest Payload.text (one line per claim).
inline std::string claimLine(const Claim& c) {
    std::string out = "{\"claim\":\"";
    jsonEscapeTo(out, c.claim);
    out += "\",\"quote\":\"";
    jsonEscapeTo(out, c.quote);
    out += "\",\"scope\":\"";
    jsonEscapeTo(out, c.scope);
    out += "\"}";
    return out;
}

// The 2B user-message body: extract instruction + fenced chunk. Deterministic:
// same inputs -> byte-identical body (suite-pinned).
inline std::string fuelBlock(std::string_view chunk, const std::string& job,
                             std::uint64_t index, std::uint64_t total) {
    std::string out;
    out.reserve(chunk.size() + 512);
    out += "Extract atomic facts from the FUEL between the markers below.\n";
    out += "Output only JSONL lines. Each line is one JSON object with string keys claim, quote, scope.\n";
    out += "quote must be a verbatim contiguous substring copied from the FUEL.\n";
    out += "claim states exactly one atomic fact supported by that quote.\n";
    out += "scope is a short label for the fact area.\n";
    out += "One line per fact. No preamble, no commentary, no markdown fences.\n";
    out += "FUEL_JOB ";
    out += job;
    out += " ";
    out += std::to_string(index);
    out += "/";
    out += std::to_string(total);
    out += "\nFUEL_BEGIN\n";
    out.append(chunk);
    out += "FUEL_END";
    return out;
}

// Line-boundary preview for the 1B question (never splits a line mid-way).
inline std::string previewLines(std::string_view chunk, std::size_t max_bytes) {
    if (chunk.size() <= max_bytes) return std::string(chunk);
    std::size_t cut = chunk.rfind('\n', max_bytes);
    if (cut == std::string_view::npos || cut == 0) cut = max_bytes;
    return std::string(chunk.substr(0, cut));
}

// The 1B keep/drop question body. Deterministic.
inline std::string routeBlock(std::string_view chunk, std::size_t preview_bytes) {
    std::string out;
    out.reserve(preview_bytes + 256);
    out += "Does the FUEL block below contain atomic extractable facts ";
    out += "(entities, numbers, dates, events, direct quotes)?\n";
    out += "Answer with exactly one word: YES or NO.\n";
    out += "FUEL_BEGIN\n";
    out += previewLines(chunk, preview_bytes);
    out += "\nFUEL_END";
    return out;
}

// First-word YES/NO verdict. Anything else DEFAULTS to keep with defaulted=true:
// honest observed-default, caller records it. (No-silent-backfill law: this is
// a decision point, never a later fill-in.)
inline bool routeKeeps(std::string_view answer, bool& defaulted) {
    defaulted = false;
    std::size_t i = 0;
    while (i < answer.size() &&
           (answer[i] == ' ' || answer[i] == '\t' ||
            answer[i] == '\n' || answer[i] == '\r')) {
        ++i;
    }
    const auto up = [](char c) -> char {
        return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : c;
    };
    if (i + 2 < answer.size() && up(answer[i]) == 'Y' &&
        up(answer[i + 1]) == 'E' && up(answer[i + 2]) == 'S') {
        return true;
    }
    if (i + 1 < answer.size() && up(answer[i]) == 'N' && up(answer[i + 1]) == 'O') {
        return false;
    }
    defaulted = true;
    return true;
}

}  // namespace runner
}  // namespace fleet

#endif  // FLEET_RUNNER_ROUTE_HPP
