// src/tests/test_ols_voice_conf.cpp — the OLS-VOICE conformance pack (batch B5, unit B5a).
//
// The predecessor's voice studio (open-local-services) was recovered to
// ~/recovered/ols-source/ (READ-ONLY witness). Its doors are documented two ways that
// do not agree, and this pack is honest about both:
//   (a) the readme census  ~/recovered/ols-source/imagegen-readme.md:251-268 — a
//       `/tts/api/*` + `/tts/files/*` block. That prefix is the OLD name; the recovered
//       C++ never wires it (no `/tts/` route exists in apiserver.cpp).
//   (b) the wired truth  ~/recovered/ols-source/apiserver.cpp:3711-3942 — every voice
//       door the predecessor actually answered, all under `/voice/api/*` and
//       `/voice/files/*`, and the page script ~/recovered/ols-source/voice.js calls the
//       same `/voice/api/*` names (voice.js:89,268,301,1807,…).
// fleet-cpp answered (b): its doors are the `/voice/api/*` table at
// src/servers/voicesvc.cpp:916-926 plus the page-name prefixes at :806-908. So the
// conformance this pack pins is fleet's `/voice/*` surface against the predecessor's
// WIRED `/voice/*` surface, with the readme `/tts/*` census carried as the documented
// ancestor of each door. Where the readme names a door neither codebase wires (the
// scripts family, the preset wav, the job event stream, job cancel, the model list and
// job list, model download) the gap is an X row in specs/conformance_matrix.md §F, not
// a pin here — a pin would attest to a door that does not stand.
//
// B6a handler pass (operator-flagged): every pin below was then deepened against the
// predecessor's ACTUAL implementation, ~/recovered/ols-source/voiceservice.cpp (3,349
// lines), not just the readme/apiserver doc layer. Each pin now carries the handler
// witness beside the doc witness. The handler corrected the doc layer in four ways and
// confirmed it in the rest; where they disagree the handler wins and the pin comment says
// so. Headline handler truths, each re-read this session:
//   - the predecessor LINKED its engine — engineStateJson names it "audio.cpp (C API,
//     linked into this binary)" (~/recovered/ols-source/voiceservice.cpp:2085-2093,
//     member statusJson :3154) — so it had NO dlopen seam and NO "engine absent" state.
//     fleet's seam-absent speak refusal (pin 4) is fleet's OWN law; the handler
//     witnesses the speak DOOR, not a seam-absent class.
//   - the library door returns a BARE ARRAY of {id,wav:"/voice/files/render/<id>",bytes,
//     …} rows, newest-first, capped (libraryListJson,
//     ~/recovered/ols-source/voiceservice.cpp:3008-3088, member :3249) — NOT
//     fleet's {items,total} object.
//     Envelope divergence recorded, pin 2.
//   - the voices door is MODEL-scoped: voicesListJson returns {model,library,presets}
//     with saved voices under "library" at "/voice/files/voice/<name>"
//     (~/recovered/ols-source/voiceservice.cpp:1233-1297, member :3228-3230) — a
//     different shape and a different meaning of "<id>" than fleet's per-name door.
//     Divergence recorded, pins 3 and 7.
//   - the byte-door URL laws are "/voice/files/voice/<name>" (:1250) and
//     "/voice/files/render/<id>" (:2535,:3026), served audio/wav by serveFileOf
//     (~/recovered/ols-source/voiceservice.cpp:3106-3127, member :3253-3256) — fleet
//     narrows this to "/voice/audio/<name>". Divergence recorded, pin 6.
// The handler also backs every X-row door with a real predecessor handler (model list
// modelsListJson :1755, job list jobsListText :1414, download startDownloadJob :2982,
// cancel cancelJobOf :1436), while the scripts family has NO handler at all and the preset
// wav no byte door (serveFileOf knows only "render"/"voice") — so those X rows stand as
// readme-documented, handler-unbacked. Unpinned-depth candidates the handler carries but
// fleet does not answer (left as X/notes, not pinned): library rows model/voice/made_at/
// word_times/said_words/audio_s (:3033-3071), voices rows has_transcript/audio_s/prefix
// (:1251-1254,:1293), status models_total/models_loaded/open_models/open_bytes/build/abi
// (:2085-2093).
//
// Suite name is `olsvoice`. Checked against every existing suite name both directions:
// no existing suite contains `olsvoice`, and `olsvoice` contains no existing suite name
// (the bare `ols` trap — `controlsrv` answers FILTER=ols — does not apply: FILTER=olsvoice
// matches only this suite). Zero cases is never a pass either way (src/core/test.cpp:69-71).
//
// Engine state: every case runs with NO TTS seam standing (the Store is built with a
// library path that is not there, src/servers/voicesvc.cpp:192-196), so nothing here needs
// a GPU or a model file. What is engine-dependent in the predecessor (real renders, real
// loads) stays an X row; what is observable without an engine is pinned here.
//
// Case count: 7 FLEET_CASE blocks.
//  (1) the status door reports engine state as an absence: engine_standing false, a `why`
//      sentence, and the card/library/preset counts — the readme's "engine state" door.
//  (2) the library door answers the {items,total} envelope the page reads, honest at zero.
//  (3) the voices door answers the same {items,total} envelope for saved voices.
//  (4) speak with no seam standing is a WORDDED 403 (message + hint), never a silent 200.
//  (5) the job door refuses an unknown job in words that NAME the job id.
//  (6) the wav byte door serves a planted render with its RIFF header intact.
//  (7) the named-voice door answers one saved voice by name.
//
// Citations mark the witness side (~/recovered/ols-source/…) and the fleet side
// (src/servers/voicesvc.cpp:…) for every shape asserted here.
#include "servers/voicesvc.hpp"

