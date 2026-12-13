// safetensors2gguf.hpp — the safetensors reader and the GGUF writer, header-only
// so both the tool (src/tools/safetensors2gguf.cpp, own main()) and the suite TU
// can pin the same logic (the sessioncat.hpp precedent: logic in a header, main
// in a named TU, pins in a test TU).
//
// Why this exists: the flux-3-klein VAE ships as safetensors and the engine reads
// GGUF only (engine_api.h:22-23: an engine must refuse a non-GGUF path by name).
// The bridge is a conversion, not a loader: each named tensor leaves as one flat
// tensor, F32 and F16 pass through, BF16 widens to F32, and any other dtype is
// refused by name — the same law the engine lives by.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <ggml.h>
#include <gguf.h>

#include "core/json.hpp"

namespace fleet::st2gg {

struct tensor_out {
  std::string name;
  std::vector<int64_t> shape;
  ggml_type type = GGML_TYPE_F32;
  std::vector<char> bytes;
};

struct convert_result {
  bool ok = false;
  std::string message; // the refusal sentence, empty on success
  std::vector<tensor_out> tensors;
};

// Little-endian u64, the safetensors header-length field.
inline std::uint64_t rd_u64_le(const unsigned char* p) {
  std::uint64_t v = 0;
  for (int i = 7; i >= 0; --i)
    v = (v << 8) | p[i];
  return v;
}

inline std::size_t type_bytes(ggml_type t) {
  switch (t) {
  case GGML_TYPE_F16:
  case GGML_TYPE_BF16:
    return 2;
  case GGML_TYPE_F32:
    return 4;
  default:
    return 0;
  }
}

// Parse one safetensors blob against its already-parsed JSON header. Refusals,
// each with a sentence: a dtype outside {F32, F16, BF16}; a shape entry <= 0 or
// more than GGML_MAX_DIMS entries; data_offsets pair not ascending, start below
// zero, or end past the blob; element count not matching the offset span.
inline convert_result parse_safetensors(const std::vector<char>& blob, const Json& header) {
  convert_result out;
  if (!header.is_object()) {
    out.message = "the safetensors header is not a JSON object";
    return out;
  }
  for (const auto& member : header.members()) {
    if (member.key == "__metadata__")
      continue;
    const Json& spec = member.value;
    tensor_out t;
    t.name = member.key;
    if (!spec.is_object()) {
      out.message = "tensor '" + t.name + "' has no spec object";
      return out;
    }
    const Json* dtype = spec.find("dtype");
    const Json* shape = spec.find("shape");
    const Json* offs = spec.find("data_offsets");
    if (dtype == nullptr || shape == nullptr || offs == nullptr) {
      out.message = "tensor '" + t.name + "' misses dtype, shape or data_offsets";
      return out;
    }
    if (!dtype->is_string() || !shape->is_array() || !offs->is_array()) {
      out.message = "tensor '" + t.name + "' has fields of the wrong JSON kind";
      return out;
    }
    const std::string dt = dtype->as_string();
    ggml_type st = GGML_TYPE_COUNT;
    if (dt == "F32")
      st = GGML_TYPE_F32;
    else if (dt == "F16")
      st = GGML_TYPE_F16;
    else if (dt == "BF16")
      st = GGML_TYPE_BF16;
    if (st == GGML_TYPE_COUNT) {
      out.message = "tensor '" + t.name + "' carries dtype '" + dt +
                    "', which this converter refuses by name";
      return out;
    }
    const std::size_t es = type_bytes(st);
    std::int64_t nelem = 1;
    for (const auto& d : shape->as_array()) {
      if (!d.is_int64() || d.as_int64() <= 0) {
        out.message = "tensor '" + t.name + "' has a shape entry that is not a positive integer";
        return out;
      }
      nelem *= d.as_int64();
      t.shape.push_back(d.as_int64());
    }
    if (t.shape.size() > static_cast<std::size_t>(GGML_MAX_DIMS)) {
      out.message = "tensor '" + t.name + "' has more dimensions than GGML_MAX_DIMS";
      return out;
    }
    if (offs->as_array().size() != 2 || !offs->as_array()[0].is_int64() ||
        !offs->as_array()[1].is_int64()) {
      out.message = "tensor '" + t.name + "' data_offsets is not a pair of integers";
      return out;
    }
    const std::int64_t b0 = offs->as_array()[0].as_int64();
    const std::int64_t b1 = offs->as_array()[1].as_int64();
    if (b0 < 0 || b1 <= b0 || static_cast<std::size_t>(b1) > blob.size()) {
      out.message = "tensor '" + t.name + "' data_offsets fall outside the blob";
      return out;
    }
    if (static_cast<std::int64_t>(b1 - b0) != nelem * static_cast<std::int64_t>(es)) {
      out.message = "tensor '" + t.name + "' byte range does not match shape times dtype size";
      return out;
    }
    // Convert to the on-disk type this converter promises: F32 passes, F16
    // passes, BF16 widens to F32 (its bits are the top half of an f32).
    if (st == GGML_TYPE_F32)
      t.type = GGML_TYPE_F32;
    else if (st == GGML_TYPE_F16)
      t.type = GGML_TYPE_F16;
    else
      t.type = GGML_TYPE_F32;
    const std::size_t out_es = type_bytes(t.type);
    t.bytes.resize(static_cast<std::size_t>(nelem) * out_es);
    const unsigned char* src = reinterpret_cast<const unsigned char*>(blob.data()) + b0;
    if (st == GGML_TYPE_F32) {
      std::memcpy(t.bytes.data(), src, static_cast<std::size_t>(nelem) * 4);
    } else if (st == GGML_TYPE_F16) {
      std::memcpy(t.bytes.data(), src, static_cast<std::size_t>(nelem) * 2);
    } else { // BF16 widens to F32: the bf16 word IS the float's top half.
      float* dst = reinterpret_cast<float*>(t.bytes.data());
      for (std::int64_t i = 0; i < nelem; ++i) {
        const std::uint32_t lo = static_cast<std::uint32_t>(src[2 * i]);
        const std::uint32_t hi = static_cast<std::uint32_t>(src[2 * i + 1]);
        const std::uint32_t bf = (hi << 8) | lo; // the bf16 word, little-endian
        const std::uint32_t word = bf << 16;     // its bits are the f32 top half
        std::memcpy(dst + i, &word, 4);
      }
    }
    out.tensors.push_back(std::move(t));
  }
  out.ok = true;
  return out;
}

// Read the header length, jump over it, and parse the blob into tensors.
inline convert_result read_safetensors(const std::vector<char>& blob) {
  if (blob.size() < 8)
    return {false, "a safetensors file is at least an 8-byte header length", {}};
  const std::uint64_t hlen = rd_u64_le(reinterpret_cast<const unsigned char*>(blob.data()));
  if (hlen + 8 > blob.size()) {
    return {false, "the safetensors header length runs past the file", {}};
  }
  const std::string text(blob.data() + 8, static_cast<std::size_t>(hlen));
  Json::ParseErr perr{};
  const auto parsed = Json::parse(text, &perr);
  if (!parsed.has_value()) {
    return {false, "the safetensors header is not JSON: " + perr.message, {}};
  }
  // data_offsets are relative to the start of the byte blob, which begins
  // after the header — so the parser sees the blob alone, not the prefix.
  const std::vector<char> section(blob.begin() + 8 + hlen, blob.end());
  return parse_safetensors(section, *parsed);
}

// Write the converted tensors out as one GGUF file with the vendored writer.
inline bool write_gguf(const std::vector<tensor_out>& tensors, const std::string& path,
                       std::string& message) {
  std::size_t mem = 1024 * 1024;
  for (const auto& t : tensors)
    mem += t.bytes.size() + 4096;
  ggml_init_params params{mem, nullptr, false};
  ggml_context* ctx = ggml_init(params);
  if (ctx == nullptr) {
    message = "ggml refused a context of " + std::to_string(mem) + " bytes";
    return false;
  }
  gguf_context* gctx = gguf_init_empty();
  if (gctx == nullptr) {
    message = "gguf refused an empty writer context";
    ggml_free(ctx);
    return false;
  }
  for (const auto& t : tensors) {
    std::int64_t ne[GGML_MAX_DIMS] = {1, 1, 1, 1};
    for (std::size_t d = 0; d < t.shape.size(); ++d) {
      ne[d] = t.shape[d];
    }
    ggml_tensor* ten = ggml_new_tensor(ctx, t.type, static_cast<int>(t.shape.size()), ne);
    if (ten == nullptr || ten->data == nullptr) {
      message = "ggml refused tensor '" + t.name + "'";
      gguf_free(gctx);
      ggml_free(ctx);
      return false;
    }
    std::memcpy(ten->data, t.bytes.data(), t.bytes.size());
    // ggml_tensor::name is a fixed 64-byte array at this pin and
    // gguf_add_tensor reads it: a name that does not fit is refused by name,
    // the same law as every other refusal in this file.
    if (t.name.size() >= sizeof(ten->name)) {
      message = "tensor '" + t.name + "' name does not fit the ggml name field";
      gguf_free(gctx);
      ggml_free(ctx);
      return false;
    }
    std::snprintf(ten->name, sizeof(ten->name), "%s", t.name.c_str());
    gguf_add_tensor(gctx, ten);
  }
  const bool wrote = gguf_write_to_file(gctx, path.c_str(), false);
  gguf_free(gctx);
  ggml_free(ctx);
  if (!wrote) {
    message = "gguf_write_to_file refused '" + path + "'";
    return false;
  }
  return true;
}

} // namespace fleet::st2gg