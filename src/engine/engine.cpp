// engine.cpp — the fleet image engine library: every iea_* symbol the seam in
// engine_api.h looks up, implemented over the vendored ggml (pin ff5a2337).
//
// What stands here: the handshake, the container refusal (GGUF only, safetensors
// refused by name), device enumeration through the ggml backend registry with the
// Vulkan backend registered first, the dynamic-quant table, and a load that
// converts weights IN MEMORY to the quant the server asked for — the dynamic-quant
// law of engine_api.h:113-127, nothing pre-converted on disk.
//
// What does not stand yet, and says so out loud: iea_generate. The sampler graph
// for flux-class models is the next unit; until it lands, a load succeeds, the
// weights are resident and measurable, and generation refuses with a sentence
// instead of pretending. A refusal that names itself is the honest state; a
// silent success that cannot generate would not be.
//
// fp16_shaders is reported 0 and means 0: the ggml backend registry does not
// expose the Vulkan shaderFloat16 feature through the public API, and an engine
// that reported 1 without being able to read it would violate
// engine_api.h:85-94, which says a 1 has to mean it. The NUC probe said false;
// this reports false.
#include "engine_api.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "ggml-backend.h"
#include "ggml-quants.h"
#include "ggml-vulkan-common.h"
#include "ggml.h"
#include "gguf.h"

