// sampler.hpp — the pure math of the image engine's sampler graph, separated
// from ggml and from the seam so it can be unit-tested without a model alone.
// The chain this header orders is the one iea_generate will run per step:
// guided combine on logits -> temperature on logits -> softmax -> top-k mask ->
// top-p mask -> categorical draw. Every stage is a plain vector map; the model
// graph feeds logits in and takes the drawn index nowhere — pixels come from
// the graph, this header only ever touches the choice of direction.
//
// Knobs misuse is refused here, in words, before any tensor is touched: the
// engine door will pass the same refusal voice through unchanged.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace fleet::engine {

struct SamplerKnobs {
  int steps = 28;           // denoise steps; always >= 1
  float guidance = 3.5f;    // classifier-free weight; always >= 0
  float temperature = 1.0f; // 0 means greedy: argmax, no draw
  int top_k = 0;            // 0 disables the mask; else keep this many winners
  double top_p = 1.0;       // nucleus mass; (0, 1]
  std::int64_t seed = 0;    // draw seed; same seed, same draws
};

// The knob law in one call: true when every field is in its domain, and `why`
// carries the refusal sentence when not. Bounds are named here and nowhere else.
bool check_knobs(const SamplerKnobs& k, std::string& why);

// Rectified-flow sigma ladder: size steps + 1, from 1.0 down to 0.0 in equal
// decrements. The Euler update in the graph walks adjacent pairs of it.
std::vector<float> flow_sigmas(int steps);

// Standard softmax with the max subtracted first; finite for any finite input.
std::vector<float> softmax(std::span<const float> logits);

// In-place stages, in the order the chain above names them.
void divide_by_temperature(std::span<float> logits, float t);
void mask_top_k(std::span<float> probs, int k);
void mask_top_p(std::span<float> probs, double p);
// out = uncond + w * (cond - uncond), elementwise; w == 1 yields cond, w == 0
// yields uncond, and any w between interpolates.
void guided_combine(std::span<float> out, std::span<const float> cond,
                    std::span<const float> uncond, float w);

// xoshiro256** over a splitmix64-seeded state: same seed, same draws, on any
// box that compiles this file.
struct Rng {
  std::uint64_t s[4]{};
};
Rng rng_from_seed(std::int64_t seed);
std::uint64_t rng_next(Rng& r);
// Categorical draw over probs (any positive total); returns an index in range.
int sample_categorical(Rng& r, std::span<const float> probs);
// Index of the largest entry; ties take the earlier one.
int argmax(std::span<const float> v);

// The full per-step chain over logits in, drawn index out. Refuses with named
// words when the knobs are out of domain or the vectors disagree in length or
// are empty; otherwise returns the index and leaves `why` empty.
int sample_step(const SamplerKnobs& k, std::span<const float> cond_logits,
                std::span<const float> uncond_logits, Rng& rng, std::string& why);

} // namespace fleet::engine