// test_tts.cpp — the TTS criterion, pinned: synthesis answers WAV bytes (RIFF
// header, the stated sample rate, a payload that is not silence), and the seam
// the library stands behind refuses honestly when no models are there.
//
// The seam library is dlopen'd repo-relative ("build/libfleet-tts.so"), the same
// law the engine seam test lives by; the E2E case runs the real pipeline only
// when FLEET_TTS_DIR names a model directory, and otherwise witnesses the
// refusal — the suite never pretends a model exists.
#include "../../third_party/qwen3-tts.cpp/src/qwen3tts_c_api.h"
#include "core/test.hpp"
#include "tts/wav.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

struct tts_lib {
  void* h = nullptr;
  void (*defaults)(Qwen3TtsParams*) = nullptr;
  Qwen3Tts* (*create)(const char*, int32_t) = nullptr;
  int (*is_loaded)(const Qwen3Tts*) = nullptr;
  Qwen3TtsAudio* (*synthesize)(Qwen3Tts*, const char*, const Qwen3TtsParams*) = nullptr;
  Qwen3TtsAudio* (*synthesize_with_voice_file)(Qwen3Tts*, const char*, const char*,
                                               const Qwen3TtsParams*) = nullptr;
  Qwen3TtsAudio* (*synthesize_in_context)(Qwen3Tts*, const char*, const char*, const char*,
                                          const Qwen3TtsParams*) = nullptr;
  int32_t (*extract_embedding_file)(Qwen3Tts*, const char*, float*, int32_t) = nullptr;
  Qwen3TtsAudio* (*synthesize_with_embedding)(Qwen3Tts*, const char*, const float*, int32_t,
                                              const Qwen3TtsParams*) = nullptr;
  int32_t (*sample_rate)(const Qwen3Tts*) = nullptr;
  void (*free_audio)(Qwen3TtsAudio*) = nullptr;
  void (*destroy)(Qwen3Tts*) = nullptr;
  const char* (*last_error)(const Qwen3Tts*) = nullptr;
};

bool open_lib(tts_lib& t, std::string& why, const char* path = "build/libfleet-tts.so") {
#ifdef _WIN32
  t.h = ::LoadLibraryExA(path, nullptr, 0);
  if (t.h == nullptr) {
    why = "LoadLibrary failed";
    return false;
  }
  auto get = [&](const char* n) {
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(t.h), n));
  };
#else
  t.h = ::dlopen(path, RTLD_NOW | RTLD_GLOBAL);
  if (t.h == nullptr) {
    const char* d = ::dlerror(); // dlerror() consumes its message: read ONCE, never twice
    why = d != nullptr ? d : "dlopen failed";
    return false;
  }
  auto get = [&](const char* n) { return ::dlsym(t.h, n); };
#endif
  t.defaults = reinterpret_cast<decltype(t.defaults)>(get("qwen3_tts_default_params"));
  t.create = reinterpret_cast<decltype(t.create)>(get("qwen3_tts_create"));
  t.is_loaded = reinterpret_cast<decltype(t.is_loaded)>(get("qwen3_tts_is_loaded"));
  t.synthesize = reinterpret_cast<decltype(t.synthesize)>(get("qwen3_tts_synthesize"));
  t.synthesize_with_voice_file = reinterpret_cast<decltype(t.synthesize_with_voice_file)>(
      get("qwen3_tts_synthesize_with_voice_file"));
  t.synthesize_in_context =
      reinterpret_cast<decltype(t.synthesize_in_context)>(get("qwen3_tts_synthesize_in_context"));
  t.extract_embedding_file =
      reinterpret_cast<decltype(t.extract_embedding_file)>(get("qwen3_tts_extract_embedding_file"));
  t.synthesize_with_embedding = reinterpret_cast<decltype(t.synthesize_with_embedding)>(
      get("qwen3_tts_synthesize_with_embedding"));
  t.sample_rate = reinterpret_cast<decltype(t.sample_rate)>(get("qwen3_tts_sample_rate"));
  t.free_audio = reinterpret_cast<decltype(t.free_audio)>(get("qwen3_tts_free_audio"));
  t.destroy = reinterpret_cast<decltype(t.destroy)>(get("qwen3_tts_destroy"));
  t.last_error = reinterpret_cast<decltype(t.last_error)>(get("qwen3_tts_get_error"));
  if (t.defaults == nullptr || t.create == nullptr || t.is_loaded == nullptr ||
      t.synthesize == nullptr || t.sample_rate == nullptr || t.free_audio == nullptr ||
      t.destroy == nullptr) {
    why = "a symbol the suite looks up is absent";
    return false;
  }
  return true;
}

} // namespace

