// fleetcore BM25 — P3 implementation. The law and every flagged assumption
// live in core/bm25.hpp. Nothing here prints, exits, or throws: all arithmetic
// is bounded by construction (corpus sizes are size_t counts of already-held
// strings; scores are finite sums of finite terms).

#include "core/bm25.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace fleet::bm25 {

std::vector<std::string> tokenize(std::string_view text) {
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < text.size()) {
    // A token starts at the first ASCII-alnum byte...
    while (i < text.size()) {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z')) {
        break;
      }
      ++i;
    }
    if (i >= text.size()) break;
    // ...and runs until the first non-alnum byte, lowercased as it goes.
    std::string tok;
    while (i < text.size()) {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      if (c >= '0' && c <= '9') {
        tok.push_back(static_cast<char>(c));
      } else if (c >= 'A' && c <= 'Z') {
        tok.push_back(static_cast<char>(c - 'A' + 'a'));
      } else if (c >= 'a' && c <= 'z') {
        tok.push_back(static_cast<char>(c));
      } else {
        break;
      }
      ++i;
    }
    out.push_back(std::move(tok));
  }
  return out;
}

void Index::rebuild(std::vector<std::pair<std::string, std::string>> docs) {
  postings_.clear();
  ids_.clear();
  doc_len_.clear();
  ids_.reserve(docs.size());
  doc_len_.reserve(docs.size());
  for (std::size_t d = 0; d < docs.size(); ++d) {
    ids_.push_back(docs[d].first);
    const std::vector<std::string> terms = tokenize(docs[d].second);
    // tf within one doc: sort the doc's terms, then run-length them into
    // postings. O(t log t) per doc, no hash containers, deterministic.
    std::vector<std::string> sorted = terms;
    std::sort(sorted.begin(), sorted.end());
    std::size_t p = 0;
    while (p < sorted.size()) {
      std::size_t q = p + 1;
      while (q < sorted.size() && sorted[q] == sorted[p]) ++q;
      postings_[sorted[p]].push_back(
          Posting{static_cast<std::uint32_t>(d), static_cast<std::uint32_t>(q - p)});
      p = q;
    }
    doc_len_.push_back(static_cast<std::uint32_t>(terms.size()));
  }
  // docs are fully indexed or the call never happened; avg only when non-empty.
  const std::uint64_t total =
      std::accumulate(doc_len_.begin(), doc_len_.end(), std::uint64_t{0});
  avg_len_ = doc_len_.empty() ? 0.0
                              : static_cast<double>(total) /
                                    static_cast<double>(doc_len_.size());
}

std::vector<Hit> Index::search(std::string_view query, std::size_t k) const {
  std::vector<Hit> out;
  if (ids_.empty() || k == 0) return out;

  // Distinct query terms, text order irrelevant here: dedup via the sorted
  // copy so each term scores once (BM25 standard; tf of the QUERY does not
  // enter the formula).
  std::vector<std::string> qterms = tokenize(query);
  std::sort(qterms.begin(), qterms.end());
  qterms.erase(std::unique(qterms.begin(), qterms.end()), qterms.end());
  if (qterms.empty()) return out;

  std::vector<double> score(ids_.size(), 0.0);
  const double n = static_cast<double>(ids_.size());
  bool any = false;
  for (const std::string& t : qterms) {
    const auto it = postings_.find(t);
    if (it == postings_.end()) continue;
    const double df = static_cast<double>(it->second.size());
    const double idf = std::log(1.0 + (n - df + 0.5) / (df + 0.5));
    // idf >= 0 by the non-negative form above (assumption pinned in the header).
    for (const Posting& p : it->second) {
      const double tf = static_cast<double>(p.tf);
      const double dl = static_cast<double>(doc_len_[p.doc]);
      const double denom =
          tf + kK1 * (1.0 - kB + kB * dl / (avg_len_ == 0.0 ? 1.0 : avg_len_));
      score[p.doc] += idf * (tf * (kK1 + 1.0)) / denom;
      any = true;
    }
  }
  if (!any) return out;

  // Collect positive scores, then order score DESC, id ASC. ids are unique,
  // so the order is total (same corpus + same query = byte-identical results).
  out.reserve(ids_.size());
  for (std::size_t d = 0; d < ids_.size(); ++d) {
    if (score[d] > 0.0) out.push_back(Hit{ids_[d], score[d]});
  }
  std::sort(out.begin(), out.end(), [](const Hit& a, const Hit& b) {
    if (a.score != b.score) return a.score > b.score;
    return a.id < b.id;
  });
  if (out.size() > k) out.resize(k);
  return out;
}

}  // namespace fleet::bm25
