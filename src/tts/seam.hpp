// seam.hpp — the TTS seam: the vendored qwen3-tts.cpp pipeline behind ONE
// dlopen'd library, never linked into the server (the imagesvc engine law:
// absence is a reported state, not a failure). The loader mirrors the test's
// own table (src/tests/test_tts.cpp:27-70) symbol for symbol; if this file and
// that one ever disagree about a symbol, the suite catchs it first.
#ifndef FLEET_TTS_SEAM_HPP
#define FLEET_TTS_SEAM_HPP

#include "../../third_party/qwen3-tts.cpp/src/qwen3tts_c_api.h"

#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fleet::tts {

struct Seam {
  void* h = nullptr;
  void (*defaults)(Qwen3TtsParams*) = nullptr;
  Qwen3Tts* (*create)(const char*, int32_t) = nullptr;
  int (*is_loaded)(const Qwen3Tts*) = nullptr;
  Qwen3TtsAudio* (*synthesize)(Qwen3Tts*, const char*, const Qwen3TtsParams*) = nullptr;
  Qwen3TtsAudio* (*synthesize_with_voice_file)(Qwen3Tts*, const char*, const char*,
                                               const Qwen3TtsParams*) = nullptr;
  // The owed order of specs/audio_studio_spec.md §6 lands here first: ICL
  // cloning, then the embedding pair. Streaming and raw-sample entry points
  // stay named-not-owed — the seam does not resolve them, and their absence
  // is the scope law, not a gap. Resolved-optional like the neighbors: a
  // library without them still opens, and the suite's owed-symbols case is
  // what names the absence.
  Qwen3TtsAudio* (*synthesize_in_context)(Qwen3Tts*, const char*, const char*, const char*,
                                          const Qwen3TtsParams*) = nullptr;
  int32_t (*extract_embedding_file)(Qwen3Tts*, const char*, float*, int32_t) = nullptr;
  Qwen3TtsAudio* (*synthesize_with_embedding)(Qwen3Tts*, const char*, const float*, int32_t,
                                              const Qwen3TtsParams*) = nullptr;
  int32_t (*sample_rate)(const Qwen3Tts*) = nullptr;
  void (*free_audio)(Qwen3TtsAudio*) = nullptr;
  void (*destroy)(Qwen3Tts*) = nullptr;
  const char* (*last_error)(const Qwen3Tts*) = nullptr;

  // Opens the library at `path` ("" falls back to the repo-relative default the
  // suite itself uses). `why` carries the sentence when it comes back false.
  bool open(const std::string& path, std::string& why) {
#ifdef _WIN32
    const char* name = path.empty() ? "build/libfleet-tts.so" : path.c_str();
    h = reinterpret_cast<void*>(::LoadLibraryExA(name, nullptr, 0));
    if (h == nullptr) {
      why = "LoadLibrary failed for " + std::string(name);
      return false;
    }
    auto get = [&](const char* n) {
      return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(h), n));
    };
#else
    const std::string name = path.empty() ? "build/libfleet-tts.so" : path;
    h = ::dlopen(name.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (h == nullptr) {
      why = "dlopen failed for " + name;
      return false;
    }
    auto get = [&](const char* n) { return ::dlsym(h, n); };
#endif
    defaults = reinterpret_cast<decltype(defaults)>(get("qwen3_tts_default_params"));
    create = reinterpret_cast<decltype(create)>(get("qwen3_tts_create"));
    is_loaded = reinterpret_cast<decltype(is_loaded)>(get("qwen3_tts_is_loaded"));
    synthesize = reinterpret_cast<decltype(synthesize)>(get("qwen3_tts_synthesize"));
    synthesize_with_voice_file = reinterpret_cast<decltype(synthesize_with_voice_file)>(
        get("qwen3_tts_synthesize_with_voice_file"));
    synthesize_in_context =
        reinterpret_cast<decltype(synthesize_in_context)>(get("qwen3_tts_synthesize_in_context"));
    extract_embedding_file =
        reinterpret_cast<decltype(extract_embedding_file)>(get("qwen3_tts_extract_embedding_file"));
    synthesize_with_embedding = reinterpret_cast<decltype(synthesize_with_embedding)>(
        get("qwen3_tts_synthesize_with_embedding"));
    sample_rate = reinterpret_cast<decltype(sample_rate)>(get("qwen3_tts_sample_rate"));
    free_audio = reinterpret_cast<decltype(free_audio)>(get("qwen3_tts_free_audio"));
    destroy = reinterpret_cast<decltype(destroy)>(get("qwen3_tts_destroy"));
    last_error = reinterpret_cast<decltype(last_error)>(get("qwen3_tts_get_error"));
    if (defaults == nullptr || create == nullptr || is_loaded == nullptr || synthesize == nullptr ||
        sample_rate == nullptr || free_audio == nullptr || destroy == nullptr) {
      why = "a symbol the server looks up is absent from " + std::string(name);
      return false;
    }
    return true;
  }

  ~Seam() {
    if (h != nullptr) {
#ifdef _WIN32
      ::FreeLibrary(reinterpret_cast<HMODULE>(h));
#else
      ::dlclose(h);
#endif
      h = nullptr;
    }
  }
};

} // namespace fleet::tts

#endif // FLEET_TTS_SEAM_HPP