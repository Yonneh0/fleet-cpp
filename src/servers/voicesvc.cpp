// voicesvc.cpp — the voice studio's server side. One table of names (voicesvc.hpp),
// one wiring pass, and the same law the image studio lives by: the seam is
// dlopen'd, never linked; its absence is a REPORTED state, and every door that
// needs it answers in words when nothing stands. The renders this server keeps
// are files under the studio's data root, named by the job that made them, and
// the byte door serves exactly those files and nothing else.
#include "servers/voicesvc.hpp"

#include "core/honesty.hpp"
#include "core/http.hpp"
#include "core/http_server.hpp"
#include "core/ops.hpp"
#include "tts/wav.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace fleet::voicesvc {

namespace {

Json honesty_json(const fleet::Result& r) {
  std::vector<Json::Pair> m;
  m.push_back({"code", Json::make_string(fleet::to_string(r.code))});
  m.push_back({"message", Json::make_string(r.message)});
  m.push_back({"detail", Json::make_string(r.detail)});
  m.push_back({"hint", Json::make_string(r.hint)});
  return Json::make_object(std::move(m));
}

void answer_json(fleet::http::Response& res, const Json& body) {
  res.set_header("Content-Type", "application/json");
  res.set_header("Cache-Control", "no-store");
  res.body = body.dump();
}

void answer_refusal(fleet::http::Response& res, const fleet::Result& r) {
  res.set_status(fleet::ops::status_for(r.code));
  answer_json(res, honesty_json(r));
}

void method_not_allowed(fleet::http::Response& res, const std::string& allow) {
  res.set_status(405);
  res.set_header("Allow", allow);
  res.set_header("Content-Type", "application/json");
  res.body =
      Json::make_object(std::vector<Json::Pair>{{"error", Json::make_string("method not allowed")}})
          .dump();
}

bool read_body_json(const fleet::http::Request& req, Json& out, std::string& why) {
  std::string text(req.body); // lifetime rule (http_server.hpp): copy out now
  fleet::Json::ParseErr pe;
  const std::optional<Json> parsed = Json::parse(text, &pe);
  if (!parsed.has_value()) {
    why = "the body is not JSON: offset " + std::to_string(pe.offset) + ", " + pe.message;
    return false;
  }
  out = *parsed;
  return true;
}

std::string iso_at(std::int64_t epoch_seconds) {
  const std::time_t t = static_cast<std::time_t>(epoch_seconds);
  std::tm parts{};
#if defined(_WIN32)
  gmtime_s(&parts, &t);
#else
  gmtime_r(&t, &parts);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return buf;
}

// One plain name, no path: every door below takes names from a page, and a name
// that travels is a door out of the directory this server keeps.
bool plain_name(const std::string& s, std::string& why) {
  if (s.empty()) {
    why = "empty";
    return false;
  }
  if (s.find('/') != std::string::npos || s.find('\\') != std::string::npos) {
    why = "carries a path";
    return false;
  }
  if (s == "." || s == "..") {
    why = "is a directory step";
    return false;
  }
  return true;
}

int b64_digit(char c) {
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '+')
    return 62;
  if (c == '/')
    return 63;
  return -1;
}

