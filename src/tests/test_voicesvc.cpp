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