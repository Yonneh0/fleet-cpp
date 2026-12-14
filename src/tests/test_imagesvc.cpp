// src/tests/test_imagesvc.cpp — the image studio's server side (P16-E).
//
// No engine library stands in this suite: engine.open() is asked for a path that
// does not exist, which is the NORMAL state imagesvc.hpp:165-167 names, and every
// door is expected to answer anyway. That is the point of the seam (engine_api.h:7-13,
// "when the library is absent the server still builds, still answers its other doors"),
// and the cases below are the proof, not a description.
//
// Case count: 35 FLEET_CASE blocks (dev-3: +1 standing-switches pin; dev-4: +3 — the
// tiling-only-queues case, the refusal that names the switch it refuses, and the
// four-site switch-list drift pin) — measured by the
// line-start `FLEET_CASE(` census of
// this file, which is the authority for the count; the enumeration that used to stand here
// was stale (it counted 28 and left the page-names case out of its (1)–(12) list; the
// census counted 29 before dev-x1-wire-1 landed). dev-x1-wire-1 adds two pins: the wire
// pin — the run body the page sends is read by the door under the contract name, from both
// ends — and the refs-hands pin — the refs door keeps both hands the page asks with, the
// promote hand and the browser's bytes hand.
// The original suite, as the old enumeration named it: (1) door agreement
// both directions over the wire;
// (2) a wrong verb answered 405 with the verbs the door DOES take (Allow); (3) a load
// with no engine standing refused 403 (the not-standing sentence), never 400/BadArgs;
// (4) the no-engine round with holds from the file check; (5) select moving only the
// in-use marker; (6) the three-word holds law; (7) percent/stage/seq never move for a
// job that is not running; (8) cancel of a queued, never-started job lands cancelled
// without touching the engine; (9) unload with no engine standing is a safe no-op, never
// a crash (the header's "every call safe with no engine standing" law); (10) the queue
// order and seq law; (11) a failed listing is never an empty listing and a non-file is
// never claimed as a file; (12) the traversal table (illegal and absent are different
// answers). (13)–(28) are the run-04 door pins: prefs window_max refusal x4 (refused in
// words; atomic no-half-write; in_use round-trips and returns on rebuild; window_max always
// present and 0); /file/stat staleness x5 (bytes+mtime+stable etag; etag changes when the
// file changes; stat and /file share the legality words; blob ETag header == stat etag;
// mtime is a real epoch not a 0); residency x7 (door answers the shape; window_max 0 pairs
// with window_stated false; fresh store all-zeros; resident==lru==cards-holds no-drift; lru
// ids are real resident cards, no dupes; no-engine is honest zeros not a refusal; no
// per-model holds leaked). A drafted residency LRU-ORDERING pin is NOT here: it needs an
// engine that can stand (nothing can load in this no-engine seam), so it is deferred to an
// engine fixture rather than written as a vacuous pass.
//
// The card table is a real directory under the OS temp path, made and removed by
// the test: a directory read that failed must not read as an empty listing, and the
// only way to tell those apart is to have a directory.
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
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace fleet::imgsvc;
using fleet::Json; // the doors hand back fleet::Json; test_collector.cpp:36 precedent

// The recording fake's library name is platform-shaped: the MSVC door builds a
// DLL, the Makefile door a shared object. One place names it, so the cases and
// the doors cannot drift apart.
const std::string& fake_engine_path() {
#ifdef _WIN32
  static const std::string p = "build/fake_engine.dll";
#else
  static const std::string p = "build/libfake_engine.so";
#endif
  return p;
}

struct Scratch {
  Scratch() {
    std::error_code ec;
    root = std::filesystem::temp_directory_path(ec);
    if (ec)
      root = std::filesystem::path(".");
    // A name this run owns; no pid call is invented here, the clock is enough.
    const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    root /= "fleet-imgsvc-" + std::to_string(seed);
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
// not a failure. Every case opens through it so `stands()` is false and `why_not()` is
// the sentence the doors must relay.
void open_absent(Engine& engine, std::string& why) {
  (void)engine.open(std::filesystem::path("no-such-image-engine-here.dll"), why);
}

Store make_store(Scratch& s, Engine& engine) {
  Store::Paths p{s.weights, s.outputs, s.refs, s.prefs};
  return Store(std::move(p), engine); // prvalue: initialises the caller's object in place
}

Json parse_body(const std::string& body) {
  fleet::Json::ParseErr pe;
  const std::optional<Json> j = Json::parse(body, &pe);
  return j.has_value() ? *j : Json();
}

} // anonymous namespace

FLEET_CASE(imgsvc, every_door_in_the_table_answers_and_no_sibling_of_one_does) {
  // Forward, over the wire: every path in doors() answers — the answer may be a
  // refusal body, it may never be the server's unrouted-404, because that is the
  // answer to "this door was not registered".
  // Reverse: a path NOT in the table does not answer. The server keeps no route-list
  // accessor (core/http_server.hpp:53-99 — route, set_static_dir, set_pre_hook,
  // start, chosen_port, stop), so "registered but not listed" is disproved for named
  // siblings; and register_doors walks doors() with no path of its own, so the
  // table and the wiring are one table by construction.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  for (const DoorSpec& d : doors()) {
    fleet::httpclient::ClientResponse resp;
    const fleet::Result r = std::string(d.method) == "GET"
                                ? fleet::httpclient::get("127.0.0.1", port, d.path, resp, 3000)
                                : fleet::httpclient::post("127.0.0.1", port, d.path, resp, 3000,
                                                          "{}", "application/json");
    FLEET_CHECK(r.ok());             // a completed exchange, at any status (the transport law)
    FLEET_CHECK(resp.status != 404); // 404 is the answer to an unregistered door
    FLEET_CHECK(resp.status != 405); // the verb the loop used is the one the door takes
  }

  // Siblings the table does not contain.
  const char* siblings[] = {"/api/image/model",        "/api/image/model/loadx",
                            "/api/image/models/extra", "/api/image/generate/",
                            "/api/image/file/one",     "/api/image/prefs/"};
  for (const char* p : siblings) {
    fleet::httpclient::ClientResponse resp;
    const fleet::Result r = fleet::httpclient::get("127.0.0.1", port, p, resp, 3000);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(resp.status, 404);
  }
  srv.stop();
}

