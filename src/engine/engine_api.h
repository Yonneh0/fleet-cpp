// engine_api.h — the fixed C contract between the fleet image server and the
// image engine library it loads at runtime.
//
// WHY A SEAM AT ALL — a deliberate design ruling, not an oversight: the engine
// is NOT linked into the server. It is a separate library, loaded at runtime
// only when an image job actually asks for one.
// The server dlopens/LoadLibrarys one library and asks it to stand; when the
// library is absent the server still builds, still answers its other doors, and
// says so — "no image engine library stands beside this server". Keeping that
// seam means `make` of the fleet server never depends on ggml, on a Vulkan SDK,
// or on a GPU being present. Keeping the seam is deliberate: a reviewer should
// treat any attempt to link the engine statically as a regression of this law,
// since the engine is meant to stand beside the server, not inside it.
//
// WHAT THE ENGINE IS, AND WHAT IT IS NOT (operator rulings; the current one
// dated 2026-12-12):
//   * The image backend is ggml plus the vendored stable-diffusion.cpp
//     (third_party/stable-diffusion.cpp, pin
//     1f843098c1f25f432846aa7e4fc11011b53ff51c). sd_backend.cpp is the live body
//     over the vendored C API; the ruling stands at Makefile:707-708.
//   * ggml only, and specifically ggml's VULKAN backend — the fleet target is
//     the NUC's AMD RX Vega M GH (gfx8_0, 4 GiB HBM2, compute via mesa RADV,
//     where shaderFloat16 is FALSE) with X1's RTX 3090 as the test bench.
//     There is no CUDA path and there will not be one: the vendoring law drops
//     CUDA and NVML, and the build is Vulkan-only by law (third_party/VENDORED.md:44,74).
//   * Containers by name (container-law, SPEC:469-471): safetensors, gguf and
//     ckpt are accepted; any other container is refused by name rather than
//     tried, before anything is resident.
//   * The vendored library's own types (`sd_ctx_t`, `new_sd_ctx`,
//     `generate_image`) do not cross this ABI; none of them is a type here.
//     The seam's surface is the iea_* names and the IMAGE_ENGINE_* constants.
//   * QUANT IS CHOSEN AT LOAD, per card, and the engine tells the server which
//     quants it can actually run right now — see iea_quant_count/iea_quant_at
//     and the dynamic-quant law below. Nothing is pre-converted on disk.
//
// ABI RULES (the same uniform error model as ols::gitcore — a throw that
// reaches a serving thread ends the server):
//   * No exception crosses this boundary. Every call that can fail returns a
//     null/zero handle-or-count or a nonzero code and writes a human sentence
//     into `err` when `err` is non-null.
//   * `err` is a caller-owned buffer of at least IMAGE_ENGINE_ERR_BYTES bytes.
//     The engine either writes a NUL-terminated sentence there or leaves it
//     untouched; it never leaves garbage without setting it.
//   * All strings crossing the boundary are UTF-8, NUL-terminated, and owned by
//     whoever produced them; the other side copies what it needs to keep.
//   * Symbols are looked up by name with the exact `iea_` spellings below.
//     `iea_abi` MUST be the first lookup: a server that cannot resolve it has
//     no business calling anything else in the library.
//   * A handle is valid until the matching `iea_unload`. Concurrent `iea_generate`
//     on one handle is not required of an engine; the server serialises jobs per
//     handle and only runs the same model once at a time.

#pragma once

#include <cstddef>
#include <cstdint>

// Room for one sentence, which is what an error is here. Chosen to be larger
// than any message the engine needs and smaller than anything that would make a
// caller think it is a data channel.
inline constexpr std::size_t IMAGE_ENGINE_ERR_BYTES = 512;

// Bump only on an incompatible change to the signatures below. The server
// refuses a library whose `iea_abi()` != this value and says the two version
// numbers out loud rather than calling into a mismatched table.
inline constexpr std::int32_t IMAGE_ENGINE_ABI = 1;

// Model kinds the fleet image surface draws. Video is a kind, not a separate
// door: the recovered studio pressed stills and clips through one door, and the
// queue law below is the same for both.
enum iea_kind : std::int32_t {
  IEA_KIND_STILL = 0,
  IEA_KIND_CLIP = 1,
};

