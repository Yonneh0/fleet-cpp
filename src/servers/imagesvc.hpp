// imagesvc.hpp — the image studio's server side (P16-E).
//
// WHAT THIS IS. The image studio's server side: the model-card table, the
// residency law, and the engine seam, all behind the fleet's one token gate and
// one static root. The design is deliberate about what it keeps and what it
// refuses. The model-card semantics and the residency law are this server's own
// contract; the heavy stable-diffusion world — `sd_ctx_t`, CUDA/NVML gates,
// safetensors, pre-converted quants — is not part of it. Each refusal below is a
// decision, not an oversight.
//
// WHAT WAS REFUSED, AND WHY (each one is a decision, not an oversight):
//   * `#include <stable-diffusion.h>` and every `sd_ctx_t` / `new_sd_ctx` /
//     `generate_image` call. Operator law (PLAN V28): "absolutely no
//     stable-diffusion: only implement the ggml-capable image models".
//   * CUDA, NVML, the Turing-only gates, safetensors and SDXL-era loading. The
//     engine speaks ggml's Vulkan backend to AMD (NUC) and NVIDIA (X1) alike.
//   * Pre-converted quant files on disk. The form is chosen AT LOAD, per card —
//     see engine_api.h's dynamic-quant table. This also removes the
//     download-then-requantise road entirely.
//   * Path-parameter doors. `fleet::httpsrv::Server::route` is EXACT-PATH ONLY
//     (core/http_server.hpp:63-65: "Exact-path dispatch (case-sensitive, path
//     without query)"), so `/api/models/<id>/load` cannot exist here. Every door
//     below is a literal path and the variable part travels in the query string
//     or the JSON body. That is not a cosmetic change: it makes the auth gate's
//     prefix rule (`auth.cpp` `needs_token`) able to see the whole surface, which
//     is precisely what `/git/…` was about to fall through (V31d).
//   * Server-sent events. `fleet::http::Response` exposes no streaming primitive
//     (core/http.hpp:51-63: set_header / set_status / set_reason / is_poisoned —
//     a buffered response, dumped once). So a job's progress is POLLED, with the
//     same seq-and-dedupe discipline the board's event table already uses
//     (web/app.js addEvents), instead of a held-open connection.
//
// ERROR MODEL: no exception is expected to escape a handler. Every operation
// returns `fleet::Result` (core/honesty.hpp) or fills an out-param plus a Code;
// the server catches anything that escapes anyway and answers 500, which is a
// bug report, not a behaviour.

#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/honesty.hpp"
#include "core/http_server.hpp"
#include "core/json.hpp"
// The widened Engine (below) takes iea_device/iea_quant/iea_kind/iea_progress_fn
// at the boundary, so the ABI header is part of THIS header's contract. Its absence
// made gcc 15.3 stop at imagesvc.hpp:197/202/213/217 (first NUC build, 2026-12-04).
#include "engine/engine_api.h"

