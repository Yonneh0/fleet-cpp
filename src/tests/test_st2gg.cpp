// test_st2gg.cpp — the safetensors-to-GGUF bridge, pinned end to end: a
// synthetic blob with F32 and BF16 tensors parses, BF16 widens to F32, the
// written GGUF re-opens through the vendored reader with the same tensors, and
// an unsupported dtype is refused by name (the law engine_api.h:22-23 lives by).
#include "core/json.hpp"
#include "core/test.hpp"
#include "tools/safetensors2gguf.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

std::vector<char> put_u64_le(std::vector<char> v, std::uint64_t x) {
  for (int i = 0; i < 8; ++i)
    v.push_back(static_cast<char>((x >> (8 * i)) & 0xFF));
  return v;
}

} // namespace

FLEET_CASE(st2gg, synthetic_blob_converts_and_survives_the_round_trip) {
  const std::string header = R"({"w":{"dtype":"F32","shape":[2,2],"data_offsets":[0,16]},)"
                             R"("h":{"dtype":"BF16","shape":[3],"data_offsets":[16,22]}})";
  std::vector<char> blob;
  blob.reserve(8 + header.size() + 22);
  // Header length precedes the JSON, the way safetensors writes it.
  blob = put_u64_le(std::vector<char>(), header.size());
  for (char c : header)
    blob.push_back(c);
  const float wf[4] = {1.0f, 2.0f, 3.0f, 4.0f};
  for (float f : wf) {
    for (int b = 0; b < 4; ++b) {
      blob.push_back(static_cast<char>((reinterpret_cast<const unsigned char*>(&f)[b])));
    }
  }
  const unsigned char bf[6] = {0x80, 0x3F, 0x00, 0x40, 0x00, 0x3F}; // 1.0, 2.0, 0.5
  for (unsigned char b : bf)
    blob.push_back(static_cast<char>(b));

  const auto r = fleet::st2gg::read_safetensors(blob);
  FLEET_CHECK(r.ok);
  FLEET_CHECK_EQ(r.tensors.size(), static_cast<std::size_t>(2));
  FLEET_CHECK_EQ(static_cast<int>(r.tensors[0].type), static_cast<int>(GGML_TYPE_F32));
  FLEET_CHECK_EQ(static_cast<int>(r.tensors[1].type), static_cast<int>(GGML_TYPE_F32));
  const float* w = reinterpret_cast<const float*>(r.tensors[0].bytes.data());
  FLEET_CHECK_EQ(static_cast<int>(w[3]), 4);
  const float* h = reinterpret_cast<const float*>(r.tensors[1].bytes.data());
  FLEET_CHECK_EQ(static_cast<int>(h[0]), 1);
  FLEET_CHECK_EQ(static_cast<int>(h[1]), 2);
  FLEET_CHECK_EQ(static_cast<int>(h[2] * 2.0f), 1); // 0.5 widened from bf16

  const char* out = "t_st2gg_out.gguf";
  std::string message;
  FLEET_CHECK(fleet::st2gg::write_gguf(r.tensors, out, message));
  gguf_init_params params{.no_alloc = true, .ctx = nullptr};
  gguf_context* ctx = gguf_init_from_file(out, params);
  FLEET_CHECK(ctx != nullptr);
  if (ctx != nullptr) {
    FLEET_CHECK_EQ(gguf_get_n_tensors(ctx), 2);
    const int64_t wi = gguf_find_tensor(ctx, "w");
    FLEET_CHECK(wi >= 0);
    FLEET_CHECK_EQ(static_cast<int>(gguf_get_tensor_type(ctx, wi)),
                   static_cast<int>(GGML_TYPE_F32));
    const int64_t* ne = gguf_get_tensor_ne(ctx, wi);
    FLEET_CHECK_EQ(ne[0], 2);
    FLEET_CHECK_EQ(ne[1], 2);
    // The tensor blob lives at its file offset; read it back raw.
    std::FILE* f = std::fopen(out, "rb");
    FLEET_CHECK(f != nullptr);
    if (f != nullptr) {
      std::vector<char> whole(4096);
      const std::size_t got = std::fread(whole.data(), 1, whole.size(), f);
      std::fclose(f);
      FLEET_CHECK(got > 0);
      const unsigned char* p = reinterpret_cast<const unsigned char*>(whole.data()) +
                               // The tensor offset is relative to the data section, not the file
                               // head: the data section itself starts at gguf_get_data_offset.
                               gguf_get_data_offset(ctx) + gguf_get_tensor_offset(ctx, wi);
      float back[4];
      std::memcpy(back, p, sizeof(back));
      FLEET_CHECK_EQ(static_cast<int>(back[0]), 1);
      FLEET_CHECK_EQ(static_cast<int>(back[3]), 4);
    }
    gguf_free(ctx);
  }
  std::remove(out);
}

FLEET_CASE(st2gg, unsupported_dtype_is_refused_by_name) {
  const std::string header = R"({"w":{"dtype":"I64","shape":[1],"data_offsets":[0,8]}})";
  std::vector<char> blob;
  for (int i = 0; i < 8; ++i)
    blob.push_back(0);
  blob = put_u64_le(std::vector<char>(), header.size());
  for (char c : header)
    blob.push_back(c);
  for (int i = 0; i < 8; ++i)
    blob.push_back(0);
  const auto r = fleet::st2gg::read_safetensors(blob);
  FLEET_CHECK(!r.ok);
  FLEET_CHECK(r.message.find("I64") != std::string::npos);
}