// base64 -> bytes; garbage in, empty out: the door then refuses in words rather
// than writing a half-decoded file.
std::vector<unsigned char> b64_decode(const std::string& in) {
  std::vector<unsigned char> out;
  int acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=' || (c >= '\n' && c <= '\r') || c == ' ')
      continue;
    const int d = b64_digit(c);
    if (d < 0)
      return {};
    acc = (acc << 6) | d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

std::string read_whole(const std::filesystem::path& p, bool& ok) {
  std::ifstream in(p, std::ios::binary);
  ok = in.good();
  if (!ok)
    return {};
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::uint64_t file_bytes(const std::filesystem::path& p) {
  std::error_code ec;
  const auto sz = std::filesystem::file_size(p, ec);
  return ec ? 0 : static_cast<std::uint64_t>(sz);
}

std::time_t file_mtime(const std::filesystem::path& p) {
  std::error_code ec;
  const auto mt = std::filesystem::last_write_time(p, ec);
  if (ec)
    return 0;
  const auto sct = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
      mt - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
  return std::chrono::system_clock::to_time_t(sct);
}

std::uint64_t dir_recursive_bytes(const std::filesystem::path& p) {
  std::uint64_t total = 0;
  std::error_code ec;
  std::filesystem::recursive_directory_iterator it(p, ec);
  if (ec)
    return 0;
  for (const auto& e : it) {
    if (e.is_regular_file())
      total += file_bytes(e.path());
  }
  return total;
}

// The verb gate same as imagesvc.cpp's: the table's allow-list, comma-joined.
bool allows(const std::string& allow, const std::string& method) {
  std::size_t at = 0;
  while (at <= allow.size()) {
    const std::size_t comma = allow.find(',', at);
    const std::string one =
        allow.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
    if (one == method)
      return true;
    if (comma == std::string::npos)
      break;
    at = comma + 1;
  }
  return false;
}

} // namespace

Store::Store(Paths paths, std::string voice_lib) : paths_(std::move(paths)) {
  (void)seam_.open(voice_lib, engine_why_);
  if (!engine_why_.empty()) {
    // open() fills `why` only on failure; a standing engine leaves it empty.
  } else {
    engine_why_.clear();
  }
}

Store::~Store() {
  for (auto& [id, h] : resident_) {
    if (h != nullptr)
      seam_.destroy(h);
  }
}

std::vector<std::string> Store::dir_names(const std::filesystem::path& p, bool dirs_only) const {
  std::vector<std::string> names;
  std::error_code ec;
  std::filesystem::directory_iterator it(p, ec);
  if (ec)
    return names;
  for (const auto& e : it) {
    const std::string name = e.path().filename().string();
    if (name.empty() || name[0] == '.')
      continue;
    if (dirs_only && !std::filesystem::is_directory(e.path()))
      continue;
    if (!dirs_only && std::filesystem::is_directory(e.path()))
      continue;
    names.push_back(name);
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::vector<std::string> Store::model_ids() const { return dir_names(paths_.models, true); }

Json Store::status_doc() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<Json::Pair> m;
  m.push_back({"engine_standing", Json::make_bool(engine_standing())});
  m.push_back({"why", Json::make_string(engine_standing() ? "" : engine_why_)});
  m.push_back({"models_dir", Json::make_string(paths_.models.string())});
  m.push_back({"library_dir", Json::make_string(paths_.library.string())});
  m.push_back({"presets_dir", Json::make_string(paths_.presets.string())});
  m.push_back({"cards", Json::make_int(static_cast<std::int64_t>(model_ids().size()))});
  m.push_back({"library",
               Json::make_int(static_cast<std::int64_t>(dir_names(paths_.library, false).size()))});
  m.push_back({"presets",
               Json::make_int(static_cast<std::int64_t>(dir_names(paths_.presets, false).size()))});
  m.push_back({"resident", Json::make_int(static_cast<std::int64_t>(resident_.size()))});
  return Json::make_object(std::move(m));
}

// Recorded divergence (lead ruling 2026-12-11): this door answers a flat card list;
// the paginated alternative is a known divergence, kept as-is, no code change owed.
Json Store::model_cards_json() {
  std::lock_guard<std::mutex> lk(mu_);
  const std::vector<std::string> ids = model_ids();
  std::vector<Json> items;
  for (const std::string& id : ids) {
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(id)});
    m.push_back({"name", Json::make_string(id)});
    m.push_back({"loaded", Json::make_bool(resident_.count(id) != 0)});
    items.push_back(Json::make_object(std::move(m)));
  }
  std::vector<Json::Pair> top;
  top.push_back({"items", Json::make_array(std::move(items))});
  top.push_back({"total", Json::make_int(static_cast<std::int64_t>(ids.size()))});
  return Json::make_object(std::move(top));
}

Json Store::model_stats_json() {
  std::lock_guard<std::mutex> lk(mu_);
  const std::vector<std::string> ids = model_ids();
  std::vector<Json> items;
  std::int64_t total = 0;
  for (const std::string& id : ids) {
    const std::filesystem::path dir = paths_.models / id;
    std::int64_t files = 0;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(dir, ec);
    if (!ec) {
      for (const auto& e : it) {
        if (e.is_regular_file())
          ++files;
      }
    }
    const std::uint64_t bytes = dir_recursive_bytes(dir);
    total += static_cast<std::int64_t>(bytes);
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(id)});
    m.push_back({"files", Json::make_int(files)});
    m.push_back({"bytes", Json::make_uint(bytes)});
    m.push_back({"resident", Json::make_bool(resident_.count(id) != 0)});
    items.push_back(Json::make_object(std::move(m)));
  }
  std::vector<Json::Pair> top;
  top.push_back({"items", Json::make_array(std::move(items))});
  top.push_back({"total_bytes", Json::make_int(total)});
  return Json::make_object(std::move(top));
}

Json Store::library_json() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<Json> items;
  for (const std::string& name : dir_names(paths_.library, false)) {
    const std::filesystem::path p = paths_.library / name;
    std::vector<Json::Pair> m;
    m.push_back({"id", Json::make_string(name)});
    m.push_back({"name", Json::make_string(name)});
    m.push_back({"wav", Json::make_string("/voice/audio/" + name)});
    m.push_back({"bytes", Json::make_uint(file_bytes(p))});
    m.push_back({"created", Json::make_string(iso_at(static_cast<std::int64_t>(file_mtime(p))))});
    items.push_back(Json::make_object(std::move(m)));
  }
  // The count is taken BEFORE the move below: a vector left from a move has no
  // size, and a document that lists one render and totals zero lies twice.
  const std::int64_t total = static_cast<std::int64_t>(items.size());
  std::vector<Json::Pair> top;
  top.push_back({"items", Json::make_array(std::move(items))});
  top.push_back({"total", Json::make_int(total)});
  return Json::make_object(std::move(top));
}

