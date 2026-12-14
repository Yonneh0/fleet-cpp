// test_statussvc.cpp — the three status doors the board page reads, pinned at
// the JSON level: a stamp the page can count from, a peer table that is honestly
// empty, and a ledger whose numbers are the ones handed in.
#include "core/json.hpp"
#include "core/test.hpp"
#include "servers/statussvc.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using fleet::Json;

namespace {

void write_file(const std::filesystem::path& p, const char* body) {
  std::ofstream out(p);
  out << body;
}

} // namespace

FLEET_CASE(statussvc, system_door_states_its_own_stamps) {
  const std::filesystem::path dir = "t_statussvc_web";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  write_file(dir / "a.txt", "older");
  write_file(dir / "b.txt", "newer");
  // b must outrank a by a stated margin, not by directory order.
  const auto now = std::filesystem::file_time_type::clock::now();
  std::filesystem::last_write_time(dir / "a.txt", now - std::chrono::seconds(30));

  const std::optional<Json> doc = Json::parse(fleet::statussvc::system_json(dir.string()));
  FLEET_CHECK(doc.has_value());
  const Json& j = *doc;
  FLEET_CHECK(j.is_object());
  const Json* compiled_at = j.find("compiled_at");
  const Json* webui_at = j.find("webui_at");
  const Json* webui_file = j.find("webui_file");
  const Json* hostname = j.find("hostname");
  const Json* os = j.find("os");
  FLEET_CHECK(compiled_at != nullptr && compiled_at->is_int64() && compiled_at->as_int64() > 0);
  FLEET_CHECK(webui_at != nullptr && webui_at->is_int64());
  FLEET_CHECK(webui_file != nullptr && webui_file->is_string());
  FLEET_CHECK_EQ(webui_file->as_string(), std::string("b.txt"));
  FLEET_CHECK(hostname != nullptr && hostname->is_string());
  FLEET_CHECK(os != nullptr && (os->as_string() == "linux" || os->as_string() == "windows"));
  const Json* backend = j.find("backend");
  FLEET_CHECK(backend != nullptr);
  FLEET_CHECK_EQ(backend->as_string(), std::string("ggml-vulkan"));
  // The version law's door half: /api/system states the build's version —
  // the commit it stands on plus the moment of the build — and the commit is
  // either the 40 hex characters of a real hash or the honest "unknown" a
  // build without git stamps. Anything else is a lie about what was built.
  const Json* version = j.find("version");
  const Json* commit = j.find("commit");
  FLEET_CHECK(version != nullptr && version->is_string());
  FLEET_CHECK(!version->as_string().empty());
  FLEET_CHECK(commit != nullptr && commit->is_string());
  const std::string cv = commit->as_string();
  FLEET_CHECK(cv == "unknown" || cv.size() == 40);
  if (cv != "unknown") {
    bool hex = true;
    for (const char c : cv)
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
        hex = false;
    FLEET_CHECK(hex);
  }
  // version_string is "<commit> <moment>" — the version law in one line.
  FLEET_CHECK(version->as_string().rfind(cv, 0) == 0);
  std::filesystem::remove_all(dir);
}

FLEET_CASE(statussvc, peers_door_keeps_no_table) {
  const std::optional<Json> doc = Json::parse(fleet::statussvc::peers_json());
  FLEET_CHECK(doc.has_value());
  const Json& j = *doc;
  const Json* peers = j.find("peers");
  FLEET_CHECK(peers != nullptr && peers->is_array());
  FLEET_CHECK_EQ(peers->size(), static_cast<std::size_t>(0));
  const Json* self = j.find("self");
  FLEET_CHECK(self != nullptr && self->is_object());
  const Json* name = self->find("name");
  FLEET_CHECK(name != nullptr && name->is_string());
}

