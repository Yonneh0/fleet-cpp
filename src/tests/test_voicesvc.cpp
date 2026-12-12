// test_voicesvc.cpp — the voice studio's doors, pinned over the wire: the shapes
// the restored voice page reads (status, model cards, stats, library, voices,
// the wav byte door and the job record), and the honest refusals where nothing
// stands. The TTS seam is dlopen'd inside the Store; with no library on the box
// the engine door answers in words and the suite witnesses the words.
#include "servers/voicesvc.hpp"

#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp"
#include "tts/wav.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using fleet::Json;

struct Scratch {
  Scratch() {
    std::error_code ec;
    root = std::filesystem::temp_directory_path(ec);
    if (ec)
      root = ".";
    const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    root /= "fleet-voicesvc-" + std::to_string(seed);
    std::filesystem::create_directories(root, ec);
    models = root / "models";
    library = root / "library";
    presets = root / "presets";
    for (const std::filesystem::path& d : {models, library, presets}) {
      std::error_code m;
      std::filesystem::create_directories(d, m);
    }
  }
  ~Scratch() {
    std::error_code rm;
    std::filesystem::remove_all(root, rm);
  }
  std::filesystem::path root, models, library, presets;
};

std::string b64(const std::vector<unsigned char>& in) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < in.size(); i += 3) {
    const std::uint32_t a = in[i];
    const std::uint32_t b = i + 1 < in.size() ? in[i + 1] : 0;
    const std::uint32_t c = i + 2 < in.size() ? in[i + 2] : 0;
    const std::uint32_t tri = (a << 16) | (b << 8) | c;
    out += tbl[(tri >> 18) & 63];
    out += tbl[(tri >> 12) & 63];
    out += i + 1 < in.size() ? tbl[(tri >> 6) & 63] : '=';
    out += i + 2 < in.size() ? tbl[tri & 63] : '=';
  }
  return out;
}

Json parse_body(const std::string& body) {
  fleet::Json::ParseErr pe;
  const std::optional<Json> j = Json::parse(body, &pe);
  return j.has_value() ? *j : Json();
}

} // anonymous namespace

FLEET_CASE(voicesvc, the_status_cards_and_speaks_answer_with_what_stands) {
  Scratch s;
  std::filesystem::create_directory(s.models / "family-a");
  std::filesystem::create_directory(s.models / "family-b");
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  FLEET_CHECK(!store.engine_standing());
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/status", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json st = parse_body(resp.body);
  FLEET_CHECK_EQ(st.find("engine_standing")->as_bool(), false);
  FLEET_CHECK(st.find("why")->is_string());
  FLEET_CHECK(st.find("cards")->as_int64() == 2);

  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/model-cards", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  const Json cards = parse_body(resp.body);
  FLEET_CHECK_EQ(cards.find("total")->as_int64(), 2);
  FLEET_CHECK(cards.find("items")->as_array().size() == 2);
  FLEET_CHECK_EQ(cards.find("items")->as_array()[0].find("id")->as_string(), "family-a");
  FLEET_CHECK_EQ(cards.find("items")->as_array()[0].find("loaded")->as_bool(), false);

  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/model-stats", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(parse_body(resp.body).find("total_bytes") != nullptr);

  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/library", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    // as_* answers a reference into the Json: name the answer, never read freed memory.
    const Json lib0 = parse_body(resp.body);
    FLEET_CHECK_EQ(lib0.find("total")->as_int64(), 0);
  }

  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/speak", resp, 3000,
                              "{\"text\": \"one quiet sentence\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200); // no engine stands: not a silent success
  FLEET_CHECK(resp.status != 404); // the door itself stands
  FLEET_CHECK(resp.status != 405);
  const Json refused = parse_body(resp.body);
  FLEET_CHECK(refused.find("message") != nullptr);
  FLEET_CHECK(refused.find("hint") != nullptr);

  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/listen", resp, 3000, "{}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200);
  srv.stop();
}

