#ifndef FLEET_CORE_EXTRACT_HPP
#define FLEET_CORE_EXTRACT_HPP

// Runner-side extraction primitives: fuel chunking and the verified-quote gate.
//
// Law traces (lead rulings 2026-12-02, this lane):
//   OQ-40 — "Chunking: split ONLY on line boundaries, each chunk <= 16384 B
//           (the named ingest cap), carry env_sha per chunk."
//   OQ-46 — "RUNNER mints verified quotes: it holds the fuel bytes, so quote
//           not substring-of-that-chunk = REJECT claim before ingest (never
//           trust model echo)."
// Both are stated as pure transforms over bytes. Nothing here reads files,
// opens sockets, or touches a model, which is what makes the gate testable at
// all (OQ-41's fixture bar runs on exactly these functions).

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace fleet {
namespace extract {

// The ingest text cap, ruled once by the lead and named here so the number has
// one home. A chunk that would exceed it is a refusal, never a silent split.
constexpr std::size_t kMaxChunkBytes = 16384;

// Longest collapsed-marker name the decoder will expand, mirroring the
// neutralizer's own bound (fleet::scrub::kMaxTokenRun). Kept as its own
// constant so the decoder is bounded even on hand-written fuel.
constexpr std::size_t kMaxTokenRunName = 64;

// Line boundary law: '\n' is the ONLY boundary. Carriage returns are ordinary
// fuel bytes and travel inside lines, so reassembly is byte-lossless.
constexpr char kLineBreak = '\n';

struct ChunkOptions {
    std::size_t max_bytes = kMaxChunkBytes;
};

// A single line of fuel, with its terminator kept (lossless rule).
struct Line {
    std::string_view text; // includes the trailing break when the fuel had one
    std::size_t index = 0; // 0-based position in the fuel
};

struct SplitResult {
    std::vector<std::string> chunks; // join(chunks) == fuel, byte for byte
    std::size_t lines = 0;           // total lines seen in the fuel
    // Refusal detail: a single line longer than max_bytes cannot be honored by
    // a line-boundary-only chunker. Splitting it would break the ruling; the
    // honest answer is to refuse the input (runner exit class 2, input-invalid).
    bool oversized_line = false;
    std::size_t oversized_index = 0;
    std::size_t oversized_bytes = 0;
    bool ok() const { return !oversized_line; }
};

// Line-boundary chunker. Pure: no allocation surprises beyond the result, no
// locale, no reading of anything outside `fuel`.
SplitResult splitLines(std::string_view fuel, const ChunkOptions& opt = {});

// Lossless-join helper, exposed so the suite (and any caller) can assert
// reassembly instead of trusting the chunker's bookkeeping.
std::string joinChunks(const std::vector<std::string>& chunks);

// Where a model-returned quote came from. The two accepted answers differ in
// HOW the quote matched, which is honest reporting, not two grades of truth.
enum class QuoteOrigin {
    kAbsent = 0, // not in this chunk: REJECT the claim before ingest (OQ-46)
    kRaw = 1,    // literal substring of the chunk as it sits on disk
    kDecoded = 2 // substring once G16 neutralization escapes are decoded
};

// The OQ-46 gate. `chunk` is the raw fuel bytes the model was shown (after G16
// neutralization — which is why kDecoded exists: a model quoting from
// neutralized text returns escapes, and the honest check is against the fuel
// those escapes stand for). An empty quote is never a match: an empty string is
// trivially a substring of everything, and "summary-only is illegal" (PLAN §3).
QuoteOrigin checkQuote(std::string_view quote, std::string_view chunk);

// Reverse of the neutralizer's bracket escapes: the visible escape forms go
// back to the bytes they represent, including a collapsed marker form.
// Unknown bracket text passes through untouched.
std::string decodeNeutral(std::string_view escaped);

// Convenience for the caller that only wants the accept/reject verb plus the
// quote bytes to store: on accept, `fuel_quote` holds the RAW fuel substring
// (never the model's escaped spelling), so what lands in the queue is evidence
// in the store's own bytes.
bool verifiedQuote(std::string_view quote, std::string_view chunk,
                   std::string& fuel_quote);

} // namespace extract
} // namespace fleet

#endif // FLEET_CORE_EXTRACT_HPP
