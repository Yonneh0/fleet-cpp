// src/tests/test_ols_conformance.cpp — the OLS conformance pack (batch B1, unit OLS-1).
//
// The predecessor's image studio (open-local-services / imagegen) was recovered to
// ~/recovered/ols-source/ (MANIFEST.json sha256 52721959…98eca, 59 artifacts); its
// ImageService.cpp/.h + apiserver.cpp + imagegen-readme.md are the witness for what the
// doors of this fleet's image surface must answer. fleet-cpp serves TWO surfaces for the
// same trade (imagesvc.cpp:832-833): the fleet's own /api/image/* paths with fleet
// envelopes, and the predecessor's page-name paths (/api/models, /api/generate, /api/jobs/,
// /api/gallery, /api/refs, /api/prefs) "answering the documents it reads". The conformance
// pins live on the page-name surface, where the shapes can actually match.
//
// Suite name is `olsconf` so that `FILTER=olsconf` selects exactly these cases: the
// substring `ols` ALSO matches suite `controlsrv` (3 cases), so bare `ols` is not the
// precise filter. Zero cases is never a pass either way (src/core/test.cpp:69-71).
//
// Engine state: every case runs with NO engine standing (open_absent below) — the state
// imagesvc.hpp:165-167 names as normal — so nothing here needs a GPU or a library file.
// What is engine-dependent in the predecessor (real renders, real loads) stays an X row
// in the matrix; what is observable without an engine is pinned here.
//
// Case count: 7 FLEET_CASE blocks.
//  (1) /api/models answers the object-with-models-array shape the predecessor documented.
//  (2) /api/image/models and /api/models answer the same card list under the two envelopes.
//  (3) POST /api/generate answers the job_id envelope; /api/image/jobs is a bare newest-
//      first array whose records carry the core fields both sides share.
//  (4) cancel through /api/jobs/<id>/cancel lands `cancelled`; unknown and already-ended
//      ids are refused in words that name the job — the predecessor's refusal class.
//  (5) load with no engine standing is 403 carrying the sentence both codebases share.
//  (6) the page prefs door round-trips the three shared keys (model, tiling, sage_attn)
//      and keeps them across a Store rebuild; a non-boolean switch is refused in words.
//  (7) /api/gallery and /api/refs answer the {items,…} envelopes the page reads, with the
//      total honest from a fresh listing.
//
// Citations mark the witness side (~/recovered/ols-source/…) and the fleet side
// (src/servers/imagesvc.cpp:…) for every shape asserted here.
#include "core/compat/win_posix.hpp"
#include "core/honesty.hpp"
#include "core/http.hpp"
#include "core/http_client.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
#include "core/test.hpp" // FLEET_CASE / FLEET_CHECK / FLEET_CHECK_EQ
#include "servers/imagesvc.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace fleet::imgsvc;
using fleet::Json; // the doors hand back fleet::Json; test_imagesvc.cpp:54 precedent

struct Scratch {
  Scratch() {
    std::error_code ec;
    root = std::filesystem::temp_directory_path(ec);
    if (ec)
      root = std::filesystem::path(".");
    // A name this run owns; no pid call is invented here, the clock is enough.
    const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    root /= "fleet-olsconf-" + std::to_string(seed);
    std::filesystem::create_directories(root, ec);
    weights = root / "weights";
    outputs = root / "outputs";
    refs = root / "refs";
    prefs = root / "prefs.json";
    for (const std::filesystem::path& d : {weights, outputs, refs}) {
      std::error_code m;
      std::filesystem::create_directories(d, m);
    }
  }
  ~Scratch() {
    std::error_code rm;
    std::filesystem::remove_all(root, rm);
  }
  std::filesystem::path root, weights, outputs, refs, prefs;
  void put(const std::filesystem::path& p) const {
    std::ofstream out(p.string(), std::ios::binary);
    out << "a file the test made";
  }
};

// An Engine pointed at a library that is not there: absence is the state under test,
// not a failure (the same construction test_imagesvc.cpp:89-91 uses).
void open_absent(Engine& engine, std::string& why) {
  (void)engine.open(std::filesystem::path("no-such-image-engine-here.dll"), why);
}

Store make_store(Scratch& s, Engine& engine) {
  // timings left empty on purpose: the documented fallback is the prefs file's
  // directory + "/timings.json" (imagesvc.hpp:250-255, imagesvc.cpp:909-911).
  Store::Paths p{s.weights, s.outputs, s.refs, s.prefs, {}};
  return Store(std::move(p), engine); // prvalue: initialises the caller's object in place
}