FLEET_CASE(voicesvc, the_library_and_presets_answer_in_the_shapes_the_page_reads) {
  Scratch s;
  const std::vector<float> tone(240, 0.1f);
  const std::vector<unsigned char> wav = fleet::tts::wav_bytes(tone.data(), 240, 24000);
  {
    std::ofstream out(s.library / "first.wav", std::ios::binary);
    out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
  }
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  // The listing sees what is on disk before any wire stands up: if this is 0, the
  // door below cannot be what failed.
  {
    const Json libdisk = store.library_json();
    FLEET_CHECK_EQ(libdisk.find("total")->as_int64(), 1);
  }
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/library", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  const Json lib = parse_body(resp.body);
  FLEET_CHECK_EQ(lib.find("total")->as_int64(), 1);
  const Json row = lib.find("items")->as_array()[0];
  FLEET_CHECK_EQ(row.find("id")->as_string(), "first.wav");
  FLEET_CHECK_EQ(row.find("wav")->as_string(), "/voice/audio/first.wav");

  r = fleet::httpclient::get("127.0.0.1", port, "/voice/audio/first.wav", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body.size(), wav.size());
  FLEET_CHECK_EQ(resp.body.compare(0, 4, "RIFF"), 0);

  r = fleet::httpclient::get("127.0.0.1", port, "/voice/audio/nothing.wav", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200);

  const std::vector<unsigned char> tiny = {1u, 2u, 3u, 4u};
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/save", resp, 3000,
                              "{\"name\": \"kept.wav\", \"data\": \"" + b64(tiny) + "\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    const Json vlist = parse_body(resp.body);
    FLEET_CHECK_EQ(vlist.find("total")->as_int64(), 1);
  }
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices/kept.wav", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    const Json vone = parse_body(resp.body);
    FLEET_CHECK_EQ(vone.find("name")->as_string(), "kept.wav");
  }
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/rename", resp, 3000,
                              "{\"from\": \"kept.wav\", \"to\": \"renamed.wav\"}",
                              "application/json");
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/delete", resp, 3000,
                              "{\"name\": \"renamed.wav\"}", "application/json");
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices", resp, 3000);
  {
    const Json vgone = parse_body(resp.body);
    FLEET_CHECK_EQ(vgone.find("total")->as_int64(), 0);
  }

  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/library/delete", resp, 3000,
                              "{\"name\": \"first.wav\"}", "application/json");
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/library", resp, 3000);
  {
    const Json vgone = parse_body(resp.body);
    FLEET_CHECK_EQ(vgone.find("total")->as_int64(), 0);
  }
  srv.stop();
}

// dev-x1-voicesave-1: the save door wrote any plain name, so a voice saved as
// "grandma" listed in GET /voice/api/voices and read back by name, yet could
// never speak: resolve_voice_reference answers <stem>.wav and <stem>.txt under
// the presets directory, so every speak naming it replied "no voice is named".
// The save door now refuses a name the resolve cannot reach, in its own words;
// both directions are pinned here — the .wav save still succeeds, the
// extension-less save is refused with a message saying why.
FLEET_CASE(voicesvc, the_save_door_refuses_a_name_the_speak_door_could_never_reach) {
  Scratch s;
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  const std::vector<unsigned char> tiny = {1u, 2u, 3u, 4u};

  // The .wav direction still saves — the shape the page's keeping hand uses.
  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::post(
      "127.0.0.1", port, "/voice/api/voices/save", resp, 3000,
      "{\"name\": \"kept.wav\", \"data\": \"" + b64(tiny) + "\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);

  // The extension-less direction is refused, and the refusal says why: the name
  // that was refused and the .wav it must carry, not a bare BAD_ARGS.
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/save", resp, 3000,
                              "{\"name\": \"grandma\", \"data\": \"" + b64(tiny) + "\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 400);
  const Json refusal = parse_body(resp.body);
  const Json* message = refusal.find("message");
  FLEET_CHECK(message != nullptr);
  FLEET_CHECK(message->is_string());
  FLEET_CHECK(message->as_string().find("grandma") != std::string::npos);
  FLEET_CHECK(message->as_string().find(".wav") != std::string::npos);

  // Nothing was written under the refused name: the listing still holds the one
  // save that can speak.
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    const Json vlist = parse_body(resp.body);
    FLEET_CHECK_EQ(vlist.find("total")->as_int64(), 1);
  }
  srv.stop();
}