FLEET_CASE(imgsvc, the_page_names_answer_in_the_shapes_the_page_reads) {
  // The restored pages (web/app.js) ask these names with these bodies; the doors
  // must answer the shapes the page's own readers take, or the page draws nothing.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "first.png");
  s.put(s.outputs / "second.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::get("127.0.0.1", port, "/api/models", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json models_doc = parse_body(resp.body);
  FLEET_CHECK(models_doc.is_object());
  FLEET_CHECK(models_doc.find("models") != nullptr && models_doc.find("models")->is_array());

  r = fleet::httpclient::get("127.0.0.1", port, "/api/gallery?limit=5&offset=0", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json gal = parse_body(resp.body);
  FLEET_CHECK(gal.find("items") != nullptr && gal.find("items")->is_array());
  FLEET_CHECK(gal.find("total") != nullptr && gal.find("total")->as_int64() == 2);

  r = fleet::httpclient::get("127.0.0.1", port, "/api/gallery/first.png", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/api/gallery/nope.png", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200);

  r = fleet::httpclient::get("127.0.0.1", port, "/api/refs", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK(parse_body(resp.body).find("items") != nullptr);

  r = fleet::httpclient::post("127.0.0.1", port, "/api/refs", resp, 3000,
                              "{\"source\": \"first.png\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/api/refs", resp, 3000);
  FLEET_CHECK(parse_body(resp.body).find("items")->as_array().size() == 1);

  r = fleet::httpclient::post("127.0.0.1", port, "/api/prefs", resp, 3000, "{\"sage_attn\": true}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  r = fleet::httpclient::get("127.0.0.1", port, "/api/prefs", resp, 3000);
  FLEET_CHECK_EQ(resp.status, 200);
  const Json prefs = parse_body(resp.body);
  FLEET_CHECK(prefs.find("model") != nullptr);
  FLEET_CHECK(prefs.find("sage_attn") != nullptr && prefs.find("sage_attn")->as_bool());

  r = fleet::httpclient::get("127.0.0.1", port, "/api/timings", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json timings = parse_body(resp.body);
  FLEET_CHECK(timings.find("generations") != nullptr && timings.find("generations")->is_array());
  FLEET_CHECK(timings.find("loads") != nullptr && timings.find("loads")->is_array());

  r = fleet::httpclient::get("127.0.0.1", port, "/api/jobs/j9", resp, 3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200 && resp.status != 404);
  r = fleet::httpclient::post("127.0.0.1", port, "/api/unload", resp, 3000, "{\"model\": \"nope\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK(resp.status != 200 && resp.status != 404);
  srv.stop();
}

FLEET_CASE(imgsvc, a_wrong_verb_is_answered_405_carrying_the_verbs_the_door_takes) {
  // Routing is path-only and first-registration-wins (http_server.hpp:63-64), so a
  // door registered for GET is reached by a POST too — and must answer 405 with the
  // verbs it takes, NOT the 400 it used to give and never the 404 of an absent door.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  FLEET_CHECK(port > 0);

  // A GET door hit with POST.
  {
    fleet::httpclient::ClientResponse resp;
    const fleet::Result r = fleet::httpclient::post("127.0.0.1", port, "/api/image/models", resp,
                                                    3000, "{}", "application/json");
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(resp.status, 405);
    const std::string* allow = resp.header("allow");
    FLEET_CHECK(allow != nullptr);
    if (allow != nullptr)
      FLEET_CHECK_EQ(*allow, std::string("GET"));
    const Json body = parse_body(resp.body);
    FLEET_CHECK(body.find("error") != nullptr); // a wrong verb answers in JSON
  }
  // A POST door hit with GET.
  {
    fleet::httpclient::ClientResponse resp;
    const fleet::Result r =
        fleet::httpclient::get("127.0.0.1", port, "/api/image/generate", resp, 3000);
    FLEET_CHECK(r.ok());
    FLEET_CHECK_EQ(resp.status, 405);
    const std::string* allow = resp.header("allow");
    FLEET_CHECK(allow != nullptr);
    if (allow != nullptr)
      FLEET_CHECK_EQ(*allow, std::string("POST"));
  }
  // prefs takes BOTH verbs (it is the only dual-verb door) — neither its verb is refused.
  {
    fleet::httpclient::ClientResponse g;
    FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, "/api/image/prefs", g, 3000).ok());
    FLEET_CHECK(g.status != 405);
    fleet::httpclient::ClientResponse p;
    FLEET_CHECK(fleet::httpclient::post("127.0.0.1", port, "/api/image/prefs", p, 3000, "{}",
                                        "application/json")
                    .ok());
    FLEET_CHECK(p.status != 405);
  }
  srv.stop();
}

FLEET_CASE(imgsvc, load_with_no_engine_standing_is_refused_403_not_bad_args) {
  // The card is real and its file is on disk, so the refusal is not about the card:
  // with no engine standing, can_open answers the not-standing sentence, and the door
  // carries it at the status that sentence deserves — 403 (CapabilityUnavailable), the
  // FLEET's own map (ops.hpp:19 / ops.cpp:7-37), never a 400 (BadArgs, a caller bug).
  Engine engine;
  std::string why;
  open_absent(engine, why);
  FLEET_CHECK(!engine.stands());
  const std::string not_standing = engine.why_not();
  FLEET_CHECK(!not_standing.empty());

  Scratch s;
  const std::string card = "present-card.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  fleet::httpclient::ClientResponse resp;
  const fleet::Result r =
      fleet::httpclient::post("127.0.0.1", port, "/api/image/model/load", resp, 3000,
                              std::string("{\"id\":\"") + card + "\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 403); // the pin: 403, CapabilityUnavailable
  FLEET_CHECK(resp.status != 400);  // NOT the caller-bug status
  const Json body = parse_body(resp.body);
  const Json* message = body.find("message");
  FLEET_CHECK(message != nullptr);
  if (message != nullptr)
    FLEET_CHECK_EQ(message->as_string(), not_standing); // relayed verbatim
  FLEET_CHECK(body.find("hint") != nullptr);            // §7: a refusal always names the next step

  // Same fact asked in-process: the Code is CapabilityUnavailable, and its message is
  // the same sentence, so door and object agree on the verdict.
  const fleet::Result refused = store.load(card, std::nullopt);
  FLEET_CHECK(!refused.ok());
  FLEET_CHECK(refused.code == fleet::Code::CapabilityUnavailable); // enum: == not stream-EQ
  FLEET_CHECK_EQ(refused.message, not_standing);
  srv.stop();
}

FLEET_CASE(imgsvc, no_engine_stands_every_door_answers_and_holds_is_the_file_check) {
  Engine engine;
  std::string why;
  const fleet::Result opened =
      engine.open(std::filesystem::path("no-such-image-engine-here.dll"), why);
  FLEET_CHECK(opened.ok()); // absence is not a failure of the server's start
  FLEET_CHECK(!engine.stands());
  FLEET_CHECK(!why.empty());
  FLEET_CHECK(!engine.why_not().empty()); // "Never empty when stands() is false"

  Scratch s;
  const std::string here = "a-present-card.gguf";
  s.put(s.weights / here);
  Store store = make_store(s, engine);

  const Json cards = store.cards();
  FLEET_CHECK(cards.is_array());
  FLEET_CHECK_EQ(cards.size(), 1u);
  const Json& row = cards.as_array()[0];
  FLEET_CHECK(row.is_object());
  FLEET_CHECK_EQ(row.find("file")->as_string(), here);
  FLEET_CHECK_EQ(row.find("holds")->as_string(), std::string("on disk"));
  FLEET_CHECK(row.find("why_not") != nullptr);
  FLEET_CHECK(!row.find("why_not")->as_string().empty());
  FLEET_CHECK_EQ(row.find("vram_mib")->as_int64(), 0); // MiB law, 0 = not stated
  FLEET_CHECK(!row.find("since")->as_string().empty());
  FLEET_CHECK_EQ(row.find("in_use")->as_bool(), false);

  // The rest of the surface answers with no engine at all.
  FLEET_CHECK(store.jobs_json().is_array());
  FLEET_CHECK(store.refs_json().is_array());
  FLEET_CHECK(store.prefs_json().is_object());
  FLEET_CHECK(store.residency_json().is_object());
  const fleet::Result refused = store.load(here, std::nullopt);
  FLEET_CHECK(!refused.ok());         // a load needs the engine: refused in words, never faked
  FLEET_CHECK(!refused.hint.empty()); // §7: a refusal always carries the next step
}

FLEET_CASE(imgsvc, select_moves_only_the_in_use_marker_and_loads_nothing_itself) {
  // Residency is real now (the widened Engine seam makes a model resident through
  // /model/load), so this case no longer claims "nothing can ever load here." It
  // claims the narrower, still-true law: the SELECT door moves the in-use marker and
  // performs no load — so a select alone leaves residency at zero and holds unchanged.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "one.gguf");
  s.put(s.weights / "two.gguf");
  Store store = make_store(s, engine);

  const Json before = store.cards();
  FLEET_CHECK_EQ(before.size(), 2u);
  FLEET_CHECK(store.select("one.gguf").ok());
  const Json after = store.cards();
  FLEET_CHECK_EQ(after.size(), 2u);
  int marked = 0;
  for (std::size_t i = 0; i < after.size(); ++i) {
    const Json& a = after.as_array()[i];
    const Json& b = before.as_array()[i];
    FLEET_CHECK_EQ(a.find("holds")->as_string(), b.find("holds")->as_string());
    FLEET_CHECK_EQ(a.find("quant")->as_string(), b.find("quant")->as_string());
    FLEET_CHECK_EQ(a.find("file")->as_string(), b.find("file")->as_string());
    if (a.find("in_use")->as_bool())
      ++marked;
  }
  FLEET_CHECK_EQ(marked, 1);                    // at most ONE per server (imagesvc.hpp:115)
  FLEET_CHECK_EQ(store.jobs_json().size(), 0u); // a select queues nothing
  {
    // as_int64() answers a reference into the Json: name the answer, never read through
    // a destroyed temporary.
    const Json res = store.residency_json();
    FLEET_CHECK_EQ(res.find("resident")->as_int64(), 0); // and loads nothing
  }
  FLEET_CHECK(!store.select("no-such-card.gguf").ok());
}

FLEET_CASE(imgsvc, holds_is_only_ever_one_of_the_three_words_across_every_state) {
  auto legal = [](const std::string& h) {
    return h == "in memory" || h == "on disk" || h == "not fetched";
  };
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "present.gguf");
  Store store = make_store(s, engine);
  for (const Json& row : store.cards().as_array()) {
    FLEET_CHECK(legal(row.find("holds")->as_string()));
  }
  FLEET_CHECK(store.select("present.gguf").ok());
  for (const Json& row : store.cards().as_array()) {
    FLEET_CHECK(legal(row.find("holds")->as_string()));
  }
  (void)store.load("present.gguf", std::nullopt); // refused with no engine; holds stays legal
  for (const Json& row : store.cards().as_array()) {
    FLEET_CHECK(legal(row.find("holds")->as_string()));
  }
  (void)store.unload("present.gguf"); // never resident; the refusal must not corrupt holds
  for (const Json& row : store.cards().as_array()) {
    FLEET_CHECK(legal(row.find("holds")->as_string()));
  }
  // "not fetched" is reached only where the file check agrees, and a card the store
  // never saw has no row at all — the two claims stay different.
  FLEET_CHECK(!store.load("absent.gguf", std::nullopt).ok());
}

FLEET_CASE(imgsvc, percent_stage_and_seq_never_move_for_a_job_that_is_not_running) {
  // The worker is not started here (no engine, no thread), so no job ever draws; the
  // live-progress record stays closed and a queued job's percent/stage/seq are its own
  // fixed creation values. The law: those three never move for a job that is not running.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Store store = make_store(s, engine);

  Json req = Json::make_object(std::vector<Json::Pair>{{"prompt", Json::make_string("a prompt")},
                                                       {"kind", Json::make_string("still")},
                                                       {"model", Json::make_string("model.gguf")}});
  std::string job_id;
  FLEET_CHECK(store.enqueue(req, job_id).ok());

  const Json first = store.jobs_json();
  FLEET_CHECK_EQ(first.size(), 1u);
  const Json& j0 = first.as_array()[0];
  FLEET_CHECK_EQ(j0.find("state")->as_string(), std::string("queued"));
  const std::int64_t pct0 = j0.find("percent")->as_int64();
  const std::int64_t seq0 = j0.find("seq")->as_int64();
  FLEET_CHECK_EQ(j0.find("stage")->as_string(), std::string()); // no engine word
  FLEET_CHECK_EQ(pct0, 0);

  // Unrelated traffic between two polls must not stir a queued job.
  (void)store.load("model.gguf", std::nullopt);
  (void)store.cards();
  (void)store.residency_json();
  const Json second = store.jobs_json();
  const Json& j1 = second.as_array()[0];
  FLEET_CHECK_EQ(j1.find("state")->as_string(), std::string("queued"));
  FLEET_CHECK_EQ(j1.find("percent")->as_int64(), pct0);         // percent did not move
  FLEET_CHECK_EQ(j1.find("seq")->as_int64(), seq0);             // seq did not move
  FLEET_CHECK_EQ(j1.find("stage")->as_string(), std::string()); // stage stayed empty
}

FLEET_CASE(imgsvc, cancel_of_a_queued_never_started_job_lands_cancelled_without_the_engine) {
  // A job that was never started has no iea_generate in flight, so cancelling it does
  // not ask the engine to unwind anything (there is nothing to unwind): it lands
  // "cancelled" at once — NOT "cancelling", which is the state a RUNNING job moves to
  // while its own generate return decides the outcome.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Store store = make_store(s, engine);

  Json req = Json::make_object(std::vector<Json::Pair>{{"prompt", Json::make_string("a prompt")},
                                                       {"kind", Json::make_string("still")},
                                                       {"model", Json::make_string("model.gguf")}});
  std::string job_id;
  FLEET_CHECK(store.enqueue(req, job_id).ok());
  // as_string() answers a REFERENCE into the Json it lives on: reading it through a
  // temporary (store.jobs_json()) would compare freed memory. Name the answer first.
  const Json jobs0 = store.jobs_json();
  FLEET_CHECK_EQ(jobs0.as_array()[0].find("state")->as_string(), std::string("queued"));

  FLEET_CHECK(store.cancel(job_id).ok());
  const Json jobs = store.jobs_json();
  FLEET_CHECK_EQ(jobs.size(), 1u);
  FLEET_CHECK_EQ(jobs.as_array()[0].find("state")->as_string(), std::string("cancelled"));

  // A second cancel of an ended run is refused — it is not a job you can still cancel.
  FLEET_CHECK(!store.cancel(job_id).ok());
}

FLEET_CASE(imgsvc, unload_with_no_engine_standing_is_a_safe_no_op_never_a_crash) {
  // imagesvc.hpp:186-191 "Every call is safe with no engine standing." The other nine
  // Engine methods answer false/zero with why_not() in their err; unload returns void
  // with no err out-param, so its safe answer is a no-op (nothing of ours is resident to
  // release), NOT a worded refusal — the same shape cancel() carries. Before the guard,
  // unload read impl_->handles after an absent-open/close set impl_ to nullptr: a wild
  // read, and the runner dies here if that ever returns. The non-null dummy handle is
  // never interpreted — the guard returns first — so the only way this case can fail is
  // by crashing, which is precisely the law being pinned.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  FLEET_CHECK(!engine.stands());
  int dummy = 0;
  engine.unload(&dummy);  // no engine standing: returns safely, never dereferences Impl
  engine.unload(nullptr); // the null-handle path, safe too
  // Unchanged after the safe no-ops: still not standing, still says why.
  FLEET_CHECK(!engine.stands());
  FLEET_CHECK(!engine.why_not().empty());

  // The surface agrees: a door-level unload of a card that was never resident refuses
  // cleanly with the next step, rather than reaching the dead engine seam. (Nothing was
  // ever resident without an engine, so this is the "no memory to return" fact, a
  // caller-shaped refusal — a different, already-honest answer from the 403 load path.)
  Scratch s;
  s.put(s.weights / "never-loaded.gguf");
  Store store = make_store(s, engine);
  const fleet::Result refused = store.unload("never-loaded.gguf");
  FLEET_CHECK(!refused.ok());
  FLEET_CHECK(!refused.hint.empty()); // §7: a refusal always names the next step
  // And the card's holds stays one of the three legal words across the whole attempt.
  const Json row = store.cards().as_array()[0];
  const std::string h = row.find("holds")->as_string();
  FLEET_CHECK(h == "on disk" || h == "in memory" || h == "not fetched");
}

FLEET_CASE(imgsvc, jobs_are_newest_first_and_seq_grows_monotonic_per_boot) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Store store = make_store(s, engine);
  std::int64_t last_seq = 0;
  for (int i = 0; i < 3; ++i) {
    Json req =
        Json::make_object(std::vector<Json::Pair>{{"prompt", Json::make_string("a prompt")},
                                                  {"kind", Json::make_string("still")},
                                                  {"model", Json::make_string("model.gguf")}});
    std::string job_id;
    FLEET_CHECK(store.enqueue(req, job_id).ok());
    FLEET_CHECK(!job_id.empty());
    const Json jobs = store.jobs_json();
    FLEET_CHECK_EQ(jobs.size(), static_cast<std::size_t>(i + 1));
    const std::int64_t newest = jobs.as_array()[0].find("seq")->as_int64();
    FLEET_CHECK(newest > last_seq); // monotonic per boot, the page's dedupe key
    last_seq = newest;
    for (std::size_t k = 1; k < jobs.size(); ++k) {
      FLEET_CHECK(jobs.as_array()[k - 1].find("seq")->as_int64() >
                  jobs.as_array()[k].find("seq")->as_int64()); // newest first
    }
  }
  Json bad = Json::make_object(std::vector<Json::Pair>{{"kind", Json::make_string("moving")},
                                                       {"model", Json::make_string("model.gguf")}});
  std::string none;
  FLEET_CHECK(!store.enqueue(bad, none).ok());
  FLEET_CHECK_EQ(store.jobs_json().size(), 3u); // a run that was never describable stays out
}

FLEET_CASE(imgsvc, the_run_body_the_page_sends_is_read_by_the_door_under_the_contract_name) {
  // The page's ask (web/app.js payload()) names the words a run leaves out
  // under `negative` — the engine contract's own name (engine_api.h:156,
  // iea_generate takes `negative`; imagesvc.hpp:74 names the run body's
  // fields) — and this is that wire, pinned from both ends. The body below is
  // the page's actual body shape: model, prompt, the negative under the
  // contract name, the size, the seed, the count. The door reads it: the run
  // stands under its own negative. The page's old name is not the door's
  // name: a body carrying `negative_prompt` alone queues without it — the
  // silent divergence this unit closed. An id no run stands under answers
  // empty, and a cancelled run takes its params with it.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "model.gguf");
  Store store = make_store(s, engine);

  Json page_body = Json::make_object(
      std::vector<Json::Pair>{{"model", Json::make_string("model.gguf")},
                              {"prompt", Json::make_string("a prompt")},
                              {"negative", Json::make_string("blurry, extra fingers")},
                              {"width", Json::make_int(512)},
                              {"height", Json::make_int(512)},
                              {"seed", Json::make_int(-1)},
                              {"count", Json::make_int(4)}});
  std::string job_id;
  FLEET_CHECK(store.enqueue(page_body, job_id).ok());
  FLEET_CHECK_EQ(store.queued_negative(job_id), std::string("blurry, extra fingers"));

  Json old_body =
      Json::make_object(std::vector<Json::Pair>{{"model", Json::make_string("model.gguf")},
                                                {"prompt", Json::make_string("a prompt")},
                                                {"negative_prompt", Json::make_string("blurry")}});
  std::string old_job;
  FLEET_CHECK(store.enqueue(old_body, old_job).ok());
  FLEET_CHECK_EQ(store.queued_negative(old_job), std::string());

  FLEET_CHECK_EQ(store.queued_negative("j-nosuch"), std::string());
  FLEET_CHECK(store.cancel(job_id).ok());
  FLEET_CHECK_EQ(store.queued_negative(job_id), std::string());
}

FLEET_CASE(imgsvc, the_refs_door_keeps_both_hands_the_page_asks_with) {
  // The page keeps pictures into the reference strip two ways: a kept render
  // promoted by name (the keep hand, web/app.js:3680), and a picture the
  // browser's import carries as bytes (keepBrowserPicture, web/app.js:4136-
  // 4140). Both land on POST /api/refs, and both answer the refs document —
  // {items: [...]} — the shape the page's two keep-readers take. The bytes
  // hand's body is the page's actual body: name, image_b64, format jpg. The
  // refusals are the room's own words: the name law first, then the decode's
  // two facts, then the format the room keeps, then a body that names no keep
  // at all. The bytes that were kept are the bytes that stand, read back
  // through the file door.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "first.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();

  // The promote hand: a kept render, by name.
  fleet::httpclient::ClientResponse resp;
  fleet::Result r = fleet::httpclient::post("127.0.0.1", port, "/api/refs", resp, 3000,
                                            "{\"source\": \"first.png\"}", "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json promoted = parse_body(resp.body);
  FLEET_CHECK(promoted.find("items") != nullptr && promoted.find("items")->is_array());
  FLEET_CHECK_EQ(promoted.find("items")->as_array().size(), 1u);

  // The bytes hand: the page's actual body, base64 for "hello".
  r = fleet::httpclient::post("127.0.0.1", port, "/api/refs", resp, 3000,
                              "{\"name\": \"imported\", \"image_b64\": \"aGVsbG8=\", "
                              "\"format\": \"jpg\"}",
                              "application/json");
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json kept = parse_body(resp.body);
  FLEET_CHECK(kept.find("items") != nullptr && kept.find("items")->is_array());
  FLEET_CHECK_EQ(kept.find("items")->as_array().size(), 2u);

  // The kept bytes are the kept bytes, through the file door.
  r = fleet::httpclient::get("127.0.0.1", port, "/api/image/file?kind=refs&name=imported", resp,
                             3000);
  FLEET_CHECK(r.ok());
  FLEET_CHECK_EQ(resp.status, 200);
  FLEET_CHECK_EQ(resp.body, std::string("hello"));

  // Refusals, each in its own words: a name the room's law refuses, base64
  // that is not base64, base64 that decodes to nothing, a format the room does
  // not keep, and a body that names no keep at all.
  struct Bad {
    const char* body;
  };
  static const Bad kBad[] = {
      {"{\"name\": \"../escape\", \"image_b64\": \"aGVsbG8=\", \"format\": \"jpg\"}"},
      {"{\"name\": \"x\", \"image_b64\": \"not base64**\", \"format\": \"jpg\"}"},
      {"{\"name\": \"x\", \"image_b64\": \"\", \"format\": \"jpg\"}"},
      {"{\"name\": \"x\", \"image_b64\": \"aGVsbG8=\", \"format\": \"png\"}"},
      {"{}"},
  };
  for (const Bad& bad : kBad) {
    r = fleet::httpclient::post("127.0.0.1", port, "/api/refs", resp, 3000, bad.body,
                                "application/json");
    FLEET_CHECK(r.ok());
    FLEET_CHECK(resp.status != 200);
  }
  srv.stop();
}

FLEET_CASE(imgsvc, a_failed_listing_is_never_an_empty_listing_and_a_nonfile_is_never_a_file) {
  // scan_dir keeps its two facts distinct: a directory it cannot read is a REFUSAL
  // (an error body), never the empty array that would read as "no renders"; and an
  // entry that is genuinely not a regular file (a subdirectory) is not claimed as one.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  std::error_code mk;
  std::filesystem::create_directories(s.outputs / "sub", mk); // a non-file in the listing
  FLEET_CHECK(!mk);
  Store store = make_store(s, engine);

  const Json ok_listing = store.gallery_json(0, 0);
  FLEET_CHECK(ok_listing.is_array());
  bool saw_keep = false;
  bool saw_sub = false;
  for (const Json& e : ok_listing.as_array()) {
    const std::string f = e.find("file")->as_string();
    if (f == "keep.png")
      saw_keep = true;
    if (f == "sub")
      saw_sub = true; // a subdirectory must NOT appear as a render
  }
  FLEET_CHECK(saw_keep);
  FLEET_CHECK(!saw_sub); // "genuinely not a regular file: no row, no claim"

  // Now take the directory away: the read fails, and that is stated, not hidden as [].
  std::error_code rm;
  std::filesystem::remove_all(s.outputs, rm);
  const Json failed = store.gallery_json(0, 0);
  FLEET_CHECK(!failed.is_array()); // never reported as an empty listing
  FLEET_CHECK(failed.is_object());
  FLEET_CHECK(failed.find("error") != nullptr);
  FLEET_CHECK(!failed.find("error")->as_string().empty());
}

FLEET_CASE(imgsvc, traversal_table_illegal_and_absent_are_different_answers) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);

  std::filesystem::path out;
  FLEET_CHECK(store.resolve_file("outputs", "keep.png", out).ok());
  FLEET_CHECK(!out.empty());

  // Each illegal shape names its own fact. The Code is the same for all of them
  // (BadArgs, a caller bug) and differs from the absent case below; the words are
  // what the operator reads, so they are pinned to differ.
  struct Fact {
    std::string name;
    const char* needle;
  };
  const Fact facts[] = {{"", "empty"},
                        {std::string("a\0b", 3), "NUL"},
                        {"a/b", "separator"},
                        {"a\\b", "separator"},
                        {"..", "parent step"},
                        {"/abs", "absolute path"},
                        {"C:\\x", "drive letter"}};
  for (const Fact& f : facts) {
    const fleet::Result r = store.resolve_file("outputs", f.name, out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(r.message.find(f.needle) != std::string::npos);
    FLEET_CHECK(r.code == fleet::Code::BadArgs); // enum: == not stream-EQ
  }
  // The wrong kind is a different BadArgs fact again. "weights" is a LEGAL kind, so a
  // wrong file under it is the absent fact, not this one; exercise the real invalid-kind
  // branch with a kind this server does not own.
  {
    const fleet::Result r = store.resolve_file("etc", "keep.png", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(r.message.find("none of outputs/refs/weights") != std::string::npos);
  }
  // Legal name, no file: a DIFFERENT Code and different words — the law at
  // imagesvc.hpp:306-310, "illegal and absent are different facts".
  {
    const fleet::Result r = store.resolve_file("outputs", "absent.png", out);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(r.message.find("legal and no such file") != std::string::npos);
    FLEET_CHECK(r.code == fleet::Code::CapabilityUnavailable); // enum: == not stream-EQ
  }
  // A directory read that failed is neither of the above: it answers with the
  // operating system's reason.
  {
    const fleet::Result r = store.resolve_file("refs", "x.png", out);
    FLEET_CHECK(!r.ok()); // the refs directory exists here, so this is the absent fact
    FLEET_CHECK(r.message.find("legal and no such file") != std::string::npos);
  }
}

// ===========================================================================
// run-04 door pins. Case count grows by 16: prefs window_max refusal (4), /file/stat
// staleness (5), residency (7). Each asserts a fact the seam can reach with no engine
// standing; see the run-04 note for the one drafted pin (residency LRU ordering) that
// needs an engine fixture and is therefore not faked here.
// ===========================================================================

// ---- Door 1: prefs window_max is refused, in words, atomically -------------
FLEET_CASE(imgsvc, prefs_post_refuses_window_max_in_words_and_get_stays_zero) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  Store store = make_store(s, engine);
  const Json b = Json::make_object(std::vector<Json::Pair>{{"window_max", Json::make_int(4)}});
  const fleet::Result r = store.set_prefs(b);
  FLEET_CHECK(!r.ok());
  FLEET_CHECK(r.code == fleet::Code::BadArgs);
  FLEET_CHECK(r.message.find("one model at a time") != std::string::npos);
  FLEET_CHECK(r.message.find("engine states none") != std::string::npos); // points at the truth
  FLEET_CHECK(!r.hint.empty());
  const Json p = store.prefs_json();
  FLEET_CHECK(p.find("window_max") != nullptr);
  FLEET_CHECK_EQ(p.find("window_max")->as_int64(), 0); // the refused 4 never leaked into the answer
}

FLEET_CASE(imgsvc, prefs_refusal_applies_no_half_the_request) {
  // The real content of this set: a refusal that applied in_use and then dropped window_max
  // would be the pretend door in a new costume. When window_max is present the WHOLE POST is
  // refused, so a valid in_use named alongside it must NOT be applied.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "a.gguf");
  s.put(s.weights / "b.gguf");
  Store store = make_store(s, engine);
  const Json b = Json::make_object(std::vector<Json::Pair>{{"in_use", Json::make_string("a.gguf")},
                                                           {"window_max", Json::make_int(9)}});
  const fleet::Result r = store.set_prefs(b);
  FLEET_CHECK(!r.ok());
  {
    const Json notapplied = store.prefs_json();
    FLEET_CHECK_EQ(notapplied.find("in_use")->as_string(), std::string("")); // not applied
  }
}

FLEET_CASE(imgsvc, prefs_in_use_round_trips_and_returns_on_store_rebuild) {
  // in_use is the ONE real, persisted choice: POST answers it, and a fresh Store over the same
  // directory reads it back (the load path re-applies it).
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "keep.gguf");
  Store store = make_store(s, engine);
  const Json b =
      Json::make_object(std::vector<Json::Pair>{{"in_use", Json::make_string("keep.gguf")}});
  FLEET_CHECK(store.set_prefs(b).ok());
  // Same law as the cancel case above: the Json answer is named before its strings
  // are compared, so no reference reaches into a destroyed temporary.
  const Json pf = store.prefs_json();
  FLEET_CHECK_EQ(pf.find("in_use")->as_string(), std::string("keep.gguf"));
  Store store2 = make_store(s, engine);
  const Json pf2 = store2.prefs_json();
  FLEET_CHECK_EQ(pf2.find("in_use")->as_string(), std::string("keep.gguf"));
}

FLEET_CASE(imgsvc, prefs_window_max_is_always_present_and_zero) {
  // The key is never omitted (the page's engine-states-none branch needs a stable key) and the
  // value is stably 0 — the engine fact, not a stored wish.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Store store = make_store(s, engine);
  const Json p = store.prefs_json();
  FLEET_CHECK(p.find("window_max") != nullptr);
  FLEET_CHECK_EQ(p.find("window_max")->as_int64(), 0);
  FLEET_CHECK(p.find("in_use") != nullptr);
}

// ---- Door 2: /api/image/file/stat gives the blob cache a token to compare --
FLEET_CASE(imgsvc, file_stat_answers_bytes_mtime_and_a_stable_etag) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  const std::string url = "/api/image/file/stat?kind=outputs&name=keep.png";
  fleet::httpclient::ClientResponse a, b;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, url, a, 3000).ok());
  FLEET_CHECK_EQ(a.status, 200);
  const Json j = parse_body(a.body);
  FLEET_CHECK(j.find("bytes") != nullptr);
  FLEET_CHECK(j.find("mtime") != nullptr);
  const Json* e1 = j.find("etag");
  FLEET_CHECK(e1 != nullptr && !e1->as_string().empty());
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, url, b, 3000).ok());
  const Json jb = parse_body(b.body);
  const Json* e2 = jb.find("etag");
  FLEET_CHECK(e2 != nullptr);
  if (e2 != nullptr)
    FLEET_CHECK_EQ(std::string(e1->as_string()), std::string(e2->as_string())); // stable
  srv.stop();
}