#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ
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
    // A name this run owns; no pid call is invented here, the clock is enough
    // (test_ols_conformance.cpp:64-66 precedent).
    const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    root /= "fleet-olsvoice-" + std::to_string(seed);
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

// One seated server for the whole case: store + doors, port chosen by the OS. The seam
// is pointed at a library that is not there, so engine_standing() is false everywhere.
// Store holds a mutex (non-movable), so it is direct-initialised in the member list, the
// test_ols_conformance.cpp:108-119 shape.
struct Seated {
  explicit Seated(Scratch& s)
      : store(fleet::voicesvc::Store::Paths{s.models, s.library, s.presets},
              "no-such-voice-library-here.so") {
    fleet::voicesvc::register_doors(srv, store);
    FLEET_CHECK(srv.start(0).ok());
    port = srv.chosen_port();
    FLEET_CHECK(port > 0);
  }
  ~Seated() { srv.stop(); }
  fleet::voicesvc::Store store;
  fleet::httpsrv::Server srv;
  int port = 0;
};

fleet::Result get_json(int port, const std::string& path, fleet::httpclient::ClientResponse& resp,
                       Json& doc) {
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", port, path, resp, 3000);
  if (r.ok())
    doc = parse_body(resp.body);
  return r;
}

fleet::Result post_json(int port, const std::string& path, const std::string& body,
                        fleet::httpclient::ClientResponse& resp, Json& doc) {
  const fleet::Result r =
      fleet::httpclient::post("127.0.0.1", port, path, resp, 3000, body, "application/json");
  if (r.ok())
    doc = parse_body(resp.body);
  return r;
}

} // anonymous namespace

// (1) The status door. The predecessor documented `GET /tts/api/status — engine state`
// (~/recovered/ols-source/imagegen-readme.md:251) and wired it as statusJson
// (~/recovered/ols-source/apiserver.cpp:3723-3725). HANDLER (B6a): engineStateJson
// (~/recovered/ols-source/voiceservice.cpp:2057-2101, member statusJson :3154) answers
// {ok,engine,build,abi,abi_named,models_total,models_loaded,open_models,open_bytes[,error]}
// — and NAMES the engine "audio.cpp (C API, linked into this binary)" (:2086): the
// predecessor LINKED the engine, so its status reports what is LOADED, not whether a seam
// stands. fleet answers the same door at /voice/api/status with a document that NAMES the
// absence: engine_standing false, a `why` sentence, and the resident counts
// (src/servers/voicesvc.cpp:229-244, door :712-714) — fleet's dlopen-seam shape, the
// handler's linked-engine shape being the divergence. The door existing and reporting
// engine+model state is the conformance; the counts are honest on an empty machine.
FLEET_CASE(olsvoice, the_status_door_reports_engine_state_as_a_named_absence) {
  Scratch s;
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/voice/api/status", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* standing = doc.find("engine_standing");
  FLEET_CHECK(standing != nullptr);
  FLEET_CHECK(standing->is_bool());
  FLEET_CHECK_EQ(standing->as_bool(), false); // no seam stands in this test
  const Json* why = doc.find("why");
  FLEET_CHECK(why != nullptr);
  FLEET_CHECK(why->is_string());
  const Json* cards = doc.find("cards");
  FLEET_CHECK(cards != nullptr);
  FLEET_CHECK_EQ(cards->as_int64(), 0); // empty models dir
}

