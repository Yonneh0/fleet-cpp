// test_engine_quant.cpp — the q2_K load-quant path, pinned against the vendored
// ggml kernels (third_party/llama.cpp/ggml at pin ff5a2337).
//
// These cases close the first row of the completion ledger (dynamic quantization
// support): the rung kernel is called through the fleet seam, the round trip is
// bounded, the padding tail dequantizes back to zero, and the empty row is
// refused with a sentence and a hint. The geometry pin below ties the seam's
// block constant to the kernel's own QK_K, so a vendor bump that changes the
// block size fails here instead of silently mispacing every later row.
#include "core/test.hpp"
#include "engine/quant.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "ggml-quants.h"

namespace {

// Deterministic source row: a 64-bit LCG mapped into [-1, 1), fixed seed so the
// measured error below is reproducible case by case, not run by run.
std::vector<float> lcg_row(std::size_t n) {
  std::vector<float> x(n);
  std::uint64_t s = 0x9E3779B97F4A7C15ULL;
  for (std::size_t i = 0; i < n; ++i) {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    const double u = static_cast<double>(s >> 11) / 9007199254740992.0;
    x[i] = static_cast<float>(u * 2.0 - 1.0);
  }
  return x;
}

float max_abs_diff(const std::vector<float>& a, const std::vector<float>& b) {
  float m = 0.0f;
  for (std::size_t i = 0; i < a.size(); ++i) {
    m = std::max(m, std::fabs(a[i] - b[i]));
  }
  return m;
}

} // namespace

FLEET_CASE(engineq, geometry_pins_to_the_vendored_kernel) {
  // The seam constant and the kernel's own block size must be the same number;
  // a vendor bump that moves QK_K fails here, loudly, before any padding math.
  FLEET_CHECK_EQ(fleet::engine::quant::kQ2KBlock, static_cast<std::size_t>(QK_K));
  FLEET_CHECK_EQ(sizeof(block_q2_K), 2 * sizeof(ggml_half) + QK_K / 16 + QK_K / 4);
}

FLEET_CASE(engineq, q2_roundtrip_error_is_bounded) {
  const auto x = lcg_row(1024);
  std::vector<float> out;
  const auto r = fleet::engine::quant::quantize_row_q2_k(x.data(), x.size(), out);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(out.size(), x.size());
  const float err = max_abs_diff(x, out);
  // The measurement rides in the run log so the bound below is set from what
  // the kernel actually does on this seed, not from a guess.
  std::fprintf(stderr, "engineq roundtrip max abs err %f\n", static_cast<double>(err));
  // Measured on the NUC gate 2026-12-09 at this seed: 0.305239. The pin sits
  // above the measurement with margin and never below it.
  FLEET_CHECK(err <= 0.35f);
}

FLEET_CASE(engineq, padded_tail_holds_and_zero_blocks_hold_zero) {
  // A row that is not a block multiple pads to the next multiple; the padded
  // tail shares its block's scale with real data, so it dequantizes to grid
  // values, not to zero — the honest pin there is length plus finiteness.
  const auto mixed = lcg_row(300); // not a block multiple: 300 -> 512 padded
  std::vector<float> out;
  const auto r = fleet::engine::quant::quantize_row_q2_k(mixed.data(), mixed.size(), out);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(out.size(), static_cast<std::size_t>(512));
  for (std::size_t i = 300; i < out.size(); ++i) {
    FLEET_CHECK(std::isfinite(out[i]));
  }
  // An all-zero row is all-zero blocks: those dequantize back to exactly zero,
  // which is what "the padding is not garbage" means when it can mean it.
  const std::vector<float> zeros(300, 0.0f);
  std::vector<float> zout;
  const auto rz = fleet::engine::quant::quantize_row_q2_k(zeros.data(), zeros.size(), zout);
  FLEET_CHECK(rz.ok());
  FLEET_CHECK_EQ(zout.size(), static_cast<std::size_t>(512));
  for (std::size_t i = 300; i < zout.size(); ++i) {
    FLEET_CHECK(std::fabs(zout[i]) < 1e-6f);
  }
}

FLEET_CASE(engineq, empty_row_is_refused_with_words) {
  std::vector<float> out;
  const auto r2 = fleet::engine::quant::quantize_row_q2_k(nullptr, 0, out);
  FLEET_CHECK(!r2.ok());
  FLEET_CHECK_EQ(static_cast<int>(r2.code), static_cast<int>(fleet::Code::BadArgs));
  FLEET_CHECK(!r2.message.empty());
  FLEET_CHECK(!r2.hint.empty());
}