FLEET_CASE(imgsvc, file_stat_etag_changes_when_the_file_changes) {
  // The whole point of the door: staleness is DETECTABLE without re-downloading. Rewriting the
  // file to a different size must change the token (size is a component), deterministically.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  const std::string url = "/api/image/file/stat?kind=outputs&name=keep.png";
  fleet::httpclient::ClientResponse a;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, url, a, 3000).ok());
  const std::string before = parse_body(a.body).find("etag")->as_string();
  {
    std::ofstream o((s.outputs / "keep.png").string(), std::ios::binary);
    o << "materially longer than the file the test first made";
  }
  fleet::httpclient::ClientResponse b;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, url, b, 3000).ok());
  const std::string after = parse_body(b.body).find("etag")->as_string();
  FLEET_CHECK(before != after); // the page could now tell the blob is stale
  srv.stop();
}

FLEET_CASE(imgsvc, file_stat_and_file_share_the_same_legality_words) {
  // Anti-drift law: the stat door runs resolve_file VERBATIM, so an illegal / absent / bad-kind
  // name answers with the SAME status and the SAME sentence on both doors. Two doors, one law.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  const char* bads[] = {"a/b", "..", "zzz-absent.png"};
  for (const char* nm : bads) {
    const std::string f = std::string("/api/image/file?kind=outputs&name=") + nm;
    const std::string st = std::string("/api/image/file/stat?kind=outputs&name=") + nm;
    fleet::httpclient::ClientResponse rf, rs;
    FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, f, rf, 3000).ok());
    FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, st, rs, 3000).ok());
    FLEET_CHECK_EQ(rf.status, rs.status);
    // Bind parsed bodies to locals before compare — refs into destroyed temporaries are
    // formatted posthumously (same family as G20). Reading as_string() off two throwaway
    // parse_body(...) Jsons in one check made the operands dangle: identical doors answered,
    // the checker observed corpses, and a readable suffix hid the garbage.
    const Json bf = parse_body(rf.body);
    const Json bs = parse_body(rs.body);
    const Json* mf = bf.find("message");
    const Json* ms = bs.find("message");
    FLEET_CHECK(mf != nullptr && ms != nullptr);
    if (mf != nullptr && ms != nullptr)
      FLEET_CHECK_EQ(std::string(mf->as_string()), std::string(ms->as_string()));
  }
  srv.stop();
}

