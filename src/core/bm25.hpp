#pragma once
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
  double score = 0.0; // Okapi BM25; > 0 for every returned hit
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
    std::uint32_t doc = 0; // index into ids_
    std::uint32_t tf = 0;  // term frequency in that doc
  };

  std::vector<std::string> ids_;
  std::vector<std::uint32_t> doc_len_;
  double avg_len_ = 0.0;
  std::map<std::string, std::vector<Posting>> postings_; // term -> docs (df = size)
};

} // namespace fleet::bm25