namespace fleet::imgsvc {

// ---------------------------------------------------------------------------
// The doors. Registered by register_doors() on the SAME server that answers
// /api/board, so one port, one token gate, one static root — there is no
// separate image port to carry.
//
//   GET  /api/image/models      the card table: every model the machine knows,
//                               with what it holds right now and which one is in use
//   POST /api/image/model/select   {"id": "..."}   marks a card in use. Reads NO
//                               weights, starts NO download, asks for NO memory —
//                               the law kept because it is the one
//                               that keeps a click cheap.
//   POST /api/image/model/load     {"id":"...","quant":"..."}   quant NULL/absent
//                               = "as shipped"; any other value must be one that
//                               model's dynamic table reported as supported.
//   POST /api/image/model/unload   {"id":"..."}   returns the memory, files stay.
//   POST /api/image/generate       the run: prompt, negative, kind, size, steps,
//                               guidance, seed, optional reference id.
//   GET  /api/image/jobs          the queue, newest first, with each job's stage
//                               and percent — this is what the page polls.
//   POST /api/image/job/cancel     {"id":"..."}   cooperative, at a step boundary.
//   GET  /api/image/gallery       kept renders, newest first, paged.
//   POST /api/image/gallery/delete {"ids":[...]}  removes records AND files.
//   GET  /api/image/refs          uploaded reference images.
//   POST /api/image/ref/delete     {"id":"..."}
//   GET  /api/image/prefs         the machine-local choices (in-use card, plus window_max).
//   POST /api/image/prefs         persists in_use — the one real choice, so the page comes back.
//     window_max is an engine fact, not a preference: this server holds one model at a time, so
//     it is always present and always 0, and a POST that names it is refused in words (the
//     refusal in set_prefs; the truth is /api/image/residency). If multi-residency ever lands,
//     window_max becomes a preference DELIBERATELY — answered from residency's effective cap,
//     not a stored wish. Do NOT "fix" prefs_json into echoing a stored window: that re-opens the
//     pretend door this wording exists to keep shut.
//   GET  /api/image/file?kind=outputs|refs|weights&name=...
//                               the bytes, with the traversal law below.
//
//   The ref UPLOAD hand stands, as a base64 body on POST /api/refs (the page's
//   own name for keep): {"name", "image_b64", "format"} keeps the bytes the
//   page's browser import carries under a plain name in the refs room
//   (Store::ref_add_bytes); {"source"} still promotes a kept render, and the
//   source hand answers first when a body names both. The fleet HTTP layer
//   parses buffered requests and has no multipart decoder, so the bytes travel
//   base64-encoded within the transport's body cap; the decoder stands in
//   imagesvc.cpp under the voicesvc precedent. Both hands answer the refs
//   document {items: [...]}, the shape the page's two keep-readers take. The
//   pick-a-file-that-is-already-here alternative the old wording weighed stays
//   unlanded: nothing on this tree serves it, and the page's import hands the
//   server bytes, not a path.
//
// The `/api/image/` prefix is inside the token gate by construction
// (`needs_token` answers true for any `/api/` prefix), so no door here can be
// reached without the fleet token. Adding a door means adding it to this comment,
// to register_doors(), and to the door test — all three, or the door is not done.
struct DoorSpec {
  const char* path;
  const char* method;
  const char* purpose; // what the door answers in one line; no code reads it (measured)
};
const std::vector<DoorSpec>& doors();

// ---------------------------------------------------------------------------
// One model card. Field names here are the field names of the JSON the doors
// emit AND the board's `models[]` entries — one vocabulary across the three
// surfaces (page, board document, image doors) so a reader never has to translate.
struct ModelCard {
  std::string id;                  // stable, machine-chosen, never the display name
  std::string name;                // what the operator reads
  std::string file;                // file name only; the directory stays server-side
  std::string quant;               // form IN USE; "as shipped" when the file's own
  std::vector<std::string> quants; // what the engine can run for THIS device
  std::string holds;               // "in memory" | "on disk" | "not fetched" — the
                                   // three states, and the only three words the
                                   // page colours. Anything else is a bug.
  bool in_use = false;             // the card a run would draw with; at most ONE per server
  std::int64_t vram_mib = 0;       // MiB, per the board's unit law. 0 = not stated,
                                   // which the page prints as "--", not as free space.
  std::string since;               // full ISO-8601 UTC seconds (G17), for `holds` transitions
};

// The residency window: how many models may
// stand at once, and the release order when it fills. `window_max` is 0 when the
// engine does not state one — then the server holds ONE model at a time and says
// so in the card, rather than silently buffering.
struct Residency {
  std::int32_t window_max = 0;
  std::int32_t resident = 0;
  // Least-recently-used first, as the release order. This is a LAW, not a hint:
  // a full window releases the least-recently-used IDLE model, never the in-use
  // one, never one with a job running.
  std::vector<std::string> lru_order;
};

// ---------------------------------------------------------------------------
// Jobs. One job per run; the queue is serial per model (the engine's own limit,
// engine_api.h: "concurrent iea_generate on one handle is not required"), and the
// board sees it through the polled door, never through a held connection.
struct Job {
  std::string id;
  std::string model_id;
  std::string kind;  // "still" | "clip"
  std::string state; // "queued" | "running" | "cancelling" | "done" | "failed" | "cancelled"
  std::int32_t percent = 0;
  std::string stage;    // the engine's word: encode | sample | decode | save
  std::string output;   // file name once it exists; empty until then
  std::string error;    // the engine's sentence, verbatim, when state=="failed"
  std::int64_t seq = 0; // monotonic per boot, for the page's dedupe
  std::string created;  // ISO-8601 UTC seconds
  // The run as it was asked, kept verbatim so the measured-cost row can name the
  // switches the run actually ran under; empty before the job is enqueued.
  std::string request;
  std::chrono::steady_clock::time_point started{}; // when the engine took it; epoch when never
};

// ---------------------------------------------------------------------------
// The engine seam. The library is LOADED, never linked: when it is absent the
// server still answers every door above, and `/api/image/models` reports each
// card with `holds` from the file check and the reason no engine stands. That is
// the load-at-runtime law, kept on purpose: `make` of the fleet server must
// never need a GPU, a Vulkan SDK, or ggml's build products. The library stands
// beside the server, and its absence is a normal, reported state.
class Engine {
public:
  Engine() = default;
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  // Look up `iea_abi` FIRST; a library that cannot answer it is not called.
  // Absence is a normal state and produces `why_not()` below, not a failure of
  // the server's start.
  fleet::Result open(const std::filesystem::path& library, std::string& why);
  void close();
  bool stands() const { return impl_ != nullptr && ok_; }