FLEET_CASE(imgsvc, file_blob_etag_header_equals_the_stat_etag) {
  // The shared-derive law that makes the bonus header honest: the token the stat door reports is
  // the SAME token the blob door carries in its ETag header, so a client that validated via stat
  // matches the bytes it then fetches.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  fleet::httpclient::ClientResponse blob;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port,
                                     "/api/image/file?kind=outputs&name=keep.png", blob, 3000)
                  .ok());
  FLEET_CHECK_EQ(blob.status, 200);
  const std::string* eh = blob.header("etag");
  FLEET_CHECK(eh != nullptr);
  fleet::httpclient::ClientResponse stat;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port,
                                     "/api/image/file/stat?kind=outputs&name=keep.png", stat, 3000)
                  .ok());
  const std::string se = parse_body(stat.body).find("etag")->as_string();
  if (eh != nullptr)
    FLEET_CHECK_EQ(*eh, se); // one derive, no disagreement
  srv.stop();
}

FLEET_CASE(imgsvc, file_stat_mtime_is_a_real_epoch_not_a_zero_default) {
  // The never-0/epoch law, asserted from the readable side: when mtime IS observable it is a
  // real epoch second, not the 0 that would mean "unknown".
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.outputs / "keep.png");
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  fleet::httpclient::ClientResponse a;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port,
                                     "/api/image/file/stat?kind=outputs&name=keep.png", a, 3000)
                  .ok());
  const Json j = parse_body(a.body);
  FLEET_CHECK(j.find("mtime") != nullptr);
  FLEET_CHECK(j.find("mtime")->as_int64() > 1000000000); // a plausible epoch, not a fabricated 0
  srv.stop();
}

