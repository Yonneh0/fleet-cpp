// test_engine_seam.cpp — the seam from the server's side: dlopen the engine
// library the way imagesvc does, handshake on iea_abi FIRST (engine_api.h:42),
// and witness the refusals that must hold before any sampler graph stands.
//
// The library path is repo-relative ("build/libfleet-engine.so") because the
// suite runs from the repo root, the same law the fixture stores live by. A box
// without the Vulkan SDK does not build the library, and on such a box this TU
// fails loudly by name rather than skipping: the gate is the NUC, and the NUC
// builds it (make engine).
#include "core/test.hpp"
#include "engine/engine_api.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

struct engine_lib {
  void* h = nullptr;
  std::int32_t (*abi)() = nullptr;
  std::int32_t (*can_open)(const char*, char*, std::size_t) = nullptr;
  std::int32_t (*device_count)() = nullptr;
  std::int32_t (*device_at)(std::int32_t, iea_device*, char*, std::size_t) = nullptr;
  std::int32_t (*quant_count)(const char*) = nullptr;
  std::int32_t (*quant_at)(const char*, std::int32_t, iea_quant*, char*, std::size_t) = nullptr;
  void* (*load)(const char*, const char*, const char*, char*, std::size_t) = nullptr;
  void (*unload)(void*) = nullptr;
  std::int32_t (*loaded_info)(void*, char*, std::size_t, char*, std::size_t, std::int64_t*, char*,
                              std::size_t) = nullptr;
  std::int32_t (*generate)(void*, iea_kind, const char*, const char*, const char*, std::int32_t,
                           std::int32_t, std::int32_t, float, std::int64_t, const char*,
                           iea_progress_fn, void*, char*, std::size_t) = nullptr;
};

bool open_lib(engine_lib& e, std::string& why, const char* path = "build/libfleet-engine.so") {
#ifdef _WIN32
  e.h = ::LoadLibraryExA(path, nullptr, 0);
  if (e.h == nullptr) {
    why = "LoadLibrary failed";
    return false;
  }
  auto get = [&](const char* n) {
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(e.h), n));
  };
#else
  e.h = ::dlopen(path, RTLD_NOW | RTLD_GLOBAL);
  if (e.h == nullptr) {
    const char* d = ::dlerror(); // dlerror() consumes its message: read ONCE, never twice
    why = d != nullptr ? d : "dlopen failed";
    return false;
  }
  auto get = [&](const char* n) { return ::dlsym(e.h, n); };
#endif
  e.abi = reinterpret_cast<decltype(e.abi)>(get("iea_abi"));
  e.can_open = reinterpret_cast<decltype(e.can_open)>(get("iea_can_open"));
  e.device_count = reinterpret_cast<decltype(e.device_count)>(get("iea_device_count"));
  e.device_at = reinterpret_cast<decltype(e.device_at)>(get("iea_device_at"));
  e.quant_count = reinterpret_cast<decltype(e.quant_count)>(get("iea_quant_count"));
  e.quant_at = reinterpret_cast<decltype(e.quant_at)>(get("iea_quant_at"));
  e.load = reinterpret_cast<decltype(e.load)>(get("iea_load"));
  e.unload = reinterpret_cast<decltype(e.unload)>(get("iea_unload"));
  e.loaded_info = reinterpret_cast<decltype(e.loaded_info)>(get("iea_loaded_info"));
  e.generate = reinterpret_cast<decltype(e.generate)>(get("iea_generate"));
  if (e.abi == nullptr || e.can_open == nullptr || e.device_count == nullptr ||
      e.device_at == nullptr || e.quant_count == nullptr || e.quant_at == nullptr ||
      e.load == nullptr || e.unload == nullptr || e.loaded_info == nullptr ||
      e.generate == nullptr) {
    why = "a symbol the server looks up is absent";
    return false;
  }
  return true;
}

void write_file(const char* path, const char* bytes, std::size_t n) {
  std::FILE* f = std::fopen(path, "wb");
  if (f == nullptr)
    return;
  std::fwrite(bytes, 1, n, f);
  std::fclose(f);
}

} // namespace

