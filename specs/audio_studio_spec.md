# Audio studio — starting spec (RECONSTRUCTED 2026-12-10, lead)

Status: reconstructed starting spec — and the shipped side has since OUTRUN parts of it:
the doors are live and the TTS engine STOOD AND SPOKE on the NUC 2026-12-10 (load → speak →
done → 114,134-byte RIFF wav over the byte door, `engine_standing:true`). This spec is fleet-RECONSTRUCTED from the shipped voicesvc code and the corpus voice witnesses; an OLS-era original of this name is attested only in a historical audit catalogue, no reachable copy exists, and the NUC path that catalogue named is gone (re-measured 2026-12-11). Gap register:
[conformance_matrix.md §F](conformance_matrix.md).

**Intent (operator ruling 2026-12-10):** the audio backend's removal at the end of the OLS era
is history, not law — the audio studio **is** part of fleet-cpp, engine and all. This spec
states the intended surface, not the predecessor's last-mile retreat.

Roads this was built from: (1) the fleet-cpp tree as it stands (every line number read that
session), and (2) the session-forensics corpus, which preserves the OLS recovery audit that
catalogued the predecessor's audio studio. Per RECOVERY LAW this is evidence of what was
written, not truth. Nothing here may enter the tree without lead review + provenance.

## 0. What the audio studio is
The board's voice surface: speak text with installed TTS models, keep every render in a
library, save voices as presets, and report honestly when no engine stands. The predecessor
(OLS) shipped this as `webui/voice.js` + `webui/tts.js` + `webui/voice.html` with a
`voice_studio_spec.md`; fleet-cpp re-homes the surface behind the standing door law
(one daemon, one token, words-for-refusals, spec-or-nothing).

## 1. The shipped shape in fleet-cpp (measured 2026-12-10)
Server side: `src/servers/voicesvc.hpp` (113 L) + `src/servers/voicesvc.cpp` (942 L as of 2026-12-12),
registered by fleet-control. Law comment voicesvc.cpp:1-6: one table of names, one wiring
pass, the same law the image studio lives by — the seam is dlopen'd, never linked; its
absence is a REPORTED state, and every door that needs it answers in words when nothing
stands. Renders are files under the studio's data root, named by the job that made them,
and the byte door serves exactly those files and nothing else.

### 1.1 The door table (voicesvc.cpp:695-705)
| Door | Verb | Answers |
| --- | --- | --- |
| /voice/api/status | GET | status_doc — engine standing + why not (hpp:70-71) |
| /voice/api/model-cards | GET | one card per model dir under voices/models |
| /voice/api/model-stats | GET | resident/loaded model stats |
| /voice/api/library | GET | renders the board has spoken |
| /voice/api/voices | GET | saved voice presets |
| /voice/api/library/delete | POST | {name\|id\|file} — one render gone (:746-755) |
| /voice/api/voices/save | POST | preset body -> voice_save (:756-757) |
| /voice/api/voices/rename | POST | {from,to} (:758-764) |
| /voice/api/voices/delete | POST | {name} (:765-770) |
| /voice/api/speak | POST | text+voice+model -> {job_id, state:"done", wav:"/voice/audio/<name>"} (:771-782) |
| /voice/api/listen | POST | REFUSES IN WORDS: "this board carries no speaker you can listen through; the render stands in the library" (:783-790) |
Plus the byte door `/voice/audio/<name>` (speak reply :777-779; library rows :301-307) — audio_bytes
serves finished render bytes (hpp:67-68).

Refusal voice: every non-2xx answers the honesty shape {code,message,detail,hint} via
honesty_json + ops::status_for (voicesvc.cpp:28-46). A name that travels is a door out of the
directory this server keeps — one plain name, no path (:82-83). base64 garbage decodes empty
and the door refuses in words rather than writing (:114-115).

### 1.2 The data root (voicesvc.hpp:7-15, Option A derivation like images/ and projects/)
- `<data_root>/voices/models` — one subdirectory per installed voice model; qwen3_tts_create()
  wants the directory holding the two GGUF files (qwen3tts_c_api.h:19-22, as quoted there)
- `<data_root>/voices/library` — every finished wav kept, named by its job
- `<data_root>/voices/presets` — saved voice references
No getenv, no second knob: paths arrive ready-made from the caller (hpp:15).

### 1.3 The engine seam
`fleet::tts::Seam` (voicesvc.hpp:21,86) over the dlopen'd Qwen3Tts C API; a wrong library
path is a reported absence, never a boot failure (hpp:43-45). Resident models are a strict
map: a handle is destroyed exactly when the unload door says so or the Store dies; nothing
else may free one (hpp:88-91). Model load/unload exist as Store acts (hpp:59-60).

### 1.4 The job model
Job {id, state done|failed, output, error, text, voice, model} (hpp:74-82); sequential seq
ids (:93); a done render lands in the library under its job name and the speak door answers
with its byte-door path immediately (synchronous speak today).

## 2. The page surface
`web/voice.html` + `web/voice.js` (121,211 B measured 2026-12-10) — the restored voice page;
28 `/voice/api/…` call sites measured. The doors table was built as the names THIS page
actually asks (hpp:1-2).

## 3. Suites
- test_voicesvc.cpp: 4 cases (doors on a Store without engine; honest absence states)
- test_tts.cpp: 5 cases (census 2026-12-11); the synthesis case stands or falls with the
  Qwen3Tts library on the box — on a library-less box it answers the honest refusal,
  recorded, not skipped