FLEET_CASE(tts, wav_header_is_riff_and_carries_the_rate) {
  std::vector<float> wave(240);
  for (int i = 0; i < 240; ++i)
    wave[i] = 0.5f * std::sin(6.2831853f * 440.0f * float(i) / 24000.0f);
  const std::vector<uint8_t> b = fleet::tts::wav_bytes(wave.data(), 240, 24000);
  FLEET_CHECK_EQ(b.size(), static_cast<std::size_t>(44 + 480));
  FLEET_CHECK_EQ(std::memcmp(b.data(), "RIFF", 4), 0);
  FLEET_CHECK_EQ(std::memcmp(b.data() + 8, "WAVE", 4), 0);
  FLEET_CHECK_EQ(std::memcmp(b.data() + 12, "fmt ", 4), 0);
  const uint32_t riff_size = b[4] | (b[5] << 8) | (b[6] << 16) | (uint32_t(b[7]) << 24);
  FLEET_CHECK_EQ(riff_size, 36u + 480u);
  const uint32_t fmt_len = b[16] | (b[17] << 8) | (b[18] << 16) | (uint32_t(b[19]) << 24);
  FLEET_CHECK_EQ(fmt_len, 16u);
  FLEET_CHECK_EQ(uint32_t(b[20] | (b[21] << 8)), 1u); // PCM
  FLEET_CHECK_EQ(uint32_t(b[22] | (b[23] << 8)), 1u); // mono
  const uint32_t rate = b[24] | (b[25] << 8) | (b[26] << 16) | (uint32_t(b[27]) << 24);
  FLEET_CHECK_EQ(rate, 24000u);
  FLEET_CHECK_EQ(uint32_t(b[34] | (b[35] << 8)), 16u); // bits
  FLEET_CHECK_EQ(std::memcmp(b.data() + 36, "data", 4), 0);
  const uint32_t data_len = b[40] | (b[41] << 8) | (b[42] << 16) | (uint32_t(b[43]) << 24);
  FLEET_CHECK_EQ(data_len, 480u);
  // The payload is a tone, not silence: at least one sample leaves zero.
  bool loud = false;
  for (std::size_t i = 44; i < b.size(); i += 2) {
    const int v = static_cast<int>(int16_t(b[i] | (b[i + 1] << 8)));
    if (v != 0)
      loud = true;
  }
  FLEET_CHECK(loud);
}

FLEET_CASE(tts, silence_wraps_cleanly_and_clamps_at_full_scale) {
  std::vector<float> silent(64, 0.0f);
  std::vector<float> hot(4);
  hot[0] = 4.0f;  // above full scale
  hot[1] = -4.0f; // below it
  hot[2] = 1.0f;
  hot[3] = -1.0f;
  const std::vector<uint8_t> z = fleet::tts::wav_bytes(silent.data(), 64, 24000);
  bool all_zero = true;
  for (std::size_t i = 44; i < z.size(); i += 2) {
    const int v = static_cast<int>(int16_t(z[i] | (z[i + 1] << 8)));
    if (v != 0)
      all_zero = false;
  }
  FLEET_CHECK(all_zero);
  const std::vector<uint8_t> h = fleet::tts::wav_bytes(hot.data(), 4, 24000);
  const int16_t q0 = static_cast<int16_t>(h[44] | (h[45] << 8));
  const int16_t q1 = static_cast<int16_t>(h[46] | (h[47] << 8));
  FLEET_CHECK_EQ(static_cast<int>(q0), 32767);
  FLEET_CHECK_EQ(static_cast<int>(q1), -32767); // clamped to -1.0, not to INT16_MIN
}

FLEET_CASE(tts, seam_library_handshakes_and_refuses_without_models) {
  tts_lib t;
  std::string why;
  FLEET_CHECK(open_lib(t, why));
  if (t.h == nullptr)
    return; // the open failure above is the recorded fact; never call through null
  Qwen3TtsParams p{};
  t.defaults(&p);
  FLEET_CHECK_EQ(p.max_audio_tokens, 4096);
  FLEET_CHECK_EQ(p.language_id, 2050);
  FLEET_CHECK(p.temperature > 0.0f && p.temperature <= 1.0f);
  // A directory without the two GGUFs is refused: create answers NULL.
  Qwen3Tts* bad = t.create("t_tts_absent_dir", 2);
  FLEET_CHECK(bad == nullptr);
  if (bad != nullptr)
    t.destroy(bad);
}

