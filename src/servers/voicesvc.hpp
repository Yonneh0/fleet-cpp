// voicesvc.hpp — the voice studio's doors: one Server, one Store, one table of
// names the restored voice page (web/voice.js) actually asks. The law is the
// imagesvc law (src/servers/imagesvc.hpp): the table lives here, the wiring
// lives in the .cpp, and every door answers in words when the machine cannot —
// the TTS seam is dlopen'd, never linked, and its absence is a REPORTED state.
//
// The three directories the Store keeps live under the studio's data_root, the
// same Option A derivation control_server applies to images/ and projects/:
//   <data_root>/voices/models   one subdirectory per installed voice model;
//                               qwen3_tts_create() wants the directory holding
//                               the two GGUF files (qwen3tts_c_api.h:19-22)
//   <data_root>/voices/library  the renders the board has spoken; every wav a
//                               job finished is kept here and named by its job
//   <data_root>/voices/presets  saved voice references the page may speak with
// No getenv, no second knob: the paths arrive ready-made from the caller.
#ifndef FLEET_VOICESVC_HPP
#define FLEET_VOICESVC_HPP

#include "core/honesty.hpp"
#include "core/json.hpp"
#include "tts/seam.hpp"

#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace fleet::httpsrv {
class Server;
}

namespace fleet::voicesvc {

struct Store {
  struct Paths {
    std::filesystem::path models;
    std::filesystem::path library;
    std::filesystem::path presets;
  };

  // voice_lib empty = the repo-relative default the suite's own seam test uses
  // (src/tests/test_tts.cpp:49); a wrong path is a reported absence, never a
  // boot failure.
  Store(Paths paths, std::string voice_lib);
  ~Store();

  // ---- the documents (each one what the page's readers take) ----------------
  Json status_doc();
  Json model_cards_json();
  Json model_stats_json();
  Json library_json();
  Json voices_json();
  std::optional<Json> voice_named(const std::string& name);
  std::optional<Json> job_doc(const std::string& id);

  // ---- the acts -------------------------------------------------------------
  fleet::Result model_load(const std::string& id);
  fleet::Result model_unload(const std::string& id);
  fleet::Result library_delete(const std::string& name);
  fleet::Result voice_save(const Json& body);
  fleet::Result voice_rename(const std::string& from, const std::string& to);
  fleet::Result voice_delete(const std::string& name);
  fleet::Result speak(const Json& body, std::string& job_id, std::string& wav_name);

  // The finished render's bytes, for the door that plays them back.
  bool audio_bytes(const std::string& name, std::string& out, std::string& why);

  const std::string& engine_why() const { return engine_why_; }
  bool engine_standing() const { return seam_.h != nullptr; }

private:
  struct Job {
    std::string id;
    std::string state;  // done | failed
    std::string output; // the library name the wav stands under, when done
    std::string error;  // the words when failed
    std::string text;
    std::string voice;
    std::string model;
  };

  std::mutex mu_;
  Paths paths_;
  fleet::tts::Seam seam_;
  std::string engine_why_;
  // Which model ids stand resident right now: the handle the seam gave us, or
  // nothing. A handle is destroyed exactly when the unload door says so or the
  // Store dies; nothing else may free one.
  std::map<std::string, Qwen3Tts*> resident_;
  std::vector<Job> jobs_;
  std::int64_t next_seq_ = 1;

  std::vector<std::string> model_ids() const;
  std::vector<std::string> dir_names(const std::filesystem::path& p, bool dirs_only) const;
  Job* job_named(const std::string& id);
};

// The table: path, verb, and the sentence the door answers with when the wiring
// and the table disagree. One table for bookkeeping and registration alike
// (imagesvc.hpp law).
struct DoorSpec {
  const char* path;
  const char* method;
};
const std::vector<DoorSpec>& doors();

// The speak door's parameter pass-through, one function so the pin and the
// door cannot drift: the defaults come from the seam itself (never copied),
// the body's seven settable fields override them, and ref_code_path stays
// the engine's escape hatch, not the door's. speak() forwards the result
// untouched; the suite calls the same function with a fake seam.
Qwen3TtsParams speak_params_from(const fleet::tts::Seam& seam, const Json& body, std::string& why);

// The voice-reference law: a voice name resolves against the presets dir —
// audio stands at <stem>.wav, and a transcript may stand beside it at
// <stem>.txt. Every shape is answered in words or by a path, never by a
// guess: the struct carries a resolved reference, or the words for the
// absence.
struct VoiceReference {
  bool ok = false;                  // a usable reference resolved
  bool in_context = false;          // the transcript stood beside the audio
  std::filesystem::path audio;      // the reference audio, when ok
  std::filesystem::path transcript; // the transcript file, when in_context
  std::string transcript_text;      // the transcript's words, when in_context
  std::string why;                  // the words, when !ok
};
VoiceReference resolve_voice_reference(const std::filesystem::path& presets,
                                       const std::string& voice);

// The two dispatches, one function each so the pin and the door cannot
// drift: a seam that did not resolve a symbol is answered in words, never
// called through; a symbol that stands receives exactly the resolved
// reference — the audio's path and, for in-context cloning, the
// transcript's words — and nothing else.
Qwen3TtsAudio* speak_with_reference(const fleet::tts::Seam& seam, Qwen3Tts* h, const char* text,
                                    const std::filesystem::path& audio, const std::string& ref_text,
                                    const Qwen3TtsParams& p, std::string& why);
Qwen3TtsAudio* speak_with_voice_file(const fleet::tts::Seam& seam, Qwen3Tts* h, const char* text,
                                     const std::filesystem::path& audio, const Qwen3TtsParams& p,
                                     std::string& why);

void register_doors(fleet::httpsrv::Server& srv, Store& store);

} // namespace fleet::voicesvc

#endif // FLEET_VOICESVC_HPP