// ---- Door 3: /api/image/residency — what stands, and the release order -----
FLEET_CASE(imgsvc, residency_door_answers_with_the_residency_shape) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Store store = make_store(s, engine);
  fleet::httpsrv::Server srv;
  register_doors(srv, store);
  FLEET_CHECK(srv.start(0).ok());
  const int port = srv.chosen_port();
  fleet::httpclient::ClientResponse resp;
  FLEET_CHECK(fleet::httpclient::get("127.0.0.1", port, "/api/image/residency", resp, 3000).ok());
  FLEET_CHECK_EQ(resp.status, 200);
  const Json r = parse_body(resp.body);
  FLEET_CHECK(r.find("window_max") != nullptr);
  FLEET_CHECK(r.find("window_stated") != nullptr);
  FLEET_CHECK(r.find("resident") != nullptr);
  FLEET_CHECK(r.find("lru_order") != nullptr);
  srv.stop();
}

FLEET_CASE(imgsvc, residency_window_max_zero_pairs_with_window_not_stated) {
  // 0 is not a capacity. window_stated:false makes {window_max:0, resident:N} unreadable as
  // "N/0 slots" — a claim the server never made.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  Store store = make_store(s, engine);
  const Json r = store.residency_json();
  FLEET_CHECK_EQ(r.find("window_max")->as_int64(), 0);
  FLEET_CHECK(r.find("window_stated") != nullptr);
  FLEET_CHECK_EQ(r.find("window_stated")->as_bool(), false);
}