Json parse_body(const std::string& body) {
  fleet::Json::ParseErr pe;
  const std::optional<Json> j = Json::parse(body, &pe);
  return j.has_value() ? *j : Json();
}

// One seated server for the whole case: store + doors, port chosen by the OS.
struct Seated {
  explicit Seated(Scratch& s, Engine& engine) : store(make_store(s, engine)) {
    register_doors(srv, store);
    FLEET_CHECK(srv.start(0).ok());
    port = srv.chosen_port();
    FLEET_CHECK(port > 0);
  }
  ~Seated() { srv.stop(); }
  Store store;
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

// (1) The predecessor's own document: `/api/models` returns `{ "models": [...] }`
// (~/recovered/ols-source/imagegen-readme.md:206). fleet answers that shape at the page's own name
// (src/servers/imagesvc.cpp:2210-2212 -> models_doc :1787-1791). A fresh machine holds
// no weights, so the array is empty — the envelope is the claim, not the census.
FLEET_CASE(olsconf, page_name_models_door_answers_the_objects_array_shape) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Seated seat{s, engine};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/api/models", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* models = doc.find("models");
  FLEET_CHECK(models != nullptr);
  FLEET_CHECK(models->is_array());
  FLEET_CHECK_EQ(models->as_array().size(), 0u);
}

// (2) The dual surface: the same card list under both envelopes — the fleet path answers
// the bare array (imagesvc.cpp:2094-2096 -> cards() :985), the page path the object
// (imagesvc.cpp:2210-2212). One store, one truth, two documented shapes.
FLEET_CASE(olsconf, the_two_models_paths_answer_one_card_list_under_two_envelopes) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Seated seat{s, engine};
  fleet::httpclient::ClientResponse respBare, respWrapped;
  Json docBare, docWrapped;
  FLEET_CHECK(get_json(seat.port, "/api/image/models", respBare, docBare).ok());
  FLEET_CHECK(get_json(seat.port, "/api/models", respWrapped, docWrapped).ok());
  FLEET_CHECK_EQ(respBare.status, 200);
  FLEET_CHECK_EQ(respWrapped.status, 200);
  FLEET_CHECK(docBare.is_array());
  FLEET_CHECK(docWrapped.is_object());
  const Json* models = docWrapped.find("models");
  FLEET_CHECK(models != nullptr);
  FLEET_CHECK(models->is_array());
  FLEET_CHECK_EQ(models->as_array().size(), docBare.as_array().size());
  FLEET_CHECK_EQ(models->as_array().size(), 1u); // the one file the weights dir holds
}