Json Store::voices_json() {
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<Json> items;
  for (const std::string& name : dir_names(paths_.presets, false)) {
    const std::filesystem::path p = paths_.presets / name;
    std::vector<Json::Pair> m;
    m.push_back({"name", Json::make_string(name)});
    m.push_back({"bytes", Json::make_uint(file_bytes(p))});
    m.push_back({"created", Json::make_string(iso_at(static_cast<std::int64_t>(file_mtime(p))))});
    items.push_back(Json::make_object(std::move(m)));
  }
  const std::int64_t total = static_cast<std::int64_t>(items.size());
  std::vector<Json::Pair> top;
  top.push_back({"items", Json::make_array(std::move(items))});
  top.push_back({"total", Json::make_int(total)});
  return Json::make_object(std::move(top));
}

std::optional<Json> Store::voice_named(const std::string& name) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!plain_name(name, why))
    return std::nullopt;
  const std::filesystem::path p = paths_.presets / name;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(p, ec))
    return std::nullopt;
  std::vector<Json::Pair> m;
  m.push_back({"name", Json::make_string(name)});
  m.push_back({"bytes", Json::make_uint(file_bytes(p))});
  m.push_back({"created", Json::make_string(iso_at(static_cast<std::int64_t>(file_mtime(p))))});
  return Json::make_object(std::move(m));
}

std::optional<Json> Store::job_doc(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  for (const Job& j : jobs_) {
    if (j.id != id)
      continue;
    std::vector<Json::Pair> m;
    m.push_back({"job_id", Json::make_string(j.id)});
    m.push_back({"id", Json::make_string(j.id)});
    m.push_back({"state", Json::make_string(j.state)});
    m.push_back({"text", Json::make_string(j.text)});
    m.push_back({"voice", Json::make_string(j.voice)});
    m.push_back({"model", Json::make_string(j.model)});
    m.push_back({"output", Json::make_string(j.output)});
    m.push_back({"wav", Json::make_string(j.output.empty() ? "" : "/voice/audio/" + j.output)});
    m.push_back({"error", Json::make_string(j.error)});
    return Json::make_object(std::move(m));
  }
  return std::nullopt;
}

fleet::Result Store::model_load(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!plain_name(id, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the model name \"" + id + "\" is " + why,
                               "a model is one plain directory under the models directory");
  }
  if (!engine_standing()) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "no voice engine stands beside this server: " + engine_why_,
        "name a voice library in the [studio] table, or build libfleet-tts beside this build");
  }
  bool known = false;
  for (const std::string& m : model_ids()) {
    if (m == id)
      known = true;
  }
  if (!known) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no model is named \"" + id + "\"",
                               "read /voice/api/model-cards for the directories that stand");
  }
  if (resident_.count(id) != 0)
    return fleet::Result::success();
  Qwen3Tts* h = seam_.create((paths_.models / id).string().c_str(), 4);
  if (h == nullptr) {
    return fleet::Result::fail(fleet::Code::Internal, "the engine refused to load \"" + id + "\"",
                               "the directory must hold the two GGUF files the engine names");
  }
  resident_[id] = h;
  return fleet::Result::success();
}

fleet::Result Store::model_unload(const std::string& id) {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = resident_.find(id);
  if (it == resident_.end()) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "no model named \"" + id + "\" stands resident",
                               "the residency table holds only models this boot loaded");
  }
  if (it->second != nullptr)
    seam_.destroy(it->second);
  resident_.erase(it);
  return fleet::Result::success();
}

fleet::Result Store::library_delete(const std::string& name) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!plain_name(name, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the name \"" + name + "\" is " + why,
                               "a render is one plain file under the library directory");
  }
  std::error_code ec;
  const std::filesystem::path p = paths_.library / name;
  if (!std::filesystem::is_regular_file(p, ec)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no render is named \"" + name + "\"",
                               "read /voice/api/library for the names this machine keeps");
  }
  std::filesystem::remove(p, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal, "removing \"" + name + "\": " + ec.message(),
                               "the render stays until the filesystem lets go of it");
  }
  return fleet::Result::success();
}

fleet::Result Store::voice_save(const Json& body) {
  if (!body.is_object()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the save body is not an object",
                               "send {\"name\": ..., \"data\": base64 wav bytes}");
  }
  const Json* name = body.find("name");
  if (name == nullptr || !name->is_string() || name->as_string().empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the save names no voice",
                               "send {\"name\": ..., \"data\": base64 wav bytes}");
  }
  std::string why;
  if (!plain_name(name->as_string(), why)) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the voice name \"" + name->as_string() + "\" is " + why,
                               "a voice is one plain file under the presets directory");
  }
  // The save door writes what the speak door can resolve: resolve_voice_reference
  // answers <stem>.wav and <stem>.txt under the presets directory, so a name
  // carrying no .wav saves a voice that lists and reads back yet can never
  // speak. Refuse it in words rather than write the lie (dev-x1-voicesave-1).
  const std::string given = name->as_string();
  const std::string wav_suffix = ".wav";
  if (given.size() <= wav_suffix.size() ||
      given.compare(given.size() - wav_suffix.size(), wav_suffix.size(), wav_suffix) != 0) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the voice name \"" + given +
                                   "\" carries no .wav: saved this way the voice can never speak",
                               "the speak door resolves a voice through <stem>.wav under the "
                               "presets directory; save the name with its .wav ending, e.g. \"" +
                                   given + ".wav\"");
  }
  const Json* data = body.find("data");
  if (data == nullptr)
    data = body.find("audio");
  if (data == nullptr)
    data = body.find("wav");
  if (data == nullptr || !data->is_string() || data->as_string().empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the save carries no audio",
                               "send the wav as base64 in \"data\"");
  }
  const std::vector<unsigned char> bytes = b64_decode(data->as_string());
  if (bytes.empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the audio is not base64",
                               "send the wav bytes base64-encoded in \"data\"");
  }
  std::lock_guard<std::mutex> lk(mu_);
  std::error_code ec;
  std::filesystem::create_directories(paths_.presets, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "making the directory for \"" + paths_.presets.string() +
                                   "\": " + ec.message(),
                               "the voice stays unwritten until the directory can be made");
  }
  std::ofstream out(paths_.presets / name->as_string(), std::ios::binary | std::ios::trunc);
  if (!out) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "opening the voice file under \"" + paths_.presets.string() + "\"",
                               "the voice stays unwritten until the file can be opened");
  }
  out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
  return fleet::Result::success();
}