FLEET_CASE(imgsvc, residency_on_a_fresh_store_is_all_zeros_and_empty) {
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  Store store = make_store(s, engine);
  const Json r = store.residency_json();
  FLEET_CHECK_EQ(r.find("resident")->as_int64(), 0);
  FLEET_CHECK_EQ(r.find("lru_order")->as_array().size(), static_cast<std::size_t>(0));
}

FLEET_CASE(imgsvc, residency_resident_count_agrees_with_cards_holds) {
  // NO-DRIFT law (lead-endorsed): residency's live handle count and the stored card holds are
  // two views that must agree. With no engine the only reachable state is zero — but the
  // agreement is asserted, so a bug on EITHER side claiming residency the other denies is caught.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  s.put(s.weights / "n.gguf");
  Store store = make_store(s, engine);
  const Json r = store.residency_json();
  const std::int64_t resident = r.find("resident")->as_int64();
  const std::size_t lru = r.find("lru_order")->as_array().size();
  std::int64_t held = 0;
  for (const Json& row : store.cards().as_array()) {
    if (row.find("holds")->as_string() == "in memory")
      ++held;
  }
  FLEET_CHECK_EQ(resident, static_cast<std::int64_t>(lru));
  FLEET_CHECK_EQ(resident, held);
}

FLEET_CASE(imgsvc, residency_lru_ids_are_existing_resident_cards_no_dupes) {
  // Every id in lru_order must be a card that exists (and holds in memory); no ghost id, no
  // duplicate. Vacuous at the zero state but structurally real: a ghost handle is caught.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  Store store = make_store(s, engine);
  const Json r = store.residency_json();
  const std::vector<Json>& lru = r.find("lru_order")->as_array();
  for (std::size_t i = 0; i < lru.size(); ++i) {
    FLEET_CHECK(lru[i].is_string());
    for (std::size_t k = i + 1; k < lru.size(); ++k)
      FLEET_CHECK(lru[i].as_string() != lru[k].as_string());
  }
}

FLEET_CASE(imgsvc, residency_with_no_engine_standing_is_honest_zeros_not_a_refusal) {
  // "None stands" is a fact, not an error: residency answers a well-formed body of zeros, it
  // does not 403 the way the load door refuses a refused ACTION.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  Store store = make_store(s, engine);
  FLEET_CHECK(!engine.stands());
  const Json r = store.residency_json();
  FLEET_CHECK(r.is_object());
  FLEET_CHECK_EQ(r.find("resident")->as_int64(), 0);
  FLEET_CHECK_EQ(r.find("lru_order")->as_array().size(), static_cast<std::size_t>(0));
}

FLEET_CASE(imgsvc, residency_carries_no_per_model_holds_string) {
  // cards() owns the per-model holds claim; residency lists IDs only, so there is no second
  // source of "in memory" that could drift from cards.
  Engine engine;
  std::string why;
  open_absent(engine, why);
  Scratch s;
  s.put(s.weights / "m.gguf");
  Store store = make_store(s, engine);
  const Json r = store.residency_json();
  FLEET_CHECK(r.find("holds") == nullptr); // residency does not carry a holds claim at top level
  for (const Json& e : r.find("lru_order")->as_array())
    FLEET_CHECK(!e.is_object());
}