// dev-x1-renamewire-1: the rename door moved a voice onto a new name carrying
// no .wav and left it listing but unresolvable — the same orphan the save door
// refuses just above (cc07be8): resolve_voice_reference answers <stem>.wav
// under the presets directory (voicesvc.cpp:679-690), so a voice renamed
// extension-less lists and reads back yet can never speak. The rename door now
// refuses a new name the speak door could never reach, in its own words; both
// directions are pinned here — the .wav rename still lands and the voice
// stands under the new name, and the extension-less rename is refused with the
// old name still standing.
FLEET_CASE(voicesvc, the_rename_door_refuses_a_new_name_the_speak_door_could_never_reach) {
  Scratch s;
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  const std::vector<unsigned char> tiny = {1u, 2u, 3u, 4u};

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::post(
      "127.0.0.1", port, "/voice/api/voices/save", resp, 3000,
      "{\"name\": \"kept.wav\", \"data\": \"" + b64(tiny) + "\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);

  // The .wav direction still renames — and the voice stands under the new name.
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/rename", resp, 3000,
                              "{\"from\": \"kept.wav\", \"to\": \"renamed.wav\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices/renamed.wav", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    const Json vone = parse_body(resp.body);
    FLEET_CHECK_EQ(vone.find("name")->as_string(), "renamed.wav");
  }

  // The extension-less direction is refused, and the refusal says why: the new
  // name that was refused and the .wav it must carry, not a bare BAD_ARGS.
  r = fleet::httpclient::post("127.0.0.1", port, "/voice/api/voices/rename", resp, 3000,
                              "{\"from\": \"renamed.wav\", \"to\": \"orphaned\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 400);
  const Json refusal = parse_body(resp.body);
  const Json* message = refusal.find("message");
  FLEET_CHECK(message != nullptr);
  FLEET_CHECK(message->is_string());
  FLEET_CHECK(message->as_string().find("orphaned") != std::string::npos);
  FLEET_CHECK(message->as_string().find(".wav") != std::string::npos);

  // Nothing moved under the refused name: the voice still stands at its old
  // name, and the list still holds the one voice that can speak.
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices/renamed.wav", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/voice/api/voices", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  {
    const Json vlist = parse_body(resp.body);
    FLEET_CHECK_EQ(vlist.find("total")->as_int64(), 1);
  }
  srv.stop();
}

FLEET_CASE(voicesvc, the_job_door_answers_a_refusal_in_words_for_a_job_that_never_stood) {
  Scratch s;
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::httpclient::get("127.0.0.1", port, "/voice/api/jobs/v9", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200);
  FLEET_CHECK(resp.status != 404); // the door stands; the JOB does not
  const Json refusal = parse_body(resp.body);
  FLEET_CHECK(refusal.find("message") != nullptr);
  srv.stop();
}

FLEET_CASE(voicesvc, the_speak_door_names_the_absence_it_cannot_fill) {
  // R-1, 2026-12-11: the speak door's absence law, pinned across the states
  // this suite can construct. With no TTS seam standing, speak names the
  // absence: 403 capability_unavailable (ops.cpp:15-16), the honesty shape
  // {code,message,detail,hint}, a message naming what is missing, and a hint.
  // The other half of the law — a named model that does not stand answering
  // capability_unavailable naming that model, and a genuine engine refusal of
  // a directory that does stand remaining Internal — needs a standing seam,
  // which this suite does not build (a test-only injection hook was declined:
  // a pin built to pass proves nothing, R4). That half is witnessed live on
  // the real deployment 10.255.0.9:9120, captured in the verifying session,
  // per the lead's ruling.
  Scratch s;
  fleet::voicesvc::Store::Paths p{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(p), "no-such-voice-library-here.so");
  FLEET_CHECK(!store.engine_standing());
  fleet::httpsrv::Server srv;
  fleet::voicesvc::register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  fleet::httpclient::ClientResponse resp;
  fleet::Result r =
      fleet::httpclient::post("127.0.0.1", port, "/voice/api/speak", resp, 3000,
                              "{\"text\": \"one quiet sentence\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 403); // CapabilityUnavailable (ops.cpp:15-16)
  const Json refusal = parse_body(resp.body);
  FLEET_CHECK_EQ(refusal.find("code")->as_string(), "CAPABILITY_UNAVAILABLE");
  const Json* message = refusal.find("message");
  FLEET_CHECK(message != nullptr);
  FLEET_CHECK(message->is_string());
  FLEET_CHECK(message->as_string().find("no voice engine stands") != std::string::npos);
  const Json* hint = refusal.find("hint");
  FLEET_CHECK(hint != nullptr);
  FLEET_CHECK(hint->is_string());
  srv.stop();
}

// FOCUS 8's door half: the speak body's parameters reach the engine, or this
// case says so. speak() builds its Qwen3TtsParams through speak_params_from
// and forwards the struct untouched, so what that function returns is what
// the seam receives — a field parsed and then dropped on the floor fails
// here. The seam arrives as a PARAMETER, not an injection hook into Store
// (the hook declined at the case above re-wired the Store itself; this
// function is production code the door runs, so the pin tests the door's
// own parse). The fake defaults below carry the documented frozen set;
// their truth against the vendor is pinned separately in test_tts.cpp
// (frozen_params_hold_the_whole_documented_set), so together the two files
// say: the seam's defaults are the frozen set, and the door forwards them
// unless the body overrides.
static int g_fake_default_calls = 0;
static void fake_seam_defaults(Qwen3TtsParams* p) {
  ++g_fake_default_calls;
  *p = Qwen3TtsParams{4096, 0.9f, 1.0f, 50, 4, 1.05f, 2050, nullptr};
}

FLEET_CASE(voicesvc, speak_params_carry_every_set_field_and_freeze_the_rest) {
  fleet::tts::Seam fake;
  fake.defaults = fake_seam_defaults;

  // Everything set: the struct carries every field the body set, and the
  // seam was actually consulted for the defaults underneath.
  g_fake_default_calls = 0;
  std::string why;
  Json all = parse_body("{\"text\":\"hi\",\"max_audio_tokens\":1024,"
                        "\"temperature\":0.3,\"top_p\":0.8,\"top_k\":20,"
                        "\"n_threads\":2,\"repetition_penalty\":1.2,"
                        "\"language_id\":2058}");
  const Qwen3TtsParams p = fleet::voicesvc::speak_params_from(fake, all, why);
  FLEET_CHECK(why.empty());
  FLEET_CHECK_EQ(g_fake_default_calls, 1);
  FLEET_CHECK_EQ(p.max_audio_tokens, 1024);
  FLEET_CHECK_EQ(p.temperature, 0.3f);
  FLEET_CHECK_EQ(p.top_p, 0.8f);
  FLEET_CHECK_EQ(p.top_k, 20);
  FLEET_CHECK_EQ(p.n_threads, 2);
  FLEET_CHECK_EQ(p.repetition_penalty, 1.2f);
  FLEET_CHECK_EQ(p.language_id, 2058);
  FLEET_CHECK(p.ref_code_path == nullptr);

  // Nothing set: the frozen defaults, byte-for-byte — "omitted means
  // default" measured, not assumed, and today's behaviour provably
  // unchanged for every body the page sends now.
  g_fake_default_calls = 0;
  std::string why2;
  Json none = parse_body("{\"text\":\"hi\"}");
  const Qwen3TtsParams q = fleet::voicesvc::speak_params_from(fake, none, why2);
  FLEET_CHECK(why2.empty());
  FLEET_CHECK_EQ(g_fake_default_calls, 1);
  FLEET_CHECK_EQ(q.max_audio_tokens, 4096);
  FLEET_CHECK_EQ(q.temperature, 0.9f);
  FLEET_CHECK_EQ(q.top_p, 1.0f);
  FLEET_CHECK_EQ(q.top_k, 50);
  FLEET_CHECK_EQ(q.n_threads, 4);
  FLEET_CHECK_EQ(q.repetition_penalty, 1.05f);
  FLEET_CHECK_EQ(q.language_id, 2050);
  FLEET_CHECK(q.ref_code_path == nullptr);

  // One set, the rest frozen: no hard-coded overwrite hiding between.
  std::string why3;
  Json one = parse_body("{\"text\":\"hi\",\"temperature\":0.0}");
  const Qwen3TtsParams o = fleet::voicesvc::speak_params_from(fake, one, why3);
  FLEET_CHECK(why3.empty());
  FLEET_CHECK_EQ(o.temperature, 0.0f); // 0 = greedy, the header's own words
  FLEET_CHECK_EQ(o.max_audio_tokens, 4096);
  FLEET_CHECK_EQ(o.language_id, 2050);

  // Legal edges: top_k 0 (disabled) and top_p 1.0 stand.
  std::string why4;
  Json edges = parse_body("{\"text\":\"hi\",\"top_k\":0,\"top_p\":1.0}");
  const Qwen3TtsParams e = fleet::voicesvc::speak_params_from(fake, edges, why4);
  FLEET_CHECK(why4.empty());
  FLEET_CHECK_EQ(e.top_k, 0);
  FLEET_CHECK_EQ(e.top_p, 1.0f);

  // The refusals answer in words — the door's law, not the engine's:
  // temperature outside [0,1]; top_p outside (0,1]; n_threads below 1;
  // max_audio_tokens below 1; repetition_penalty at or below 0; a field of
  // the wrong JSON kind; and the eighth field, ref_code_path, which is the
  // engine's escape hatch and never the door's.
  const char* bad[] = {
      "{\"text\":\"hi\",\"temperature\":2.0}",
      "{\"text\":\"hi\",\"temperature\":-0.5}",
      "{\"text\":\"hi\",\"top_p\":0}",
      "{\"text\":\"hi\",\"top_p\":1.5}",
      "{\"text\":\"hi\",\"n_threads\":0}",
      "{\"text\":\"hi\",\"max_audio_tokens\":0}",
      "{\"text\":\"hi\",\"repetition_penalty\":0}",
      "{\"text\":\"hi\",\"max_audio_tokens\":\"many\"}",
      "{\"text\":\"hi\",\"ref_code_path\":\"/tmp/codecs.bin\"}",
  };
  for (const char* raw : bad) {
    std::string w;
    fleet::voicesvc::speak_params_from(fake, parse_body(raw), w);
    if (w.empty()) {
      std::fprintf(stderr, "voicesvc: a bad ask went unrefused: %s\n", raw);
      FLEET_CHECK(!w.empty());
    }
  }
}

FLEET_CASE(voicesvc, a_well_formed_speak_against_a_closed_seam_answers_the_absence_sentence) {
  // The law the null-pointer crash broke: a well-formed speak body against a
  // seam whose defaults is nullptr answers the CapabilityUnavailable sentence
  // rather than crashing. Pinned at both ends — the params law consults no
  // defaults that do not stand and answers in words or nothing, never through
  // a null pointer, and the store answers the absence sentence for a body
  // that asked nothing wrong. The broader absence pin lives in
  // the_speak_door_names_the_absence_it_cannot_fill; this case is the crash's
  // own witness, landed with the guard in the params law (2026-12-12).
  fleet::tts::Seam closed; // never opened: defaults stays nullptr (seam.hpp:23)
  FLEET_CHECK(closed.defaults == nullptr);
  std::string why;
  const Qwen3TtsParams p = fleet::voicesvc::speak_params_from(
      closed, parse_body("{\"text\":\"one quiet sentence\"}"), why);
  FLEET_CHECK(why.empty()); // a well-formed ask is well-formed against a closed seam
  FLEET_CHECK(p.ref_code_path == nullptr);

  Scratch s;
  fleet::voicesvc::Store::Paths paths{s.models, s.library, s.presets};
  fleet::voicesvc::Store store(std::move(paths), "no-such-voice-library-here.so");
  FLEET_CHECK(!store.engine_standing());
  std::string job_id, wav_name;
  const fleet::Result r =
      store.speak(parse_body("{\"text\":\"one quiet sentence\"}"), job_id, wav_name);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::CapabilityUnavailable);
  FLEET_CHECK(r.message.find("no voice engine stands") != std::string::npos);
}

// ---- the in-context voice law (item 8) -----------------------------------
// The seam resolves resolve-optional symbols (seam.hpp:29-34): a library that
// stands without one is legal, and the door's law is the same in every state
// — a symbol that does not stand is answered in words, never called through.
// The pins below walk that law for the two dispatches built on it, and the
// resolution law under them: every shape of a voice name answered in words or
// by a path, never by a guess.

static std::string g_icl_audio;
static std::string g_icl_text;
static int g_icl_calls = 0;

static Qwen3TtsAudio* fake_in_context(Qwen3Tts*, const char*, const char* ref_audio,
                                      const char* ref_text, const Qwen3TtsParams*) {
  ++g_icl_calls;
  g_icl_audio = ref_audio ? ref_audio : "";
  g_icl_text = ref_text ? ref_text : "";
  static const float samples[4] = {0.1f, -0.2f, 0.3f, -0.4f};
  return new Qwen3TtsAudio{samples, 4, 24000};
}

static Qwen3TtsAudio* fake_voice_file(Qwen3Tts*, const char*, const char*, const Qwen3TtsParams*) {
  static const float samples[4] = {0.1f, -0.2f, 0.3f, -0.4f};
  return new Qwen3TtsAudio{samples, 4, 24000};
}

FLEET_CASE(voicesvc, the_voice_reference_law_answers_every_shape_in_words) {
  Scratch s;
  const std::filesystem::path& p = s.presets;
  {
    std::ofstream out(p / "timbre.wav", std::ios::binary);
    out.write("RIFFx", 5);
  }
  {
    std::ofstream out(p / "clone.wav", std::ios::binary);
    out.write("RIFFx", 5);
  }
  {
    std::ofstream out(p / "clone.txt");
    out << "a transcript to clone";
  }
  {
    std::ofstream out(p / "lonely.txt");
    out << "a transcript without its audio";
  }
  {
    std::ofstream out(p / "empty.wav", std::ios::binary);
    out.write("RIFFx", 5);
  }
  {
    std::ofstream out(p / "empty.txt");
  }

  // No such voice: the words the door already answers with.
  const auto ghost = fleet::voicesvc::resolve_voice_reference(p, "ghost");
  FLEET_CHECK(!ghost.ok);
  FLEET_CHECK(ghost.why.find("no voice is named") != std::string::npos);

  // Audio only: the timbre reference, and the stem form resolves to it too.
  const auto timbre = fleet::voicesvc::resolve_voice_reference(p, "timbre.wav");
  FLEET_CHECK(timbre.ok);
  FLEET_CHECK(!timbre.in_context);
  FLEET_CHECK(timbre.audio.string().find("timbre.wav") != std::string::npos);
  const auto stem = fleet::voicesvc::resolve_voice_reference(p, "timbre");
  FLEET_CHECK(stem.ok);
  FLEET_CHECK(!stem.in_context);

  // Audio plus transcript: the in-context pair, both paths resolved and the
  // transcript's words in hand.
  const auto pair = fleet::voicesvc::resolve_voice_reference(p, "clone");
  FLEET_CHECK(pair.ok);
  FLEET_CHECK(pair.in_context);
  FLEET_CHECK(pair.transcript_text == "a transcript to clone");

  // A transcript without its audio: words, naming the absence — never a call
  // the engine could not honour.
  const auto half = fleet::voicesvc::resolve_voice_reference(p, "lonely");
  FLEET_CHECK(!half.ok);
  FLEET_CHECK(half.why.find("transcript") != std::string::npos);
  FLEET_CHECK(half.why.find("audio") != std::string::npos);

  // A transcript that stands empty: the same law — in-context cloning needs
  // words to hear.
  const auto empty = fleet::voicesvc::resolve_voice_reference(p, "empty");
  FLEET_CHECK(!empty.ok);
  FLEET_CHECK(empty.why.find("empty") != std::string::npos);
}

FLEET_CASE(voicesvc, the_in_context_dispatch_answers_its_absence_and_carries_the_reference) {
  Qwen3TtsParams p{};
  std::string why;

  // The seam resolves no in-context symbol: the absence is answered in words,
  // and the null pointer is never called through.
  fleet::tts::Seam closed;
  Qwen3TtsAudio* a =
      fleet::voicesvc::speak_with_reference(closed, nullptr, "say it", "ref.wav", "words", p, why);
  FLEET_CHECK(a == nullptr);
  FLEET_CHECK(why.find("in-context") != std::string::npos);
  FLEET_CHECK_EQ(g_icl_calls, 0);

  // The seam resolves it: the resolved reference — the audio path and the
  // transcript's words — is what reaches the engine, and nothing else.
  fleet::tts::Seam open;
  open.synthesize_in_context = fake_in_context;
  g_icl_calls = 0;
  why.clear();
  a = fleet::voicesvc::speak_with_reference(open, nullptr, "say it", "ref.wav", "words", p, why);
  FLEET_CHECK(a != nullptr);
  FLEET_CHECK(why.empty());
  FLEET_CHECK_EQ(g_icl_calls, 1);
  FLEET_CHECK(g_icl_audio.find("ref.wav") != std::string::npos);
  FLEET_CHECK(g_icl_text == "words");
  delete a; // the fake's own allocation; the seam's free_audio never saw it
}

FLEET_CASE(voicesvc, the_voice_file_dispatch_answers_the_absence_of_its_symbol) {
  // The same law on the adjacent symbol: the timbre dispatch reached the door
  // before this lesson was learned, and a library resolving without it would
  // have been called through a null pointer. The guard and its pin land with
  // the in-context unit; the witness stays.
  Qwen3TtsParams p{};
  std::string why;

  fleet::tts::Seam closed;
  Qwen3TtsAudio* a =
      fleet::voicesvc::speak_with_voice_file(closed, nullptr, "say it", "ref.wav", p, why);
  FLEET_CHECK(a == nullptr);
  FLEET_CHECK(why.find("voice-file") != std::string::npos);

  fleet::tts::Seam open;
  open.synthesize_with_voice_file = fake_voice_file;
  why.clear();
  a = fleet::voicesvc::speak_with_voice_file(open, nullptr, "say it", "ref.wav", p, why);
  FLEET_CHECK(a != nullptr);
  FLEET_CHECK(why.empty());
  delete a;
}