fleet::Result Store::voice_rename(const std::string& from, const std::string& to) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!plain_name(from, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the voice \"" + from + "\" is " + why,
                               "a voice is one plain file under the presets directory");
  }
  if (!plain_name(to, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the new name \"" + to + "\" is " + why,
                               "a voice is one plain file under the presets directory");
  }
  // The same resolvability law the save door carries (dev-x1-voicesave-1):
  // resolve_voice_reference answers <stem>.wav under the presets directory, so
  // a voice renamed to a name carrying no .wav lists and reads back yet can
  // never speak. Refuse it in words rather than orphan it.
  const std::string wav_suffix = ".wav";
  if (to.size() <= wav_suffix.size() ||
      to.compare(to.size() - wav_suffix.size(), wav_suffix.size(), wav_suffix) != 0) {
    return fleet::Result::fail(fleet::Code::BadArgs,
                               "the new name \"" + to +
                                   "\" carries no .wav: renamed this way the voice can never "
                                   "speak",
                               "the speak door resolves a voice through <stem>.wav under the "
                               "presets directory; rename the voice to a name with its .wav "
                               "ending, e.g. \"" +
                                   to + ".wav\"");
  }
  std::error_code ec;
  const std::filesystem::path src = paths_.presets / from;
  if (!std::filesystem::is_regular_file(src, ec)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no voice is named \"" + from + "\"",
                               "read /voice/api/voices for the names this machine keeps");
  }
  std::filesystem::rename(src, paths_.presets / to, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal, "renaming \"" + from + "\": " + ec.message(),
                               "the voice keeps its old name until the move lands");
  }
  return fleet::Result::success();
}

fleet::Result Store::voice_delete(const std::string& name) {
  std::lock_guard<std::mutex> lk(mu_);
  std::string why;
  if (!plain_name(name, why)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the voice \"" + name + "\" is " + why,
                               "a voice is one plain file under the presets directory");
  }
  std::error_code ec;
  const std::filesystem::path p = paths_.presets / name;
  if (!std::filesystem::is_regular_file(p, ec)) {
    return fleet::Result::fail(fleet::Code::BadArgs, "no voice is named \"" + name + "\"",
                               "read /voice/api/voices for the names this machine keeps");
  }
  std::filesystem::remove(p, ec);
  if (ec) {
    return fleet::Result::fail(fleet::Code::Internal, "removing \"" + name + "\": " + ec.message(),
                               "the voice stays until the filesystem lets go of it");
  }
  return fleet::Result::success();
}

