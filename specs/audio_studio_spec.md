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

### 1.1 The door table (voicesvc.cpp:916-926)
| Door | Verb | Answers |
| --- | --- | --- |
| /voice/api/status | GET | status_doc — engine standing + why not (hpp:70-71) |
| /voice/api/model-cards | GET | one card per model dir under voices/models |
| /voice/api/model-stats | GET | resident/loaded model stats |
| /voice/api/library | GET | renders the board has spoken |
| /voice/api/voices | GET | saved voice presets |
| /voice/api/library/delete | POST | {name\|id\|file} — one render gone (:746-755) |
| /voice/api/voices/save | POST | preset body -> voice_save (:756-757); REFUSES a name carrying no .wav IN WORDS: `the voice name "<name>" carries no .wav: saved this way the voice can never speak` — resolve answers <stem>.wav / <stem>.txt only (dev-x1-voicesave-1) |
| /voice/api/voices/rename | POST | {from,to} — the door reads them at src/servers/voicesvc.cpp:1011-1013, the page posts them at web/voice.js:1507-1510; REFUSES a new name carrying no .wav IN WORDS: `the new name "<name>" carries no .wav: renamed this way the voice can never speak` — resolve answers <stem>.wav only (dev-x1-renamewire-1) |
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
`web/voice.html` + `web/voice.js` (121,956 B measured 2026-12-12 by file size on the edit
box, after the rename-wire unit landed) — the restored voice page; 28 `/voice/api/…` call
sites measured. The doors table was built as the names THIS page actually asks (hpp:1-2).
Every name the page posts to the keep door carries the .wav ending that door requires:
`wavVoiceName` (web/voice.js:1661-1667) keeps `safeVoiceName`'s plain-name law — no path,
no traversal, the page's characters, the page's 64-name cap — and appends the ending the
resolver needs; the three save hands route through it (the file keep hand converts at
:1670 and posts at :1687; the recording hand posts at :1950; the create-keep hand converts
at :2949 and posts at :2969), pinned by the webhygiene addendum-19 case. The rename hand
posts the rename door's own body — {from, to} at web/voice.js:1507-1510, with the new name
formed by wavVoiceName — and the rename door refuses a new name carrying no .wav, the save
door's orphan law carried across (dev-x1-renamewire-1), pinned by the voicesvc
rename-refusal case and the webhygiene addendum-20 case.

## 3. Suites
- test_voicesvc.cpp: 11 cases (measured 2026-12-12 by a line-start FLEET_CASE census of the
  file: doors on a Store without engine, honest absence states, and the save- and
  rename-door name-refusal pins)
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
**twelve** of its **fifteen** functions (the three named-not-owed below stay unresolved by law):

| vendor C API | header | in seam | reached by a door |
| --- | --- | --- | --- |
| `qwen3_tts_default_params` | `:35` | yes `:67` | `speak` via `speak_params_from` (`voicesvc.cpp:577`) |
| `qwen3_tts_create` | `:41` | yes `:68` | model open |
| `qwen3_tts_is_loaded` | `:44` | yes `:69` | status |
| `qwen3_tts_synthesize` | `:48` | yes `:70` | `POST /voice/api/speak` (`:850`) |
| `qwen3_tts_sample_rate` | `:51` | yes `:79` | wav header |
| `qwen3_tts_free_audio` | `:54` | yes `:80` | cleanup |
| `qwen3_tts_destroy` | `:57` | yes `:81` | cleanup |
| `qwen3_tts_get_error` | `:90` | yes `:82` | refusal text |
| `qwen3_tts_synthesize_with_voice_file` | `:62` | yes `:72` | `speak` with `voice` naming a preset (voice branch, `:828-848`) |
| `qwen3_tts_extract_embedding_file` | `:78` | yes `:76` | — |
| `qwen3_tts_synthesize_with_embedding` | `:85` | yes `:78` | — |
| `qwen3_tts_synthesize_in_context` | `:97` | yes `:74` | `speak` with a reference pair via the in-context dispatch (`:837`) |
| `qwen3_tts_synthesize_with_voice_samples` | `:69` | **no** | — |
| `qwen3_tts_synthesize_streaming` | `:113` | **no** | — |
| `qwen3_tts_synthesize_in_context_streaming` | `:117` | **no** | — |

