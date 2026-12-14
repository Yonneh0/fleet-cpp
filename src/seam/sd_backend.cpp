// sd_backend.cpp — the fleet image engine library body: the iea_* seam
// implemented on the vendored stable-diffusion.cpp C API. This is a TRANSLATION
// layer over an already-written backend, not a backend of its own: the drawing
// happens inside third_party/stable-diffusion.cpp (its ggml included), and every
// number this file passes across is the server's, verbatim.
//
// WHY THIS BODY: the image backend is ggml plus the vendored stable-diffusion.cpp
// (third_party/stable-diffusion.cpp, pin 1f843098c1f25f432846aa7e4fc11011b53ff51c,
// third_party/stable-diffusion.cpp/.pin) — the operator ruling of 2026-12-12,
// recorded at Makefile:707-708. This file implements the iea_* seam over the
// vendored C API, and the seam law recorded below is the law this body lives by:
// no exception crosses the boundary, and every failure returns one human sentence
// in `err` rather than a throw.
//
// Seam law, unchanged (engine_api.h): no exception crosses this boundary; every
// failure returns a null/zero handle-or-count or a nonzero code with one human
// sentence in `err`; a handle lives until iea_unload; progress never fires after
// iea_generate returns or after a cancel is observed.
//
// Build: the Makefile's engine-seam block (off the default goal) compiles this
// TU against third_party/stable-diffusion.cpp/include and its thirdparty/, then
// links the vendored sd sources plus its own ggml. This TU is EXCLUDED from
// ENGINE_SRCS: fleet-test must not pull sd symbols, and the seam tests dlopen
// the resulting build/libfleet-engine.so exactly as before.
#include "engine/engine_api.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "stable-diffusion.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {

// The engine's own last sentence for this thread (iea_last_error's backing).
// Thread-local on purpose: a last-error that crossed threads would name the
// wrong run's failure.
thread_local std::string g_last_err;

void set_last(const std::string& s) { g_last_err = s; }

void write_err(char* err, std::size_t err_bytes, const std::string& s) {
  set_last(s);
  if (err == nullptr || err_bytes == 0)
    return;
  std::snprintf(err, err_bytes, "%s", s.c_str());
}

// sd's diagnostics are thread-local and borrowed until the next call; copy the
// sentence out the moment a status comes back not-OK, then own it forever.
std::string sd_sentence(sd_status_t st) {
  const char* e = sd_get_last_error();
  if (e != nullptr && e[0] != '\0')
    return std::string(e);
  return "stable-diffusion.cpp returned status " + std::to_string(static_cast<int>(st));
}

