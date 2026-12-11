// sampler.cpp — the sampler graph's pure math. No ggml, no seam, no model:
// every function here is a vector map or a draw, testable on any box with a
// compiler. The order of the chain lives in the header; this file is the body.
#include "engine/sampler.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <vector>

namespace fleet::engine {

bool check_knobs(const SamplerKnobs& k, std::string& why) {
  if (k.steps < 1) {
    why = "steps must be at least 1";
    return false;
  }
  if (!std::isfinite(k.guidance) || k.guidance < 0.0f) {
    why = "guidance must be non-negative and finite";
    return false;
  }
  if (!std::isfinite(k.temperature) || k.temperature < 0.0f) {
    why = "temperature must be non-negative and finite";
    return false;
  }
  if (k.top_k < 0) {
    why = "top_k must not be negative";
    return false;
  }
  if (!(k.top_p > 0.0) || k.top_p > 1.0) {
    why = "top_p must lie in (0, 1]";
    return false;
  }
  why.clear();
  return true;
}

std::vector<float> flow_sigmas(int steps) {
  std::vector<float> out;
  if (steps < 1)
    return out;
  out.reserve(static_cast<std::size_t>(steps) + 1);
  for (int i = 0; i <= steps; ++i)
    out.push_back(1.0f - static_cast<float>(i) / static_cast<float>(steps));
  return out;
}

std::vector<float> softmax(std::span<const float> logits) {
  std::vector<float> out(logits.size());
  if (logits.empty())
    return out;
  float m = *std::max_element(logits.begin(), logits.end());
  double sum = 0.0;
  for (std::size_t i = 0; i < logits.size(); ++i) {
    out[i] = std::exp(static_cast<double>(logits[i]) - static_cast<double>(m));
    sum += out[i];
  }
  const float inv = static_cast<float>(1.0 / sum);
  for (float& x : out)
    x *= inv;
  return out;
}

void divide_by_temperature(std::span<float> logits, float t) {
  if (t <= 0.0f)
    return; // greedy: argmax is unchanged by any positive scaling
  for (float& x : logits)
    x /= t;
}

void mask_top_k(std::span<float> probs, int k) {
  const std::size_t n = probs.size();
  if (k <= 0 || static_cast<std::size_t>(k) >= n)
    return;
  std::vector<std::size_t> idx(n);
  std::iota(idx.begin(), idx.end(), std::size_t{0});
  std::nth_element(idx.begin(), idx.begin() + k, idx.end(),
                   [&](std::size_t a, std::size_t b) { return probs[a] > probs[b]; });
  for (std::size_t i = k; i < n; ++i)
    probs[idx[i]] = 0.0f;
}

void mask_top_p(std::span<float> probs, double p) {
  const std::size_t n = probs.size();
  if (n == 0 || p >= 1.0)
    return;
  std::vector<std::size_t> idx(n);
  std::iota(idx.begin(), idx.end(), std::size_t{0});
  std::stable_sort(idx.begin(), idx.end(),
                   [&](std::size_t a, std::size_t b) { return probs[a] > probs[b]; });
  double acc = 0.0;
  std::size_t nucleus = n; // tokens kept: the prefix whose mass reaches p
  for (std::size_t i = 0; i < n; ++i) {
    acc += probs[idx[i]];
    nucleus = i + 1;
    if (acc >= static_cast<float>(p))
      break;
  }
  for (std::size_t i = nucleus; i < n; ++i)
    probs[idx[i]] = 0.0f;
}

void guided_combine(std::span<float> out, std::span<const float> cond,
                    std::span<const float> uncond, float w) {
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = uncond[i] + w * (cond[i] - uncond[i]);
}

Rng rng_from_seed(std::int64_t seed) {
  Rng r;
  std::uint64_t x = static_cast<std::uint64_t>(seed);
  for (int i = 0; i < 4; ++i) {
    x += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = x;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z = z ^ (z >> 31);
    r.s[i] = z;
  }
  return r;
}

std::uint64_t rng_next(Rng& r) {
  const std::uint64_t result = std::rotl(r.s[1] * 5ull, 7) * 9ull;
  const std::uint64_t t = r.s[1] << 17;
  r.s[2] ^= r.s[0];
  r.s[3] ^= r.s[1];
  r.s[1] ^= r.s[2];
  r.s[0] ^= r.s[3];
  r.s[2] ^= t;
  r.s[3] = std::rotl(r.s[3], 45);
  return result;
}

int sample_categorical(Rng& r, std::span<const float> probs) {
  double total = 0.0;
  for (float p : probs)
    total += p;
  if (total <= 0.0)
    return 0;
  const double u = static_cast<double>(rng_next(r) >> 11) / 9007199254740992.0;
  double target = u * total;
  for (std::size_t i = 0; i < probs.size(); ++i) {
    target -= probs[i];
    if (target < 0.0)
      return static_cast<int>(i);
  }
  return static_cast<int>(probs.size() - 1);
}

int argmax(std::span<const float> v) {
  int best = 0;
  for (std::size_t i = 1; i < v.size(); ++i) {
    if (v[i] > v[best])
      best = static_cast<int>(i);
  }
  return best;
}

int sample_step(const SamplerKnobs& k, std::span<const float> cond_logits,
                std::span<const float> uncond_logits, Rng& rng, std::string& why) {
  if (cond_logits.size() != uncond_logits.size() || cond_logits.empty()) {
    why = "the two logits vectors must be the same non-empty length";
    return -1;
  }
  if (!check_knobs(k, why))
    return -1;
  std::vector<float> logits(cond_logits.begin(), cond_logits.end());
  guided_combine(logits, cond_logits, uncond_logits, k.guidance);
  divide_by_temperature(logits, k.temperature);
  std::vector<float> probs = softmax(logits);
  mask_top_k(probs, k.top_k);
  mask_top_p(probs, static_cast<double>(k.top_p));
  if (k.temperature <= 0.0f)
    return argmax(probs);
  return sample_categorical(rng, probs);
}

} // namespace fleet::engine