// (3) The job doors. POST /api/generate answers the job_id envelope the predecessor
// answered (~/recovered/ols-source/apiserver.cpp:522 `{"job_id": id}`, :2949 at status 202; fleet
// answers the same body at 200 — imagesvc.cpp:2276-2283, http.hpp:52 default — the
// status difference is recorded as an X row, the envelope is the conformance). The list
// answer is a BARE array, newest first (~/recovered/ols-source/imagegen-readme.md:207-208), whose
// records carry the core fields both sides name — id, kind, model (fleet `model_id`),
// state, error (~/recovered/ols-source/imagegen-readme.md:208-210; fleet imagesvc.cpp:1052-1061).
FLEET_CASE(olsconf, generate_answers_the_job_id_envelope_and_the_list_is_newest_first) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Seated seat{s, engine};
  const std::string body1 =
      "{\"prompt\":\"first ask\",\"kind\":\"still\",\"model\":\"model.gguf\"}";
  const std::string body2 =
      "{\"prompt\":\"second ask\",\"kind\":\"still\",\"model\":\"model.gguf\"}";
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(post_json(seat.port, "/api/generate", body1, resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json* id1 = doc.find("job_id");
  FLEET_CHECK(id1 != nullptr);
  FLEET_CHECK(id1->is_string());
  FLEET_CHECK(!id1->as_string().empty());
  // Copy the id out now: the next post reassigns `doc`, and as_string() answers a
  // reference into the Json it lives on (the lifetime law test_imagesvc.cpp:487-488 names).
  const std::string job1 = id1->as_string();
  FLEET_CHECK(post_json(seat.port, "/api/generate", body2, resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json* id2 = doc.find("job_id");
  FLEET_CHECK(id2 != nullptr);
  FLEET_CHECK(id2->is_string());
  const std::string job2 = id2->as_string();
  FLEET_CHECK(job2 != job1);

  FLEET_CHECK(get_json(seat.port, "/api/image/jobs", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_array()); // a bare array, not an object wrapping one
  FLEET_CHECK_EQ(doc.as_array().size(), 2u);
  const Json& newest = doc.as_array()[0];
  FLEET_CHECK_EQ(newest.find("id")->as_string(), job2); // newest first
  FLEET_CHECK_EQ(newest.find("kind")->as_string(), std::string("still"));
  FLEET_CHECK_EQ(newest.find("state")->as_string(), std::string("queued"));
  FLEET_CHECK_EQ(newest.find("model_id")->as_string(), std::string("model.gguf"));
  const Json& older = doc.as_array()[1];
  FLEET_CHECK_EQ(older.find("id")->as_string(), job1);
}

// (4) The cancel law and the refusal class. A queued job cancelled through the page's
// own door lands `cancelled` (~/recovered/ols-source/imagegen-readme.md:225-227: a cancel stops the
// job and reports `cancelled`; ~/recovered/ols-source/apiserver.cpp:2960-2967: cancel refusal answers 404 with
// cancelRefusalWords, success answers 200). Unknown ids and already-ended ids are both
// refused in words that NAME the job and its fate (~/recovered/ols-source/apiserver.cpp:2029-2035:
// "Unknown job: <id>" / "This job has already stopped"); fleet's words differ and are
// asserted as fleet's own ("no job is named" / "already ended as", imagesvc.cpp:1474,
// 1496) — the class is the conformance, the wording is fleet's.
FLEET_CASE(olsconf, cancel_lands_cancelled_and_unknown_or_ended_ids_are_refused_in_words) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Seated seat{s, engine};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(post_json(seat.port, "/api/generate",
                        "{\"prompt\":\"p\",\"kind\":\"still\",\"model\":\"model.gguf\"}", resp, doc)
                  .ok());
  const std::string job = doc.find("job_id")->as_string();

  // The page-name cancel door carries the id in the path (imagesvc.cpp:2362-2369).
  FLEET_CHECK(post_json(seat.port, "/api/jobs/" + job + "/cancel", "{}", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json* ok = doc.find("ok");
  FLEET_CHECK(ok != nullptr);
  FLEET_CHECK(ok->is_bool() && ok->as_bool());

  FLEET_CHECK(get_json(seat.port, "/api/jobs/" + job, resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(doc.find("state")->as_string(), std::string("cancelled"));

  // A second cancel of an ended run: refused, naming the fate.
  FLEET_CHECK(post_json(seat.port, "/api/jobs/" + job + "/cancel", "{}", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 400);
  FLEET_CHECK(doc.find("message") != nullptr);
  FLEET_CHECK(doc.find("message")->as_string().find("already ended") != std::string::npos);

  // An unknown job, both by record and by cancel: refused, naming the id.
  FLEET_CHECK(get_json(seat.port, "/api/jobs/no-such-job", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 400);
  FLEET_CHECK(doc.find("message")->as_string().find("no-such-job") != std::string::npos);
  FLEET_CHECK(post_json(seat.port, "/api/jobs/no-such-job/cancel", "{}", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 400);
  FLEET_CHECK(doc.find("message")->as_string().find("no-such-job") != std::string::npos);
}

// (5) The no-engine refusal. The predecessor said, in words, that the engine library was
// not standing (~/recovered/ols-source/ImageService.cpp:592-597 engineRefused: "no image engine
// library stands beside this server to answer …", with the reason held per-thread at
// :579-584 so concurrent refusals never overwrote each other). fleet shares the sentence
// root (src/servers/imagesvc.cpp:575) and answers it 403 — CapabilityUnavailable, never
// a blanket 400 (imagesvc.cpp:2027-2036 + ops.cpp status_for). The shared sentence is
// the conformance; the status isfleet's own documented law.
FLEET_CASE(olsconf, load_with_no_engine_is_403_carrying_the_shared_sentence) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Seated seat{s, engine};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(
      post_json(seat.port, "/api/image/model/load", "{\"id\":\"model.gguf\"}", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 403);
  FLEET_CHECK(doc.find("message") != nullptr);
  const std::string message = doc.find("message")->as_string();
  FLEET_CHECK(message.find("no image engine library stands beside this server") !=
              std::string::npos);
}

// (6) The page prefs round-trip on the three keys BOTH sides name: `model` (the last
// card the page used), `tiling`, `sage_attn` (~/recovered/ols-source/imagegen-readme.md:220-221 lists
// the page switches; ~/recovered/ols-source/ImageService.cpp:1265-1275 answers them all; ~/recovered/ols-source/ui-image.test.cjs:84-86
// reads /api/prefs and compares the switches). fleet keeps model+tiling+sage_attn (plus
// cpu, an addition) at imagesvc.cpp:1868-1883 (prefs_doc) and :1600-1627 (set_prefs);
// persistence lives in prefs.json and is re-read at construction (imagesvc.cpp:890-908),
// the same class as the predecessor's .ui-prefs.json (readme:221-223). The predecessor
// also carried blur_adult and offload; fleet does not — recorded as an X row, not pinned.
FLEET_CASE(olsconf, prefs_round_trip_the_shared_keys_and_survive_a_rebuild) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  {
    Seated seat{s, engine};
    fleet::httpclient::ClientResponse resp;
    Json doc;
    FLEET_CHECK(post_json(seat.port, "/api/prefs",
                          "{\"tiling\":true,\"sage_attn\":true,\"model\":\"model.gguf\"}", resp,
                          doc)
                    .ok());
    FLEET_CHECK_EQ(resp.status, 200);
    FLEET_CHECK(get_json(seat.port, "/api/prefs", resp, doc).ok());
    FLEET_CHECK_EQ(resp.status, 200);
    FLEET_CHECK(doc.find("tiling") != nullptr);
    FLEET_CHECK(doc.find("tiling")->is_bool() && doc.find("tiling")->as_bool());
    FLEET_CHECK(doc.find("sage_attn") != nullptr);
    FLEET_CHECK(doc.find("sage_attn")->is_bool() && doc.find("sage_attn")->as_bool());
    FLEET_CHECK(doc.find("model") != nullptr);
    FLEET_CHECK_EQ(doc.find("model")->as_string(), std::string("model.gguf"));
    // A switch that is not a boolean is refused in words, never guessed (imagesvc.cpp:
    // 1600-1607), the same honesty class as the predecessor's rejected malformed bodies
    // (~/recovered/ols-source/ImageService.cpp:1278-1282: a body that is not an object answers false).
    FLEET_CHECK(post_json(seat.port, "/api/prefs", "{\"tiling\":\"yes\"}", resp, doc).ok());
    FLEET_CHECK_EQ(resp.status, 400);
    FLEET_CHECK(doc.find("message") != nullptr);
    FLEET_CHECK(doc.find("message")->as_string().find("is not a switch") != std::string::npos);
  } // the server stops here; the store and its written prefs.json live on in Scratch
  // A second Store on the same prefs path re-reads the switches (imagesvc.cpp:890-908):
  // what the page saved comes back, the predecessor's reload law (readme:221-223).
  {
    Seated seat2{s, engine};
    fleet::httpclient::ClientResponse resp;
    Json doc;
    FLEET_CHECK(get_json(seat2.port, "/api/prefs", resp, doc).ok());
    FLEET_CHECK_EQ(resp.status, 200);
    FLEET_CHECK(doc.find("tiling") != nullptr);
    FLEET_CHECK(doc.find("tiling")->is_bool() && doc.find("tiling")->as_bool());
    FLEET_CHECK(doc.find("sage_attn") != nullptr);
    FLEET_CHECK(doc.find("sage_attn")->is_bool() && doc.find("sage_attn")->as_bool());
    FLEET_CHECK_EQ(doc.find("model")->as_string(), std::string("model.gguf"));
  }
}

// (7) The two listing envelopes the page reads: /api/gallery answers {items, total}
// (~/recovered/ols-source/imagegen-readme.md:207 "/api/gallery returns { \"items\": [...] }"; fleet
// imagesvc.cpp:2214-2224 -> gallery_doc :1793-1807, taking the predecessor's own limit/
// offset query names), and /api/refs answers {items} (~/recovered/ols-source/ui-image.test.cjs:173
// reads `.items` off /api/refs; fleet imagesvc.cpp:2226-2228 -> refs_doc :1832-1836).
// On a fresh machine both are empty and the total is honest: zero stated from the
// listing, never guessed (the gallery law at fleet specs/image_studio_spec.md:522-528).
FLEET_CASE(olsconf, gallery_and_refs_answer_the_items_envelopes_with_honest_totals) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Seated seat{s, engine};
  fleet::httpclient::ClientResponse resp;
  Json doc;
  FLEET_CHECK(get_json(seat.port, "/api/gallery?limit=24", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* items = doc.find("items");
  FLEET_CHECK(items != nullptr);
  FLEET_CHECK(items->is_array());
  FLEET_CHECK_EQ(items->as_array().size(), 0u);
  const Json* total = doc.find("total");
  FLEET_CHECK(total != nullptr);
  FLEET_CHECK_EQ(total->as_int64(), 0);
  FLEET_CHECK(get_json(seat.port, "/api/refs", resp, doc).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(doc.is_object());
  const Json* refItems = doc.find("items");
  FLEET_CHECK(refItems != nullptr);
  FLEET_CHECK(refItems->is_array());
  FLEET_CHECK_EQ(refItems->as_array().size(), 0u);
}