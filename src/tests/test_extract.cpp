// Chunker + verified-quote gate suite (OQ-40 chunking law, OQ-46 quote law).
//
// Any fixture carrying delimiter bytes is assembled from hex at runtime, and
// raw-fuel comparisons use FLEET_CHECK (message carries only the expression),
// never FLEET_CHECK_EQ (which prints the values).

#include "core/extract.hpp"
#include "core/scrub.hpp"
#include "core/test.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace {

constexpr unsigned char kLt = 0x3c;
constexpr unsigned char kGt = 0x3e;
constexpr unsigned char kVb = 0x7c;

std::string mk(std::initializer_list<int> bs) {
    std::string s;
    for (int b : bs) s.push_back(static_cast<char>(static_cast<unsigned char>(b)));
    return s;
}
std::string markerOf(const std::string& run) {
    return mk({kLt, kVb}) + run + mk({kVb, kGt});
}
std::string lines(int n, const std::string& each) {
    std::string s;
    for (int i = 0; i < n; ++i) s += each;
    return s;
}

} // namespace

FLEET_CASE(extract, empty_fuel_yields_no_chunks) {
    const fleet::extract::SplitResult r = fleet::extract::splitLines(std::string());
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(0));
    FLEET_CHECK_EQ(r.lines, std::size_t(0));
}

FLEET_CASE(extract, single_line_is_one_chunk) {
    const std::string fuel = "one line\n";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(1));
    FLEET_CHECK_EQ(r.lines, std::size_t(1));
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == fuel);
}

FLEET_CASE(extract, reassembly_is_byte_identical) {
    const std::string fuel = "alpha\nbeta\ngamma\n";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel, {8});
    FLEET_CHECK(r.ok());
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == fuel);
    FLEET_CHECK(r.chunks.size() >= 3);
}

FLEET_CASE(extract, cap_boundary_exactly_fits_one_chunk) {
    // two 3-byte lines = 6 bytes total; cap 6 fits both in one chunk.
    const fleet::extract::SplitResult r = fleet::extract::splitLines("ab\ncd\n", {6});
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(1));
}

FLEET_CASE(extract, one_byte_over_cap_splits) {
    // Same fuel, cap 5: the second line no longer fits, so it opens chunk two.
    const fleet::extract::SplitResult r = fleet::extract::splitLines("ab\ncd\n", {5});
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(2));
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == std::string("ab\ncd\n"));
}

FLEET_CASE(extract, missing_trailing_newline_is_not_dropped) {
    const std::string fuel = "a\nb";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.lines, std::size_t(2));
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == fuel);
}

FLEET_CASE(extract, carriage_return_is_data_not_boundary) {
    // Boundary law is the break byte only, so a CR stays inside its line and the
    // line count reflects break bytes, not rendered lines.
    const std::string fuel = mk({'a', 0x0d, 0x0a, 'b', 0x0a});
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.lines, std::size_t(2));
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == fuel);
}

FLEET_CASE(extract, oversized_line_refuses_input) {
    const std::string fuel = lines(1000, "x") + "\n"; // 1001 bytes > 16384? no
    const fleet::extract::SplitResult fits = fleet::extract::splitLines(fuel);
    FLEET_CHECK(fits.ok());
    const std::string big = lines(fleet::extract::kMaxChunkBytes + 1, "y") + "\n";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(big);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(r.oversized_line);
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(0));
    FLEET_CHECK(r.oversized_bytes > fleet::extract::kMaxChunkBytes);
}

FLEET_CASE(extract, oversized_line_reports_its_index) {
    const std::string big = lines(20, "z");
    const std::string fuel = "a\nb\n" + big + "\nc\n";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel, {16});
    FLEET_CHECK(!r.ok());
    FLEET_CHECK_EQ(r.oversized_index, std::size_t(2));
    FLEET_CHECK_EQ(r.oversized_bytes, std::size_t(21)); // 20 z + break
}

FLEET_CASE(extract, chunk_math_on_uniform_small_lines) {
    // 1000 lines of 20 bytes, cap 200 -> 10 lines per chunk -> 100 chunks.
    const std::string each = std::string(19, 'q') + "\n";
    const std::string fuel = lines(1000, each);
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel, {200});
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(100));
    FLEET_CHECK_EQ(r.lines, std::size_t(1000));
    for (const std::string& c : r.chunks) FLEET_CHECK(c.size() <= 200);
    FLEET_CHECK(fleet::extract::joinChunks(r.chunks) == fuel);
}

FLEET_CASE(extract, default_cap_is_the_ruled_ingest_bound) {
    FLEET_CHECK_EQ(fleet::extract::kMaxChunkBytes, std::size_t(16384));
    // An unset option must not mean "unlimited-by-zero" nor refuse everything.
    fleet::extract::ChunkOptions opt;
    opt.max_bytes = 0;
    const std::string fuel = lines(100, "w") + "\n";
    const fleet::extract::SplitResult r = fleet::extract::splitLines(fuel, opt);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(r.chunks.size(), std::size_t(1));
}

FLEET_CASE(extract, raw_substring_quote_accepted) {
    const std::string chunk = "the witness said the pump failed at 03:12\n";
    FLEET_CHECK(fleet::extract::checkQuote("the pump failed", chunk) ==
                fleet::extract::QuoteOrigin::kRaw);
}

