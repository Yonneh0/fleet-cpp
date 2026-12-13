// p4gold2 ck-3a - route PURE-surface cases (11). Suite law: these test the
// header-only invariants (fuelBlock/routeBlock/parse/claimLine/routeKeeps);
// the templated-prompt shape is certified by --print-prompt-hex + the ck-3b
// gold gate, NOT here (fleet-test links zero llama; wrapChat cases are dead).
#include "runner/route.hpp"

#include "core/scrub.hpp"
#include "core/test.hpp"

#include <string>

namespace {

const char* const kChunk = "Acme Corp reported revenue of 4.2 million USD on March 3, 2024.\n"
                           "The CEO was quoted saying the deal closed at noon.\n";

} // namespace

FLEET_CASE(runner_route, fuelblock_deterministic_and_framed) {
  const std::string a = fleet::runner::fuelBlock(kChunk, "job-a", 0, 2);
  const std::string b = fleet::runner::fuelBlock(kChunk, "job-a", 0, 2);
  FLEET_CHECK_EQ(a, b); // determinism: byte-identical, same inputs
  FLEET_CHECK(a.find("FUEL_BEGIN") != std::string::npos);
  FLEET_CHECK(a.find("FUEL_END") != std::string::npos);
  FLEET_CHECK(a.find("JSONL") != std::string::npos);
}

FLEET_CASE(runner_route, fuelblock_chunk_verbatim_meta_line) {
  const std::string a = fleet::runner::fuelBlock(kChunk, "job-42", 1, 3);
  FLEET_CHECK(a.find(kChunk) != std::string::npos); // chunk lossless inside
  FLEET_CHECK(a.find("FUEL_JOB job-42 1/3") != std::string::npos);
  FLEET_CHECK(a.compare(a.size() - 8, 8, "FUEL_END") == 0);
}

FLEET_CASE(runner_route, fuelblock_overhead_bounded) {
  const std::string a = fleet::runner::fuelBlock(kChunk, "j", 0, 1);
  FLEET_CHECK(a.size() > std::string(kChunk).size());
  FLEET_CHECK(a.size() - std::string(kChunk).size() < 4096); // pinned cap
}

FLEET_CASE(runner_route, parseclaims_accepts_verified_quote) {
  const std::string out = "{\"claim\":\"Acme revenue was 4.2 million USD\",\"quote\":\"revenue of "
                          "4.2 million USD\",\"scope\":\"finance\"}\n";
  const auto rep = fleet::runner::parseClaims(out, kChunk);
  FLEET_CHECK_EQ(rep.lines, 1u);
  FLEET_CHECK_EQ(rep.claims.size(), 1u);
  FLEET_CHECK_EQ(rep.rejected_quote, 0u);
  FLEET_CHECK_EQ(rep.claims[0].quote, std::string("revenue of 4.2 million USD"));
}

FLEET_CASE(runner_route, parseclaims_rejects_unverified_quote) {
  const std::string out =
      "{\"claim\":\"Fabricated fact\",\"quote\":\"not present in fuel\",\"scope\":\"x\"}\n";
  const auto rep = fleet::runner::parseClaims(out, kChunk);
  FLEET_CHECK_EQ(rep.claims.size(), 0u); // OQ-46: rejected BEFORE ingest
  FLEET_CHECK_EQ(rep.rejected_quote, 1u);
}

FLEET_CASE(runner_route, parseclaims_counts_malformed_keeps_good) {
  const std::string out = "garbage line\n"
                          "{\"claim\" truncated\n"
                          "{\"claim\":\"CEO deal closed at noon\",\"quote\":\"deal closed at "
                          "noon\",\"scope\":\"events\"}\n";
  const auto rep = fleet::runner::parseClaims(out, kChunk);
  FLEET_CHECK_EQ(rep.lines, 3u);
  FLEET_CHECK_EQ(rep.malformed, 2u);
  FLEET_CHECK_EQ(rep.claims.size(), 1u);
}

FLEET_CASE(runner_route, parseclaims_empty_output_honest_zero) {
  const auto rep = fleet::runner::parseClaims("", kChunk);
  FLEET_CHECK_EQ(rep.lines, 0u);
  FLEET_CHECK_EQ(rep.claims.size(), 0u);
  FLEET_CHECK_EQ(rep.malformed, 0u);
  FLEET_CHECK_EQ(rep.rejected_quote, 0u);
}

FLEET_CASE(runner_route, parseclaims_rejects_unterminated_object) {
  // The line runs out after the last value: the object never closed with '}'.
  // That is a malformed line, not a claim — the codec must refuse it rather
  // than wave the missing brace through.
  const std::string out =
      "{\"claim\":\"Acme revenue was 4.2 million USD\",\"quote\":\"revenue of 4.2 million USD\"\n";
  const auto rep = fleet::runner::parseClaims(out, kChunk);
  FLEET_CHECK_EQ(rep.lines, 1u);
  FLEET_CHECK_EQ(rep.malformed, 1u);
  FLEET_CHECK_EQ(rep.claims.size(), 0u);
}

FLEET_CASE(runner_route, claimline_roundtrip_escapes) {
  fleet::runner::Claim c;
  c.claim = std::string("He said \"hi\"\nn = 1\\1 \xc3\xa9"); // quotes, LF, BS, UTF-8
  c.quote = std::string("tab\there");
  c.scope = "misc";
  const std::string line = fleet::runner::claimLine(c);
  fleet::runner::Claim back;
  FLEET_CHECK(fleet::runner::parseClaimLine(line, back));
  FLEET_CHECK_EQ(back.claim, c.claim);
  FLEET_CHECK_EQ(back.quote, c.quote);
  FLEET_CHECK_EQ(back.scope, c.scope);
}

FLEET_CASE(runner_route, routeblock_preview_and_verdicts) {
  const std::string big(20000, 'x');
  std::string big_lines;
  for (int i = 0; i < 400; ++i)
    big_lines += "line " + std::to_string(i) + "\n";
  const std::string blk = fleet::runner::routeBlock(big_lines, 512);
  FLEET_CHECK(blk.find("YES or NO") != std::string::npos);
  FLEET_CHECK(blk.size() < 512 + 256); // preview bounded, not whole chunk
  bool def = false;
  FLEET_CHECK(fleet::runner::routeKeeps(" YES\n", def) && !def);
  FLEET_CHECK(!fleet::runner::routeKeeps("no.", def) && !def);
  FLEET_CHECK(fleet::runner::routeKeeps("maybe", def) && def); // honest default
}

FLEET_CASE(runner_route, decoded_quote_maps_to_raw_fuel) {
  // Contract (extract.cpp checkQuote/verifiedQuote): chunk param = RAW fuel.
  // The model saw the neutralized form and quotes it back; decodeNeutral
  // must recover the raw substring and the claim must land raw bytes.
  const std::string raw = "temp below < threshold at noon\n";
  const std::string shown = fleet::scrub::escape(raw);
  FLEET_CHECK(!shown.empty());
  FLEET_CHECK(shown != raw); // delimiter codepoint WAS escaped (measured)
  const std::string out = "{\"claim\":\"temp below threshold\",\"quote\":\"" +
                          fleet::runner::jsonEscape(shown) + "\",\"scope\":\"w\"}\n";
  const auto rep = fleet::runner::parseClaims(out, raw);
  FLEET_CHECK_EQ(rep.claims.size(), 1u);
  FLEET_CHECK_EQ(rep.claims[0].quote, raw); // raw fuel bytes land, never escapes
}
