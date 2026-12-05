// G16 neutralizer suite. See core/scrub.hpp for the law and the three
// properties under test.
//
// FIXTURE LAW (G16 transcript hygiene): no delimiter pair and no marker spelling
// is typed anywhere in this file, source text or comments. Every adversarial
// input is assembled from hex codepoints at runtime.
//
// ASSERTION LAW: FLEET_CHECK_EQ prints the compared VALUES into its failure
// message, so it is used only on counts, booleans, and already-neutralized
// output. Raw adversarial inputs are compared with FLEET_CHECK, whose message
// carries only the expression text — a failing run can never spray delimiter
// bytes into the suite log (which is itself transcript-shaped text).

#include "core/scrub.hpp"

#include "core/test.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace {

constexpr unsigned char kLt = 0x3c;   // less-than
constexpr unsigned char kGt = 0x3e;   // greater-than
constexpr unsigned char kVb = 0x7c;   // vertical bar

std::string mk(std::initializer_list<int> bs) {
    std::string s;
    s.reserve(bs.size());
    for (int b : bs) s.push_back(static_cast<char>(static_cast<unsigned char>(b)));
    return s;
}

// An open delimiter pair, from bytes.
std::string openPair() { return mk({kLt, kVb}); }
// A close delimiter pair, from bytes.
std::string closePair() { return mk({kVb, kGt}); }
// A full marker with the given run assembled from bytes.
std::string marker(const std::string& run) {
    return openPair() + run + closePair();
}
std::string rep(char c, std::size_t n) { return std::string(n, c); }

} // namespace

FLEET_CASE(scrub, empty_input_is_identity) {
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(std::string());
    FLEET_CHECK_EQ(o.text.size(), std::size_t(0));
    FLEET_CHECK_EQ(o.markers, std::size_t(0));
    FLEET_CHECK_EQ(o.halves, std::size_t(0));
    FLEET_CHECK_EQ(o.chars, std::size_t(0));
    FLEET_CHECK(!o.changed());
    FLEET_CHECK(fleet::scrub::isNeutral(o.text));
}

FLEET_CASE(scrub, plain_ascii_untouched) {
    const std::string in = "hello world 42\nsecond line\ttab\n";
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK(o.text == in);
    FLEET_CHECK(!o.changed());
}

FLEET_CASE(scrub, bare_less_than_escaped) {
    const std::string in = mk({kLt}) + "b";
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("[lt]b"));
    FLEET_CHECK_EQ(o.chars, std::size_t(1));
    FLEET_CHECK(o.markers == 0 && o.halves == 0);
    FLEET_CHECK(fleet::scrub::isNeutral(o.text));
}

FLEET_CASE(scrub, bare_vertical_bar_escaped) {
    const std::string in = "a" + mk({kVb}) + "b";
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("a[vert]b"));
    FLEET_CHECK_EQ(o.chars, std::size_t(1));
    FLEET_CHECK(fleet::scrub::isNeutral(o.text));
}

FLEET_CASE(scrub, full_marker_collapses_once) {
    // The begin-of-turn vocabulary marker class, assembled from bytes:
    // open pair + "im_start" + close pair.
    const std::string in = marker("im_start");
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("[tok:im_start]"));
    FLEET_CHECK_EQ(o.markers, std::size_t(1));
    FLEET_CHECK_EQ(o.halves, std::size_t(0));
    FLEET_CHECK(o.text.find_first_of(mk({kLt, kVb})) == std::string::npos);
}

FLEET_CASE(scrub, marker_neutralizes_without_naming) {
    // The scrub must not depend on knowing which vocabulary names are real: any
    // run in the accepted charset collapses the same way.
    const std::string in = marker("zqz_unknown_special");
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("[tok:zqz_unknown_special]"));
    FLEET_CHECK_EQ(o.markers, std::size_t(1));
}

FLEET_CASE(scrub, open_pair_without_close_is_stray) {
    const std::string in = openPair() + "abc";
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("[open]abc"));
    FLEET_CHECK_EQ(o.halves, std::size_t(1));
    FLEET_CHECK_EQ(o.markers, std::size_t(0));
}

FLEET_CASE(scrub, adjacent_pairs_never_swallow_each_other) {
    // open, close, open, close in a row: four independent halves, no
    // accidental full-marker read across the boundary.
    const std::string in = openPair() + closePair() + openPair() + closePair();
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.text, std::string("[open][close][open][close]"));
    FLEET_CHECK_EQ(o.halves, std::size_t(4));
    FLEET_CHECK_EQ(o.markers, std::size_t(0));
}

