// src/tests/support/fake_engine.cpp — the RECORDING FAKE image engine (UNIT 1b).
//
// WHY THIS EXISTS. The image engine stands behind a dlopen seam (engine_api.h:7-13),
// and the real body (src/seam/sd_backend.cpp) is built by `make engine` over the
// vendored stable-diffusion.cpp — a 600-TU build that cannot run on X1. The server's
// law under test (SPEC#run-inherits-page-switch) is about what the SERVER
// hands the engine: the load options (iea_load's opts_json) composed from the three
// standing switches. To observe that hand-off WITHOUT the real engine, this fake
// stands in its place: it exports the same iea_* ABI, and its iea_load RECORDS the
// opts_json it was handed to a file the test can read back.
//
// It is a TEST FIXTURE, not a product. It is deliberately NOT under the Makefile's
// src/tests/*.cpp wildcard (this file sits in support/, one level down), so it is
// never linked into fleet-test; it is compiled separately by each door - the Linux
// door by the Makefile's fake-engine target into build/libfake_engine.so - and
// dlopen'd by the cases that need it. No MSVC door stands: the tree carries no
// scripts beyond the two release doors, and the suite lane that dlopens the fake
// is a Linux-box lane.
//
// The recorded file path is taken from the environment variable
// FLEET_FAKE_ENGINE_RECORD (set by the test before it loads a model); when unset it
// falls back to "fake_engine_last_load.json" in the working directory.
#include "engine/engine_api.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#ifdef _WIN32
#define FAKE_API __declspec(dllexport)
#else
#define FAKE_API __attribute__((visibility("default")))
#endif

// engine_api.h already declares each iea_* symbol; re-declaring the definition with
// FAKE_API (dllexport on Windows) is what exports it, and clang rightly notes the
// attribute is added on a redeclaration. The export is intended; silence the note.
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wdll-attribute-on-redeclaration"
#endif

namespace {

// One fake resident context. The handle the server holds is a pointer to this.
struct fake_handle {
  std::string path;
  std::string quant;
  std::string opts;
};

void set_err(char* err, std::size_t err_bytes, const char* msg) {
  if (err == nullptr || err_bytes == 0)
    return;
  std::snprintf(err, err_bytes, "%s", msg);
}

} // namespace

extern "C" {

FAKE_API std::int32_t iea_abi(void) { return IMAGE_ENGINE_ABI; }

// Permissive: the fake opens any path, so the server's container-law gate is not
// what this case is pinning. (The container law itself is pinned by test_engine_seam.)
FAKE_API std::int32_t iea_can_open(const char* gguf_path, char* err, std::size_t err_bytes) {
  (void)gguf_path;
  (void)err;
  (void)err_bytes;
  return 0;
}

FAKE_API std::int32_t iea_device_count(void) { return 0; }

FAKE_API std::int32_t iea_device_at(std::int32_t index, iea_device* out, char* err,
                                    std::size_t err_bytes) {
  (void)index;
  (void)out;
  set_err(err, err_bytes, "fake engine: no devices");
  return -1;
}

FAKE_API std::int32_t iea_quant_count(const char* gguf_path) {
  (void)gguf_path;
  return 1; // one rung: native
}

FAKE_API std::int32_t iea_quant_at(const char* gguf_path, std::int32_t index, iea_quant* out,
                                   char* err, std::size_t err_bytes) {
  (void)gguf_path;
  if (out == nullptr || index != 0) {
    set_err(err, err_bytes, "fake engine: quant index out of range");
    return -1;
  }
  std::snprintf(out->name, sizeof(out->name), "native");
  out->bits = 0;
  out->vram_mib = 0;
  out->supported = 1;
  return 0;
}

// THE RECORDING POINT. Whatever opts_json the server composed is written verbatim to
// the record file, so the test can assert the server handed it the standing switches.
FAKE_API void* iea_load(const char* gguf_path, const char* quant, const char* opts_json, char* err,
                        std::size_t err_bytes) {
  (void)err;
  (void)err_bytes;
  const std::string opts = (opts_json != nullptr) ? opts_json : "";
  // Record beside the model file so the pin case can find it without an env var
  // (an env var set in the test does not reliably cross into a dlopen'd DLL on
  // Windows — measured: the fake fell back to the CWD instead of seeing it).
  std::string rec = "iea_load_record.json";
  if (gguf_path != nullptr && gguf_path[0] != '\0') {
    const std::filesystem::path gp(gguf_path);
    if (!gp.parent_path().empty())
      rec = (gp.parent_path() / "iea_load_record.json").string();
  }
  {
    FILE* f = std::fopen(rec.c_str(), "wb");
    if (f != nullptr) {
      std::fwrite(opts.data(), 1, opts.size(), f);
      std::fclose(f);
    }
  }
  fake_handle* h = new (std::nothrow) fake_handle();
  if (h == nullptr) {
    set_err(err, err_bytes, "fake engine: out of memory");
    return nullptr;
  }
  h->path = (gguf_path != nullptr) ? gguf_path : "";
  h->quant = (quant != nullptr && quant[0] != '\0') ? quant : "native";
  h->opts = opts;
  return static_cast<void*>(h);
}

FAKE_API void iea_unload(void* handle) {
  delete static_cast<fake_handle*>(handle);
}

FAKE_API std::int32_t iea_loaded_info(void* handle, char* file_out, std::size_t file_bytes,
                                      char* quant_out, std::size_t quant_bytes,
                                      std::int64_t* resident_mib, char* err,
                                      std::size_t err_bytes) {
  (void)err;
  (void)err_bytes;
  const fake_handle* h = static_cast<const fake_handle*>(handle);
  if (h == nullptr) {
    set_err(err, err_bytes, "fake engine: null handle");
    return -1;
  }
  if (file_out != nullptr && file_bytes > 0)
    std::snprintf(file_out, file_bytes, "%s", h->path.c_str());
  if (quant_out != nullptr && quant_bytes > 0)
    std::snprintf(quant_out, quant_bytes, "%s", h->quant.c_str());
  if (resident_mib != nullptr)
    *resident_mib = 0;
  return 0;
}

FAKE_API std::int32_t iea_generate(void* handle, iea_kind kind, const char* prompt,
                                   const char* negative, const char* reference_path,
                                   std::int32_t width, std::int32_t height, std::int32_t steps,
                                   float guidance, std::int64_t seed, const char* out_path,
                                   iea_progress_fn progress, void* user, char* err,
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
  (void)progress;
  (void)user;
  (void)err;
  (void)err_bytes;
  // The pin cases never drive the worker, but a generate that is driven must not
  // crash: write an empty marker so a "done" job has its file, and report success.
  if (out_path != nullptr && out_path[0] != '\0') {
    FILE* f = std::fopen(out_path, "wb");
    if (f != nullptr)
      std::fclose(f);
  }
  return 0;
}

FAKE_API void iea_cancel(void* handle) { (void)handle; }

FAKE_API const char* iea_last_error(void) { return ""; }

} // extern "C"