FLEET_CASE(engineq, seam_library_handshakes_and_refuses_by_name) {
  engine_lib e;
  std::string why;
  FLEET_CHECK(open_lib(e, why));
  if (!why.empty()) {
    std::fprintf(stderr, "engineq seam: %s\n", why.c_str());
  }
  // The handshake is the first lookup and the only fatal one (engine_api.h:42-43).
  FLEET_CHECK_EQ(e.abi(), IMAGE_ENGINE_ABI);

  // container-law (SPEC:469-471; rulings R-1/R-2, handoff/lead.md): safetensors,
  // gguf and ckpt open by name; any other container is refused by name, before
  // anything is resident (engine_api.h:107-111). The refusal case also proves
  // the refusal sentence reaches the CALLER's err buffer, not only the engine's
  // thread-local last-error slot.
  char err[IMAGE_ENGINE_ERR_BYTES] = {0};

  // Each accepted container answers 0, by name, before any read.
  const char st_body[] = "safetens";
  const char* st_path = "t_seam_opens.safetensors";
  write_file(st_path, st_body, sizeof(st_body));
  std::memset(err, 0, sizeof(err));
  FLEET_CHECK_EQ(e.can_open(st_path, err, sizeof(err)), 0);
  std::remove(st_path);

  const char* ck_path = "t_seam_opens.ckpt";
  write_file(ck_path, st_body, sizeof(st_body));
  std::memset(err, 0, sizeof(err));
  FLEET_CHECK_EQ(e.can_open(ck_path, err, sizeof(err)), 0);
  std::remove(ck_path);

  // An unnamed container is refused by name, and the refusal names itself in
  // err: sd_backend.cpp's write_err sets both the caller's buffer and the
  // thread-local last-error slot; a refusal in silence is the defect pinned.
  const char* pt_path = "t_seam_refused.pt";
  write_file(pt_path, st_body, sizeof(st_body));
  std::memset(err, 0, sizeof(err));
  FLEET_CHECK_EQ(e.can_open(pt_path, err, sizeof(err)), -1);
  FLEET_CHECK(std::strlen(err) > 0);
  std::remove(pt_path);

  // A .gguf-named file opens: per container-law the container test is the name
  // suffix (has_suffix in sd_backend.cpp), not the file's magic bytes.
  const char gg_path[] = "t_seam_opens.gguf";
  char gg_body[16] = {0};
  gg_body[0] = 'G';
  gg_body[1] = 'G';
  gg_body[2] = 'U';
  gg_body[3] = 'F';
  write_file(gg_path, gg_body, sizeof(gg_body));
  std::memset(err, 0, sizeof(err));
  FLEET_CHECK_EQ(e.can_open(gg_path, err, sizeof(err)), 0);
  std::remove(gg_path);

  // Devices: the count is honest (zero on a box without a Vulkan stack) and
  // index zero, when it exists, carries a name and a memory figure.
  const std::int32_t n = e.device_count();
  FLEET_CHECK(n >= 0);
  if (n > 0) {
    iea_device dev{};
    std::memset(err, 0, sizeof(err));
    FLEET_CHECK_EQ(e.device_at(0, &dev, err, sizeof(err)), 0);
    FLEET_CHECK(dev.name[0] != '\0');
    FLEET_CHECK_EQ(dev.vulkan, 1);
    // The NUC probe said shaderFloat16 is false on RADV VEGAM; the engine may
    // report 0 or 1 only if it can mean it, and the registry cannot read it.
    FLEET_CHECK(dev.fp16_shaders == 0 || dev.fp16_shaders == 1);
  }
  e.unload(nullptr); // null handle is a no-op, not a crash
}

// The absent-library path must FAIL the open with words — never crash the process
// (same measured defect as test_tts.cpp:51 — dlerror() consumed by its own test in
// the ternary; the second read is nullptr). This case is that crash, pinned.
FLEET_CASE(engineq, absent_engine_seam_fails_open_with_words) {
  engine_lib e;
  std::string why;
  FLEET_CHECK(!open_lib(e, why, "build/libfleet-engine-NO-SUCH-LIB.so"));
  FLEET_CHECK(!why.empty());
}

// The load options are read, not carried: the parse stands before anything is
// resident, so these refusals need no weights and no device.
// SPEC#run-inherits-page-switch makes the standing switches ride iea_load's
// opts_json; a switch this seam does not carry must fail loudly by name, not
// drop silently.
FLEET_CASE(engineq, load_options_unknown_switches_are_refused_by_name) {
  engine_lib e;
  std::string why;
  FLEET_CHECK(open_lib(e, why));
  char err[IMAGE_ENGINE_ERR_BYTES] = {0};

  // An unknown key: refused, and the key itself named in the refusal.
  std::memset(err, 0, sizeof(err));
  void* h = e.load("t_seam_never_resident.gguf", nullptr,
                   "{\"tiling\":false,\"watermark\":true}", err, sizeof(err));
  FLEET_CHECK(h == nullptr);
  FLEET_CHECK(std::strlen(err) > 0);
  FLEET_CHECK(std::strstr(err, "watermark") != nullptr);

  // A value that is not a boolean: refused, the key named.
  std::memset(err, 0, sizeof(err));
  h = e.load("t_seam_never_resident.gguf", nullptr, "{\"tiling\":\"yes\"}", err, sizeof(err));
  FLEET_CHECK(h == nullptr);
  FLEET_CHECK(std::strlen(err) > 0);
  FLEET_CHECK(std::strstr(err, "tiling") != nullptr);

  // A malformed object: refused with words.
  std::memset(err, 0, sizeof(err));
  h = e.load("t_seam_never_resident.gguf", nullptr, "{tiling true", err, sizeof(err));
  FLEET_CHECK(h == nullptr);
  FLEET_CHECK(std::strlen(err) > 0);

  // Null opts stand as they always have: the load's own first sentence,
  // untouched by the parse this unit added.
  std::memset(err, 0, sizeof(err));
  h = e.load(nullptr, nullptr, nullptr, err, sizeof(err));
  FLEET_CHECK(h == nullptr);
  FLEET_CHECK(std::strlen(err) > 0);
  FLEET_CHECK(std::strstr(err, "no model path named") != nullptr);
}