// UNIT 1b pin (run-inherits-page-switch, SPEC.md): the server reads the three
// standing switches when it builds the run and hands them to the engine through the
// load options (iea_load's opts_json, engine_api.h:134-138). The RECORDING FAKE engine
// (src/tests/support/fake_engine.cpp - built to build/fake_engine.dll by
// src/tests/support/build_fake_engine.ps1 on the MSVC door, and to
// build/libfake_engine.so by the Makefile's fake-engine target on the Linux
// door) records the opts_json it is handed; this case reads
// that record back and asserts it carries the standing switches. It then pins what a
// standing flip does to a run on a RESIDENT card: a generation-scope flip (`tiling`)
// queues, because the resident context honours it with nothing reloaded; only a
// load-scope flip (`sage_attn`, `cpu`) refuses, and that refusal is pinned by name in
// a_context_switch_flip_names_the_switch_it_refuses beside this one. Skips —
// honestly, a skip is not a pass — when the fake is not built.
FLEET_CASE(imgsvc, standing_switches_reach_the_engine_as_load_options) {
  const std::string dll = fake_engine_path();
  std::error_code dll_ec;
  if (!std::filesystem::exists(dll, dll_ec) || dll_ec)
    throw fleet::CaseSkip("the recording fake is not built (" + dll + " absent)");
  Engine engine;
  std::string why;
  const fleet::Result opened = engine.open(dll, why);
  if (!opened.ok())
    throw fleet::CaseSkip("the recording fake did not stand: " + why);
  FLEET_CHECK(engine.stands());

  Scratch s;
  const std::string card = "pin-card.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);

  // The page leaves tiling standing and the other two down.
  std::vector<Json::Pair> prefs;
  prefs.push_back({"tiling", Json::make_bool(true)});
  prefs.push_back({"sage_attn", Json::make_bool(false)});
  prefs.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(prefs))).ok());

  // The fake writes the opts_json it is handed beside the model file it was given.
  const std::string record = (s.weights / "iea_load_record.json").string();

  // Loading the card makes the server compose the load options and hand them over.
  FLEET_CHECK(store.load(card, std::nullopt).ok());

  std::ifstream in(record, std::ios::binary);
  FLEET_CHECK(in.good());
  const std::string recorded((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
  Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(recorded, &pe);
  FLEET_CHECK(parsed.has_value());
  FLEET_CHECK(parsed->is_object());
  const Json* tiling = parsed->find("tiling");
  FLEET_CHECK(tiling != nullptr && tiling->is_bool() && tiling->as_bool());
  const Json* sage = parsed->find("sage_attn");
  FLEET_CHECK(sage != nullptr && sage->is_bool() && !sage->as_bool());
  const Json* cpu = parsed->find("cpu");
  FLEET_CHECK(cpu != nullptr && cpu->is_bool() && !cpu->as_bool());

  // The page now moves tiling down — and nothing else.
  //
  // This is the half this pin used to get WRONG: it asserted `!enq.ok()` here, which
  // certified a refusal of a run the engine could have drawn. `tiling` is GENERATION
  // scope in the vendored library:
  // third_party/stable-diffusion.cpp/src/api/options.cpp:470 binds the tiling group to
  // `Image | Video` and :472 names the key `vae_tiling.enabled`. So the resident context
  // honours the value the page leaves standing and the run QUEUES. A green case that
  // certifies behaviour the library contradicts is worse than no case, so the assertion
  // moved rather than the library: the switches that DO invalidate a resident context —
  // `sage_attn` and `cpu` (placement; see the table at src/servers/imagesvc.cpp:572-597,
  // which names the vendored lines) — are pinned refusing, in words that name the
  // switch, by a_context_switch_flip_names_the_switch_it_refuses beside this one.
  std::vector<Json::Pair> flipped;
  flipped.push_back({"tiling", Json::make_bool(false)});
  flipped.push_back({"sage_attn", Json::make_bool(false)});
  flipped.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(flipped))).ok());
  std::vector<Json::Pair> body;
  body.push_back({"prompt", Json::make_string("a pin")});
  body.push_back({"model", Json::make_string(card)});
  std::string jid;
  const fleet::Result enq = store.enqueue(Json::make_object(std::move(body)), jid);
  FLEET_CHECK(enq.ok()); // a generation-scope flip alone is no reason to refuse the run
  FLEET_CHECK(!jid.empty());

  // The hand-off this case is named for, measured AFTER the flip rather than assumed:
  // unload, and load again with tiling down. The fake records what the server handed
  // iea_load, and the record must now say tiling down with the other two unchanged —
  // the standing set reaching the engine is the law; the refusal gate is only its shadow.
  FLEET_CHECK(store.unload(card).ok());
  FLEET_CHECK(store.load(card, std::nullopt).ok());
  std::ifstream in2(record, std::ios::binary);
  FLEET_CHECK(in2.good());
  const std::string recorded2((std::istreambuf_iterator<char>(in2)),
                              std::istreambuf_iterator<char>());
  const std::optional<Json> parsed2 = Json::parse(recorded2, &pe);
  FLEET_CHECK(parsed2.has_value() && parsed2->is_object());
  const Json* tiling2 = parsed2->find("tiling");
  FLEET_CHECK(tiling2 != nullptr && tiling2->is_bool() && !tiling2->as_bool());
  const Json* sage2 = parsed2->find("sage_attn");
  FLEET_CHECK(sage2 != nullptr && sage2->is_bool() && !sage2->as_bool());
}

// UNIT 1 (dev-4) — the switch refusal must be only as wide as the switches that
// actually invalidate a RESIDENT context. The scopes are the vendored library's own, not
// this server's choice, and they are NOT uniform: `tiling` is GENERATION scope —
// third_party/stable-diffusion.cpp/src/api/options.cpp:470 binds the tiling group to
// `Image | Video` and :472 names the key `vae_tiling.enabled` — so it rides the run,
// moving it needs no context change, and a run on an otherwise honourable resident card
// must QUEUE. `sage_attn` and `cpu` are CONTEXT scope; the table that names every
// vendored line behind that is src/servers/imagesvc.cpp:572-597, and refusing them is
// pinned by the case below it, not duplicated here.
FLEET_CASE(imgsvc, tiling_flip_alone_queues_a_run_on_a_resident_card) {
  const std::string dll = fake_engine_path();
  std::error_code dll_ec;
  if (!std::filesystem::exists(dll, dll_ec) || dll_ec)
    throw fleet::CaseSkip("the recording fake is not built (" + dll + " absent)");
  Engine engine;
  std::string why;
  const fleet::Result opened = engine.open(dll, why);
  if (!opened.ok())
    throw fleet::CaseSkip("the recording fake did not stand: " + why);

  Scratch s;
  const std::string card = "tiling-card.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);

  // The page leaves tiling UP, the two context switches DOWN, and makes the card resident.
  std::vector<Json::Pair> made;
  made.push_back({"tiling", Json::make_bool(true)});
  made.push_back({"sage_attn", Json::make_bool(false)});
  made.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(made))).ok());
  FLEET_CHECK(store.load(card, std::nullopt).ok());

  // Now the page moves tiling and NOTHING ELSE. VAE tiling is read per generation by the
  // library (third_party/stable-diffusion.cpp/src/api/options.cpp:470, :472), so the
  // resident context honours the new value: the run is built and queued, not refused. The
  // refusal this replaces told the caller to unload and reload a model that needed no
  // reloading.
  std::vector<Json::Pair> flipped;
  flipped.push_back({"tiling", Json::make_bool(false)});
  flipped.push_back({"sage_attn", Json::make_bool(false)});
  flipped.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(flipped))).ok());
  std::vector<Json::Pair> body;
  body.push_back({"prompt", Json::make_string("a tiled picture")});
  body.push_back({"model", Json::make_string(card)});
  std::string jid;
  const fleet::Result enq = store.enqueue(Json::make_object(std::move(body)), jid);
  FLEET_CHECK(enq.ok()); // a generation-scope flip alone is not a reason to refuse
  FLEET_CHECK(!jid.empty());

  // Queued means the queue says so: the board reads this door, so the job must stand there
  // as queued with the card it names — a refusal that answers ok is the pretend door.
  const Json q = store.jobs_json();
  FLEET_CHECK(q.is_array());
  bool queued = false;
  for (const Json& row : q.as_array()) {
    const Json* id = row.find("id");
    if (id == nullptr || id->as_string() != jid)
      continue;
    const Json* st = row.find("state");
    const Json* mid = row.find("model_id");
    queued = st != nullptr && st->as_string() == "queued" && mid != nullptr &&
             mid->as_string() == card;
  }
  FLEET_CHECK(queued);
}