## 4. Predecessor catalogue (from session forensics, session 9419e04f, audit ck-3/ck-4)
The OLS recovery audit measured the audio family before withholding it: `voice_studio`
62 paths / 41 recoverable from the transcript corpus. Withheld from the delivered pack
(459,275 B total, rule `voice|tts|audio|stable-diffusion|cuda|speech|whisper`), names +
sha256 + bytes preserved in `discard-list.json`: `webui/voice.js` 141,232 B, `webui/tts.js`
56,068 B, `webui/voice.html`, `voice_studio_spec.md`, `api/vendor/stable-diffusion.cpp/*`,
`vendor/audio.cpp/docs/*`. Case-variant service layer seen in transcripts:
`api/VoiceService.cpp` (content generally available under the canonical spelling).

## 5. Owed to close this spec (operator-gated)
1. The ORIGINAL `voice_studio_spec.md` bytes are attested only in a historical audit catalogue;
   the NUC path that catalogue named (`~/ols-final/tree-clean/`) is gone (re-measured 2026-12-11),
   so retrieval is closed as unreachable. The reconstruction stands as fleet's spec of record
   unless the operator produces a surviving copy.
2. STT reality: the listen door is law-conformant refusal today (§1.1). **RULED 2026-12-11 by the
   operator: there is no second engine.** The audio surface speaks qwen3-TTS and nothing else, so a
   SenseVoice-class or whisper-family STT spine behind a second dlopen seam is **not owed** and `listen`
   stays the honest refusal it is today. See §6.
3. The async job path: speak is synchronous end-to-end today; the Job model already carries
   failed/error — a job-poll door would be the smallest honest extension if renders ever
   outlive a request. **RULED 2026-12-11 (lead): not now.** Consumers depend on the synchronous
   answer, so `speak` stays synchronous; the extension is named here so its absence reads as decided.

## 6. SCOPE LAW — one engine: qwen3-TTS, with all of its features (operator, 2026-12-11)

Operator ruling, recorded here rather than only in a note because this is the scope that **"keeps
toggling back and forth"** across the project's history: the audio engine supports **qwen3-TTS only,
with all of its features, for now**. The multi-engine surface the old era carried (`vendor/audio.cpp/*`,
seen in the recovered transcripts above) is **out**, and no second engine or STT seam is built. Widening
past one engine is a regression of this law, not a feature. "All of its features" is what closes the
other direction: the surface must reach the engine it has, not stand next to it.

Measured against the vendored header at pin `134251fbf573036f4aebb0a2283a4fbfe7c31633`
(`third_party/qwen3-tts.cpp/src/qwen3tts_c_api.h`) and the seam (`src/tts/seam.hpp`), which resolves
**nine** of its **fifteen** functions:

| vendor C API | header | in seam | reached by a door |
| --- | --- | --- | --- |
| `qwen3_tts_default_params` | `:35` | yes `:56` | `speak` (`voicesvc.cpp:615`) |
| `qwen3_tts_create` | `:41` | yes `:57` | model open |
| `qwen3_tts_is_loaded` | `:44` | yes `:58` | status |
| `qwen3_tts_synthesize` | `:48` | yes `:59` | `POST /voice/api/speak` (`:629`) |
| `qwen3_tts_sample_rate` | `:51` | yes `:62` | wav header |
| `qwen3_tts_free_audio` | `:54` | yes `:63` | cleanup |
| `qwen3_tts_destroy` | `:57` | yes `:64` | cleanup |
| `qwen3_tts_get_error` | `:90` | yes `:65` | refusal text |
| `qwen3_tts_synthesize_with_voice_file` | `:62` | yes `:60` | `speak` with `voice` naming a preset (`:618-627`) |
| `qwen3_tts_synthesize_with_voice_samples` | `:69` | **no** | — |
| `qwen3_tts_extract_embedding_file` | `:78` | **no** | — |
| `qwen3_tts_synthesize_with_embedding` | `:85` | **no** | — |
| `qwen3_tts_synthesize_in_context` | `:97` | **no** | — |
| `qwen3_tts_synthesize_streaming` | `:113` | **no** | — |
| `qwen3_tts_synthesize_in_context_streaming` | `:117` | **no** | — |

**The params are all defaults and nothing is settable.** `voicesvc.cpp:614-615` zero-fills a
`Qwen3TtsParams` and then calls `defaults()`, so every field carries the vendor default —
`max_audio_tokens` 4096, `temperature` 0.9, `top_p` 1.0, `top_k` 50, `n_threads` 4,
`repetition_penalty` 1.05 (`qwen3tts_c_api.h:15-25`) — and **no door sets any of the eight fields**,
`language_id` included. That is a feature the engine has and the surface does not.

**Owed under this law**, in priority: `synthesize_in_context` (ICL cloning — preserves accent and
prosody, not just timbre, and needs the reference transcript); `extract_embedding_file` plus
`synthesize_with_embedding` (extract once, reuse, skipping the encoder — the cost win that makes saved
voices cheap); and exposing the generation params the doors currently freeze. **Named, not owed:**
`synthesize_streaming` and `synthesize_in_context_streaming` (they change the transport contract, and the
surface is file-over-byte-door today) and `synthesize_with_voice_samples` (no page flow uploads raw PCM).
Anything beyond one engine is not owed at all: see the law above.