**The params were frozen and nothing was settable — until FOCUS 8's pass-through (2026-12-12).**
`speak` builds its `Qwen3TtsParams` through `speak_params_from` (`voicesvc.cpp:577`): the frozen set
still comes from the seam's own `defaults()` — `max_audio_tokens` 4096, `temperature` 0.9, `top_p` 1.0,
`top_k` 50, `n_threads` 4, `repetition_penalty` 1.05, `language_id` 2050, `ref_code_path` null
(`qwen3tts_c_api.h:15-25`; the vendor's own assignments measured at `third_party/qwen3-tts.cpp/src/qwen3tts_c_api.cpp:93-104`) —
and the body may now set seven of the eight fields within the door's ranges: `temperature` [0,1]
(0 = greedy, the header's own words), `top_p` (0,1], `top_k` >= 0 (0 disables), `n_threads` >= 1,
`max_audio_tokens` >= 1, `repetition_penalty` > 0 (the door's law; the header is silent), and
`language_id` any integer the C type holds. The eighth, `ref_code_path`, is refused through the
door — the engine's escape hatch, not a page's — answered in words like every refusal here. The
refusal is a shape ruling, not a permanent no: the vendor's own words name the field "pre-computed
codec tokens file (ICL only; bypasses the codec encoder)" (`qwen3tts_c_api.h:23-24`), and a door
taking it would hand the engine an arbitrary filesystem path the page chose. ICL lands as a
voice-library reference the server resolves — the page names a voice, `voicesvc` resolves it to the
engine's path — and that unit's witness is a pair: the resolved path reaches the seam, and a body
carrying a raw path is still refused. The pin at `test_voicesvc.cpp:363` is the pair's second half
and does not block the feature. A body carrying none of the fields yields the frozen set byte-for-byte. The pin in `test_voicesvc.cpp` (suite `voicesvc`) did not run both directions when it landed and could not have as written: the case initialized `why` to a non-empty sentinel and asserted `why.empty()` on bodies that trigger no refusal, making all four of its checks unsatisfiable, and it was committed without any Tier-1 gate having run the `voicesvc` filter. The closed-seam path compounded it: with the seam unopened, the first seam access in `speak_params_from` called the null `defaults` pointer (`voicesvc.cpp:548`, `seam.hpp:23`) before the engine guard could answer (`:641` before `:649`), so the door segfaulted instead of refusing — `FILTER=voicesvc` RC=2 at `Makefile:700`, two suite cases RC=139, measured 2026-12-12. Read the pass-through accordingly: code landed; the door's verification path — the pin and the closed-seam refusal — was broken until this unit. The same unit ended a product defect with it: the deployed door had been refusing the page's own shape since the param law landed — a speak body carrying only text, what the page sends, took the range refusal max_audio_tokens must be at least 1, because the field helper read an omitted field as zero.

**Owed under this law — all three landed 2026-12-12:** `synthesize_in_context` (ICL cloning —
preserves accent and prosody, not just timbre, and needs the reference transcript) and
`extract_embedding_file` + `synthesize_with_embedding` (extract once, reuse, skipping the encoder —
the cost win that makes saved voices cheap) resolve in the seam (d7068b7), and the generation params
the doors freeze are exposed (c2191b5, above). The owed order
(`RULES.md` R-12: ICL cloning, then embedding extract/cache, then the frozen params) saw its third
rank land first through the door because it was the cheap one. **The first rank has since landed
through the door (item 8, 2026-12-12):** `speak` resolves a voice reference — audio standing at
`<stem>.wav` in the presets directory, a transcript beside it at `<stem>.txt` — and dispatches
through `speak_with_reference`, which answers the absence of the symbol in words rather than
calling through it; the timbre dispatch gained the same guard (`speak_with_voice_file`), because
the seam resolves both symbols optional and the unchecked-pointer lesson applies to both. Three
pins walk the law (`the_voice_reference_law_answers_every_shape_in_words`,
`the_in_context_dispatch_answers_its_absence_and_carries_the_reference`,
`the_voice_file_dispatch_answers_the_absence_of_its_symbol`), and the raw-path refusal stays
pinned where it was. What remains owed: the live witness — a real reference speaking through the
engine on a box that holds one — and the embedding rank, whose doors no page flow asks for yet.
The `yes` rows above record the seam's resolution and this paragraph records the door; no reader
should finish this section believing a render has been witnessed on a real engine. **Named, not
owed:**
`synthesize_streaming` and `synthesize_in_context_streaming` (they change the transport contract, and the
surface is file-over-byte-door today) and `synthesize_with_voice_samples` (no page flow uploads raw PCM).
Anything beyond one engine is not owed at all: see the law above.