FLEET_CASE(extract, invented_quote_rejected) {
    const std::string chunk = "the witness said the pump failed at 03:12\n";
    FLEET_CHECK(fleet::extract::checkQuote("the pump was replaced at dawn", chunk) ==
                fleet::extract::QuoteOrigin::kAbsent);
    std::string stored = "sentinel";
    FLEET_CHECK(!fleet::extract::verifiedQuote("the pump was replaced", chunk, stored));
    FLEET_CHECK_EQ(stored, std::string());
}

FLEET_CASE(extract, empty_quote_is_never_evidence) {
    const std::string chunk = "anything at all\n";
    FLEET_CHECK(fleet::extract::checkQuote(std::string(), chunk) ==
                fleet::extract::QuoteOrigin::kAbsent);
    FLEET_CHECK(fleet::extract::checkQuote("anything", std::string()) ==
                fleet::extract::QuoteOrigin::kAbsent);
}

FLEET_CASE(extract, escaped_quote_matches_the_fuel_it_came_from) {
    // Fuel holds a bare less-than; the model saw the neutralized form and
    // quotes that form back. The gate must still accept it, and the stored
    // quote must be the fuel's own bytes.
    const std::string chunk = "threshold " + mk({kLt}) + " 5 percent noted\n";
    const std::string escaped_quote = "threshold [lt] 5 percent";
    FLEET_CHECK(fleet::extract::checkQuote(escaped_quote, chunk) ==
                fleet::extract::QuoteOrigin::kDecoded);
    std::string stored;
    FLEET_CHECK(fleet::extract::verifiedQuote(escaped_quote, chunk, stored));
    FLEET_CHECK(stored == "threshold " + mk({kLt}) + " 5 percent");
}

FLEET_CASE(extract, marker_bearing_quote_round_trips) {
    // A chunk that genuinely contains a vocabulary marker (assembled from
    // bytes): a model quoting the neutralized text returns the collapsed form,
    // which must decode back onto the real bytes.
    const std::string chunk = "x " + markerOf("im_end") + " y\n";
    const std::string escaped_quote = "x [tok:im_end] y";
    FLEET_CHECK(fleet::extract::checkQuote(escaped_quote, chunk) ==
                fleet::extract::QuoteOrigin::kDecoded);
    std::string stored;
    FLEET_CHECK(fleet::extract::verifiedQuote(escaped_quote, chunk, stored));
    FLEET_CHECK(stored == "x " + markerOf("im_end") + " y");
    // And the stored evidence contains the marker bytes, never the escape.
    FLEET_CHECK(stored.find("[tok:") == std::string::npos);
}

FLEET_CASE(extract, quote_spanning_lines_accepted) {
    const std::string chunk = "first line\nsecond line\nthird\n";
    FLEET_CHECK(fleet::extract::checkQuote("second line\nthird", chunk) ==
                fleet::extract::QuoteOrigin::kRaw);
}

FLEET_CASE(extract, decoder_is_inverse_of_neutralizer) {
    const std::vector<std::string> nasty = {
        std::string("plain prose with no escapes"),
        "a" + mk({kLt}) + "b" + mk({kVb}) + "c",
        markerOf("im_start") + "body" + markerOf("im_end"),
        mk({kLt, kVb}) + mk({kVb, kGt}),
        "line\nwith\nbreaks\n",
        std::string(30, 'z'),
    };
    for (const std::string& s : nasty) {
        const std::string round = fleet::extract::decodeNeutral(fleet::scrub::escape(s));
        FLEET_CHECK(round == s);
    }
}

FLEET_CASE(extract, escape_names_in_fuel_are_a_documented_collision) {
    // Honest limit of the bracket escape scheme: fuel that already spells one of
    // this lane's escape names decodes as if it had been escaped, so the
    // round-trip is not a bijection on arbitrary fuel. The gate does not depend
    // on it — acceptance is always proved by finding the bytes in the chunk —
    // and a claim whose stored quote hits this case is still verified evidence,
    // just via the raw path. Recorded instead of papered over.
    const std::string fuel = "[lt] spelled literally in the fuel\n";
    const std::string round = fleet::extract::decodeNeutral(fleet::scrub::escape(fuel));
    FLEET_CHECK(round != fuel);
    // Raw path still accepts the literal text.
    FLEET_CHECK(fleet::extract::checkQuote("[lt] spelled literally", fuel) ==
                fleet::extract::QuoteOrigin::kRaw);
}

FLEET_CASE(extract, decoder_leaves_unknown_brackets_visible) {
    FLEET_CHECK_EQ(fleet::extract::decodeNeutral(std::string("[not-an-escape]")),
                   std::string("[not-an-escape]"));
    FLEET_CHECK_EQ(fleet::extract::decodeNeutral(std::string("[tok:]")),
                   std::string("[tok:]"));
    // A vocabulary hit stands for bytes this side does not know.
    FLEET_CHECK_EQ(fleet::extract::decodeNeutral(std::string("[vocab]")),
                   std::string("[vocab]"));
}

FLEET_CASE(extract, gate_rejects_quote_from_a_different_chunk) {
    const std::string chunk_a = "alpha notes about the valve\n";
    const std::string chunk_b = "beta notes about the valve\n";
    FLEET_CHECK(fleet::extract::checkQuote("alpha notes", chunk_b) ==
                fleet::extract::QuoteOrigin::kAbsent);
    FLEET_CHECK(fleet::extract::checkQuote("alpha notes", chunk_a) ==
                fleet::extract::QuoteOrigin::kRaw);
}