FLEET_CASE(scrub, marker_run_at_cap_collapses) {
    const std::string run = rep('a', fleet::scrub::kMaxTokenRun);
    const std::string in = marker(run);
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.markers, std::size_t(1));
    FLEET_CHECK_EQ(o.text, "[tok:" + run + "]");
}

FLEET_CASE(scrub, marker_run_over_cap_is_stray_open) {
    // A run longer than any real vocabulary token is not a marker; the open pair
    // still gets neutralized and the run survives as inert text.
    const std::string run = rep('a', fleet::scrub::kMaxTokenRun + 1);
    const std::string in = marker(run);
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.markers, std::size_t(0));
    FLEET_CHECK_EQ(o.halves, std::size_t(2)); // stray open AND stray close
    FLEET_CHECK_EQ(o.text, "[open]" + run + "[close]");
    FLEET_CHECK(o.text.find_first_of(mk({kLt, kVb})) == std::string::npos);
}

FLEET_CASE(scrub, non_token_char_ends_run) {
    // A space inside the run means this is not a vocabulary token.
    const std::string in = openPair() + "a b" + closePair();
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.markers, std::size_t(0));
    FLEET_CHECK_EQ(o.halves, std::size_t(2));
    FLEET_CHECK_EQ(o.text, std::string("[open]a b[close]"));
}

FLEET_CASE(scrub, nul_bytes_and_utf8_pass_through) {
    const std::string in = mk({0x00, 'a', 0xe4, 0xb8, 0xad, 0xff, 0x80});
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK(o.text == in);
    FLEET_CHECK_EQ(o.text.size(), in.size());
    FLEET_CHECK(!o.changed());
    FLEET_CHECK(fleet::scrub::isNeutral(o.text));
}

FLEET_CASE(scrub, high_bytes_are_not_delimiters) {
    std::string in;
    for (int b = 0x80; b <= 0xff; ++b) in.push_back(static_cast<char>(b));
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK(o.text == in);
    FLEET_CHECK(!o.changed());
}

FLEET_CASE(scrub, output_carries_neither_delimiter_codepoint) {
    const std::vector<std::string> nasty = {
        marker("im_start") + "body" + marker("im_end"),
        openPair() + closePair(),
        openPair() + rep('x', 500) + closePair(),
        mk({kLt, kVb, kLt, kVb, kVb, kGt, kGt}),
        "a" + mk({kLt}) + mk({kVb}) + "c",
        std::string(64, static_cast<char>(kVb)),
        std::string(64, static_cast<char>(kLt)),
        marker("endoftext"),
    };
    const std::string forbidden = mk({kLt, kVb});
    for (const std::string& s : nasty) {
        const fleet::scrub::Outcome o = fleet::scrub::neutralize(s);
        FLEET_CHECK(o.text.find_first_of(forbidden) == std::string::npos);
        FLEET_CHECK(fleet::scrub::isNeutral(o.text));
    }
}

FLEET_CASE(scrub, idempotent_on_adversarial_input) {
    const std::string in = marker("im_start") + "hi" + openPair() + mk({kVb}) +
                           "tail" + closePair();
    const fleet::scrub::Outcome first = fleet::scrub::neutralize(in);
    const fleet::scrub::Outcome second = fleet::scrub::neutralize(first.text);
    FLEET_CHECK(first.text == second.text);
    FLEET_CHECK_EQ(second.markers, std::size_t(0));
    FLEET_CHECK_EQ(second.halves, std::size_t(0));
    FLEET_CHECK_EQ(second.chars, std::size_t(0));
    FLEET_CHECK(!second.changed());
    FLEET_CHECK(first.changed());
}

FLEET_CASE(scrub, split_marker_across_chunk_boundary_cannot_reassemble) {
    // The attack class G16 names: the delimiter is split across two chunks, so
    // neither chunk contains a complete marker, yet naive concatenation would
    // form one. Neutralized chunks are concat-closed by construction.
    const std::string left = "head" + mk({kLt});
    const std::string right = mk({kVb}) + "im_start" + closePair() + " body";
    FLEET_CHECK(fleet::scrub::isNeutral(left + right) == false); // raw would be live
    const std::string joined =
        fleet::scrub::escape(left) + fleet::scrub::escape(right);
    FLEET_CHECK(fleet::scrub::isNeutral(joined));
    FLEET_CHECK_EQ(joined, std::string("head[lt][vert]im_start[close] body"));
}