  // The sentence the server puts in the card when nothing stands, e.g.
  // "no image engine library stands beside this server". Never empty when
  // stands() is false — the page has nothing else to say.
  const std::string& why_not() const { return why_; }

  // --- the ABI-bearing calls --------------------------------------------------
  // These mirror `src/engine/engine_api.h` one-for-one. They are on the CLASS
  // because they were not, once: they lived only inside `Impl`, a handler outside
  // this class could not reach a handle, and the whole server therefore could not
  // make a model resident — `load()` could only refuse, a queued job stayed
  // queued, and `holds` could never honestly read "in memory". A contract that
  // cannot express the thing it exists for is a defect in the contract, not a
  // constraint on its callers (2026-12-03, after the reporting refusal did its
  // job — its line number died in the same-day rewrite; the event stands, by file name only).
  //
  // Every call is safe with no engine standing: the answer is a false/zero plus
  // `err` naming the not-standing sentence. No handler should have to branch on
  // stands() first, though it may, to say something better.
  //
  // `quant == nullptr` means "native, as the file carries it" (the dynamic-quant
  // law in engine_api.h); any other value must be one quant_at() just returned
  // with `supported` != 0. `reference_path == nullptr` means text-to-X.
  bool can_open(const std::string& gguf_path, std::string& err) const;

  int device_count() const;
  bool device_at(std::int32_t index, iea_device& out, std::string& err) const;

  // Asked PER MODEL PATH, on the device the engine currently holds — this is the
  // dropdown data for a card, and the reason nothing is pre-converted on disk.
  int quant_count(const std::string& gguf_path) const;
  bool quant_at(const std::string& gguf_path, std::int32_t index, iea_quant& out,
                std::string& err) const;

  // A handle is valid until the matching unload(); the server runs one model at a
  // time and serialises jobs per handle (engine_api.h:44-46).
  bool load(const std::string& gguf_path, const char* quant, const std::string& opts_json,
            void** handle_out, std::string& err);
  void unload(void* handle);
  bool loaded_info(void* handle, std::string& file_out, std::string& quant_out,
                   std::int64_t& resident_mib, std::string& err) const;

  bool generate(void* handle, iea_kind kind, const std::string& prompt, const std::string& negative,
                const char* reference_path, std::int32_t width, std::int32_t height,
                std::int32_t steps, float guidance, std::int64_t seed, const std::string& out_path,
                iea_progress_fn progress, void* user, std::string& err);
  void cancel(void* handle);

  struct Impl;

private:
  Impl* impl_ = nullptr;
  bool ok_ = false;
  std::string why_;
};

// ---------------------------------------------------------------------------
// State + wiring. `Store` owns the cards, the queue, the gallery index, the
// reference list and the prefs file; every handler takes the mutex, touches
// state, releases it, then writes its response — no handler holds the lock while
// the engine runs.
class Store {
public:
  struct Paths {
    std::filesystem::path weights; // GGUF files
    std::filesystem::path outputs; // finished renders (the gallery's files)
    std::filesystem::path refs;    // uploaded references
    std::filesystem::path prefs;   // one small JSON file
    std::filesystem::path timings; // one small JSON file of measured costs; empty falls
                                   // back to the prefs file's directory + "/timings.json"
  };

  Store(Paths paths, Engine& engine);
  // Declared, defined in the .cpp: a dying Store must release its engine
  // residency (unload handles, erase its registry entry) before the Engine& can
  // outlive it — tests construct and destroy Stores, and a stale handle across an
  // address reuse is the UB the residency registry exists to prevent.
  ~Store();