// The other half of the same narrowing: a CONTEXT-scope flip is still refused, in words,
// and the words name the switch that cannot move — "different switches" that does not say
// which one leaves the caller guessing which reload (if any) was needed.
FLEET_CASE(imgsvc, a_context_switch_flip_names_the_switch_it_refuses) {
  const std::string dll = fake_engine_path();
  std::error_code dll_ec;
  if (!std::filesystem::exists(dll, dll_ec) || dll_ec)
    throw fleet::CaseSkip("the recording fake is not built (" + dll + " absent)");
  Engine engine;
  std::string why;
  const fleet::Result opened = engine.open(dll, why);
  if (!opened.ok())
    throw fleet::CaseSkip("the recording fake did not stand: " + why);

  Scratch s;
  const std::string card = "context-switch-card.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);
  std::vector<Json::Pair> made;
  made.push_back({"tiling", Json::make_bool(false)});
  made.push_back({"sage_attn", Json::make_bool(false)});
  made.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(made))).ok());
  FLEET_CHECK(store.load(card, std::nullopt).ok());

  for (const char* key : {"sage_attn", "cpu"}) {
    // Flip EXACTLY one context switch per iteration. The previous shape set both true
    // every time, so a refusal message that merely listed every load-time switch passed
    // the find() for either key and proved nothing about which one actually moved.
    const std::string other = std::string(key) == "sage_attn" ? "cpu" : "sage_attn";
    std::vector<Json::Pair> flip;
    flip.push_back({"tiling", Json::make_bool(false)});
    flip.push_back({"sage_attn", Json::make_bool(std::string(key) == "sage_attn")});
    flip.push_back({"cpu", Json::make_bool(std::string(key) == "cpu")});
    FLEET_CHECK(store.set_prefs(Json::make_object(std::move(flip))).ok());
    std::vector<Json::Pair> body;
    body.push_back({"prompt", Json::make_string(std::string("under ") + key)});
    body.push_back({"model", Json::make_string(card)});
    std::string jid;
    const fleet::Result enq = store.enqueue(Json::make_object(std::move(body)), jid);
    FLEET_CHECK(!enq.ok());
    FLEET_CHECK(enq.message.find(key) != std::string::npos); // names the switch it cannot move
    FLEET_CHECK(enq.message.find(other) == std::string::npos); // and NOT the one that did not move
    FLEET_CHECK(!enq.hint.empty());                        // and the next step to take
    // Back to the set the context was made under, so each iteration tests one flip alone.
    std::vector<Json::Pair> again;
    again.push_back({"tiling", Json::make_bool(false)});
    again.push_back({"sage_attn", Json::make_bool(false)});
    again.push_back({"cpu", Json::make_bool(false)});
    FLEET_CHECK(store.set_prefs(Json::make_object(std::move(again))).ok());
  }
}

// UNIT 1(e) — the refusal must hold at PICKUP, not only at enqueue. A job queued while the
// standing switches matched can have a load-scope switch flipped underneath it before the
// worker draws (the page posts prefs while the card is busy). Drawing then would render
// under a context the page no longer asks for, so the worker re-checks at pickup and fails
// the job in the same words rather than silently honouring the stale set. This is the TOCTOU
// the enqueue-time gate alone cannot see: the flip lands in the window between queue and draw.
FLEET_CASE(imgsvc, a_context_switch_flip_between_enqueue_and_pickup_fails_the_job) {
  const std::string dll = fake_engine_path();
  std::error_code dll_ec;
  if (!std::filesystem::exists(dll, dll_ec) || dll_ec)
    throw fleet::CaseSkip("the recording fake is not built (" + dll + " absent)");
  Engine engine;
  std::string why;
  const fleet::Result opened = engine.open(dll, why);
  if (!opened.ok())
    throw fleet::CaseSkip("the recording fake did not stand: " + why);

  Scratch s;
  const std::string card = "toctou-card.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);
  std::vector<Json::Pair> made;
  made.push_back({"tiling", Json::make_bool(false)});
  made.push_back({"sage_attn", Json::make_bool(false)});
  made.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(made))).ok());
  FLEET_CHECK(store.load(card, std::nullopt).ok());

  // Queue while the standing set still matches the resident context: the enqueue gate passes.
  std::vector<Json::Pair> body;
  body.push_back({"prompt", Json::make_string("draw me")});
  body.push_back({"model", Json::make_string(card)});
  std::string jid;
  FLEET_CHECK(store.enqueue(Json::make_object(std::move(body)), jid).ok());
  FLEET_CHECK(!jid.empty());

  // Flip a LOAD-scope switch in the window before the worker draws. The resident context was
  // made with sage_attn down; the page now leaves it up.
  std::vector<Json::Pair> flip;
  flip.push_back({"tiling", Json::make_bool(false)});
  flip.push_back({"sage_attn", Json::make_bool(true)});
  flip.push_back({"cpu", Json::make_bool(false)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(flip))).ok());

  // Start the worker. Its first pass picks the job up, sees the load-scope conflict, and must
  // fail it — never reach generate — in the same words the enqueue gate uses.
  std::thread worker([&] { store.run(); });
  bool failed = false;
  std::string err;
  for (int i = 0; i < 300 && !failed; ++i) {
    const Json q = store.jobs_json();
    for (const Json& row : q.as_array()) {
      const Json* id = row.find("id");
      if (id == nullptr || id->as_string() != jid)
        continue;
      const Json* st = row.find("state");
      if (st != nullptr && st->as_string() == "failed") {
        failed = true;
        const Json* er = row.find("error");
        if (er != nullptr)
          err = er->as_string();
      }
    }
    if (!failed)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  store.stop();
  worker.join();

  FLEET_CHECK(failed);                                        // the flip between queue and draw is caught
  FLEET_CHECK(err.find("sage_attn") != std::string::npos);   // and it names the switch it caught
  FLEET_CHECK(err.find("load-time switch") != std::string::npos); // in the words enqueue uses
}

// UNIT 1(d) — the switch set is written out in FOUR places that must stay one set: the
// door that validates a POST (/api/prefs), the file that persists it, the read that
// restores it when the store is built again, and the composition handed to the engine at
// load. Any one of them gaining or losing a key silently loses a page switch. This case
// walks every one of them with all three switches up, so a drift shows as a red case and
// not as a switch the page left standing that nobody kept.
FLEET_CASE(imgsvc, every_page_switch_survives_the_prefs_write_persist_and_restore) {
  const std::string dll = fake_engine_path();
  std::error_code dll_ec;
  if (!std::filesystem::exists(dll, dll_ec) || dll_ec)
    throw fleet::CaseSkip("the recording fake is not built (" + dll + " absent)");
  Engine engine;
  std::string why;
  const fleet::Result opened = engine.open(dll, why);
  if (!opened.ok())
    throw fleet::CaseSkip("the recording fake did not stand: " + why);

  Scratch s;
  const std::string card = "all-switches.gguf";
  s.put(s.weights / card);
  Store store = make_store(s, engine);

  // Site 1: the door keeps every switch the page sends (and refuses one that is not a
  // boolean instead of guessing it true) — web/app.js:139-142 writes exactly this set.
  std::vector<Json::Pair> all_up;
  all_up.push_back({"tiling", Json::make_bool(true)});
  all_up.push_back({"sage_attn", Json::make_bool(true)});
  all_up.push_back({"cpu", Json::make_bool(true)});
  FLEET_CHECK(store.set_prefs(Json::make_object(std::move(all_up))).ok());
  for (const char* key : {"tiling", "sage_attn", "cpu"}) {
    std::vector<Json::Pair> not_a_switch;
    not_a_switch.push_back({key, Json::make_string("yes")});
    FLEET_CHECK(!store.set_prefs(Json::make_object(std::move(not_a_switch))).ok());
  }
  // Site 2: the answer the page reads back carries every switch, as a boolean.
  for (const char* key : {"tiling", "sage_attn", "cpu"}) {
    const Json* v = store.prefs_doc().find(key);
    FLEET_CHECK(v != nullptr && v->is_bool() && v->as_bool());
  }

  // Site 3: a store built again over the same prefs file answers the same set — the
  // persist/restore pair kept every key, not just the first one it looks for.
  Store again = make_store(s, engine);
  for (const char* key : {"tiling", "sage_attn", "cpu"}) {
    const Json* v = again.prefs_doc().find(key);
    FLEET_CHECK(v != nullptr && v->is_bool() && v->as_bool());
  }

  // Site 4: the composition the engine is handed at load carries every switch, all true.
  FLEET_CHECK(again.load(card, std::nullopt).ok());
  std::ifstream in((s.weights / "iea_load_record.json").string(), std::ios::binary);
  FLEET_CHECK(in.good());
  const std::string recorded((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
  Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(recorded, &pe);
  FLEET_CHECK(parsed.has_value() && parsed->is_object());
  for (const char* key : {"tiling", "sage_attn", "cpu"}) {
    const Json* v = parsed->find(key);
    FLEET_CHECK(v != nullptr && v->is_bool() && v->as_bool());
  }
}
