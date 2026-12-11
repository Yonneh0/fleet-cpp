// test_engine_sampler.cpp — the sampler graph's pure math, pinned case by
// case. Every stage is a vector map with a named order; these cases hold the
// order, the endpoints and the refusals down so a later model-graph unit
// cannot quietly reorder the chain underneath iea_generate.
#include "core/test.hpp"
#include "engine/sampler.hpp"

#include <cmath>
#include <span>
#include <vector>

namespace {

bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int draw_many(const fleet::engine::SamplerKnobs& k, std::int64_t seed, int n) {
  // Eight uniform classes drawn n times; returns a packed fingerprint of the
  // draw sequence so two seeds can be compared as sequences, not as draws.
  std::vector<float> cond(8, 1.0f), uncond(8, 1.0f);
  fleet::engine::Rng rng = fleet::engine::rng_from_seed(seed);
  int packed = 0;
  std::string why;
  for (int i = 0; i < n; ++i) {
    const int d = fleet::engine::sample_step(k, cond, uncond, rng, why);
    if (d < 0)
      return -1;
    packed = packed * 9 + d;
  }
  return packed;
}

} // namespace

FLEET_CASE(engine, sampler_knobs_name_the_first_failure) {
  std::string why;
  fleet::engine::SamplerKnobs k;
  FLEET_CHECK(fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why.empty());
  k.steps = 0;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why == "steps must be at least 1");
  k.steps = 28;
  k.guidance = -1.0f;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why == "guidance must be non-negative and finite");
  k.guidance = 3.5f;
  k.temperature = -0.5f;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why == "temperature must be non-negative and finite");
  k.temperature = 1.0f;
  k.top_k = -1;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why == "top_k must not be negative");
  k.top_k = 0;
  k.top_p = 0.0;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  FLEET_CHECK(why == "top_p must lie in (0, 1]");
  k.top_p = 1.01;
  FLEET_CHECK(!fleet::engine::check_knobs(k, why));
  k.top_p = 1.0;
  FLEET_CHECK(fleet::engine::check_knobs(k, why));
}

FLEET_CASE(engine, sampler_sigmas_run_one_to_zero) {
  const std::vector<float> s = fleet::engine::flow_sigmas(4);
  FLEET_CHECK_EQ(s.size(), std::size_t{5});
  FLEET_CHECK(near(s[0], 1.0f));
  FLEET_CHECK(near(s[4], 0.0f));
  FLEET_CHECK(near(s[1], 0.75f));
  for (std::size_t i = 1; i < s.size(); ++i)
    FLEET_CHECK(s[i] < s[i - 1]);
  FLEET_CHECK(fleet::engine::flow_sigmas(0).empty());
}

FLEET_CASE(engine, softmax_peaks_and_survives_big_logits) {
  const std::vector<float> three{1.0f, 2.0f, 3.0f};
  const std::vector<float> p = fleet::engine::softmax(three);
  FLEET_CHECK_EQ(p.size(), std::size_t{3});
  double sum = 0.0;
  for (float x : p)
    sum += x;
  FLEET_CHECK(near(static_cast<float>(sum), 1.0f));
  FLEET_CHECK(fleet::engine::argmax(p) == 2);
  const std::vector<float> pair{1000.0f, 1000.5f};
  const std::vector<float> big = fleet::engine::softmax(pair);
  FLEET_CHECK(std::isfinite(big[0]) && std::isfinite(big[1]));
  FLEET_CHECK(big[1] > big[0]);
}

FLEET_CASE(engine, temperature_zero_leaves_the_argmax_alone) {
  std::vector<float> l{1.0f, 5.0f, 3.0f};
  fleet::engine::divide_by_temperature(l, 0.0f);
  FLEET_CHECK(near(l[1], 5.0f));
  std::vector<float> t{1.0f, 5.0f, 3.0f};
  fleet::engine::divide_by_temperature(t, 2.0f);
  FLEET_CHECK(near(t[0], 0.5f) && near(t[1], 2.5f) && near(t[2], 1.5f));
  FLEET_CHECK(fleet::engine::argmax(fleet::engine::softmax(t)) == 1);
}