// The speak door's parameter law, in one place (the header declares it; the
// suite pins it with a fake seam, and speak() runs this same code). The door
// sets seven of the eight fields; ref_code_path is the engine's escape hatch
// — a door that took a path from the wire would hand the engine a file the
// page chose — so it is answered here, in words, like everything else this
// tree refuses. Ranges: temperature [0,1] (0 = greedy, the header's own
// words), top_p (0,1], top_k >= 0 (0 = disabled), n_threads >= 1,
// max_audio_tokens >= 1, repetition_penalty > 0 (the door's law; the header
// is silent), language_id any integer the C type holds (the engine's
// language table is the engine's).
Qwen3TtsParams speak_params_from(const fleet::tts::Seam& seam, const Json& body, std::string& why) {
  Qwen3TtsParams p{};
  // The frozen set comes from the seam, never from here — but a seam that
  // does not stand has no frozen set to load (seam.hpp:23, :83-87): the
  // params stay zero-filled, the law below still answers in words for what
  // the wire sent, and speak()'s engine-stood guard answers the absence.
  // Absence is a reported state, not a failure, so a null defaults is never
  // called through.
  if (seam.defaults != nullptr)
    seam.defaults(&p);
  // The seven settable fields, in three states: 0 = omitted (the frozen
  // default stands), 1 = set on the wire, -1 = illegal JSON kind (why carries
  // the words). An omission is never range-checked: there is no number on the
  // wire to bind, and "omitted means default" is the law the page reads.
  const auto field = [&body, &why](const char* key, double& out) -> int {
    const Json* f = body.find(key);
    if (f == nullptr)
      return 0; // omitted: the default stands
    if (!f->is_number()) {
      why = std::string("the speak body's ") + key + " is not a number";
      return -1;
    }
    out = f->as_double();
    return 1;
  };
  double d = 0.0;
  {
    const int s = field("max_audio_tokens", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d < 1.0) {
        why = "max_audio_tokens must be at least 1";
        return p;
      }
      p.max_audio_tokens = static_cast<int32_t>(d);
    }
  }
  {
    const int s = field("temperature", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d < 0.0 || d > 1.0) {
        why = "temperature must be within [0, 1] (0 = greedy)";
        return p;
      }
      p.temperature = static_cast<float>(d);
    }
  }
  {
    const int s = field("top_p", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d <= 0.0 || d > 1.0) {
        why = "top_p must be within (0, 1]";
        return p;
      }
      p.top_p = static_cast<float>(d);
    }
  }
  {
    const int s = field("top_k", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d < 0.0) {
        why = "top_k must not be negative (0 disables it)";
        return p;
      }
      p.top_k = static_cast<int32_t>(d);
    }
  }
  {
    const int s = field("n_threads", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d < 1.0) {
        why = "n_threads must be at least 1";
        return p;
      }
      p.n_threads = static_cast<int32_t>(d);
    }
  }
  {
    const int s = field("repetition_penalty", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d <= 0.0) {
        why = "repetition_penalty must be above 0";
        return p;
      }
      p.repetition_penalty = static_cast<float>(d);
    }
  }
  {
    const int s = field("language_id", d);
    if (s < 0)
      return p;
    if (s > 0) {
      if (d < -2147483648.0 || d > 2147483647.0) {
        why = "language_id is outside the range an int holds";
        return p;
      }
      p.language_id = static_cast<int32_t>(d);
    }
  }
  if (body.find("ref_code_path") != nullptr) {
    why = "ref_code_path is the engine's escape hatch, not a door's: the speak "
          "body speaks with text and voice";
    return p;
  }
  return p;
}

VoiceReference resolve_voice_reference(const std::filesystem::path& presets,
                                       const std::string& voice) {
  VoiceReference out;
  // The stem: a name may carry the .wav it stands under, or drop it; both
  // resolve to the same pair, so a page need not know which it holds.
  std::string stem = voice;
  const std::string suffix = ".wav";
  if (stem.size() > suffix.size() &&
      stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0)
    stem.erase(stem.size() - suffix.size());
  const std::filesystem::path audio = presets / (stem + ".wav");
  const std::filesystem::path transcript = presets / (stem + ".txt");
  std::error_code ec;
  const bool has_audio = std::filesystem::is_regular_file(audio, ec);
  ec.clear();
  const bool has_text = std::filesystem::is_regular_file(transcript, ec);
  if (has_audio && has_text) {
    std::ifstream in(transcript);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Whitespace-only is empty for the law's purposes: in-context cloning
    // needs words to hear.
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
      out.why = "the voice \"" + voice +
                "\" stands as an empty transcript: in-context cloning needs words to hear";
      return out;
    }
    out.ok = true;
    out.in_context = true;
    out.audio = audio;
    out.transcript = transcript;
    out.transcript_text = text;
    return out;
  }
  if (has_audio) {
    out.ok = true;
    out.audio = audio;
    return out;
  }
  if (has_text) {
    out.why = "the voice \"" + voice +
              "\" stands as a transcript without its audio: a transcript alone clones nothing";
    return out;
  }
  out.why = "no voice is named \"" + voice + "\"";
  return out;
}

Qwen3TtsAudio* speak_with_reference(const fleet::tts::Seam& seam, Qwen3Tts* h, const char* text,
                                    const std::filesystem::path& audio, const std::string& ref_text,
                                    const Qwen3TtsParams& p, std::string& why) {
  if (seam.synthesize_in_context == nullptr) {
    why = "no in-context cloning stands in this library: the engine behind the door never "
          "opened the symbol";
    return nullptr;
  }
  return seam.synthesize_in_context(h, text, audio.string().c_str(), ref_text.c_str(), &p);
}

Qwen3TtsAudio* speak_with_voice_file(const fleet::tts::Seam& seam, Qwen3Tts* h, const char* text,
                                     const std::filesystem::path& audio, const Qwen3TtsParams& p,
                                     std::string& why) {
  if (seam.synthesize_with_voice_file == nullptr) {
    why = "no voice-file synthesis stands in this library: the engine behind the door never "
          "opened the symbol";
    return nullptr;
  }
  return seam.synthesize_with_voice_file(h, text, audio.string().c_str(), &p);
}

