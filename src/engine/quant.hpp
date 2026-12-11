// quant.hpp — load-time weight quantization over the vendored ggml kernels.
//
// Why this file exists: the dynamic-quant law written into engine_api.h says the
// quant is chosen at load, per card, and nothing is pre-converted on disk. The
// arithmetic of that conversion is ggml's own block kernels (ggml-quants.c,
// vendored under third_party/llama.cpp/ggml at pin ff5a2337); this file is the
// fleet-side seam that calls them under the fleet honesty contract, so a caller
// gets a refusal with a message and a hint instead of a crash or a silent zero.
//
// Scope of this unit: the q2_K rung, row-shaped. The GGUF container walk and the
// Vulkan graph ride the same seam in later units; nothing here opens a file,
// touches a device, or knows what a model is.
#pragma once

#include <cstddef>
#include <vector>

#include "core/honesty.hpp"

namespace fleet::engine::quant {

// Block geometry of q2_K as the vendored kernel defines it (ggml-quants.h:
// block_q2_K, QK_K = 256 elements per block). Pinned here so callers that pad a
// row to the kernel's block size agree on the number; the suite pins it against
// the vendored symbol itself.
inline constexpr std::size_t kQ2KBlock = 256;

// Quantize x to q2_K and dequantize the blocks back, writing the round trip into
// `out`. `out` comes back at the padded length (a multiple of kQ2KBlock); the
// trailing zero-padded elements dequantize back to zero and are the caller's to
// trim. Refusal: a null pointer or n == 0 answers Code::BadArgs with a sentence
// and a hint — an empty row is not a quantization.
Result quantize_row_q2_k(const float* x, std::size_t n, std::vector<float>& out);

} // namespace fleet::engine::quant