// One line of the dynamic-quant table. `bits` is the nominal weight width the
// variant reaches (4 = q4-class, 8 = q8-class, 0 = "native / as the file
// carries it"), `vram_mib` is the engine's own estimate of what that variant
// needs resident for the model that was just asked about — 0 means "the engine
// cannot estimate this one", which the server must show as unknown rather than
// as zero. The NUC's 4 GiB HBM2 is exactly why this number is asked for before
// a load instead of after a failed one.
struct iea_quant {
  char name[32];
  std::int32_t bits;
  std::int32_t vram_mib;
  std::int32_t supported; // 0 = named but not runnable on this device right now
};

// Facts about the device the engine picked. `fp16_shaders` is the honest answer
// to the NUC probe result (shaderFloat16 = false on RADV VEGAM); an engine that
// reports 1 here has to mean it, because the server shows it on the card and
// uses it to decide whether a half-precision variant is even offered.
struct iea_device {
  char name[128];
  std::int64_t vram_mib;
  std::int32_t vulkan; // always 1 for a compliant engine
  std::int32_t fp16_shaders;
};

extern "C" {

// --- handshake ---------------------------------------------------------------
// The only function whose absence is fatal: it is the version stamp.
std::int32_t iea_abi(void);

// Refuse anything the engine cannot honour, BEFORE anything is resident.
// `gguf_path` is the file the server was asked to run; per container-law the
// engine accepts safetensors, gguf and ckpt by name and refuses any other
// container by name, so a bad file is turned away here, not obscurely later.
std::int32_t iea_can_open(const char* gguf_path, char* err, std::size_t err_bytes);

// --- devices (Vulkan enumeration owned by the engine, not the server) --------
std::int32_t iea_device_count(void);
std::int32_t iea_device_at(std::int32_t index, iea_device* out, char* err, std::size_t err_bytes);

// --- dynamic quant table -----------------------------------------------------
// DYNAMIC-QUANT LAW. The quant is not baked into a file on disk and is not
// chosen by the server guessing: the engine is asked, per model path, what it
// can run on the device it currently holds, and the answer is what the card's
// dropdown shows. `quant == NULL` on iea_load means "run the file's native
// quantisation"; any other value must be one this call just returned with
// `supported` != 0, or the load must refuse and name the quant it was given.
//
// This exists because the NUC has 4 GiB resident and the recovered lane learned
// the expensive way that a pre-conversion step produces files that are wrong
// for whichever machine picks them up next. Converting at load, per card, is the
// behaviour; the pre-conversion road is deleted and stays deleted.
std::int32_t iea_quant_count(const char* gguf_path);
std::int32_t iea_quant_at(const char* gguf_path, std::int32_t index, iea_quant* out, char* err,
                          std::size_t err_bytes);

// --- residency ---------------------------------------------------------------
// `quant` may be NULL (native). Opts are a JSON object string the server does
// not interpret beyond passing it through (steps, guidance, size, seed).
// Returns a handle, or NULL with the reason in `err`.
void* iea_load(const char* gguf_path, const char* quant, const char* opts_json, char* err,
               std::size_t err_bytes);
void iea_unload(void* handle);

// What is resident, for the server's model cards: the file, the quant actually
// in use (which is the quant the card wears), and the bytes the engine says it
// is holding. Returns 0 on success.
std::int32_t iea_loaded_info(void* handle, char* file_out, std::size_t file_bytes, char* quant_out,
                             std::size_t quant_bytes, std::int64_t* resident_mib, char* err,
                             std::size_t err_bytes);

// --- the run -----------------------------------------------------------------
// Progress arrives through the callback on the engine's own thread; the callback
// MUST NOT be called after iea_generate returns or after iea_cancel has been
// observed. `percent` is 0..100, `stage` is a short word ("encode", "sample",
// "decode", "save") the server relays verbatim to the job's event stream.
typedef void (*iea_progress_fn)(void* user, std::int32_t percent, const char* stage);

// One generation. `out_path` is where the engine writes the finished image or
// clip (the server owns the directory and passes the full target path, so the
// gallery law stays in the server). Returns 0 on success.
std::int32_t iea_generate(void* handle, iea_kind kind, const char* prompt, const char* negative,
                          const char* reference_path, // NULL = text-to-X
                          std::int32_t width, std::int32_t height, std::int32_t steps,
                          float guidance, std::int64_t seed, const char* out_path,
                          iea_progress_fn progress, void* user, char* err, std::size_t err_bytes);

// Cooperative cancel. Returns immediately; the in-flight iea_generate unwinds at
// its next step boundary and returns nonzero with `err` naming the cancellation.
void iea_cancel(void* handle);

// --- words -------------------------------------------------------------------
// The engine's own last message for this thread, for logging when a call
// returned nonzero and the caller passed err == NULL.
const char* iea_last_error(void);

} // extern "C"