fleet::Result Store::speak(const Json& body, std::string& job_id, std::string& wav_name) {
  if (!body.is_object()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the speak body is not an object",
                               "send {\"text\": ..., \"voice\": ..., \"model\": ...}");
  }
  const Json* text = body.find("text");
  if (text == nullptr || !text->is_string() || text->as_string().empty()) {
    return fleet::Result::fail(fleet::Code::BadArgs, "the speak body carries no text",
                               "send {\"text\": \"...\"}; an empty sentence speaks nothing");
  }
  std::string voice;
  const Json* v = body.find("voice");
  if (v != nullptr && v->is_string())
    voice = v->as_string();
  std::string model;
  const Json* m = body.find("model");
  if (m != nullptr && m->is_string())
    model = m->as_string();

  // The parameter law runs before the machine is consulted: a malformed ask
  // is malformed whatever stands beside the server, and the door's jobs are
  // answered in words either way.
  std::string pwhy;
  const Qwen3TtsParams p = speak_params_from(seam_, body, pwhy);
  if (!pwhy.empty())
    return fleet::Result::fail(
        fleet::Code::BadArgs, pwhy,
        "the sendable fields are max_audio_tokens, temperature, top_p, top_k, n_threads, "
        "repetition_penalty and language_id; ref_code_path stays the engine's");

  std::lock_guard<std::mutex> lk(mu_);
  if (!engine_standing()) {
    return fleet::Result::fail(
        fleet::Code::CapabilityUnavailable,
        "no voice engine stands beside this server: " + engine_why_,
        "build libfleet-tts.so and name it in the [studio] table, or read the library "
        "for the renders that stand");
  }
  // The model directory: named, else the only one standing, else the models
  // directory itself when it holds the two GGUF files directly.
  const std::vector<std::string> ids = model_ids();
  std::filesystem::path dir;
  if (!model.empty()) {
    bool known = false;
    for (const std::string& id : ids) {
      if (id == model)
        known = true;
    }
    // The absence law: a named model that does not stand is the machine's
    // absence, not a malformed ask - answer the 403 class, naming the model.
    if (!known) {
      return fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                                 "no model is named \"" + model + "\"",
                                 "read /voice/api/model-cards for the directories that stand");
    }
    dir = paths_.models / model;
  } else if (ids.size() == 1) {
    dir = paths_.models / ids[0];
    model = ids[0];
  } else if (ids.empty()) {
    dir = paths_.models;
  } else {
    return fleet::Result::fail(
        fleet::Code::BadArgs,
        "several models stand and none is named: " + std::to_string(ids.size()),
        "name one in the ask, or /voice/api/models/<id>/load the one to speak with");
  }

  Qwen3Tts* h = nullptr;
  const bool resident = !model.empty() && resident_.count(model) != 0;
  if (resident) {
    h = resident_[model];
  } else {
    h = seam_.create(dir.string().c_str(), 4);
    if (h == nullptr) {
      // Nothing stood to open: an absence to name, not an engine refusal; a
      // directory that does stand and is refused stays the engine's answer.
      if (ids.empty()) {
        return fleet::Result::fail(
            fleet::Code::CapabilityUnavailable,
            "no model stands beside this server: the models tree holds nothing to open",
            "install a model directory, or read /voice/api/model-cards for what stands");
      }
      return fleet::Result::fail(fleet::Code::Internal,
                                 "the engine refused to open \"" + dir.string() + "\"",
                                 "the directory must hold the GGUF files the engine names");
    }
  }

  Qwen3TtsAudio* a = nullptr;
  std::string model_key = model.empty() ? "(models dir)" : model;
  if (!voice.empty()) {
    // The reference law: every shape of a voice name is answered in words or
    // by a resolved path, and each dispatch answers the absence of its own
    // symbol in words rather than calling through a null pointer.
    const VoiceReference ref = resolve_voice_reference(paths_.presets, voice);
    if (!ref.ok) {
      if (!resident)
        seam_.destroy(h);
      return fleet::Result::fail(fleet::Code::BadArgs, ref.why,
                                 "read /voice/api/voices for the names this machine keeps");
    }
    std::string dwhy;
    if (ref.in_context) {
      a = speak_with_reference(seam_, h, text->as_string().c_str(), ref.audio, ref.transcript_text,
                               p, dwhy);
    } else {
      a = speak_with_voice_file(seam_, h, text->as_string().c_str(), ref.audio, p, dwhy);
    }
    if (!dwhy.empty()) {
      if (!resident)
        seam_.destroy(h);
      return fleet::Result::fail(fleet::Code::CapabilityUnavailable, dwhy,
                                 "name a voice this library can answer, or read the library for "
                                 "the renders that stand");
    }
  } else {
    a = seam_.synthesize(h, text->as_string().c_str(), &p);
  }
  if (a == nullptr) {
    if (!resident)
      seam_.destroy(h);
    return fleet::Result::fail(fleet::Code::Internal,
                               "the engine refused the sentence: " + std::string(model_key) +
                                   " produced no audio",
                               "try a plainer sentence, or a model whose GGUF files stand whole");
  }
  const std::vector<float> samples(a->samples, a->samples + a->n_samples);
  const std::vector<unsigned char> wav =
      fleet::tts::wav_bytes(samples.data(), static_cast<std::size_t>(a->n_samples), a->sample_rate);
  seam_.free_audio(a);
  if (!resident)
    seam_.destroy(h);

  std::error_code ec;
  std::filesystem::create_directories(paths_.library, ec);
  const std::string id = "v" + std::to_string(next_seq_++);
  const std::string out_name = id + ".wav";
  std::ofstream out(paths_.library / out_name, std::ios::binary | std::ios::trunc);
  if (!out) {
    return fleet::Result::fail(fleet::Code::Internal,
                               "opening the render file under \"" + paths_.library.string() + "\"",
                               "the sentence spoke but nothing was kept");
  }
  out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
  // Recorded divergence (lead ruling 2026-12-11): speak answers synchronously -
  // 200 with state "done" - where the ols-era api-server was asynchronous, 202
  // {job_id}. The shape went unrecorded; the ruling keeps it: consumers depend
  // on the synchronous state, conversion is out of scope. Decided, not unnoticed.
  Job j;
  j.id = id;
  j.state = "done";
  j.output = out_name;
  j.text = text->as_string();
  j.voice = voice;
  j.model = model_key;
  jobs_.push_back(j);
  job_id = id;
  wav_name = out_name;
  return fleet::Result::success();
}

