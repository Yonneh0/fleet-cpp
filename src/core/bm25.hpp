#pragma once
// fleetcore BM25 — the hand-rolled inverted index (PLAN §2 L54-55 verbatim:
// "Recall is a **hand-rolled BM25 inverted index in C++**; SQLite/FTS5 only if
// the operator later OKs the package"). The §2 fleetcore row (L51) names BM25 a
// fleetcore component: JSON-RPC framing, honesty types, TOML, safety gate,
// HTTP, SSH, BM25. Zero dependencies beyond the standard library; this header
// knows nothing about claims, tiers, or the store — it indexes (id, text)
// pairs and ranks them.
//
// Link law (Makefile 4648b669f732/62L confirmed = box): src/core/bm25.cpp falls
// inside the CORE_SRCS wildcard, so fleet-test AND the memoryd link pick it up
// with zero Makefile edits — the same no-edit landing as core/auth.cpp (§13
// P1.ag / auth.hpp:38-39). No main() here (test.cpp reverse trap avoided).
//
// Honest-return law (same shape as core/auth.* and core/store.*): nothing here
// prints, exits, or logs. Pure data in, pure data out.
//
// PARAMETERS (the plan names BM25 but pins no scoring parameters; k defaults
// and the context budget were RULED 2026-12-02 — notes §RULES/P3-OQ-08 — and
// live in the service config, not here. The scoring choices below remain
// flagged choices: the lead can re-rule any number without touching the
// interface):
//   * k1 = 1.2, b = 0.75 (the canonical Okapi/Robertson-Walker defaults).
//   * idf form: log(1 + (N - df + 0.5) / (df + 0.5)) — the Lucene non-negative
//     variant, so an unseen-in-corpus term can never contribute a negative term.
//   * Token law: a token is a maximal run of ASCII [0-9A-Za-z] bytes,
//     lowercased; every other byte is a separator. [LEAD-RULED 2026-12-02 —
//     P3-OQ-09]: accepted as the honest P3 limitation; multi-script (CJK)
//     recall is a P7 golden-driven upgrade.
//   * Tie-break: score DESC then id ASC — the plan's "deterministic" law
//     (§4 L103) applied to ranking: the same corpus and query always answer
//     byte-identical.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fleet::bm25 {

inline constexpr double kK1 = 1.2;
inline constexpr double kB = 0.75;

struct Hit {
  std::string id;
  double score = 0.0;  // Okapi BM25; > 0 for every returned hit
};

// Tokenize per the token law above. Returns terms in text order (duplicates
// kept — the index counts term frequency; search() deduplicates query terms).
std::vector<std::string> tokenize(std::string_view text);

class Index {
 public:
  // The only mutation: a full rebuild from (id, text) pairs. P3 corpus scale
  // (the P2 store's views/claims lines) makes a full rebuild cheaper than
  // incremental bookkeeping, and it cannot drift (flagged design choice).
  // ids are taken as given (the caller enforces claim-id law).
  void rebuild(std::vector<std::pair<std::string, std::string>> docs);

  std::size_t doc_count() const { return doc_len_.size(); }
  std::size_t term_count() const { return postings_.size(); }

  // Top-k by score DESC, id ASC. k == 0 answers empty. k > match count answers
  // all matches. Only terms that occur in the corpus contribute.
  std::vector<Hit> search(std::string_view query, std::size_t k) const;

 private:
  struct Posting {
    std::uint32_t doc = 0;  // index into ids_
    std::uint32_t tf = 0;   // term frequency in that doc
  };

  std::vector<std::string> ids_;
  std::vector<std::uint32_t> doc_len_;
  double avg_len_ = 0.0;
  std::map<std::string, std::vector<Posting>> postings_;  // term -> docs (df = size)
};

}  // namespace fleet::bm25