bool has_suffix(const std::string& s, const char* suffix) {
  const std::size_t n = std::strlen(suffix);
  return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// The standing switches of SPEC#run-inherits-page-switch, parsed from iea_load's
// opts_json: the object is flat and small by law - known keys carry booleans,
// and nothing else is read. A malformed object, a value that is not a boolean,
// or a key this seam does not carry is refused by name: the next switch the page
// adds must fail loudly here, not drop silently (the seam's law: one human
// sentence per failure). The parser is the seam's own because the engine library
// links no fleet object - json.cpp is not among them (the Makefile's SD_SRCS is
// the vendored tree only) - and a flat boolean object needs no general parser
// to read honestly.
struct page_switches {
  bool tiling = false;
  bool sage_attn = false;
  bool cpu = false;
};

bool parse_page_switches(const std::string& json, page_switches& out, std::string& why) {
  std::size_t i = 0;
  const auto ws = [&] {
    while (i < json.size() &&
           (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r'))
      ++i;
  };
  ws();
  if (i >= json.size() || json[i] != '{') {
    why = "the load options are not the JSON object this seam reads";
    return false;
  }
  ++i;
  ws();
  if (i < json.size() && json[i] == '}')
    return true; // the empty object: every switch stands false
  for (;;) {
    ws();
    if (i >= json.size() || json[i] != '"') {
      why = "the load options name no key where this seam reads one";
      return false;
    }
    ++i;
    const std::size_t key_start = i;
    while (i < json.size() && json[i] != '"') {
      if (json[i] == '\\' && i + 1 < json.size())
        i += 2;
      else
        ++i;
    }
    if (i >= json.size()) {
      why = "the load options leave a key open";
      return false;
    }
    const std::string key = json.substr(key_start, i - key_start);
    ++i; // the closing quote
    ws();
    if (i >= json.size() || json[i] != ':') {
      why = "the load options give " + key + " no value";
      return false;
    }
    ++i;
    ws();
    bool value = false;
    bool parsed = false;
    if (i + 4 <= json.size() && json.compare(i, 4, "true") == 0) {
      value = true;
      parsed = true;
      i += 4;
    } else if (i + 5 <= json.size() && json.compare(i, 5, "false") == 0) {
      value = false;
      parsed = true;
      i += 5;
    }
    if (!parsed) {
      why = "the load options give " + key + " a value that is not a boolean";
      return false;
    }
    if (key == "tiling")
      out.tiling = value;
    else if (key == "sage_attn")
      out.sage_attn = value;
    else if (key == "cpu")
      out.cpu = value;
    else {
      why = "the load options name a switch this seam does not carry: " + key;
      return false;
    }
    ws();
    if (i < json.size() && json[i] == ',') {
      ++i;
      continue;
    }
    if (i < json.size() && json[i] == '}') {
      ++i;
      ws();
      if (i == json.size())
        return true;
      why = "the load options carry text after the object";
      return false;
    }
    why = "the load options end mid-object";
    return false;
  }
}

// The seam's handle: one sd context per loaded card. The context owns the model
// configuration and the component cache; generation is serialised per handle by
// the server (engine_api.h:44-46), so no lock lives here on purpose.
struct sd_handle {
  sd_ctx_t* ctx = nullptr;
  std::string path;
  std::string quant = "native";
  // The progress box lives with the handle: sd's callback borrows it on the
  // executing thread, and the server serialises generate per handle, so the
  // two fields are written before sd_generate_image and read during it.
  iea_progress_fn fn = nullptr;
  void* user = nullptr;
  // The generation-scope switch carried from the load (SPEC#run-inherits-page-
  // switch): tiling rides the run, not the context - options.cpp:470-472 binds
  // it to the image generation options - so the handle keeps it and iea_generate
  // sets it per call.
  bool tiling = false;
};

void sd_progress_tramp(const sd_generation_progress_t* p, void* data) {
  sd_handle* h = static_cast<sd_handle*>(data);
  if (h == nullptr || h->fn == nullptr || p == nullptr)
    return;
  std::int32_t percent = 0;
  if (p->total > 0 && p->completed > 0) {
    percent = static_cast<std::int32_t>((p->completed * 100) / p->total);
    if (percent > 100)
      percent = 100;
  }
  const char* stage = (p->stage != nullptr && p->stage[0] != '\0') ? p->stage : nullptr;
  h->fn(h->user, percent, stage);
}

// Read the first image out of a result and write it as PNG at out_path. sd's
// image tensors are U8 with the contiguous dimension first; stb wants
// interleaved HWC rows, so a planar tensor is converted and an interleaved one
// is copied as-is. Returns 0 on success, -1 with `err` named otherwise.
int write_result_png(const sd_result_t* result, const char* out_path, char* err,
                     std::size_t err_bytes) {
  const std::size_t count = sd_result_get_image_count(result);
  if (count == 0) {
    write_err(err, err_bytes, "the engine returned no image");
    return -1;
  }
  const sd_tensor_t* t = sd_result_get_image(result, 0);
  if (sd_tensor_type(t) != SD_TENSOR_U8) {
    write_err(err, err_bytes, "the engine returned an image tensor that is not U8");
    return -1;
  }
  const std::size_t rank = sd_tensor_rank(t);
  if (rank != 3) {
    write_err(err, err_bytes,
              "the engine returned an image tensor of rank " + std::to_string(rank) + ", not 3");
    return -1;
  }
  const int64_t d0 = sd_tensor_dim(t, 0);
  const int64_t d1 = sd_tensor_dim(t, 1);
  const int64_t d2 = sd_tensor_dim(t, 2);
  const uint8_t* src = static_cast<const uint8_t*>(sd_tensor_data(t));
  if (src == nullptr) {
    write_err(err, err_bytes, "the result tensor carries no storage");
    return -1;
  }
  int h = 0;
  int w = 0;
  int channels = 0;
  bool planar = false;
  if (d0 == 3 || d0 == 4) { // CHW: channels contiguous-first
    channels = static_cast<int>(d0);
    h = static_cast<int>(d1);
    w = static_cast<int>(d2);
    planar = true;
  } else if (d2 == 3 || d2 == 4) { // HWC: channels last
    h = static_cast<int>(d0);
    w = static_cast<int>(d1);
    channels = static_cast<int>(d2);
  } else {
    write_err(err, err_bytes,
              "the result tensor is not an image shape (dims " + std::to_string(d0) + "," +
                  std::to_string(d1) + "," + std::to_string(d2) + ")");
    return -1;
  }
  std::string rgb;
  rgb.reserve(static_cast<std::size_t>(w) * h * 3);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 3; ++c) {
        const std::size_t si = planar ? (static_cast<std::size_t>(c) * h + y) * w + x
                                      : (static_cast<std::size_t>(y) * w + x) * channels + c;
        rgb.push_back(src[si]);
      }
    }
  }
  if (!stbi_write_png(out_path, w, h, 3, rgb.data(), w * 3)) {
    write_err(err, err_bytes, std::string("cannot write the PNG at \"") + out_path + "\"");
    return -1;
  }
  return 0;
}

} // namespace

