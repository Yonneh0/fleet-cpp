// test_engine_load.cpp — the dynamic-quant closure: the engine loads a GGUF,
// converts whole weights at load time to the declared rung, and refuses rungs
// and containers the table does not offer. The fixture bytes come from the
// in-tree safetensors-to-GGUF writer, so what the engine reads is exactly what
// the bridge ships, never a hand-poisoned blob.
#include "core/test.hpp"
#include "engine/engine_api.h"
#include "tools/safetensors2gguf.hpp"

#include "ggml-quants.h"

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
  std::int32_t (*quant_count)(const char*) = nullptr;
  std::int32_t (*quant_at)(const char*, std::int32_t, iea_quant*, char*, std::size_t) = nullptr;
  void* (*load)(const char*, const char*, const char*, char*, std::size_t) = nullptr;
  void (*unload)(void*) = nullptr;
  std::int32_t (*loaded_info)(void*, char*, std::size_t, char*, std::size_t, std::int64_t*, char*,
                              std::size_t) = nullptr;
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
  e.quant_count = reinterpret_cast<decltype(e.quant_count)>(get("iea_quant_count"));
  e.quant_at = reinterpret_cast<decltype(e.quant_at)>(get("iea_quant_at"));
  e.load = reinterpret_cast<decltype(e.load)>(get("iea_load"));
  e.unload = reinterpret_cast<decltype(e.unload)>(get("iea_unload"));
  e.loaded_info = reinterpret_cast<decltype(e.loaded_info)>(get("iea_loaded_info"));
  if (e.abi == nullptr || e.can_open == nullptr || e.device_count == nullptr ||
      e.quant_count == nullptr || e.quant_at == nullptr || e.load == nullptr ||
      e.unload == nullptr || e.loaded_info == nullptr) {
    why = "a symbol the server looks up is absent";
    return false;
  }
  return true;
}

// 4 Mi elements: 16 MiB resident as f32, and enough blocks that the q2 rung's
// resident size disagrees with native by far more than one MiB of rounding.
constexpr std::int64_t kN = 4 * 1024 * 1024;

} // namespace

FLEET_CASE(engineq, load_converts_whole_weights_to_the_declared_rung) {
  engine_lib e;
  std::string why;
  FLEET_CHECK(open_lib(e, why));
  if (!why.empty()) {
    std::fprintf(stderr, "engineq load: %s\n", why.c_str());
  }

  const bool has_device = e.device_count() > 0;
  if (!has_device) {
    // A box with no image device must refuse, naming why, not fake residency.
    char err[IMAGE_ENGINE_ERR_BYTES] = {0};
    FLEET_CHECK(e.load("t_engine_absent.gguf", "q2", nullptr, err, sizeof(err)) == nullptr);
    // The refusal is checked; the conversion law could not run on this box.
    // That is a SKIP, not a pass: a case that returned here reported green
    // while the whole law - gguf fixture, can_open, the rung table, q2
    // conversion, native residency, the rung refusal - never executed. The
    // harness law (test.hpp): a run carrying any skip is not ok; a skip is
    // not a pass. An in-case return dodged even the skip accounting.
    throw fleet::CaseSkip("no image device on this box - the refusal is checked, "
                          "the conversion law did not run");
  }

  fleet::st2gg::tensor_out t;
  t.name = "w";
  t.shape = {kN};
  t.type = GGML_TYPE_F32;
  t.bytes.assign(static_cast<std::size_t>(kN) * 4, 0);
  std::string message;
  FLEET_CHECK(fleet::st2gg::write_gguf({t}, "t_engine_load.gguf", message));
  if (!message.empty()) {
    std::fprintf(stderr, "engineq load: fixture: %s\n", message.c_str());
  }

  char err[IMAGE_ENGINE_ERR_BYTES] = {0};
  FLEET_CHECK_EQ(e.can_open("t_engine_load.gguf", err, sizeof(err)), 0);

  // The table offers exactly the two rungs the loader implements.
  FLEET_CHECK_EQ(e.quant_count("t_engine_load.gguf"), 2);
  iea_quant q{};
  FLEET_CHECK_EQ(e.quant_at("t_engine_load.gguf", 0, &q, err, sizeof(err)), 0);
  FLEET_CHECK_EQ(std::strcmp(q.name, "native"), 0);
  FLEET_CHECK_EQ(e.quant_at("t_engine_load.gguf", 1, &q, err, sizeof(err)), 0);
  FLEET_CHECK_EQ(std::strcmp(q.name, "q2"), 0);
  FLEET_CHECK_EQ(static_cast<int>(q.bits), 2);

  // q2: whole weights converted at load; resident size is the formula's, not a guess.
  void* h = e.load("t_engine_load.gguf", "q2", nullptr, err, sizeof(err));
  FLEET_CHECK(h != nullptr);
  if (h != nullptr) {
    char file[128] = {0};
    char quant[32] = {0};
    std::int64_t mib = -1;
    FLEET_CHECK_EQ(
        e.loaded_info(h, file, sizeof(file), quant, sizeof(quant), &mib, err, sizeof(err)), 0);
    FLEET_CHECK_EQ(std::strcmp(quant, "q2"), 0);
    const std::int64_t blocks = (kN + QK_K - 1) / QK_K;
    const std::int64_t want =
        (blocks * static_cast<std::int64_t>(sizeof(block_q2_K))) / (1024 * 1024);
    FLEET_CHECK_EQ(mib, want);
    e.unload(h);
  }

  // native: the file's own bytes, resident whole.
  h = e.load("t_engine_load.gguf", "native", nullptr, err, sizeof(err));
  FLEET_CHECK(h != nullptr);
  if (h != nullptr) {
    char quant[32] = {0};
    std::int64_t mib = -1;
    FLEET_CHECK_EQ(e.loaded_info(h, nullptr, 0, quant, sizeof(quant), &mib, err, sizeof(err)), 0);
    FLEET_CHECK_EQ(std::strcmp(quant, "native"), 0);
    FLEET_CHECK_EQ(mib, static_cast<std::int64_t>(kN) * 4 / (1024 * 1024));
    e.unload(h);
  }

  // A rung the table does not offer is refused by name, never silently rounded.
  h = e.load("t_engine_load.gguf", "q8", nullptr, err, sizeof(err));
  FLEET_CHECK(h == nullptr);
  FLEET_CHECK(std::strstr(err, "q8") != nullptr);

  // The no-op law again, on the door that owns the handles.
  e.unload(nullptr);
  std::remove("t_engine_load.gguf");
}

// The absent-library path must FAIL the open with words — never crash the process
// (same measured defect as test_tts.cpp:51 — dlerror() consumed by its own test in
// the ternary; the second read is nullptr). This case is that crash, pinned.
FLEET_CASE(engineq, absent_engine_library_fails_open_with_words) {
  engine_lib e;
  std::string why;
  FLEET_CHECK(!open_lib(e, why, "build/libfleet-engine-NO-SUCH-LIB.so"));
  FLEET_CHECK(!why.empty());
}