// (2) The library listing. The predecessor: `GET /tts/api/library — saved renders`
// (~/recovered/ols-source/imagegen-readme.md:261), wired as libraryJson
// (~/recovered/ols-source/apiserver.cpp:3729-3731). HANDLER (B6a): libraryListJson
// (~/recovered/ols-source/voiceservice.cpp:3008-3088, member :3249) returns a BARE ARRAY
// of {id, wav:"/voice/files/render/<id>", bytes, model, voice, made_at, word_times,
// said_words, audio_s} rows, newest-first by made_at (:3075-3082), capped at kShownRenders
// (:3085-3086) — NOT an {items,total} object. fleet answers /voice/api/library with the
// {items,total} envelope the page reads (src/servers/voicesvc.cpp:296-316, door :724-726):
// a deliberate envelope divergence, recorded here, the handler's bare array being the
// predecessor's truth. On a fresh machine fleet's total is honestly zero (the
// test_voicesvc.cpp:110-111 precedent).
FLEET_CASE(olsvoice, the_library_door_answers_the_items_total_envelope_honestly_at_zero) {
  Scratch s;
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/voice/api/library", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* items = doc.find("items");
  FLEET_CHECK(items != nullptr);
  FLEET_CHECK(items->is_array());
  FLEET_CHECK_EQ(items->as_array().size(), 0u);
  const Json* total = doc.find("total");
  FLEET_CHECK(total != nullptr);
  FLEET_CHECK_EQ(total->as_int64(), 0);
}

// (3) The voices listing. The predecessor: `GET /tts/api/voices — preset and saved voices`
// (~/recovered/ols-source/imagegen-readme.md:252), wired under the voices/ prefix
// (~/recovered/ols-source/apiserver.cpp:3732-3747). HANDLER (B6a): voicesListJson
// (~/recovered/ols-source/voiceservice.cpp:1233-1297, member :3228-3230) is MODEL-scoped —
// it answers {model, library:[{name, wav:"/voice/files/voice/<name>", has_transcript,
// audio_s}], presets:[{name, prefix}]}, the saved voices sitting under "library". That is
// a different envelope AND a different meaning of the path tail than fleet's flat list.
// fleet answers /voice/api/voices with the {items,total} envelope (src/servers/voicesvc.cpp:
// 316-332, door :711-713); the divergence is recorded, the handler's model-scoped shape is
// the predecessor's truth.
FLEET_CASE(olsvoice, the_voices_door_answers_the_items_total_envelope) {
  Scratch s;
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/voice/api/voices", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* items = doc.find("items");
  FLEET_CHECK(items != nullptr);
  FLEET_CHECK(items->is_array());
  const Json* total = doc.find("total");
  FLEET_CHECK(total != nullptr);
  FLEET_CHECK_EQ(total->as_int64(), 0);
}

// (4) The seam-absent speak refusal — the wording class. The predecessor's synth door
// (`POST /tts/api/synth`, ~/recovered/ols-source/imagegen-readme.md:257) was wired as
// speak, which needs the engine (~/recovered/ols-source/apiserver.cpp:3800-3811). HANDLER
// (B6a): startSpeak (~/recovered/ols-source/voiceservice.cpp:2550-2562, via startJob
// :3197-3216) spawns runSpeakJob; because the engine is LINKED in (:2086), the handler has
// NO seam-absent state to refuse — its speak refusals are unknown-model / nothing-to-say
// (~/recovered/ols-source/apiserver.cpp:3807-3809). So this pin's class is FLEET'S OWN: fleet dlopens the seam and
// answers the absence with a WORDDED 403 — a message naming the absence and a hint saying
// what to build (src/servers/voicesvc.cpp:556-562, door :771-782; status map ops.cpp:15-16).
// The handler witnesses the speak DOOR; the seam-absent refusal is fleet's law, never a
// silent 200, never a bare 404.
FLEET_CASE(olsvoice, speak_without_a_seam_is_a_worded_refusal_not_a_silent_success) {
  Scratch s;
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(post_json(seat.port, "/voice/api/speak", "{\"text\": \"one quiet sentence\"}", resp,
                        doc)
                  .ok());
  FLEET_CHECK_EQ(resp.status, 403); // CapabilityUnavailable (ops.cpp:15-16)
  const Json* message = doc.find("message");
  FLEET_CHECK(message != nullptr);
  FLEET_CHECK(message->is_string());
  FLEET_CHECK(message->as_string().find("no voice engine stands") != std::string::npos);
  const Json* hint = doc.find("hint");
  FLEET_CHECK(hint != nullptr);
  FLEET_CHECK(hint->is_string());
}