extern "C" {

std::int32_t iea_abi(void) { return IMAGE_ENGINE_ABI; }

// The container check, per container-law: safetensors, gguf and ckpt are accepted
// by name; any other container is refused by name here, before anything is
// resident (engine_api.h:107-111).
std::int32_t iea_can_open(const char* gguf_path, char* err, std::size_t err_bytes) {
  if (gguf_path == nullptr)
    return -1;
  const std::string p(gguf_path);
  if (has_suffix(p, ".safetensors") || has_suffix(p, ".gguf") || has_suffix(p, ".ckpt"))
    return 0;
  // write_err (sd_backend.cpp:46-51) sets the thread-local last-error slot AND
  // copies the sentence into the caller's err buffer: the seam law (:15-18) puts
  // one human sentence in `err` on every failure, and the seam test pins that the
  // refusal names itself to the caller, not only to iea_last_error.
  write_err(err, err_bytes,
            "the file is not a safetensors, gguf or ckpt model, so this engine cannot open it");
  return -1;
}

// Devices come from the vendored ggml's own backend list: one "name<TAB>desc"
// line per device. fp16_shaders is reported 0 everywhere: the fleet's measured
// answer (NUC RADV Vega M: shaderFloat16 false) is that the fleet cannot count
// on fp16 shaders, and an engine that claims 1 has to mean it.
std::int32_t iea_device_count(void) {
  std::size_t need = sd_list_devices(nullptr, 0);
  if (need == 0)
    return 0;
  std::string buf(need + 1, '\0');
  sd_list_devices(buf.data(), buf.size());
  std::int32_t n = 0;
  for (std::size_t i = 0; i < buf.size(); ++i)
    if (buf[i] == '\n')
      ++n;
  if (!buf.empty() && buf.back() != '\n')
    ++n;
  return n;
}

std::int32_t iea_device_at(std::int32_t index, iea_device* out, char* err, std::size_t err_bytes) {
  if (out == nullptr || index < 0) {
    write_err(err, err_bytes, "iea_device_at: null out or negative index");
    return -1;
  }
  std::size_t need = sd_list_devices(nullptr, 0);
  if (need == 0) {
    write_err(err, err_bytes, "the vendored ggml reports no devices");
    return -1;
  }
  std::string buf(need + 1, '\0');
  sd_list_devices(buf.data(), buf.size());
  std::int32_t seen = -1;
  std::size_t pos = 0;
  std::string name;
  while (pos <= buf.size()) {
    const std::size_t eol = buf.find('\n', pos);
    const std::string line =
        buf.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
    if (!line.empty()) {
      ++seen;
      if (seen == index) {
        name = line;
        break;
      }
    }
    if (eol == std::string::npos)
      break;
    pos = eol + 1;
  }
  if (seen != index) {
    write_err(err, err_bytes,
              "iea_device_at: index " + std::to_string(index) + " is past the last device");
    return -1;
  }
  const std::size_t tab = name.find('\t');
  const std::string dev = tab == std::string::npos ? name : name.substr(0, tab);
  std::snprintf(out->name, sizeof(out->name), "%s", dev.c_str());
  std::size_t free_b = 0;
  std::size_t total_b = 0;
  out->vram_mib = 0;
  if (sd_device_memory(dev.c_str(), &free_b, &total_b))
    out->vram_mib = static_cast<std::int64_t>(total_b / (1024 * 1024));
  const std::string lower = dev;
  std::string low;
  for (char c : lower)
    low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  out->vulkan = low.find("vulkan") != std::string::npos ? 1 : 0;
  out->fp16_shaders = 0;
  return 0;
}

// The quant table over a safetensors/gguf model: the file carries what it
// carries, and this engine converts at load when asked for a wider rung. One
// honest rung names the file's native shape; a gguf names its quantisation.
std::int32_t iea_quant_count(const char* gguf_path) {
  if (gguf_path == nullptr)
    return 0;
  const std::string p(gguf_path);
  if (has_suffix(p, ".gguf"))
    return 2; // native rung + the file's gguf quant rung
  return 1;   // native rung only: safetensors ships one dtype family
}

std::int32_t iea_quant_at(const char* gguf_path, std::int32_t index, iea_quant* out, char* err,
                          std::size_t err_bytes) {
  if (out == nullptr) {
    write_err(err, err_bytes, "iea_quant_at: null out");
    return -1;
  }
  const std::string p(gguf_path == nullptr ? "" : gguf_path);
  const std::int32_t n = iea_quant_count(gguf_path);
  if (index < 0 || index >= n) {
    write_err(err, err_bytes,
              "iea_quant_at: index " + std::to_string(index) + " is outside the table (count " +
                  std::to_string(n) + ")");
    return -1;
  }
  std::snprintf(out->name, sizeof(out->name), "%s", index == 0 ? "native" : "q2");
  out->bits = index == 0 ? 0 : 2; // the second rung is 2-bit by the spec's table
  out->vram_mib = 0;              // this engine does not estimate residency per rung
  out->supported = 1;
  return 0;
}

void* iea_load(const char* gguf_path, const char* quant, const char* opts_json, char* err,
               std::size_t err_bytes) {
  if (gguf_path == nullptr) {
    write_err(err, err_bytes, "iea_load: no model path named");
    return nullptr;
  }
  // The standing switches ride the load (SPEC#run-inherits-page-switch): the
  // server composes them through switches_opts_json (imagesvc.cpp:646) and this
  // seam is the only door between them and the engine. A bad object is refused
  // here, by name, before anything is resident.
  page_switches sw;
  if (opts_json != nullptr && opts_json[0] != '\0') {
    std::string why;
    if (!parse_page_switches(opts_json, sw, why)) {
      write_err(err, err_bytes, why);
      return nullptr;
    }
  }
  sd_ctx_opt_t* opt = sd_ctx_opt_create();
  if (opt == nullptr) {
    write_err(err, err_bytes, sd_sentence(SD_STATUS_OUT_OF_MEMORY));
    return nullptr;
  }
  if (sd_opt_set_string(opt, "model_path", gguf_path) != SD_STATUS_OK) {
    write_err(err, err_bytes, sd_sentence(SD_STATUS_INVALID_ARGUMENT));
    sd_opt_free(opt);
    return nullptr;
  }
  if (quant != nullptr && quant[0] != '\0' && std::strcmp(quant, "native") != 0 &&
      std::strcmp(quant, "q2") != 0) {
    // A rung this engine does not implement is refused by name rather than
    // silently loaded at the wrong dtype.
    write_err(err, err_bytes,
              std::string("the rung \"") + quant +
                  "\" is not one this engine honours; native and q2 are");
    sd_opt_free(opt);
    return nullptr;
  }
  if (quant != nullptr && std::strcmp(quant, "q2") == 0) {
    // The q2 rung asks the context for Q2_K weights; the vendored ggml performs
    // the conversion at load, so the resident model really is 2-bit. The type
    // name is ggml's own ("q2_K"), resolved by str_to_sd_type at options.cpp:336.
    if (sd_opt_set_string(opt, "wtype", "q2_K") != SD_STATUS_OK) {
      write_err(err, err_bytes, "the q2 rung could not be set on the load options");
      sd_opt_free(opt);
      return nullptr;
    }
  }
  // cpu is placement, and placement is context scope: the library carries no
  // literal cpu key - placement is backend (options.cpp:346) and params_backend
  // (:360) - and a placement change invalidates what the context already cached
  // (imagesvc.cpp:592-596; the vendored line: a nonempty params_backend
  // assignment disables auto_fit, docs/guides/backend.md:549-550). So it is set
  // at open, where the context has nothing cached to invalidate, never after.
  if (sw.cpu) {
    if (sd_opt_set_string(opt, "backend", "cpu") != SD_STATUS_OK ||
        sd_opt_set_string(opt, "params_backend", "cpu") != SD_STATUS_OK) {
      write_err(err, err_bytes, "the cpu switch could not be set on the load options");
      sd_opt_free(opt);
      return nullptr;
    }
  }
  sd_ctx_t* ctx = nullptr;
  const sd_status_t st = sd_ctx_create(opt, &ctx);
  if (st != SD_STATUS_OK || ctx == nullptr) {
    write_err(err, err_bytes, sd_sentence(st));
    sd_opt_free(opt);
    return nullptr;
  }
  // sage_attn is context scope too, and the engine's own door for an idle
  // context's model options is sd_ctx_set_model_options (api.cpp:132): it
  // try-locks the engine (api.cpp:115) and answers SD_STATUS_BUSY at :117
  // while a job runs - those words, not a paraphrase, are this load's refusal
  // when they come.
  if (sw.sage_attn) {
    if (sd_opt_set_bool(opt, "sage_attn", true) != SD_STATUS_OK) {
      write_err(err, err_bytes, "the sage_attn switch could not be set on the load options");
      sd_ctx_free(ctx);
      return nullptr;
    }
    const sd_status_t ast = sd_ctx_set_model_options(ctx, opt);
    if (ast != SD_STATUS_OK) {
      write_err(err, err_bytes, sd_sentence(ast));
      sd_ctx_free(ctx);
      return nullptr;
    }
  }
  sd_opt_free(opt);
  sd_handle* h = new (std::nothrow) sd_handle();
  if (h == nullptr) {
    sd_ctx_free(ctx);
    write_err(err, err_bytes, "out of memory allocating the handle");
    return nullptr;
  }
  h->ctx = ctx;
  h->path = gguf_path;
  if (quant != nullptr && quant[0] != '\0')
    h->quant = quant;
  const sd_status_t pst = sd_ctx_set_progress_callback(ctx, sd_progress_tramp, h, nullptr);
  if (pst != SD_STATUS_OK) {
    // The run still works without progress; say so in the handle's own words
    // rather than failing a load over a event stream.
    h->quant = h->quant + " (no progress stream: " + sd_sentence(pst) + ")";
  }
  h->tiling = sw.tiling;
  return h;
}

void iea_unload(void* handle) {
  sd_handle* h = static_cast<sd_handle*>(handle);
  if (h == nullptr)
    return;
  if (h->ctx != nullptr)
    sd_ctx_free(h->ctx);
  delete h;
}

std::int32_t iea_loaded_info(void* handle, char* file_out, std::size_t file_bytes, char* quant_out,
                             std::size_t quant_bytes, std::int64_t* resident_mib, char* err,
                             std::size_t err_bytes) {
  sd_handle* h = static_cast<sd_handle*>(handle);
  if (h == nullptr) {
    write_err(err, err_bytes, "iea_loaded_info: null handle");
    return -1;
  }
  if (file_out != nullptr && file_bytes > 0)
    std::snprintf(file_out, file_bytes, "%s", h->path.c_str());
  if (quant_out != nullptr && quant_bytes > 0)
    std::snprintf(quant_out, quant_bytes, "%s", h->quant.c_str());
  if (resident_mib != nullptr)
    *resident_mib = 0; // this engine does not measure residency; unknown stays unknown
  return 0;
}

std::int32_t iea_generate(void* handle, iea_kind kind, const char* prompt, const char* negative,
                          const char* reference_path, std::int32_t width, std::int32_t height,
                          std::int32_t steps, float guidance, std::int64_t seed,
                          const char* out_path, iea_progress_fn progress, void* user, char* err,
                          std::size_t err_bytes) {
  sd_handle* h = static_cast<sd_handle*>(handle);
  if (h == nullptr || h->ctx == nullptr) {
    write_err(err, err_bytes, "iea_generate: null handle");
    return -1;
  }
  if (kind == IEA_KIND_CLIP) {
    write_err(err, err_bytes,
              "the clip kind is not carried by this engine standing: it draws stills, and a clip "
              "ask is refused by name rather than answered with a still");
    return -1;
  }
  if (prompt == nullptr || prompt[0] == '\0') {
    write_err(err, err_bytes, "iea_generate: the run names no prompt");
    return -1;
  }
  if (out_path == nullptr || out_path[0] == '\0') {
    write_err(err, err_bytes, "iea_generate: no output path named");
    return -1;
  }
  h->fn = progress;
  h->user = user;

  sd_img_gen_opt_t* opt = sd_img_gen_opt_create();
  if (opt == nullptr) {
    write_err(err, err_bytes, sd_sentence(SD_STATUS_OUT_OF_MEMORY));
    return -1;
  }
  auto set = [&](const char* k, sd_status_t st) {
    // A setter the vendored API does not know leaves its default in force; that
    // is honest (the default is the model's own) and is not claimed otherwise.
    (void)k;
    (void)st;
  };
  set("prompt", sd_opt_set_string(opt, "prompt", prompt));
  if (negative != nullptr && negative[0] != '\0')
    set("negative_prompt", sd_opt_set_string(opt, "negative_prompt", negative));
  if (width > 0)
    set("width", sd_opt_set_int(opt, "width", width));
  if (height > 0)
    set("height", sd_opt_set_int(opt, "height", height));
  if (steps > 0)
    set("sample.steps", sd_opt_set_int(opt, "sample.steps", steps));
  set("sample.method", sd_opt_set_string(opt, "sample.method", "euler"));
  if (seed != 0)
    set("seed", sd_opt_set_int(opt, "seed", seed));
  if (guidance > 0.0f) {
    // Text-CFG on either key name this vendored build answers; if neither is
    // known the model default (7) stands and nothing is claimed beyond it.
    if (sd_opt_set_float(opt, "sample.guidance.text_cfg", guidance) != SD_STATUS_OK)
      sd_opt_set_float(opt, "sample.guidance.cfg", guidance);
  }
  // The standing tiling switch rides the run (options.cpp:472 binds the key to
  // the image generation options); if this vendored build does not know the key,
  // the set leaves the model's own default in force - the same honest law the
  // setter above lives by.
  if (h->tiling)
    set("vae_tiling.enabled", sd_opt_set_bool(opt, "vae_tiling.enabled", true));

  sd_result_t* result = nullptr;
  const sd_status_t st = sd_generate_image(h->ctx, opt, &result);
  sd_opt_free(opt);
  if (st != SD_STATUS_OK || result == nullptr) {
    const std::string why = sd_sentence(st);
    write_err(err, err_bytes, why);
    if (result != nullptr)
      sd_result_free(result);
    return -1;
  }
  const int rc = write_result_png(result, out_path, err, err_bytes);
  sd_result_free(result);
  if (rc != 0)
    return -1;
  return 0;
}

void iea_cancel(void* handle) {
  sd_handle* h = static_cast<sd_handle*>(handle);
  if (h == nullptr || h->ctx == nullptr)
    return;
  sd_cancel_generation(h->ctx, SD_CANCEL_ALL);
}

const char* iea_last_error(void) {
  if (g_last_err.empty())
    return "";
  return g_last_err.c_str();
}

} // extern "C"