// The absent-library path must FAIL the open with words — never crash the process.
// Measured defect 2026-12-11: on a tree where `make tts` has never run, the ternary
// in open_lib called dlerror() twice; the second call returns nullptr (dlerror
// consumes the message), and constructing the string from it segfaulted the suite
// (rc 139, no JSON witness). This case is that crash, pinned.
FLEET_CASE(tts, absent_seam_library_fails_open_with_words) {
  tts_lib t;
  std::string why;
  FLEET_CHECK(!open_lib(t, why, "build/libfleet-tts-NO-SUCH-LIB.so"));
  FLEET_CHECK(!why.empty());
}

// The mirror law (src/tts/seam.hpp:3-5) makes these two cases' partners in
// the seam land with them, not after: the owed order's resolutions and the
// frozen set it must preserve.
FLEET_CASE(tts, owed_seam_symbols_resolve_when_the_library_stands) {
  tts_lib t;
  std::string why;
  FLEET_CHECK(open_lib(t, why));
  if (t.h == nullptr)
    return; // the open failure above is the recorded fact; never call through null
  FLEET_CHECK(t.synthesize_in_context != nullptr);
  FLEET_CHECK(t.extract_embedding_file != nullptr);
  FLEET_CHECK(t.synthesize_with_embedding != nullptr);
}

FLEET_CASE(tts, frozen_params_hold_the_whole_documented_set) {
  tts_lib t;
  std::string why;
  FLEET_CHECK(open_lib(t, why));
  if (t.h == nullptr)
    return;
  Qwen3TtsParams p{};
  t.defaults(&p);
  // The eight fields the doors freeze (audio_studio_spec.md §6), held whole:
  // header docs at qwen3tts_c_api.h:15-25, implementation measured at
  // third_party/qwen3-tts.cpp/src/qwen3tts_c_api.cpp:93-104. Exact equality is
  // sound here — the defaults are literal assignments, not computed values.
  FLEET_CHECK_EQ(p.max_audio_tokens, 4096);
  FLEET_CHECK_EQ(p.temperature, 0.9f);
  FLEET_CHECK_EQ(p.top_p, 1.0f);
  FLEET_CHECK_EQ(p.top_k, 50);
  FLEET_CHECK_EQ(p.n_threads, 4);
  FLEET_CHECK_EQ(p.repetition_penalty, 1.05f);
  FLEET_CHECK_EQ(p.language_id, 2050);
  FLEET_CHECK(p.ref_code_path == nullptr);
}

FLEET_CASE(tts, synthesis_answers_wav_bytes_when_models_are_named) {
  const char* dir = std::getenv("FLEET_TTS_DIR");
  tts_lib t;
  std::string why;
  FLEET_CHECK(open_lib(t, why));
  if (t.h == nullptr)
    return; // the open failure is the recorded fact; never call through null
  if (dir == nullptr || *dir == '\0') {
    // No models on this box: the honest refusal is the case.
    Qwen3Tts* bad = t.create("t_tts_absent_dir", 2);
    FLEET_CHECK(bad == nullptr);
    if (bad != nullptr)
      t.destroy(bad);
    return;
  }
  Qwen3Tts* h = t.create(dir, 4);
  if (h == nullptr) {
    std::fprintf(stderr, "tts: create(%s) refused\n", dir);
    FLEET_CHECK(h != nullptr);
    return;
  }
  FLEET_CHECK_EQ(t.is_loaded(h), 1);
  FLEET_CHECK_EQ(t.sample_rate(h), 24000);
  Qwen3TtsParams p{};
  t.defaults(&p);
  p.max_audio_tokens = 512;
  Qwen3TtsAudio* a = t.synthesize(h, "fleet standing up.", &p);
  FLEET_CHECK(a != nullptr);
  if (a != nullptr) {
    FLEET_CHECK(a->n_samples > 0);
    FLEET_CHECK_EQ(a->sample_rate, 24000);
    const std::vector<uint8_t> wav =
        fleet::tts::wav_bytes(a->samples, a->n_samples, a->sample_rate);
    FLEET_CHECK_EQ(wav.size(), static_cast<std::size_t>(44 + 2 * a->n_samples));
    FLEET_CHECK_EQ(std::memcmp(wav.data(), "RIFF", 4), 0);
    bool loud = false;
    for (std::size_t i = 44; i < wav.size(); i += 2) {
      const int v = static_cast<int>(int16_t(wav[i] | (wav[i + 1] << 8)));
      if (v != 0)
        loud = true;
    }
    FLEET_CHECK(loud);
    t.free_audio(a);
  }
  t.destroy(h);
}