  // The card table, in the order the page should show it: in-use first, then the
  // rest by name. `holds` is computed here and nowhere else — file check plus
  // what the engine says is resident — so a card cannot disagree with the door.
  Json cards();
  Json residency_json();
  Json jobs_json();
  // The negative prompt the queued run named `job_id` asked to leave out — the
  // `negative` the generate door reads from its run body, the engine contract's
  // own name (engine_api.h:156). The run's engine args
  // are not Job fields; they stand beside the job until the worker takes them
  // (RunParams, imagesvc.cpp), so this is the queue's own answer to what a run
  // asked, askable with no engine standing. Empty when no run stands under the
  // id, or once the worker has taken the job. Pinned by test_imagesvc.cpp's
  // wire case, which sends the page's actual body and reads the answer back.
  std::string queued_negative(const std::string& job_id);
  Json gallery_json(std::int64_t before, std::int32_t page);
  Json refs_json();
  Json prefs_json();

  // The same trade under the page's own names (web/app.js and web/voice.js ask
  // for these exactly): documents shaped the way the page reads them, the single
  // record the page asks by name, and the measured costs the timings panel draws.
  Json models_doc();
  Json gallery_doc(std::int32_t page, std::int32_t offset);
  Json gallery_named(const std::string& name);
  Json refs_doc();
  fleet::Result ref_add(const std::string& source);
  // The browser hand's keep: bytes the page's import carries, base64-decoded
  // and written under `name` in the refs room. The name law is the room's own
  // (name_is_plain, the promote hand answers under it too); an existing name
  // is overwritten, the promote hand's copy law.
  fleet::Result ref_add_bytes(const std::string& name, const std::string& image_b64);
  Json prefs_doc();
  Json timings_doc();
  std::optional<Json> job_doc(const std::string& id);

  // Each returns `Result::success()` or `Result::fail(code, message, hint)` — and
  // under the honesty contract (core/honesty.hpp:26-38) a refusal ALWAYS carries a
  // message AND a hint, because a refusal with no next step is the thing the
  // operator has to guess at.
  fleet::Result select(const std::string& id);
  fleet::Result load(const std::string& id, const std::optional<std::string>& quant);
  fleet::Result unload(const std::string& id);
  fleet::Result enqueue(Json request, std::string& out_job_id);
  fleet::Result cancel(const std::string& job_id);
  fleet::Result delete_outputs(const std::vector<std::string>& ids);
  fleet::Result delete_ref(const std::string& id);
  fleet::Result set_prefs(const Json& body);

  // The worker loop: pulls queued jobs, runs them on the engine, publishes
  // progress into Job. One thread, started by register_doors' owner.
  void run();
  void stop();

  // TRAVERSAL LAW for /api/image/file: `name` is a single path component — no
  // separator, no "..", no drive letter, no NUL, and it must exist under exactly
  // one of the three dirs `kind` selects. Anything else is refused with a Code;
  // the answer is never "the file is not there" for a name that was illegal,
  // because those are different facts and the operator reads them differently.
  fleet::Result resolve_file(const std::string& kind, const std::string& name,
                             std::filesystem::path& out) const;

private:
  Paths paths_;
  Engine& engine_;
  mutable std::mutex mu_;
  std::vector<ModelCard> cards_;
  std::vector<Job> jobs_;
  // The page's three switches, kept as kept: true only when this machine was
  // asked to hold it so. Never guessed, never defaulted per reader.
  std::map<std::string, bool> switches_;
  void gallery_rows(std::int64_t before, std::int32_t page, std::int32_t offset,
                    std::vector<Json>* items, std::int64_t* total, std::string* why);
  void append_timings_row(const std::string& page, const Json& row);
  bool stop_ = false;
  std::int64_t next_seq_ = 1;
  // ... the gallery index and the loaded-handle table live in the .cpp; they are
  // not part of any other translation unit's business.
};

// Register every door in doors() on `srv` and bind them to `store`. The caller
// owns the token gate (the pre-hook) and the static root; this function attaches
// no auth of its own, because a door that authenticates itself is a door the
// board's gate cannot see.
void register_doors(fleet::httpsrv::Server& srv, Store& store);

} // namespace fleet::imgsvc