FLEET_CASE(engine, top_k_keeps_only_the_winners) {
  std::vector<float> p{0.10f, 0.50f, 0.25f, 0.15f};
  fleet::engine::mask_top_k(p, 2);
  FLEET_CHECK(near(p[1], 0.50f) && near(p[2], 0.25f));
  FLEET_CHECK(near(p[0], 0.0f) && near(p[3], 0.0f));
  std::vector<float> off{0.10f, 0.50f, 0.25f, 0.15f};
  fleet::engine::mask_top_k(off, 0);
  fleet::engine::mask_top_k(off, 9);
  FLEET_CHECK(near(off[0], 0.10f) && near(off[3], 0.15f));
}

FLEET_CASE(engine, top_p_nucleus_stops_at_the_mass) {
  std::vector<float> p{0.40f, 0.30f, 0.20f, 0.10f};
  fleet::engine::mask_top_p(p, 0.7);
  FLEET_CHECK(near(p[0], 0.40f) && near(p[1], 0.30f));
  FLEET_CHECK(near(p[2], 0.0f) && near(p[3], 0.0f));
  std::vector<float> wide{0.40f, 0.30f, 0.20f, 0.10f};
  fleet::engine::mask_top_p(wide, 1.0);
  FLEET_CHECK(near(wide[3], 0.10f));
}

FLEET_CASE(engine, guided_combine_hits_both_endpoints_and_the_mid) {
  const std::vector<float> cond{2.0f, 4.0f};
  const std::vector<float> uncond{0.0f, 2.0f};
  std::vector<float> out(2);
  fleet::engine::guided_combine(out, cond, uncond, 1.0f);
  FLEET_CHECK(near(out[0], 2.0f) && near(out[1], 4.0f));
  fleet::engine::guided_combine(out, cond, uncond, 0.0f);
  FLEET_CHECK(near(out[0], 0.0f) && near(out[1], 2.0f));
  fleet::engine::guided_combine(out, cond, uncond, 2.0f);
  FLEET_CHECK(near(out[0], 4.0f) && near(out[1], 6.0f));
}

FLEET_CASE(engine, same_seed_same_draws_other_seed_other_draws) {
  fleet::engine::SamplerKnobs k;
  k.temperature = 1.0f;
  const int a1 = draw_many(k, 11, 64);
  const int a2 = draw_many(k, 11, 64);
  FLEET_CHECK_EQ(a1, a2);
  const int b = draw_many(k, 12, 64);
  FLEET_CHECK(a1 != b);
}

FLEET_CASE(engine, sample_step_refuses_mixed_lengths_and_bad_knobs) {
  const std::vector<float> a{0.0f, 1.0f, 0.0f};
  const std::vector<float> shorter{0.0f, 1.0f};
  std::string why;
  fleet::engine::Rng rng = fleet::engine::rng_from_seed(1);
  fleet::engine::SamplerKnobs k;
  FLEET_CHECK_EQ(fleet::engine::sample_step(k, a, shorter, rng, why), -1);
  FLEET_CHECK(why == "the two logits vectors must be the same non-empty length");
  FLEET_CHECK_EQ(
      fleet::engine::sample_step(k, std::span<const float>{}, std::span<const float>{}, rng, why),
      -1);
  k.steps = 0;
  FLEET_CHECK_EQ(fleet::engine::sample_step(k, a, a, rng, why), -1);
  FLEET_CHECK(why == "steps must be at least 1");
  k.steps = 28;
  const int d = fleet::engine::sample_step(k, a, a, rng, why);
  FLEET_CHECK(d >= 0 && d < 3);
}

FLEET_CASE(engine, greedy_takes_the_argmax_of_the_guided_logits) {
  const std::vector<float> cond{0.0f, 10.0f, 0.0f};
  const std::vector<float> uncond{0.0f, 0.0f, 9.0f};
  std::string why;
  fleet::engine::Rng rng = fleet::engine::rng_from_seed(5);
  fleet::engine::SamplerKnobs k;
  k.temperature = 0.0f;
  k.guidance = 1.0f; // combine yields cond exactly: the guided argmax is 1
  FLEET_CHECK_EQ(fleet::engine::sample_step(k, cond, uncond, rng, why), 1);
  k.guidance = 0.0f; // combine yields uncond exactly: the guided argmax is 2
  FLEET_CHECK_EQ(fleet::engine::sample_step(k, cond, uncond, rng, why), 2);
}