FLEET_CASE(statussvc, monitor_door_states_the_ledger_it_was_handed) {
  fleet::statussvc::counts c;
  c.retained = 3;
  c.active = 2;
  c.queued = 2;
  c.last_image_s = 4.5;
  const std::optional<Json> doc = Json::parse(fleet::statussvc::monitor_json(c));
  FLEET_CHECK(doc.has_value());
  const Json& j = *doc;
  const Json* queue = j.find("queue");
  FLEET_CHECK(queue != nullptr);
  const Json* standing = queue->find("standing");
  const Json* unmeasured = queue->find("unmeasured");
  FLEET_CHECK(standing != nullptr && standing->as_int64() == 2);
  // Every standing job is queued and the machine states its cost, so nothing
  // is unweighed and the clock reads queued work priced at the stated cost
  // (matrix row 422: standing and unmeasured are two quantities).
  FLEET_CHECK(unmeasured != nullptr && unmeasured->as_int64() == 0);
  const Json* left = queue->find("left_s");
  FLEET_CHECK(left != nullptr && left->as_double() == 9.0);
  const Json* summary = j.find("summary");
  FLEET_CHECK(summary != nullptr);
  const Json* retained = summary->find("retained");
  FLEET_CHECK(retained != nullptr && retained->as_int64() == 3);
  const Json* image = summary->find("image");
  FLEET_CHECK(image != nullptr);
  const Json* last = image->find("last_s");
  FLEET_CHECK(last != nullptr && last->as_double() == 4.5);
  const Json* jobs = j.find("jobs");
  const Json* models = j.find("models");
  FLEET_CHECK(jobs != nullptr && jobs->is_array() && jobs->size() == 0);
  FLEET_CHECK(models != nullptr && models->is_array() && models->size() == 0);
}

// Matrix row 422's other half: with no stated cost for the kind, queued work
// is unweighed, the clock key is absent (the page names the absence), and the
// running job is named too — standing and unmeasured stay two quantities.
FLEET_CASE(statussvc, monitor_door_names_the_unweighed_when_no_cost_stands) {
  fleet::statussvc::counts c;
  c.retained = 4;
  c.active = 3;
  c.queued = 2; // one of the three is running or cancelling, none carry a stated cost
  const std::optional<Json> doc = Json::parse(fleet::statussvc::monitor_json(c));
  FLEET_CHECK(doc.has_value());
  const Json* queue = doc->find("queue");
  FLEET_CHECK(queue != nullptr);
  const Json* standing = queue->find("standing");
  const Json* unmeasured = queue->find("unmeasured");
  FLEET_CHECK(standing != nullptr && standing->as_int64() == 3);
  FLEET_CHECK(unmeasured != nullptr && unmeasured->as_int64() == 3);
  FLEET_CHECK(queue->find("left_s") == nullptr);
}

// The ruling's witness (matrix §C open-models row): in-process, because no
// engine library stands on the gate box — a bound-port test could only ever
// witness the absence direction. The fixture words are the machine's own, from
// the why_ site at imagesvc.cpp:575, never an invented sentence.
FLEET_CASE(statussvc, monitor_door_states_the_absence_only_when_the_seam_speaks) {
  // Direction one, words standing: the seam's sentence rides the document
  // verbatim beside the models array it explains, and every field the document
  // already carried survives around it.
  fleet::statussvc::counts absent;
  absent.engine_absence =
      "no image engine library stands beside this server (asked for \"t/engine\")";
  const std::optional<Json> with_words = Json::parse(fleet::statussvc::monitor_json(absent));
  FLEET_CHECK(with_words.has_value());
  const Json* models = with_words->find("models");
  FLEET_CHECK(models != nullptr && models->is_array() && models->size() == 0);
  const Json* why = with_words->find("engine_absence");
  FLEET_CHECK(why != nullptr && why->is_string());
  FLEET_CHECK_EQ(why->as_string(), absent.engine_absence);
  const Json* queue = with_words->find("queue");
  const Json* summary = with_words->find("summary");
  const Json* jobs = with_words->find("jobs");
  const Json* system = with_words->find("system");
  FLEET_CHECK(queue != nullptr && summary != nullptr && jobs != nullptr && system != nullptr);
  // Direction two, nothing to say: a read with no absence words leaves the key
  // OUT — an invented sentence would overwrite the page's own honest absence
  // line (statussvc.hpp's honesty law).
  fleet::statussvc::counts standing;
  const std::optional<Json> without = Json::parse(fleet::statussvc::monitor_json(standing));
  FLEET_CHECK(without.has_value());
  FLEET_CHECK(without->find("engine_absence") == nullptr);
  // The door states no model rows yet (statussvc.hpp), so the ruling's "absent
  // when the array is not empty" direction is unreachable through this door and
  // is not pretended here; the nine-field entry set the consumer enumerates
  // (matrix §C open-models row) binds the day the models array fills.
}