bool Store::audio_bytes(const std::string& name, std::string& out, std::string& why) {
  std::string plain;
  if (!plain_name(name, plain)) {
    why = "the name \"" + name + "\" is " + plain;
    return false;
  }
  std::error_code ec;
  const std::filesystem::path p = paths_.library / name;
  if (!std::filesystem::is_regular_file(p, ec)) {
    why = "no render is named \"" + name + "\"";
    return false;
  }
  bool ok = false;
  out = read_whole(p, ok);
  if (!ok) {
    why = "the render \"" + name + "\" could not be read";
    return false;
  }
  return true;
}

const std::vector<DoorSpec>& doors() {
  static const std::vector<DoorSpec> table = {
      {"/voice/api/status", "GET"},         {"/voice/api/model-cards", "GET"},
      {"/voice/api/model-stats", "GET"},    {"/voice/api/library", "GET"},
      {"/voice/api/voices", "GET"},         {"/voice/api/library/delete", "POST"},
      {"/voice/api/voices/save", "POST"},   {"/voice/api/voices/rename", "POST"},
      {"/voice/api/voices/delete", "POST"}, {"/voice/api/speak", "POST"},
      {"/voice/api/listen", "POST"},
  };
  return table;
}

namespace {

void serve_get(Store& store, const std::string& path, const fleet::http::Request& req,
               fleet::http::Response& res) {
  (void)req;
  if (path == "/voice/api/status") {
    answer_json(res, store.status_doc());
    return;
  }
  if (path == "/voice/api/model-cards") {
    answer_json(res, store.model_cards_json());
    return;
  }
  if (path == "/voice/api/model-stats") {
    answer_json(res, store.model_stats_json());
    return;
  }
  if (path == "/voice/api/library") {
    answer_json(res, store.library_json());
    return;
  }
  if (path == "/voice/api/voices") {
    answer_json(res, store.voices_json());
    return;
  }
  answer_refusal(res, fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                          "the door table and the wiring disagree"));
}

void serve_post(Store& store, const std::string& path, const fleet::http::Request& req,
                fleet::http::Response& res) {
  Json body;
  std::string why;
  if (!read_body_json(req, body, why)) {
    answer_refusal(res, fleet::Result::fail(fleet::Code::BadArgs, why,
                                            "post JSON: an object with the fields the door names"));
    return;
  }
  fleet::Result r;
  if (path == "/voice/api/library/delete") {
    const Json* name = body.find("name");
    if (name == nullptr)
      name = body.find("id");
    if (name == nullptr)
      name = body.find("file");
    r = name != nullptr && name->is_string()
            ? store.library_delete(name->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the delete body names no render",
                                  "send {\"name\": \"...\"}");
  } else if (path == "/voice/api/voices/save") {
    r = store.voice_save(body);
  } else if (path == "/voice/api/voices/rename") {
    const Json* from = body.find("from");
    const Json* to = body.find("to");
    r = from != nullptr && to != nullptr && from->is_string() && to->is_string()
            ? store.voice_rename(from->as_string(), to->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the rename body names no voices",
                                  "send {\"from\": \"...\", \"to\": \"...\"}");
  } else if (path == "/voice/api/voices/delete") {
    const Json* name = body.find("name");
    r = name != nullptr && name->is_string()
            ? store.voice_delete(name->as_string())
            : fleet::Result::fail(fleet::Code::BadArgs, "the delete body names no voice",
                                  "send {\"name\": \"...\"}");
  } else if (path == "/voice/api/speak") {
    std::string job_id;
    std::string wav_name;
    r = store.speak(body, job_id, wav_name);
    if (r.ok()) {
      std::vector<Json::Pair> m;
      m.push_back({"job_id", Json::make_string(job_id)});
      m.push_back({"state", Json::make_string("done")});
      m.push_back({"wav", Json::make_string("/voice/audio/" + wav_name)});
      answer_json(res, Json::make_object(std::move(m)));
      return;
    }
  } else if (path == "/voice/api/listen") {
    answer_refusal(res,
                   fleet::Result::fail(fleet::Code::CapabilityUnavailable,
                                       "this board carries no speaker you can listen through; the "
                                       "render stands in the library",
                                       "ask /voice/api/speak for the wav, then read it from /voice/"
                                       "audio/<name> or the library row"));
    return;
  } else {
    answer_refusal(res, fleet::Result::fail(fleet::Code::Internal, "unwired door",
                                            "the door table and the wiring disagree"));
    return;
  }
  if (r.ok()) {
    answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
    return;
  }
  answer_refusal(res, r);
}

