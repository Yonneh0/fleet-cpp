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
Server side: `src/servers/voicesvc.hpp` (113 L) + `src/servers/voicesvc.cpp` (925 L),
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
| /voice/api/library/delete | POST | {name\|id\|file} — one render gone (:729-738) |
| /voice/api/voices/save | POST | preset body -> voice_save (:739-740) |
| /voice/api/voices/rename | POST | {from,to} (:741-747) |
| /voice/api/voices/delete | POST | {name} (:748-753) |
| /voice/api/speak | POST | text+voice+model -> {job_id, state:"done", wav:"/voice/audio/<name>"} (:754-764) |
| /voice/api/listen | POST | REFUSES IN WORDS: "this board carries no speaker you can listen through; the render stands in the library" (:766-772) |
Plus the byte door `/voice/audio/<name>` (speak reply :762; library rows :302) — audio_bytes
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
- test_voicesvc.cpp: 3 cases (doors on a Store without engine; honest absence states)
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
2. STT reality: the listen door is law-conformant refusal today (§1.1). Whether listen ever
   gets a spine (SenseVoice-class or whisper-family STT behind a second dlopen seam) is a
   ruling owed, not an omission.
3. The async job path: speak is synchronous end-to-end today; the Job model already carries
   failed/error — a job-poll door would be the smallest honest extension if renders ever
   outlive a request.