FLEET_CASE(scrub, escaped_text_still_reads_as_the_fuel) {
    // Escaping is visible, not silent: prose stays legible enough for the model
    // to quote from it, which the verified-quote law depends on.
    const std::string in = mk({kLt}) + "b" + mk({kVb}) + "c";
    FLEET_CHECK_EQ(fleet::scrub::escape(in), std::string("[lt]b[vert]c"));
}

FLEET_CASE(scrub, escape_convenience_matches_outcome_text) {
    const std::string in = "x" + marker("q.1") + "y";
    FLEET_CHECK(fleet::scrub::escape(in) == fleet::scrub::neutralize(in).text);
}

FLEET_CASE(scrub, counts_sum_on_compound_input) {
    const std::string in = marker("im_start") + " body " + openPair() +
                           mk({kVb}) + "z" + mk({kLt});
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.markers, std::size_t(1));
    FLEET_CHECK_EQ(o.halves, std::size_t(1));
    FLEET_CHECK_EQ(o.chars, std::size_t(2)); // the stray bar + the bare less-than
    FLEET_CHECK_EQ(o.text, std::string("[tok:im_start] body [open][vert]z[lt]"));
}

FLEET_CASE(scrub, linear_work_on_large_fuel) {
    std::string in;
    in.reserve(200000);
    for (int i = 0; i < 20000; ++i) in += "line of fuel " + mk({kLt}) + "\n";
    in += marker("im_end");
    const fleet::scrub::Outcome o = fleet::scrub::neutralize(in);
    FLEET_CHECK_EQ(o.chars, std::size_t(20000));
    FLEET_CHECK_EQ(o.markers, std::size_t(1));
    FLEET_CHECK_EQ(o.text.size(), std::size_t(360012)); // 20000*(13+4+1) + 12
    FLEET_CHECK(fleet::scrub::isNeutral(o.text));
}

FLEET_CASE(scrub, vocab_hit_replaced_before_codepoint_pass) {
    // A tokenizer special spelled with control bytes that carry neither
    // delimiter codepoint: the codepoint rule alone would miss it, so the
    // vocabulary pass is what catches it. Built from bytes.
    const std::string special = mk({0x01, 'c', 't', 'r', 'l', 0x02});
    const std::string in = "a" + special + "b";
    std::string out;
    const bool ok = fleet::scrub::escapeVocab(in, {special}, out);
    FLEET_CHECK(ok);
    FLEET_CHECK_EQ(out, std::string("a[vocab]b"));
    FLEET_CHECK(out.find(special) == std::string::npos);
}

FLEET_CASE(scrub, vocab_longest_match_wins) {
    const std::string in = "abcd";
    std::string out;
    const bool ok = fleet::scrub::escapeVocab(in, {"ab", "abc"}, out);
    FLEET_CHECK(ok);
    FLEET_CHECK_EQ(out, std::string("[vocab]d"));
}

FLEET_CASE(scrub, vocab_empty_list_is_identity_pass) {
    const std::string in = "a" + mk({kLt}) + "b";
    std::string out;
    FLEET_CHECK(fleet::scrub::escapeVocab(in, {}, out));
    FLEET_CHECK_EQ(out, std::string("a[lt]b"));
}

FLEET_CASE(scrub, vocab_rejects_empty_entry) {
    std::vector<std::string> v;
    v.push_back(std::string());
    std::string out = "sentinel";
    FLEET_CHECK(!fleet::scrub::escapeVocab("x", v, out));
    FLEET_CHECK_EQ(out, std::string());
}

FLEET_CASE(scrub, vocab_rejects_duplicates) {
    std::string out = "sentinel";
    FLEET_CHECK(!fleet::scrub::escapeVocab("x", {"aa", "aa"}, out));
    FLEET_CHECK_EQ(out, std::string());
}

FLEET_CASE(scrub, vocab_rejects_oversize_entry) {
    std::string out = "sentinel";
    const std::string big = rep('q', fleet::scrub::kMaxTokenRun + 1);
    FLEET_CHECK(!fleet::scrub::escapeVocab("x", {big}, out));
    FLEET_CHECK_EQ(out, std::string());
}

FLEET_CASE(scrub, vocab_scratch_exposed_for_callers) {
    const std::string in = "pre" + mk({0x01}) + "post";
    std::string scratch;
    FLEET_CHECK(fleet::scrub::scratchVocab(in, {mk({0x01})}, scratch));
    FLEET_CHECK_EQ(scratch, std::string("pre[vocab]post"));
    // The scratch output still goes through the codepoint pass downstream.
    FLEET_CHECK_EQ(fleet::scrub::escape(scratch), scratch);
}