// The <segment>-shaped doors under the page's names: models/<id>/load|unload,
// voices/<name>, jobs/<id>, and the wav bytes themselves. Prefixes because the
// exact table answers same-path only (http_server.hpp:63-64).
void register_page_names(fleet::httpsrv::Server& srv, Store& store) {
  srv.route_prefix("/voice/api/models/", [&store](const fleet::http::Request& req,
                                                  fleet::http::Response& res) {
    const std::string rest = req.path.substr(std::string("/voice/api/models/").size());
    const std::size_t slash = rest.find('/');
    const std::string id = slash == std::string::npos ? rest : rest.substr(0, slash);
    const std::string action = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
    if (id.empty()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "the models door names no model",
                                         "the page asks /voice/api/models/<id>/load"));
      return;
    }
    if (req.method != "POST") {
      method_not_allowed(res, "POST");
      return;
    }
    if (action == "load") {
      const fleet::Result r = store.model_load(id);
      if (!r.ok()) {
        answer_refusal(res, r);
        return;
      }
      answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
      return;
    }
    if (action == "unload") {
      const fleet::Result r = store.model_unload(id);
      if (!r.ok()) {
        answer_refusal(res, r);
        return;
      }
      answer_json(res, Json::make_object(std::vector<Json::Pair>{{"ok", Json::make_bool(true)}}));
      return;
    }
    answer_refusal(
        res, fleet::Result::fail(fleet::Code::BadArgs, "the model door knows only load and unload",
                                 "the page asks /voice/api/models/<id>/load or /unload"));
  });
  srv.route_prefix("/voice/api/voices/", [&store](const fleet::http::Request& req,
                                                  fleet::http::Response& res) {
    const std::string name = req.path.substr(std::string("/voice/api/voices/").size());
    if (name.empty()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "the voices door names no voice",
                                         "the page asks /voice/api/voices/<name>"));
      return;
    }
    if (req.method != "GET") {
      method_not_allowed(res, "GET");
      return;
    }
    const std::optional<Json> doc = store.voice_named(name);
    if (!doc.has_value()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "no voice is named \"" + name + "\"",
                                         "read /voice/api/voices for the names this "
                                         "machine keeps"));
      return;
    }
    answer_json(res, *doc);
  });
  srv.route_prefix("/voice/api/jobs/", [&store](const fleet::http::Request& req,
                                                fleet::http::Response& res) {
    const std::string id = req.path.substr(std::string("/voice/api/jobs/").size());
    if (id.empty()) {
      answer_refusal(res, fleet::Result::fail(fleet::Code::BadArgs, "the jobs door names no job",
                                              "the page asks /voice/api/jobs/<id>"));
      return;
    }
    if (req.method != "GET") {
      method_not_allowed(res, "GET");
      return;
    }
    const std::optional<Json> doc = store.job_doc(id);
    if (!doc.has_value()) {
      answer_refusal(res,
                     fleet::Result::fail(fleet::Code::BadArgs, "no job is named \"" + id + "\"",
                                         "speak first: /voice/api/speak carries the text"));
      return;
    }
    answer_json(res, *doc);
  });
  srv.route_prefix(
      "/voice/audio/", [&store](const fleet::http::Request& req, fleet::http::Response& res) {
        const std::string name = req.path.substr(std::string("/voice/audio/").size());
        if (req.method != "GET") {
          method_not_allowed(res, "GET");
          return;
        }
        std::string out;
        std::string why;
        if (!store.audio_bytes(name, out, why)) {
          answer_refusal(res, fleet::Result::fail(fleet::Code::BadArgs, why,
                                                  "read /voice/api/library for the names the "
                                                  "machine keeps"));
          return;
        }
        res.set_header("Content-Type", "audio/wav");
        res.set_header("Cache-Control", "no-store");
        res.body = std::move(out);
      });
}

} // namespace

void register_doors(fleet::httpsrv::Server& srv, Store& store) {
  std::vector<std::string> seen;
  for (const DoorSpec& d : doors()) {
    if (std::find(seen.begin(), seen.end(), d.path) != seen.end())
      continue;
    seen.push_back(d.path);
    const std::string path = d.path;
    std::string allow;
    for (const DoorSpec& e : doors()) {
      if (e.path != path)
        continue;
      if (!allow.empty())
        allow += ", ";
      allow += e.method;
    }
    srv.route(path,
              [&store, path, allow](const fleet::http::Request& req, fleet::http::Response& res) {
                if (!allows(allow, req.method)) {
                  method_not_allowed(res, allow);
                  return;
                }
                if (req.method == "GET")
                  serve_get(store, path, req, res);
                else
                  serve_post(store, path, req, res);
              });
  }
  register_page_names(srv, store);
}

} // namespace fleet::voicesvc