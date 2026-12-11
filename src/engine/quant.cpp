// quant.cpp — the q2_K row path over the vendored ggml block kernels.
// See quant.hpp for the seam's place in the dynamic-quant law.
#include "engine/quant.hpp"

#include <cstring>
#include <vector>

// The vendored kernels live in ggml/src, which the Makefile carries on the
// include path; ggml-quants.h declares block_q2_K and the two row entries
// used here. No ggml context, backend, or device is touched: quantization is a
// load-time weight transform, and the compute graph runs elsewhere (Vulkan).
#include "ggml-quants.h"

namespace fleet::engine::quant {

Result quantize_row_q2_k(const float* x, std::size_t n, std::vector<float>& out) {
  if (x == nullptr || n == 0) {
    return Result::fail(Code::BadArgs, "quantize_row_q2_k got an empty row",
                        "pass a row of at least one float");
  }
  const std::size_t blocks = (n + kQ2KBlock - 1) / kQ2KBlock;
  const std::size_t padded = blocks * kQ2KBlock;

  // The kernel quantizes whole blocks; the tail past n is zero-filled so the
  // padded block exists and dequantizes back to zero rather than to garbage
  // read from unowned memory.
  std::vector<float> src(padded, 0.0f);
  std::memcpy(src.data(), x, n * sizeof(float));

  std::vector<block_q2_K> q(blocks);
  std::vector<float> round(padded);
  for (std::size_t b = 0; b < blocks; ++b) {
    quantize_row_q2_K_ref(src.data() + b * kQ2KBlock, &q[b], static_cast<int64_t>(kQ2KBlock));
    dequantize_row_q2_K(&q[b], round.data() + b * kQ2KBlock, static_cast<int64_t>(kQ2KBlock));
  }
  out.swap(round);
  return Result::success();
}

} // namespace fleet::engine::quant