// (5) The job door's refusal class. The predecessor: `GET /tts/api/jobs/<id> — job state`
// (~/recovered/ols-source/imagegen-readme.md:258), wired to answer "Unknown job: <id>" for
// an id that never stood (~/recovered/ols-source/apiserver.cpp:3870-3871). HANDLER (B6a):
// jobStateOf (~/recovered/ols-source/voiceservice.cpp:1427-1434, member :3221-3223) returns
// the plain string "no such job" for an unknown id, which the apiserver layer then shapes
// into the 404 "Unknown job: <id>" — the handler CONFIRMS the class (unknown job → a
// worded refusal that identifies the job), the wording differing by layer. fleet refuses an
// unknown job in words that NAME the id (src/servers/voicesvc.cpp:880-885, door :868-888):
// the class is the conformance, the exact sentence is fleet's own.
FLEET_CASE(olsvoice, the_job_door_refuses_an_unknown_job_in_words_that_name_it) {
  Scratch s;
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/voice/api/jobs/v9", resp, doc).ok());
  FLEET_CHECK(resp.status != 200); // the JOB does not stand
  FLEET_CHECK(resp.status != 404); // the DOOR stands
  const Json* message = doc.find("message");
  FLEET_CHECK(message != nullptr);
  FLEET_CHECK(message->is_string());
  FLEET_CHECK(message->as_string().find("v9") != std::string::npos); // names the job
}

// (6) The wav byte door. The predecessor: `GET /tts/files/audio/<name> — rendered wav`
// (~/recovered/ols-source/imagegen-readme.md:267), served by serveFile(..., "voice", …)
// (~/recovered/ols-source/apiserver.cpp:3935-3942). HANDLER (B6a): serveFileOf
// (~/recovered/ols-source/voiceservice.cpp:3106-3127, member :3253-3256) answers audio/wav
// from two kinds — "render" → renderDir()/<name>.wav and "voice" → voiceDir()/<name>.wav —
// under the URL laws "/voice/files/render/<id>" (:2535,:3026) and
// "/voice/files/voice/<name>" (:1250); the predecessor also PARSES the wav (chunkNamedAt
// :53, littleEndianAt :65, wavSeconds :627) to report duration. fleet narrows this to one
// door, /voice/audio/<name>, serving the stored bytes with its RIFF header intact
// (src/servers/voicesvc.cpp:889-907); the planted wav is built by the same tts::wav_bytes
// the page's own renders use (test_voicesvc.cpp:133-134,161-165 precedent). The URL-law
// divergence (two prefixed kinds vs one flat door) is recorded; the RIFF byte contract is
// the conformance both sides keep.
FLEET_CASE(olsvoice, the_wav_byte_door_serves_a_planted_render_with_its_riff_header) {
  Scratch s;
  const std::vector<float> tone(240, 0.1f);
  const std::vector<unsigned char> wav = fleet::tts::wav_bytes(tone.data(), 240, 24000);
  {
    std::ofstream out(s.library / "kept.wav", std::ios::binary);
    out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
  }
  Seated seat{s};
  fleet::httpclient::ClientResponse resp;
  const fleet::Result r = fleet::httpclient::get("127.0.0.1", seat.port, "/voice/audio/kept.wav",
                                                 resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body.size(), wav.size());
  FLEET_CHECK_EQ(resp.body.compare(0, 4, "RIFF"), 0); // the byte door keeps the header
}

// (7) The named-voice door. The predecessor: `GET /tts/api/voices/<id> — one voice`
// (~/recovered/ols-source/imagegen-readme.md:254), wired under the voices/ prefix
// (~/recovered/ols-source/apiserver.cpp:3732-3747). HANDLER (B6a): that prefix resolves to
// voicesJson(model) → voicesListJson (~/recovered/ols-source/voiceservice.cpp:1233-1297,
// member :3228-3230), so the predecessor's "<id>" is a MODEL id answering the whole
// {model,library,presets} document — NOT one saved voice by name. fleet's
// /voice/api/voices/<name> is the refinement: one saved voice by name
// (src/servers/voicesvc.cpp:336-350, door :845-867); the save is the same voices/save door
// the predecessor wired (~/recovered/ols-source/apiserver.cpp:3749-3760 → storeVoice
// ~/recovered/ols-source/voiceservice.cpp:3233-3236, fleet src/servers/voicesvc.cpp:756-757). The single-voice
// answer is fleet's own sharpening of the predecessor's model-scoped door; recorded.
FLEET_CASE(olsvoice, the_named_voice_door_answers_one_saved_voice) {
  Scratch s;
  Seated seat{s};
  const std::vector<unsigned char> tiny = {1u, 2u, 3u, 4u};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(post_json(seat.port, "/voice/api/voices/save",
                        "{\"name\": \"kept.wav\", \"data\": \"" + b64(tiny) + "\"}", resp, doc)
                  .ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(get_json(seat.port, "/voice/api/voices/kept.wav", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json* name = doc.find("name");
  FLEET_CHECK(name != nullptr);
  FLEET_CHECK_EQ(name->as_string(), std::string("kept.wav"));
}