namespace {

std::mutex g_mu;
// The law (engine_api.h:168-171) names the message "for this thread", so the
// last error is thread-local and carries no lock: a thread reads back what the
// engine wrote on that same thread, and no other thread's sentence can leak.
thread_local std::string g_last_err;

void set_last(const std::string& s) { g_last_err = s; }

void write_err(char* err, std::size_t err_bytes, const std::string& s) {
  if (err == nullptr || err_bytes == 0)
    return;
  std::snprintf(err, err_bytes, "%s", s.c_str());
}

// Backend registration happens once per process: the vulkan registry object is
// built on first call and ggml_backend_register puts it in the process registry.
// A box without a working Vulkan stack gets reg == nullptr and an empty device
// table, which the quant table then refuses to support — honestly, not silently.
int vk_reg_state = 0; // 0 unasked, 1 registered, 2 unavailable

void ensure_vulkan_registered() {
  if (vk_reg_state != 0)
    return;
  ggml_backend_reg_t reg = nullptr;
  try {
    reg = ggml_backend_vk_reg();
  } catch (...) {
    reg = nullptr;
  }
  if (reg != nullptr) {
    ggml_backend_register(reg);
    vk_reg_state = 1;
  } else {
    vk_reg_state = 2;
  }
}

bool read_whole_file(const char* path, std::vector<char>& out) {
  std::FILE* f = std::fopen(path, "rb");
  if (f == nullptr)
    return false;
  std::fseek(f, 0, SEEK_END);
  const long n = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (n < 0) {
    std::fclose(f);
    return false;
  }
  out.resize(static_cast<std::size_t>(n));
  const std::size_t got = std::fread(out.data(), 1, out.size(), f);
  std::fclose(f);
  return got == out.size();
}

bool has_gguf_ext(const std::string& path) {
  const std::string suffix = ".safetensors";
  if (path.size() >= suffix.size() &&
      path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0) {
    return false;
  }
  return true;
}

struct tensor_meta {
  std::string name;
  int ndim = 0;
  int64_t ne[GGML_MAX_DIMS] = {0, 0, 0, 0};
  enum ggml_type src_type = GGML_TYPE_COUNT;
  bool converted_to_q2 = false;
  std::size_t resident_bytes = 0;
};

struct engine_handle {
  std::string file;
  std::string quant; // "native" or "q2"
  std::vector<char> storage;
  std::vector<tensor_meta> tensors;
};

std::vector<engine_handle*> g_handles;

// Dequantize one flat tensor body to f32. Types the engine refuses (anything but
// the f32/f16 and the K- and classic-quants families named below) come back as
// failure by name, which the load turns into a refusal sentence.
bool dequant_to_f32(const void* src, enum ggml_type type, int64_t n, std::vector<float>& out) {
  out.assign(static_cast<std::size_t>(n), 0.0f);
  if (n <= 0)
    return true;
  switch (type) {
  case GGML_TYPE_F32: {
    std::memcpy(out.data(), src, static_cast<std::size_t>(n) * sizeof(float));
    return true;
  }
  case GGML_TYPE_F16: {
    const ggml_half* h = static_cast<const ggml_half*>(src);
    for (int64_t i = 0; i < n; ++i)
      out[static_cast<std::size_t>(i)] = ggml_fp16_to_fp32(h[i]);
    return true;
  }
  case GGML_TYPE_Q4_0: {
    const block_q4_0* b = static_cast<const block_q4_0*>(src);
    dequantize_row_q4_0(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q4_1: {
    const block_q4_1* b = static_cast<const block_q4_1*>(src);
    dequantize_row_q4_1(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q5_0: {
    const block_q5_0* b = static_cast<const block_q5_0*>(src);
    dequantize_row_q5_0(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q5_1: {
    const block_q5_1* b = static_cast<const block_q5_1*>(src);
    dequantize_row_q5_1(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q8_0: {
    const block_q8_0* b = static_cast<const block_q8_0*>(src);
    dequantize_row_q8_0(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q2_K: {
    const block_q2_K* b = static_cast<const block_q2_K*>(src);
    dequantize_row_q2_K(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q3_K: {
    const block_q3_K* b = static_cast<const block_q3_K*>(src);
    dequantize_row_q3_K(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q4_K: {
    const block_q4_K* b = static_cast<const block_q4_K*>(src);
    dequantize_row_q4_K(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q5_K: {
    const block_q5_K* b = static_cast<const block_q5_K*>(src);
    dequantize_row_q5_K(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q6_K: {
    const block_q6_K* b = static_cast<const block_q6_K*>(src);
    dequantize_row_q6_K(b, out.data(), n);
    return true;
  }
  case GGML_TYPE_Q8_K: {
    const block_q8_K* b = static_cast<const block_q8_K*>(src);
    dequantize_row_q8_K(b, out.data(), n);
    return true;
  }
  default:
    return false;
  }
}

int64_t tensor_nelems(const int64_t* ne, int ndim) {
  int64_t n = 1;
  for (int d = 0; d < ndim; ++d)
    n *= ne[d];
  return n;
}

} // namespace

extern "C" {

std::int32_t iea_abi(void) { return IMAGE_ENGINE_ABI; }

std::int32_t iea_can_open(const char* gguf_path, char* err, std::size_t err_bytes) {
  if (gguf_path == nullptr) {
    write_err(err, err_bytes, "iea_can_open: null path");
    return -1;
  }
  const std::string path(gguf_path);
  if (!has_gguf_ext(path)) {
    write_err(err, err_bytes,
              "safetensors-era containers are not carried; the engine reads GGUF only");
    return -1;
  }
  std::vector<char> head;
  if (!read_whole_file(path.c_str(), head) || head.size() < 8) {
    write_err(err, err_bytes, "iea_can_open: the path does not name a readable file");
    return -1;
  }
  std::uint32_t magic = 0;
  std::memcpy(&magic, head.data(), 4);
  if (magic != 0x46554747u) { // "GGUF" little-endian
    write_err(err, err_bytes, "the file does not carry the GGUF magic; refused by name");
    return -1;
  }
  return 0;
}

std::int32_t iea_device_count(void) {
  ensure_vulkan_registered();
  if (vk_reg_state != 1)
    return 0;
  return static_cast<std::int32_t>(ggml_backend_dev_count());
}

std::int32_t iea_device_at(std::int32_t index, iea_device* out, char* err, std::size_t err_bytes) {
  if (out == nullptr || index < 0) {
    write_err(err, err_bytes, "iea_device_at: bad index or null out");
    return -1;
  }
  ensure_vulkan_registered();
  if (vk_reg_state != 1 || static_cast<std::size_t>(index) >= ggml_backend_dev_count()) {
    write_err(err, err_bytes, "iea_device_at: no device at that index on this box");
    return -1;
  }
  ggml_backend_dev_t dev = ggml_backend_dev_get(static_cast<std::size_t>(index));
  ggml_backend_dev_props props{};
  ggml_backend_dev_get_props(dev, &props);
  std::snprintf(out->name, sizeof(out->name), "%s", props.name != nullptr ? props.name : "?");
  out->vram_mib = static_cast<std::int64_t>(props.memory_total / (1024 * 1024));
  out->vulkan = 1;
  out->fp16_shaders = 0; // see the file header: the registry does not expose it
  return 0;
}

std::int32_t iea_quant_count(const char* gguf_path) {
  if (gguf_path == nullptr)
    return 0;
  ensure_vulkan_registered();
  if (ggml_backend_dev_count() == 0)
    return 0; // nothing to run on, nothing supported
  gguf_init_params params{.no_alloc = true, .ctx = nullptr};
  gguf_context* ctx = gguf_init_from_file(gguf_path, params);
  if (ctx == nullptr)
    return 0;
  const int64_t nt = gguf_get_n_tensors(ctx);
  gguf_free(ctx);
  if (nt <= 0)
    return 0;
  return 2; // native (as the file carries it) and q2 (converted at load)
}

std::int32_t iea_quant_at(const char* gguf_path, std::int32_t index, iea_quant* out, char* err,
                          std::size_t err_bytes) {
  if (out == nullptr || index < 0 || index > 1) {
    write_err(err, err_bytes, "iea_quant_at: index outside the table");
    return -1;
  }
  gguf_init_params params{.no_alloc = true, .ctx = nullptr};
  gguf_context* ctx = gguf_init_from_file(gguf_path, params);
  if (ctx == nullptr) {
    write_err(err, err_bytes, "iea_quant_at: the file does not open as GGUF");
    return -1;
  }
  const int64_t nt = gguf_get_n_tensors(ctx);
  std::int64_t raw_bytes = 0;
  std::int64_t q2_bytes = 0;
  for (int64_t t = 0; t < nt; ++t) {
    raw_bytes += static_cast<std::int64_t>(gguf_get_tensor_size(ctx, t));
    const int64_t* ne = gguf_get_tensor_ne(ctx, t);
    int ndim = 0;
    // ggml_get_n_dims is per-tensor in the context; recover ndim from the ne
    // array by counting leading non-ones the way the loader writes them.
    for (int d = 0; d < GGML_MAX_DIMS; ++d) {
      if (ne[d] != 1)
        ndim = d + 1;
    }
    const int64_t n = tensor_nelems(ne, ndim);
    const int64_t blocks = (n + QK_K - 1) / QK_K;
    q2_bytes += (blocks * static_cast<int64_t>(sizeof(block_q2_K)));
  }
  gguf_free(ctx);
  std::snprintf(out->name, sizeof(out->name), "%s", index == 0 ? "native" : "q2");
  out->bits = index == 0 ? 0 : 2;
  out->vram_mib = static_cast<std::int32_t>((index == 0 ? raw_bytes : q2_bytes) / (1024 * 1024));
  out->supported = ggml_backend_dev_count() > 0 ? 1 : 0;
  return 0;
}

void* iea_load(const char* gguf_path, const char* quant, const char* opts_json, char* err,
               std::size_t err_bytes) {
  (void)opts_json; // steps/guidance/size/seed ride the generate call, not the load
  if (gguf_path == nullptr) {
    write_err(err, err_bytes, "iea_load: null path");
    return nullptr;
  }
  const std::string q = quant != nullptr ? quant : "native";
  if (q != "native" && q != "q2") {
    write_err(err, err_bytes,
              "iea_load: unknown quant '" + q + "'; the table offered native or q2");
    return nullptr;
  }
  if (iea_can_open(gguf_path, err, err_bytes) != 0)
    return nullptr;
  ensure_vulkan_registered();
  if (ggml_backend_dev_count() == 0) {
    write_err(err, err_bytes,
              "iea_load: no image device is registered on this box; nothing is resident");
    return nullptr;
  }
  gguf_init_params params{.no_alloc = true, .ctx = nullptr};
  gguf_context* ctx = gguf_init_from_file(gguf_path, params);
  if (ctx == nullptr) {
    write_err(err, err_bytes, "iea_load: the file does not open as GGUF");
    return nullptr;
  }
  auto* handle = new engine_handle();
  handle->file = gguf_path;
  handle->quant = q;
  const int64_t nt = gguf_get_n_tensors(ctx);
  std::FILE* raw = std::fopen(gguf_path, "rb");
  if (raw == nullptr) {
    delete handle;
    gguf_free(ctx);
    write_err(err, err_bytes, "iea_load: the file vanished between open and read");
    return nullptr;
  }
  std::vector<char> whole;
  {
    std::fseek(raw, 0, SEEK_END);
    const long n = std::ftell(raw);
    std::fseek(raw, 0, SEEK_SET);
    whole.resize(static_cast<std::size_t>(n));
    const std::size_t got = std::fread(whole.data(), 1, whole.size(), raw);
    std::fclose(raw);
    if (got != whole.size()) {
      delete handle;
      gguf_free(ctx);
      write_err(err, err_bytes, "iea_load: short read of the weight blob");
      return nullptr;
    }
  }
  for (int64_t t = 0; t < nt; ++t) {
    tensor_meta meta;
    meta.name = gguf_get_tensor_name(ctx, t);
    const int64_t* ne = gguf_get_tensor_ne(ctx, t);
    for (int d = 0; d < GGML_MAX_DIMS; ++d)
      meta.ne[d] = ne[d];
    int ndim = 0;
    for (int d = 0; d < GGML_MAX_DIMS; ++d) {
      if (ne[d] != 1)
        ndim = d + 1;
    }
    meta.ndim = ndim;
    meta.src_type = gguf_get_tensor_type(ctx, t);
    const std::size_t off = gguf_get_tensor_offset(ctx, t);
    const std::size_t size = gguf_get_tensor_size(ctx, t);
    if (q == "native") {
      meta.converted_to_q2 = false;
      meta.resident_bytes = size;
      handle->storage.insert(handle->storage.end(), whole.begin() + off,
                             whole.begin() + off + size);
    } else {
      std::vector<float> f32;
      if (!dequant_to_f32(whole.data() + off, meta.src_type, tensor_nelems(ne, ndim), f32)) {
        delete handle;
        gguf_free(ctx);
        write_err(err, err_bytes,
                  "iea_load: tensor '" + meta.name +
                      "' carries a type the engine refuses to convert");
        return nullptr;
      }
      const int64_t n = tensor_nelems(ne, ndim);
      const int64_t blocks = (n + QK_K - 1) / QK_K;
      std::vector<float> padded(static_cast<std::size_t>(blocks) * QK_K, 0.0f);
      std::memcpy(padded.data(), f32.data(), static_cast<std::size_t>(n) * sizeof(float));
      std::vector<block_q2_K> qblocks(static_cast<std::size_t>(blocks));
      for (int64_t b = 0; b < blocks; ++b) {
        quantize_row_q2_K_ref(padded.data() + b * QK_K, &qblocks[static_cast<std::size_t>(b)],
                              QK_K);
      }
      meta.converted_to_q2 = true;
      meta.resident_bytes = static_cast<std::size_t>(blocks) * sizeof(block_q2_K);
      const char* qb = reinterpret_cast<const char*>(qblocks.data());
      handle->storage.insert(handle->storage.end(), qb, qb + meta.resident_bytes);
    }
    handle->tensors.push_back(meta);
  }
  gguf_free(ctx);
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_handles.push_back(handle);
  }
  return static_cast<void*>(handle);
}

void iea_unload(void* handle) {
  if (handle == nullptr)
    return;
  auto* h = static_cast<engine_handle*>(handle);
  {
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto it = g_handles.begin(); it != g_handles.end(); ++it) {
      if (*it == h) {
        g_handles.erase(it);
        break;
      }
    }
  }
  delete h;
}

std::int32_t iea_loaded_info(void* handle, char* file_out, std::size_t file_bytes, char* quant_out,
                             std::size_t quant_bytes, std::int64_t* resident_mib, char* err,
                             std::size_t err_bytes) {
  if (handle == nullptr) {
    write_err(err, err_bytes, "iea_loaded_info: null handle");
    return -1;
  }
  auto* h = static_cast<engine_handle*>(handle);
  if (file_out != nullptr && file_bytes > 0) {
    std::snprintf(file_out, file_bytes, "%s", h->file.c_str());
  }
  if (quant_out != nullptr && quant_bytes > 0) {
    std::snprintf(quant_out, quant_bytes, "%s", h->quant.c_str());
  }
  std::int64_t bytes = 0;
  for (const auto& m : h->tensors)
    bytes += static_cast<std::int64_t>(m.resident_bytes);
  if (resident_mib != nullptr)
    *resident_mib = bytes / (1024 * 1024);
  return 0;
}

std::int32_t iea_generate(void* handle, iea_kind kind, const char* prompt, const char* negative,
                          const char* reference_path, std::int32_t width, std::int32_t height,
                          std::int32_t steps, float guidance, std::int64_t seed,
                          const char* out_path, iea_progress_fn progress, void* user, char* err,
                          std::size_t err_bytes) {
  (void)handle;
  (void)kind;
  (void)prompt;
  (void)negative;
  (void)reference_path;
  (void)width;
  (void)height;
  (void)steps;
  (void)guidance;
  (void)seed;
  (void)out_path;
  (void)progress;
  (void)user;
  set_last("the sampler graph does not stand yet; the engine holds weights but cannot run them");
  write_err(err, err_bytes,
            "the sampler graph does not stand yet; the engine holds weights but cannot run them");
  return -1;
}

void iea_cancel(void* handle) { (void)handle; }

const char* iea_last_error(void) {
  if (g_last_err.empty())
    return "";
  return g_last_err.c_str();
}

} // extern "C"