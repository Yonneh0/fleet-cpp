#ifndef FLEET_CORE_SCRUB_HPP
#define FLEET_CORE_SCRUB_HPP

// G16 fuel-to-prompt neutralizer (PLAN.md L38 law, added 2026-12-02).
//
// Law, in short: any text that was ever a transcript, ingest payload, web fetch,
// or stored claim must pass a special-token neutralizer BEFORE entering a
// llama.cpp prompt. It runs consumer-side, never server-side, and it is
// idempotent.
//
// TRANSCRIPT-HYGIENE LAW BINDING THIS FILE (G16, last clause): the glyph forms of
// ChatML-style delimiters must never be written anywhere in this repo, including
// in comments; code may only construct them from bytes. So no literal marker pair
// appears below — this file names the two DELIMITER CODEPOINTS instead, and the
// matching rule is: an ASCII-less-than immediately followed by a vertical bar, or
// a vertical bar immediately followed by an ASCII-greater-than.
//
// Design law chosen here (documented, reversible):
//   NEUTRALIZE = eliminate the delimiter codepoints themselves.
//   Every vertical bar and every ASCII less-than in the input is rewritten to a
//   visible bracketed escape; every well-formed marker (delimiter-open, a short
//   token run, delimiter-close) collapses to one compact readable escape naming
//   the run instead of two.
//
// Two properties follow, and both are what the law's evidence actually needs:
//   1. OUTPUT INVARIANT — the result contains no vertical-bar and no ASCII
//      less-than codepoint at all. Therefore no delimiter form can exist in it.
//   2. CONCAT-CLOSED — because a neutralized segment contributes neither of the
//      two codepoints, concatenating any number of neutralized segments can never
//      re-form a delimiter. This is what protects chunked prompts: masking whole
//      words does not, since tokenization reassembles split spellings (G16's own
//      finding).
//   3. IDEMPOTENT — a second pass sees neither codepoint, so it is the identity.
//
// Over-neutralization is deliberate: plain prose pipes and comparison operators
// inside fuel also get escaped. Failing safe toward a mangled-but-inert prompt is
// the honest trade under G16's evidence (five premature turn terminations from
// transcript-shaped marker text); quality tuning of the escape scope is a lead
// call, not an executor call, and narrowing it is a one-constant change.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace fleet {
namespace scrub {

// The two delimiter codepoints, as numbers on purpose (never as literals here).
constexpr unsigned char kCodepointLt = 0x3c;   // ASCII less-than
constexpr unsigned char kCodepointVert = 0x7c; // vertical bar

// Longest token run accepted between the delimiters before the pair is treated
// as stray delimiter halves instead of one marker. Bounds work on adversarial
// fuel and is far above any real vocabulary token length.
constexpr std::size_t kMaxTokenRun = 64;

// Result of a neutralization pass: the escaped text plus honest counts, so a
// caller can report what was observed instead of a bare success flag (honesty
// law: no unobserved result is ever reported).
struct Outcome {
    std::string text;        // neutralized text (see output invariant above)
    std::size_t markers = 0; // full marker forms collapsed (open+run+close)
    std::size_t halves = 0;  // stray open/close pairs, unmatched by a closer
    std::size_t chars = 0;   // bare delimiter codepoints escaped one at a time
    bool changed() const { return markers || halves || chars; }
};

// The neutralizer. Pure: no I/O, no globals, no locale, no allocation beyond
// the result. Never fails; there is nothing to refuse, escaping is total.
Outcome neutralize(std::string_view in);

// Convenience: text only.
std::string escape(std::string_view in);

// Post-condition check used by the suite and by generate-site guards: true iff
// the text carries neither delimiter codepoint, i.e. it is safe to hand to a
// prompt builder and safe under concatenation with any other checked text.
bool isNeutral(std::string_view text);

// Replacement written in place of any vocabulary hit. Bracket text only, so it
// can never itself carry a delimiter codepoint.
constexpr std::string_view kVocabToken = "[vocab]";

// Pre-pass used by escapeVocab, exposed for testing: replaces every occurrence
// of every vocabulary entry (longest match wins, left to right) with
// kVocabToken, applying the same contract validation as escapeVocab. On refusal
// `out` is left empty.
bool scratchVocab(std::string_view in, const std::vector<std::string>& vocab,
                  std::string& out);

// Vocabulary-aware pre-pass. A tokenizer may declare specials whose bytes do not
// use either delimiter codepoint; those survive the codepoint rule, so a caller
// that knows its model's special vocabulary passes the literal token bytes here
// and they are replaced first, by longest-match-wins.
//
// Contract on `vocab` (deliberately enforced, since a wrong entry is a silent
// scrub failure):
//   - every entry must be non-empty,
//   - every entry must be at most kMaxTokenRun bytes,
//   - entries equal to the empty string or duplicated are rejected by returning
//     false and clearing `out` (a refusal never carries a stale result).
// Callers construct the bytes; this file never spells any of them out.
bool escapeVocab(std::string_view in, const std::vector<std::string>& vocab,
                 std::string& out);

} // namespace scrub
} // namespace fleet

#endif // FLEET_CORE_SCRUB_HPP
