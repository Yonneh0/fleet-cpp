# image_studio_spec.md — Image Studio

The image side of this machine: the models it knows, the weights it holds, the runs it makes, and every door a page or a program walks through to ask for any of it. **What it is for is wider than making pictures** — operator ruling 2026-12-11: this surface exists to examine what image models can do and how they are built, which is why the weights held here are full-precision originals quantized at load (`src/engine/quant.hpp:3-5`): the subject is the architecture, not only the output.
That direction is named, not owed. The operator's stated next steps are LoRA wiring and automated image-product pipelines; neither is built, no door claims either, and nothing is reserved for them until a ruling funds them — recorded here so their absence reads as not-yet-built rather than omitted.

This file states the image module whole — its tables, its jobs, its files on disk, and its
doors. The law shared by every module (transport, credential, rate gate, job law, cache
law, the file doors, the pages) lives in **spec.md** and is not restated here; where this
file needs it, it points there. The voice side is **audio_studio_spec.md**; the project
side is **project_studio_spec.md**. Where code and this file disagree, one of them is
wrong.

**Shipped (measured 2026-12-11)**: the door tables live in `src/servers/imagesvc.cpp:852-884`
— 16 `/api/image/*` doors plus 13 page-name aliases (counting method: the table carries 29
entries in all; of the 13 aliases, 4 are trailing-slash prefix doors — `/api/jobs/`
(`imagesvc.cpp:880`), the two `/api/gallery/` entries (`imagesvc.cpp:881-882`) and
`/api/refs/` DELETE (`imagesvc.cpp:883`) — which `register_page_names` (`imagesvc.cpp:2468`)
attaches as prefix handlers and `register_doors` (`imagesvc.cpp:2587-2589`) skips, so the
table reads as 29 entries or as 25 exact paths plus 4 prefix handlers; the two readings are
the same table), mounted on fleet-control :9120; the
engine is a dlopen'd ggml-Vulkan GGUF library reached through `src/engine/engine_api.h`, absent
by design until installed, so every dependent door answers the honest "no engine standing"
refusal. The OLS-era file map below (`src/ImageService.*`, in-process stable-diffusion.cpp)
describes the predecessor: superseded by the ggml-only seam ruling (VENDORED.md names what is
deliberately not a dependency). **Incomplete, all registered**: engine wiring (operator-gated
seam law), Vulkan target consumer, internet/download doors (unenforceable under the no-download
law — absence is law-conformant). See matrix §E.

---

## 0. Shape and related files

One engine stands behind this module — as a separate library, not in-process:
`libfleet-engine.so`, built by `make engine` from `src/engine/engine.cpp` (Makefile:632-643)
and reached through the dlopen seam at `src/engine/engine_api.h`, never linked into the
server, absent by default so every dependent door answers the honest refusal. The vendored
**stable-diffusion.cpp** is the predecessor's shape — pinned per VENDORED.md, built by
nothing in this tree; the OLS-era file map below describes it. There is no second
executable, no python, no subprocess for drawing — the engine answers through the seam,
and what it hands back this machine writes to disk itself.

| File | What stands in it — **the OLS-era predecessor's map**, superseded (:17-18); none of these files exists in this tree (measured 2026-12-12: `src/ImageService.h`, `src/ImageService.cpp`, `src/OpenLocalServices.cpp`, `webui/app.js` all absent) |
| --- | --- |
| `src/ImageService.h` | The module's whole public surface: the constructor and every hand the doors call. |
| `src/ImageService.cpp` | Everything else: the model tables, the weights room law, the open/line/card law, the run, the clip writers, the gallery, the refs, the timings. |
| `src/OpenLocalServices.cpp` | The doors. Every `/api/*` image route lives in `route()` there and is a thin read/answer over this module. |
| `src/VerifiedRoom.h/.cpp` | The weights room's records — which files stand proved (spec.md §12 law, applied here). |
| `src/Common.h` | `makeId`, `kKeptJobs`, `deviceCard()`, the atomic file writers, the sha readers. |
| `src/Platform.h` | `curlFetch` / `quotableInShell` — the only road this module takes to the internet. |
| `webui/app.js` | The image studio page: models, the ask, the line, the gallery, the reference strip. |
| `webui/index.html`, `webui/style.css`, `webui/common.js` | The shell the page hangs in (spec.md §13). |

### The doors at a glance

Every door below is behind the credential and the rate gate like everything else
(spec.md §2, §3), and answers with the cache stamps of spec.md §7.

| Door | Method | What it opens |
| --- | --- | --- |
| `/api/models` | GET | Every model this machine knows, with what is on disk. |
| `/api/generate` | POST | A run: a picture or a clip. Answers 200 with a job id. |
| `/api/models/<id>/load` | POST | Open a model's weights. Answers 200 — the shipped door is `/api/image/model/load`, answering `{"ok":true}` or its own refusal words (note below). |
| `/api/unload` | POST | Let one model go. |
| `/api/jobs` | GET | Every job this engine keeps, newest first, with its place in the line. |
| `/api/jobs/<id>` | GET | One job's whole record. |
| `/api/jobs/<id>/cancel` | POST | Stop a standing job. |
| `/api/jobs/<id>/events` | GET | The job's event stream (SSE) — spec.md §6. |
| `/api/jobs/reorder` | POST | Move a queued run inside the line. |
| `/api/timings` | GET | What this machine's own runs cost. |
| `/api/gallery` | GET | The room of finished work, newest first, one window. |
| `/api/gallery/<id>` | GET | One record by its id. |
| `/api/gallery/<id>` | DELETE | Take one output and its parts off the disk. |
| `/api/refs` | GET | The kept pictures. |
| `/api/refs` | POST | Keep a picture (from the gallery, or from the browser's own bytes). |
| `/api/refs/<id>` | DELETE | Drop a kept picture. |
| `/api/prefs` | GET | The switches the page left standing. |
| `/api/prefs` | POST | Turn the switches. |
| `/files/outputs/<name>` | GET | A made thing and its parts (spec.md §9). |
| `/files/refs/<name>` | GET | A kept picture. |
| `/files/weights/<name>` | GET | A weights file, by name. |

**Load-door status (measured 2026-12-11, B15):** the `/api/models/<id>/load` row above is
the design of record, not a shipped door: the door table (`imagesvc.cpp:852-884`) carries no
such route, and the load door the service actually stands is `POST /api/image/model/load`
(`imagesvc.cpp:855`, handler `imagesvc.cpp:2358-2367`), which names the card's `id`
(optionally `quant`) and answers `{"ok":true}` or its own refusal words - it is not a job
door, and answers no 202 and no job id. The page's load hands asked the design row until
B15 retargeted them to the real door (`web/app.js`, `web/monitor.js`); the download door
remains the shipped gap stated in §2, and §4.4 below describes its design.

**`/files` rows status (measured 2026-12-12, dev-x1-wire-1):** the three `/files/...`
rows above are the design of record, not shipped doors: the door table
(`imagesvc.cpp:852-884`) carries no `/files/` route, and no other host in the tree mounts
them — fleet-control mounts `/api/*`, `/git/*`, `/voice/*` and the static `web/` tree, and
the static fallback refuses `..` steps. Outputs are served under the gated
`GET /api/image/file?kind=outputs&name=<file>` (door row `imagesvc.cpp:866`, handler
`imagesvc.cpp:2224`, law `Store::resolve_file`, `imagesvc.cpp:2065`) — but an `<img>` or
`<a download>` cannot carry the Bearer token that door requires, and no
cookie-credential mechanism exists anywhere in the tree (`needs_token`,
`src/core/auth.cpp:201-211`, gates on the header token alone). Landing a `/files/` door
is therefore a decision, not a fix: ungated it breaks the content-door-carries-token
law; gated it needs a credential-carry mechanism the tree does not have. And until the
engine lands, no gallery picture can exist at all (`iea_generate` refuses), so nothing
the decision would serve can render. The decision stands open, with its options recorded
in the gap matrix.

---

## 1. The model tables

**Labelling note — predecessor behaviour (measured 2026-12-11).** Everything in this section
describes what the predecessor's `open-local-services` coded, not what this tree ships: the
recovered predecessor's `ImageService.cpp` under `~/recovered/ols-source/` is the only source
of these rows — a twelve-row table starting at its line 309 — and this tree carries no model
table at all (`git grep` over `src/` and `web/` returns none; the only model-id mentions are
two comments, and the listed cards come from the weights-directory scan,
`src/servers/imagesvc.cpp:864-889`, one card per file, `imagesvc.cpp:874-888`). Four models
were researched in the predecessor era and never coded — `qwen-image`,
`majicmix-realistic-v7`, `sd35-medium`, `flux-2-klein-4b`, named researched in the recovered
`image-model-status.md` — and they belong to no table on either side.

What this machine can draw stands in three hand-written tables beside one row list, all in
`ImageService.cpp`. A model is **known** because it is in the row list — nothing is
discovered from disk, and nothing is offered that the tables do not name.

### 1.1 The row list

There is no `kModelList` symbol in the tree (zero `src/` hits); the card list is the
weights-directory scan at runtime — `scan_dir(paths_.weights, rows, why)` at
imagesvc.cpp:866, cards ARE the weights directory (imagesvc.cpp:859-863), `holds` set
only via `recompute_holds` — so §1.1's table is illustrative pack vocabulary, not a
tree-fact, and the real row count is whatever the weights directory holds on the machine.

One row per model: `id`, `name`, `repo`, `steps`, `guidance`, a demo `prompt`, a shipped
`negative`, optional `sigmas`, an optional `civitaiVersion`, the `files` the model is made
of, and an optional `wtype`. The rows as they stand:

| id | name | repo | steps | guidance | files (slot → path) |
| --- | --- | --- | --- | --- | --- |
| `flux-3-klein` | FLUX.3 Klein | (its card's) | 16 | 0 | `diffusion_model` model.safetensors, `vae` ae.safetensors, `llm` hf:Qwen/Qwen3-VL-4B-Instruct-GGUF/Qwen3VL-4B-Instruct-Q4_K_M.gguf; wtype q8_0 |
| `z-image-turbo` | Z-Image Turbo | Comfy-Org/z_image_turbo | 8 | 1 | `diffusion_model` int8_convrot, `vae` ae, `llm` hf:unsloth/Qwen3-4B-Instruct-2507-GGUF Q4_K_M |
| `qwen-image-2.1` | Qwen Image 2.1 | Comfy-Org/Qwen-Image-2.1 | 25 | 6 | `diffusion_model`, `vae`, `llm` (int8_convrot set) |
| `qwen-image-2.1-turbo` | Qwen Image 2.1 Turbo | Comfy-Org/Qwen-Image-2.1 | 8 | 1 | the same set, turbo denoiser, own sigmas |
| `sdxl-turbo` | SDXL Turbo | stabilityai/sdxl-turbo | 4 | 0 | `model` sd_xl_turbo_1.0_fp16.safetensors |
| `realvisxl-v5-lightning` | RealVisXL V5 Lightning | SG161222/RealVisXL_V5.0_Lightning | 5 | 1.5 | `model` fp16 safetensors, shipped negative prompt |
| `pony-diffusion-v6` | Pony Diffusion V6 XL | LyliaEngine/Pony_Diffusion_V6_XL | 25 | 7 | `model` + `vae` sdxl_vae |
| `cyberrealistic-xl` | CyberRealistic XL | its card's | 28 | 7.5 | `model` |
| `animagine-xl-3.1` | Animagine XL 3.1 | its card's | 25 | 6 | `model` |
| `lustify-sdxl` | Lustify NSFW Checkpoint | civitaiVersion 638929 | 30 | 5 | `model` |
| `juggernaut-xl-v9` | Juggernaut XL v9 | its card's | 30 | 7 | `model` |
| `minimax-h3` | MiniMax H3 | unsloth/MiniMax-H3-GGUF + Comfy-Org/MiniMax-H3 | (video) | — | `diffusion_model` fl2va_pruned-Q4_K.gguf, `llm` qwen3vl_32b Q4_K_M, `vae` video vae, `audio_vae` audio vae |

The rows measured against the predecessor code they mirror — seven deviations, both values
read this session (witness: the recovered `ImageService.cpp` under `~/recovered/ols-source/`;
line numbers below are that file's):

1. `flux-3-klein` guidance — the table above says `0`; the code says `1.0` (line 309).
2. `flux-3-klein` `diffusion_model` file — the table says `model.safetensors`; the code says
   `hf:unsloth/flux-3-image-klein-GGUF/flux-3-image-klein-BF16.gguf` (line 314).
3. `flux-3-klein` wtype — the table says `q8_0`; the code says `bf16` (line 317).
4. `animagine-xl-3.1` steps — the table says `25`; the code says `28` (line 388).
5. `juggernaut-xl-v9` steps and guidance — the table says `30` and `7`; the code says `35`
   and `5` (line 402).
6. `minimax-h3` denoiser — the table says `fl2va_pruned-Q4_K.gguf`; the code's row, added at
   lines 425 to 434, names `minimax_h3_fl2va_pruned-Q8_0.gguf` (line 430) with wtype `q8_0`
   (line 434). The two recovered witnesses disagree and neither is picked here: the recovered
   `ImageService.cpp` row says Q8_0, while the recovered `image-model-status.md` in the same
   directory says the row's default was the 11 GB Q4_K (its lines 21 and 295).
7. `z-image-turbo` `diffusion_model` — the table's cell says `int8_convrot`, which is a form
   the predecessor could open — a `ModelForm` of that name pointing at
   `split_files/diffusion_models/z_image_turbo_int8_convrot.safetensors`, around line 1970 —
   not the row the code ships: the row names
   `split_files/diffusion_models/z_image_turbo_bf16.safetensors` (line 324).

A file path may carry the `hf:<repo>/<path>` spelling — the repo the file comes from
beside the row's own, and the name it stands under locally. A path naming `-00001-of-`
is a shard set: the whole family of pieces is read from the repo's tree listing
(§ 4.2) and every piece must stand before the model opens.

### 1.2 Specialty (`kSpecialty`)

One line per model, stated by the card, saying what the model is good at — "photoreal
scenes, diagrams, and crisp rendered words in a small fast package" for FLUX.3 Klein,
"moving pictures with their own stereo sound, from words and from frames" for MiniMax H3.
The words a run asks with are typed on the page; nothing about scenes travels with the
model table.

### 1.3 Capability (`kCapability`)

How a model uses pictures, and how many it takes:

| id | kind | refs |
| --- | --- | --- |
| `flux-3-klein`, `qwen-image-2.1`, `qwen-image-2.1-turbo` | edit | 10 |
| `minimax-h3` | edit | 2 (first frame, last frame) |
| every other model | redraw | 1 |

An **editing** model reads each picture handed to it and keeps them apart by position. A
**redraw** model takes one picture and changes it, followed by `strength` (default 0.6,
clamped 0..1).

### 1.4 Tuning (`kTuning`)

What a model's own card and its own weight files say about running it, in the engine's
words: the size it was trained at, the sampler and scheduler its release names, whether a
step cache has room in the steps it asks for, and (trailing) `clip_skip`, `flow_shift`,
and for a moving model the `video` flag with the `frames` and `fps` its card states it
runs at home at. One row per model; a model with no row keeps the engine's own choice for
its family. The rows as they stand:

| id | size | sampler | scheduler | cache |
| --- | --- | --- | --- | --- |
| `sdxl-turbo` | 512² | euler_a | sgm_uniform | off |
| `flux-3-klein` | 1024² | euler | — | off |
| `z-image-turbo` | 1024² | — | — | off |
| `qwen-image-2.1` / `-turbo` | 1024² | euler | — | off |
| `realvisxl-v5-lightning` | 1024² | dpm++2m_sde | karras | off |
| `pony-diffusion-v6` | 1024² | euler_a | — | on |
| `cyberrealistic-xl` | 1024² | dpm++2m_sde_bt | karras | on |
| `animagine-xl-3.1` | 1024² | euler_a | — | on |
| `lustify-sdxl` | 832×1152 | dpm++2m_sde | karras | on |
| `juggernaut-xl-v9` | 832×1216 | dpm++2m | karras | on |
| `minimax-h3` | 960×544 | — | — | off; flow_shift 12.0; video, 124 frames at 24 fps |

The step cache is the engine's UCache path: it starts at fifteen percent of a run's steps
and stops at ninety, so a distilled model trained for four or five steps names the cache
off — the window would be offered the whole sampling.

---

## 2. Forms: what a model can be taken as

A **form** is the same model opened under a quantized rung of one of its parts. This is
the **last revision of quant support**, per operator ruling 2026-12-10:

> it only downloads the highest quality weights; and generates the quants in place it's
> self, as needed.

Concretely, as the shipped code stands it (`imagesvc.cpp:1225-1310`):

- **Downloads take the model's top-quality package.** A rung is never fetched as a
  separate file: earlier revisions that offered per-rung downloads (rung GGUFs from a
  `-GGUF` repo, `.chosen-quants.json` picking among fetched rungs) are **retired history**
  — superseded law, kept here only so old transcripts can be read.
- **The rungs are made here, when asked.** For the file that actually stands, the engine
  itself names what it can open it as: `iea_quant_count` / `iea_quant_at` rebuild the
  card's rung list **from the standing file** (`quant_count`/`quant_at`,
  imagesvc.cpp:675-699, 1225-1237). Opening with a rung (`load(gguf, quant)`) produces
  that rung **in place, at open time**, from the high-quality file that stands on disk;
  omitting the ask (or `"as shipped"`) opens the file's own form with no re-quantization
  (`imagesvc.cpp:878, 1293`).
- **A rung the engine does not name for that file is refused at the door**, in words,
  with the names it does answer to (`imagesvc.cpp:1239-1256`) — nothing is invented and
  nothing is opened short.
- What the row's card shows as `uses_quant` is the rung the engine said stands in use
  (`loaded_info`, imagesvc.cpp:790-814); where a file's own form *is* a named rung, that
  rung's name is said, so a page never reads "no form in use" about bytes that are one of
  the named forms.

The model rows (§ 1) keep their design intent — a model whose parts are separate
checkpoints may offer forms that move either part, and the MiniMax H3 encoder forms
(`Sakura-Q4_K_M`, `Sakura-Q8_0` — an abliterated text encoder, not-for-all-audiences) are
said on the card rather than hidden here. But the **mechanism for every form is the
in-place one above**: pick the rung, the engine makes it from the best bytes on disk.

**Shipped gap (matrix § E):** the download door itself (`POST /api/models/<id>/download`,
§ 4.4) is not in the door table — weights arrive by hand today; the fetch
design below is the design of record for when it lands, under the last-revision law: it
fetches top-quality files, and only those.

---

## 3. The weights room and its records

**Labelling note — design of record, not built here (measured 2026-12-11).** The
`.hf-tree-<repo>.json` listing files this section keeps beside the weights are predecessor
design: `git grep` under `src/` returns zero hits for `hf:` and for `hf-tree`, and the
tree-listing machinery they belong to is named unbuilt at § 4.2.

The weights live under `OLS_WEIGHTS_DIR` (default `data/weights`), one folder per model
(`weights/<model-id>/`). What stands proved about their bytes is the room's own record —
`VerifiedRoom` (spec.md §12): `proved()` reads nothing but the records file plus the
file's length and date; `prove()` reads a file once (whole sha and per-chunk sums against
the card's stated sum); `vouch()` stands the `whole` voucher after the fact when a card
states no sum. **A weight is read once on a machine, and never again while its bytes
stand** — nothing a page asks costs a reading of a hundred gigabytes.

When a card states no sum, the file's own header says whether it is whole, in whichever
dialect it keeps:

- **safetensors** (`safetensorsComplete`): the eight bytes that open the file count its
  json header; the furthest `data_offsets` end the header names must end inside the file.
  A figure past any conceivable file (`1<<48`) is refused before it is added to anything.
- **GGUF** (`ggufComplete`): magic, version, counts, metadata key-values (four-byte type
  tags, thirteen type widths, arrays walked), then tensor records; the data starts at the
  header's end padded to the alignment the file names (32 when it names none), and the
  furthest tensor offset must end inside the file. Little-endian on every platform; a
  host that reads the other way answers honestly that nothing was stated.
- **Neither dialect** (a config, a tokenizer): its length is what it can be asked, and
  that was asked already.

`integrityOk` asks the size the card states, then the sum (lower-cased, `sha256:` prefix
stripped), then the header. A file that came down and does not answer is refused:
"the file that came down does not match the sum its card states" / "the file that came
down is not whole".

Beside the room's records, the module keeps its own small files in the weights room:

| File | What stands in it |
| --- | --- |
| `.chosen-quants.json` | Which precision of a model a person last asked for. |
| `.ui-prefs.json` | The page's switches (§ 10). |
| `.run-timings.json` | The timings ledger (§ 11). |
| `.hf-tree-<repo>.json` | A repo's file listing, kept beside the weights it describes. |

---

## 4. Fetching weights

### 4.1 Where a file comes from

`downloadUrl`: a row with a `civitaiVersion` comes from
`https://civitai.com/api/download/models/<version>`; an `hf:`-spelled file from
`https://huggingface.co/<repo>/resolve/main/<path>`; anything else from the row's repo the
same way. The fetch rides `ols::platform::curlFetch` (spec.md §11) with the key that
belongs to the address: `CIVITAI_API_KEY` for civitai.com, `HF_TOKEN` for huggingface.

### 4.2 Listings and shards

**Labelling note — design of record, not built here (measured 2026-12-11).** The
`hf:<repo>/<path>` spelling and the `-00001-of-` shard expansion described below are
predecessor behaviour, designed in the recovered `ImageService.cpp` under
`~/recovered/ols-source/` (its slot-name helpers around lines 1296 to 1336; its
`expandShards` around lines 1431 to 1457) — and this tree carries no code for either:
`git grep` under `src/` for `hf:`, `00001-of` and `shard` returns zero hits.

A repo's tree is fetched once (`https://huggingface.co/api/models/<repo>/tree/main?recursive=true`)
and kept in `.hf-tree-<repo>.json`; a listing that stopped halfway is taken away rather
than left to answer wrong. A slot naming `-00001-of-` expands through that listing to
every piece of its family (`.safetensors` and `.gguf` sets are both split the same way),
sorted, and every piece is fetched and proved.

### 4.3 Rounds

A file comes down in rounds of `kFetchSliceSeconds` = 20 seconds each, every round
resuming from the bytes already down — so a stop is believed inside twenty seconds and a
bar has something to read while thirty gigabytes arrive. Five rounds that carry nothing
give the file up on. What arrived stays where it arrived: the next round — today or after
a restart — continues from that byte. Each round stands its numbers on the job's record
(`bytes`, `total_bytes`, `speed`, `avg`, `file`) and pushes a `fetch` event.

### 4.4 The download job

`POST /api/models/<id>/download` (body may name `quant`). The job walks the model's files
as the chosen form stands them; a file that already stands proved is passed over without
being read. Sizes and sums for a file not yet here are read from the repo's listing (the
`lfs` block, when it ships one, states both and wins). A stopped fetch says so and where
it stopped: "the fetch was stopped; what is down stands where it is and the next fetch
continues from that byte".

---

## 5. Opening a model

What opens a model in this tree is one door: `POST /api/image/model/load`
(`imagesvc.cpp:855`, handler `imagesvc.cpp:2358-2367`), answered by `Store::load`
(`imagesvc.cpp:1220-1371`). There is no `openContext` symbol in the tree and no second
road that makes a model resident. The law the door keeps, each claim with its witness:

- **The card must be named, and the file must stand.** An id no card carries is refused
  in words (`imagesvc.cpp:1223-1233`); the file's presence is a server-side fact checked
  before the engine is asked anything, and a missing file moves the card and says so
  (`imagesvc.cpp:1235-1246`).
- **The container is refused before anything is resident.** `can_open` goes first, and a
  non-GGUF path — a `.safetensors`, say — is turned away by name: the engine refuses it
  with "safetensors-era containers are not carried; the engine reads GGUF only"
  (`imagesvc.cpp:1261-1271`; the refusal at `engine.cpp:210-233`, its sentence at
  `engine.cpp:216-219`, the GGUF magic check at `engine.cpp:226-231`). With no engine
  standing the same call answers the not-standing sentence, never a crash
  (`imagesvc.hpp:207-209`).
- **The rung list is the engine's, rebuilt per file.** The card's dropdown is rebuilt
  from the standing file through `iea_quant_count`/`iea_quant_at`, keeping only the rungs
  the engine says it can run right now (`imagesvc.cpp:1273-1285`); the engine's table
  offers two rungs, native and q2 (`engine.cpp:262-277`, native-or-q2 at `engine.cpp:276`,
  the supported flag at `engine.cpp:312`). A quant the engine did not just offer is
  refused in words naming what it can (`imagesvc.cpp:1287-1307`); absent, or "as shipped",
  is native — and NULL, never the word, crosses the seam (`imagesvc.cpp:1289, 1344`; the
  law at `engine_api.h:113-127`).
- **One model stands at a time.** The engine states no window, so this server holds one
  (`imagesvc.cpp:1034-1043, 1309-1312`); a full window releases the least-recently-used
  IDLE model — never the in-use card, never one a job is drawing on
  (`imagesvc.cpp:1313-1339`, release at `imagesvc.cpp:556-575`) — and when nothing idle
  can leave, the refusal names the window instead of dropping a model the page is using
  (`imagesvc.cpp:1330-1337`). There is no heap-fraction eviction law in this tree.
- **What stands is read back from the engine.** vram and the quant in use come from
  `iea_loaded_info`, `holds` is recomputed from residency plus the file check, and the
  moment is stamped (`imagesvc.cpp:1350-1361`); the load's own cost goes to the timings
  ledger (`imagesvc.cpp:1362-1369`, § 11).
- **Letting go.** `POST /api/image/model/unload` (`imagesvc.cpp:856`, handler
  `imagesvc.cpp:2368-2373`) returns one card's memory and keeps the files
  (`imagesvc.cpp:1373-1408`); a card a job is drawing on cannot be released under it
  (`imagesvc.cpp:1398-1405`), and a card with nothing resident answers in words that
  there is no memory to return (`imagesvc.cpp:1387-1397`). The page-name door
  `POST /api/unload` (`imagesvc.cpp:878, 2313-2320`) is the same trade.

**Predecessor surface, not in this tree.** This section used to tell an `openContext`
story — slot tables (`model`, `clip_l`, `clip_g`, `t5xxl`, `diffusion_model`, `vae`,
`llm`, `llm_vision`, `audio_vae`), a device law (hip/vulkan preferred, cpu on ask,
`CPU_RNG` for the video model), a flash-attention cutoff at compute 7.5, a vram budget
of the card's GiB minus four, three-quarters-of-heap eviction, a streaming-recipe retry
(`params_backend "*=cpu"`), and a shared `ols::deviceCard()` mutex with the voice
engine. None of it stands here, measured this session: none of the names the story
stands on — `openContext`, `ols::deviceCard()`, `CPU_RNG`, `params_backend` — exists
under `src/`, and `Store::load` read whole (`imagesvc.cpp:1220-1371`) carries no device
choice, no budget and no retry recipe. A card is one GGUF file from the
weights-directory scan (`imagesvc.cpp:896-926`); the engine enumerates devices and
reports them, and nothing else (`engine.cpp:235-260`); residency is this server's own
per-Store table (`imagesvc.cpp:472-523`). The old story is design of record for a later
engine unit — it is not a description of this product, and nothing here promises it.

---

## 6. The card and the line

**Labelling note — predecessor behaviour, with this tree's worker named (measured
2026-12-11).** The turnstile this section names — `gJobOrder`, `waitForTurn`, the reorder
door — is predecessor behaviour, none of it living in this tree (`git grep` over `src/` and
`web/` returns zero hits for `gJobOrder` and `waitForTurn`, and no reorder door stands in
the door table at `src/servers/imagesvc.cpp:852-884`). What does stand is one worker,
`Store::run` (`imagesvc.cpp:1712-1828`), which claims a queued job only when its model is
already resident (`imagesvc.cpp:1734-1735`) — so a queued job whose model was never loaded
waits forever, the worker never loading for a job, and no generation has ever completed on
the live box (§ 16 records the capture); even with a model resident the generate door
refuses, `iea_generate` answering "the sampler graph does not stand yet; the engine holds
weights but cannot run them" and returning -1 (`src/engine/engine.cpp:461-483`).

One render works on the card at a time, whatever model it stands for. The order a
generate job keeps in `gJobOrder` is the line it stands in: whoever reaches the head of
the standing generate jobs while the card is free is the one that goes
(`waitForTurn`), and the job holds the card the moment it sees its turn — before it lets
the lock go — so two waiters never cross the head together. A stop asked while standing
is believed there: the engine is never started for a picture nobody wants.

`POST /api/jobs/reorder` `{id, shift}` moves a **queued generate** job inside the line —
it trades places with the job `shift` steps away. Anything else (not queued, not a
generate, moving past either end) is refused at the door: "that job does not stand in the
line, or cannot move that far".

`GET /api/jobs` stamps each generate job with `queue_pos`: **0** stands on the card, the
queued ones are numbered **1..** in the order they will go, whether or not anyone is on
the card this instant.

---

## 7. The run

`POST /api/generate` — and its studio-name twin `POST /api/image/generate`
(`imagesvc.cpp:857` and `imagesvc.cpp:879`; both handled at `imagesvc.cpp:2374-2382`) —
takes a json body, enqueues one job, and answers 200 with `{"job_id": "j<N>"}`; the id is
`"j"` plus a per-boot sequence (`imagesvc.cpp:1447-1448`). This is a receipt, not a
picture: no engine-driven run has ever produced a file on this tree, because the engine's
generate refuses — `iea_generate` answers "the sampler graph does not stand yet; the
engine holds weights but cannot run them" and returns -1 (`engine.cpp:461-483`; § 6
records the live capture).

The body's fields — the whole set the door reads (`Store::enqueue`,
`imagesvc.cpp:1410-1513`):

| Field | Law | Witness |
| --- | --- | --- |
| `prompt` | required, non-empty string; nothing else is defaulted in | `imagesvc.cpp:1417-1421` |
| `kind` | `"still"` or `"clip"`, default still | `imagesvc.cpp:1422-1428` |
| `model` | required; must name a card the store holds | `imagesvc.cpp:1429-1445` |
| `negative` | optional string | `imagesvc.cpp:1460-1462` |
| `width` / `height` | optional numbers; the `size` string `"WxH"` is read too, and an unparsable one leaves the defaults | `imagesvc.cpp:1464-1478` |
| `steps` / `guidance` / `seed` | optional numbers, taken as given | `imagesvc.cpp:1479-1484` |
| `reference` | one optional plain name, kept underneath the refs directory; a path, an absolute name, or a name not on disk is refused | `imagesvc.cpp:1486-1503`; name law `imagesvc.cpp:123-155` |

Absent numbers keep the run-params defaults: 512 × 512, 20 steps, guidance 7.0, seed 0
(`imagesvc.cpp:443-447`). The output name is the job's under the outputs directory —
`<job>.png` for a still, `<job>.mp4` for a clip — and the full path is what the engine is
handed, because the server owns the directory (`imagesvc.cpp:1505-1507`;
`engine_api.h:152-154`).

**No range law stands.** `enqueue` validates no side, no step count, no guidance and no
batch: the numbers that arrive are the numbers the run params carry
(`imagesvc.cpp:1464-1484`), and no refusal sentence for an out-of-range ask exists
anywhere in the tree. The bounds an earlier revision of this file carried (sides 64..4096,
steps 1..150, guidance 0..100, batch clamped to 16, frames 5..243, "0 answered as 1.0")
describe the predecessor, not this door; § 15 records which of those numbers stand
anywhere today.

**Fields the door does not read.** `count`, `frames`, `fps`, `strength`, `references`
(the plural), `tiling`, `cache`, `sage_attn`, `cpu` and `quant` ride no part of the run:
`enqueue` reads exactly the fields the table above names and ignores anything else
(`imagesvc.cpp:1410-1513`). The page's three switches (`tiling`, `sage_attn`, `cpu`) are
kept by the prefs store (`imagesvc.cpp:1648-1658`) and never reach the engine; the form
is a load-time law (§ 2, `Store::load`), not a run field.

**The worker.** One worker, `Store::run` (`imagesvc.cpp:1712-1828`): it claims a queued
job only when that job's model is already resident (`imagesvc.cpp:1731-1738`) — so a
queued job whose model was never loaded waits forever, the worker never loading for a
job (§ 6). The engine call runs with the store lock released (`imagesvc.cpp:1773-1778`).
Success is claimed only when the output file actually stands in the outputs directory
(`imagesvc.cpp:1790-1796`); a success with no file fails with the server's own named
sentence (`imagesvc.cpp:1811-1815`); a nonzero return fails with the engine's own
sentence verbatim (`imagesvc.cpp:1817-1820`), and a job the cancel door had moved to
"cancelling" ends cancelled, not failed (`imagesvc.cpp:1821`).

**Progress.** The seam carries a progress callback (`engine_api.h:145-150`); the server's
thunk stores percent/stage/seq under the running job's own mutex
(`imagesvc.cpp:531-541`) and `GET /api/image/jobs` merges it onto the running job's row
(`imagesvc.cpp:1054-1087`). What the callback would report is the engine's word, relayed
verbatim; since `iea_generate` refuses, no progress is produced today. The predecessor's
progress-ladder story — ladders per phase, a window of steps × pictures — has no code
here and is not described further.

**Stopping.** `POST /api/image/job/cancel`, or the page's `POST /api/jobs/<id>/cancel`
(`imagesvc.cpp:2383-2388`): a queued job is cancelled at once, its run params dropped
(`imagesvc.cpp:1528-1534`); a running job takes the engine's cooperative cancel and moves
to "cancelling", the generate's own return deciding the end
(`imagesvc.cpp:1536-1542`); an already-ended job is refused in words naming its state
(`imagesvc.cpp:1520-1524`); an unknown id is refused (`imagesvc.cpp:1544-1545`). The
batch-position semantics a reader may remember — stops believed from the next picture —
describe the predecessor; nothing here divides a run into pictures.

---

## 8. What a run leaves on disk

What stands, and all that stands: a run's target is a file the server names under the
outputs directory — `<job-id>.png` for a still, `<job-id>.mp4` for a clip
(`imagesvc.cpp:1457-1459`) — handed to the engine as the full path, because the server
owns the directory and the gallery law stays with it (`engine_api.h:152-154`). When the
engine returns success the server verifies the file actually stands before claiming the
job done, and the job's record carries the output's name (`imagesvc.cpp:1742-1749`,
`imagesvc.cpp:1958`); a success with no file on disk fails the job with the server's own
sentence (`imagesvc.cpp:1763-1767`).

The gallery then answers what the outputs directory holds — it is a listing of the room,
not a ledger beside it: a directory scan, newest write first, one row per file carrying
`id` (the file name), `file`, `bytes` when the OS stated one and `created` from the write
time, `unreadable` standing in where a fact was refused (§ 12, `imagesvc.cpp:1080-1113`).

**What does not stand, named so no reader comes looking for it.** No per-output record
file: nothing writes a `gen-<job>-<n>.png.json` (or any `.json`) beside an output, and
the field list an earlier revision of this section carried (`model, name, width, height,
prompt, steps, seed, references, quant, device, machine, vram_bytes, sampler, scheduler,
tiling, ms, open_ms`) describes no file this tree writes. No clip part family: the
`.avi` / `.raw.avi` / `.poster.png` / `.preview.apng` / `.wav` suite, the byte-for-byte
AVI writer, the motion number and the frames/audio laws that came with it are
predecessor surface with no code here — a clip run names a `.mp4` target and nothing
else (`imagesvc.cpp:1458`). No room-depth law: no ceiling, no trim pass, no
`OLS_GALLERY_MAX` — the gallery lists what stands and keeps no count of how much that
is (measured this session: no gallery-ceiling or trim symbol stands under `src/`; § 15).
And no exception law beyond the worker's own end-states: a job ends done, failed or
cancelled from the generate's return (`imagesvc.cpp:1742-1774`), never from a caught
exception becoming the job's error.

And the standing fact over all of it: on this tree no run has ever left a file on disk,
because `iea_generate` refuses until the sampler graph lands (`engine.cpp:461-483`).
This section states the law a finished run will write by when that day comes; today no
run writes it.

---

## 9. Kept pictures (refs)

The refs room is the Store's own directory (`Store::Paths::refs`,
`imagesvc.hpp:254-261`), and what stands in it is a copy law, not a library. The
room's door is `POST /api/refs` (`imagesvc.cpp:2419-2456`), and it answers the TWO
hands the page keeps pictures with — the promote hand names a kept render, and the
browser hand carries its own bytes.

- The promote hand: `{"source": "<name>"}` promotes one kept render — the name must
  be a plain file name of something already standing in the outputs directory
  (`imagesvc.cpp:2425-2426` → `Store::ref_add`, `imagesvc.cpp:1886-1914`): the name
  law first (`imagesvc.cpp:1889-1892`), then "no kept render is named ..." for
  anything the outputs directory does not hold (`imagesvc.cpp:1895-1898`), then the
  copy, an existing destination overwritten (`imagesvc.cpp:1906-1912`). The refusal
  words an earlier revision of this section quoted — "what to keep was not named",
  the 2 MB cap, the png/jpg/webp law — belong to the predecessor; this tree's words
  are the ones quoted here and at `imagesvc.cpp:1890-1897`.
- The browser hand: `{"name": ..., "image_b64": ..., "format": "jpg"}` keeps, under
  the name the page gave, in the same room, the bytes the page's browser import
  carries (`web/app.js:4136-4140`) — `Store::ref_add_bytes`
  (`imagesvc.cpp:1916-1964`): the same name law first, then the base64 decode in its
  two facts — not base64, and base64 that decoded to no bytes — then the write, an
  existing name overwritten, the promote hand's copy law. The decode stands at
  `imagesvc.cpp:164-192` under the voicesvc precedent (`voicesvc.cpp:100-134`); the
  fleet HTTP layer parses buffered requests and has no multipart decoder, so the
  bytes travel base64-encoded within the transport's body cap (the page's budget at
  `web/common.js:803`, the server's 1 MiB). The format field is read and kept to the
  one shape the page's import writes, jpg; a body naming any other is refused in
  words. The source hand answers first when a body names both.

- Both POST hands answer the refs document, `{items: [...]}`
  (`imagesvc.cpp:2452-2455`) — the shape the page's two keep readers take
  (`web/app.js:3692` and `web/app.js:4149`) — where the generic POST ok answer stands
  for every other door. That answer is this door's alone; the generic answer carries on
  for the rest.
- `GET /api/image/refs` answers the bare array (`imagesvc.cpp:2200-2203`);
  `GET /api/refs` answers `{items: [...]}` (`imagesvc.cpp:2324-2327`; `refs_doc`,
  `imagesvc.cpp:1880-1884`). Each row is what the directory scan saw: `id` and `file`
  (the file name), `bytes` and `since` when the OS stated them, `unreadable` standing
  in for a fact it refused (`imagesvc.cpp:1163-1185`). No `name`, `created`, `source`
  or `url` field stands on any row, and no newest-first sort law stands — rows answer
  in the directory's own order.
- Deletion names one file and names it plainly: `POST /api/image/ref/delete`
  `{"id": ...}` (`imagesvc.cpp:2401-2406`) and the page's `DELETE /api/refs/<name>`
  (`imagesvc.cpp:2553-2580`) both land on `Store::delete_ref`
  (`imagesvc.cpp:1579-1606`): an illegal name in its own words, a legal-and-absent
  name in its own different words, and the removal itself reported from the OS.
- A run takes references by one field: `reference`, a single plain name that must stand
  in the refs directory when the run is queued (`imagesvc.cpp:1486-1503`); the name law
  refuses paths, absolutes and parent steps (`imagesvc.cpp:123-155`).

**What does not stand.** The pick-a-file-that-is-already-here door the old wording
weighed stays unlanded: nothing on this tree serves it, and the page's import hands
the server bytes, not a path. No format law beyond the jpg the browser hand keeps
(the predecessor's png/jpg/webp law does not stand), no size cap beyond the
transport's body cap, no "newest 24" retention, no clip-poster rule —
none of those symbols or limits stands under `src/` (§ 15). And no `resolveReference`
chain: a reference resolves nowhere but the refs directory; the outputs fallback, the
clip poster/preview lookup and the absolute-path answer are predecessor behaviour, and
absolute names are refused by the name law, not resolved.

---

## 10. The switches (prefs)

Kept on the server so a page reload shows the same page: `tiling`, `sage_attn`, `cpu`
(booleans, stored as "1"/"0" in `.ui-prefs.json`) and `model` (the last model chosen,
which must be one this machine knows). A run that names none of the switches takes the
switch the page left standing — a switch that only works when a run happens to name it is
a switch the page should not be asked to leave standing.

- `GET /api/prefs` → `{"tiling": bool, "sage_attn": bool, "cpu": bool, "model": str}`.
- `POST /api/prefs` takes any of them; a switch this machine does not keep, or a value
  worded no way a switch speaks, is passed over rather than answered as a failure.
  Nothing touched → the door answers the refusal.

---

## 11. What a run costs (timings)

What stands is a ledger, not a statistics engine. The file is the Store's `timings`
path — the prefs file's directory plus `timings.json` when nothing better is named
(`imagesvc.cpp:909-911`) — and every row is appended verbatim as it happened
(`Store::append_timings_row`, `imagesvc.cpp:2007-2042`): no key, no aggregation, no row
ceiling, no eviction. Two pages of rows stand in it:

- **loads** — one row per successful model load: `{model, ms, at}`, `ms` measured
  around the whole `Store::load` call (`imagesvc.cpp:1174, 1314-1321`).
- **generations** — one row per run that finished with its picture on disk:
  `{model, steps, width, height, ms_per_step, at}`, filed only inside the success
  branch, only when steps were asked and the output file stands
  (`imagesvc.cpp:1742-1761`). A cancelled or failed run is therefore never filed —
  the law the predecessor's ledger kept, kept here by construction.

`GET /api/timings` (`imagesvc.cpp:877, 2234-2237`) answers
`{generations: [...], loads: [...]}` (`Store::timings_doc`,
`imagesvc.cpp:1982-2005`): the rows as they stand in the file, in file order — oldest
first — with no `row_count`, no mean/min/max columns and no per-setting grouping. The
answer contains what was run and nothing else; no door invents a number.

**Predecessor surface, not in this tree.** The ledger an earlier revision described —
`.run-timings.json`, a 400-row ceiling (`kMaxTimingRows`), oldest-touched eviction, a
`kind|model|settings` key carrying sides, steps, guidance, form, solver, grid, cache,
tiling, device, sage switch, batch, reference count and clip length with the seed
deliberately out, and `count/mean_ms/min_ms/max_ms/last_ms/mean_ms_per_step/
mean_ms_per_picture` columns newest-first — stands nowhere: measured this session, none
of those symbols exists under `src/` (§ 15), and the file this tree writes is
`timings.json` beside the prefs, rows appended and never keyed.

---

## 12. The gallery

The gallery is a listing of the outputs directory, not a ledger beside it (§ 8): every
answer scans the room, and a row is a file with what the OS would say about it. Two
doors list it, two take it down, and the name law below is the one rule every door that
names a file shares.

**One listing law, two envelopes.** Rows come from `Store::gallery_rows`
(`imagesvc.cpp:1128-1161`): a scan of the outputs directory (`imagesvc.cpp:1131`, the
scan law itself at `imagesvc.cpp:260-307`), sorted newest-write-first by the write time
each row carries (`imagesvc.cpp:1133-1135`), one row per regular file — `id` and
`file`, both the file's own name (`imagesvc.cpp:1150-1151`), `bytes` when the OS stated
one and `created` from the write time when it stated one (`imagesvc.cpp:1152-1155`),
and `unreadable` standing in where a fact was refused (`imagesvc.cpp:1156-1157`). No
row carries a `url`: the address a picture is fetched from is built page-side (§ 14,
`web/app.js:3268-3270`), and no `/files/` door stands in this tree — the door table
(`imagesvc.cpp:852-884`) carries none.

- `GET /api/gallery?limit=&offset=` — the page's door (`imagesvc.cpp:2312-2323`):
  `limit` is the count, `offset` the skip; the answer is `Store::gallery_doc`
  (`imagesvc.cpp:1841-1855`), `{items: [...], total: N}`. The window is named by the
  ask and not stated back — the answer carries no offset field, and § 16 records the
  divergence from the predecessor's answer.
- `GET /api/image/gallery?before=&page=` — the studio's own door
  (`imagesvc.cpp:2212-2223`): `before` cuts the listing at a write time (rows at or
  after it are skipped, `imagesvc.cpp:1141-1142`), `page` is the count, and a count of
  zero or fewer takes the default 20 (`imagesvc.cpp:1137`); the answer is the bare
  array (`imagesvc.cpp:1115-1126`).
- A failed directory read answers `{"error": ...}` with the OS's own sentence at both
  doors (`imagesvc.cpp:1120-1124` and `imagesvc.cpp:1846-1850`): a listing that could
  not be read is never an empty listing.

**`total` is the whole room's count, stated from the listing** (`imagesvc.cpp:1136`): a
reader that took a shorter window can say what it left out rather than look like it had
seen everything.

**What one answer costs.** Every answer enumerates the whole outputs directory and
stats every regular file in it (`imagesvc.cpp:1131`, through the scan law at
`imagesvc.cpp:260-307`), then sorts the whole listing (`imagesvc.cpp:1133-1135`); the
offset skip (`imagesvc.cpp:1143-1146`) and the page count (`imagesvc.cpp:1147-1148`)
choose only how many rows get built. The work grows with the room, not the window, and
no file's content is read at any depth: a row carries stat facts and nothing else. (The
claim an earlier revision carried — that a gallery of ten thousand pictures costs the
same handful of reads per page as one of forty — is not what the code does, and is
gone.)

**By name.** `GET /api/gallery/<name>` scans the outputs directory and takes the row
whose name equals the asked name exactly (`imagesvc.cpp:1857-1878`; the match at
`imagesvc.cpp:1866-1867`); a name the directory does not hold is refused in words
(`imagesvc.cpp:2523-2528`). There is no lookup behind each ending a record can hang
under: a record's `id` is the file's own name (`imagesvc.cpp:1150`), so one exact name
is the whole key.

**Down.** `DELETE /api/gallery/<name>` removes one file (`imagesvc.cpp:2532-2540`),
and `POST /api/image/gallery/delete {"ids": [...]}` removes as many files as it names
(`imagesvc.cpp:2389-2400`); both land on `Store::delete_outputs`
(`imagesvc.cpp:1548-1577`): the name law first, then a legal-and-absent name answered
as its own fact (`imagesvc.cpp:1564-1567`), then the removal reported from the OS
(`imagesvc.cpp:1569-1574`). What a deletion does not also take — the output's record
file, a clip's parts — stands nowhere to take: § 8 records that no per-output record
file and no clip part family exist in this tree.

**The name law.** Every door that names a file checks the name with `name_is_plain`
(`imagesvc.cpp:123-155`): empty, carrying a NUL, absolute (`/`-first), carrying a
colon (a drive letter), carrying a separator (`/` or `\`), and carrying a parent step
(`..`) are each refused in their own words, and legal-and-absent is a different fact
answered elsewhere — the file door's worked form at `imagesvc.cpp:2102-2109`. The
symbol an earlier revision named here — `safeItemName` — stands nowhere (measured this
session: zero hits under `src/` and `web/`), and the "no dot at the start" rule it was
credited with is not a rule this tree enforces: `name_is_plain` reads no leading dot.

---

## 13. The module's hands (Store, imagesvc.hpp)

The module's public surface is not a header named for the predecessor. § 0 records
`src/ImageService.h` absent, and measured this session the tree carries no
`ImageService.*` and no `webui/` at all (`git ls-files` returns neither). What stands
is `Store` and the `Engine` seam, both in `src/servers/imagesvc.hpp`, behind the door
table the daemon registers.

**Standing the module up.** fleet-control builds one `Store` over its paths and the
engine seam (`control_server.cpp:634-639`), registers every door
(`control_server.cpp:768`, the wiring at `imagesvc.cpp:2587-2625`), and starts the one
worker thread (`control_server.cpp:823-824`, the loop at `imagesvc.cpp:1712-1828`).

**The hands the doors call** — each with its witness:

| Hand | What it answers | Witness |
| --- | --- | --- |
| `cards()` and `models_doc()` | The card table and its `{models: [...]}` envelope; `holds` is computed here and nowhere else | `imagesvc.hpp:270-273`; implementations `imagesvc.cpp:1007-1023` and `imagesvc.cpp:1835-1839`; the row shape `imagesvc.cpp:981-1003` |
| `residency_json()` | What stands resident and the release order, window 0 stated | `imagesvc.hpp:274`; implementation `imagesvc.cpp:1025-1047` |
| `jobs_json()` and `job_doc()` | The queue, newest first, with the running job's live progress merged on; one record by id | `imagesvc.hpp:275` and `imagesvc.hpp:304`; implementations `imagesvc.cpp:1049-1102` and `imagesvc.cpp:2044-2063` |
| `gallery_json()`, `gallery_doc()`, `gallery_named()` | § 12's three answers | `imagesvc.hpp:285` and `imagesvc.hpp:293-294`; implementations at § 12's cites |
| `refs_json()`, `refs_doc()`, `ref_add()`, `delete_ref()` | § 9's room | `imagesvc.hpp:286`, `imagesvc.hpp:295-296`, `imagesvc.hpp:316`; implementations `imagesvc.cpp:1163-1185`, `imagesvc.cpp:1880-1884`, `imagesvc.cpp:1886-1914`, `imagesvc.cpp:1579-1606` |
| `prefs_json()`, `prefs_doc()`, `set_prefs()`, `select()` | § 10's switches and the in-use card | `imagesvc.hpp:287`, `imagesvc.hpp:302`, `imagesvc.hpp:317`, `imagesvc.hpp:310`; implementations `imagesvc.cpp:1187-1202`, `imagesvc.cpp:1966-1980`, `imagesvc.cpp:1608-1710`, `imagesvc.cpp:1204-1218` |
| `load()` and `unload()` | § 5's one door each way | `imagesvc.hpp:311-312`; implementations `imagesvc.cpp:1220-1371` and `imagesvc.cpp:1373-1408` |
| `enqueue()`, `cancel()`, `delete_outputs()` | § 7's receipt and stop, § 12's down hand | `imagesvc.hpp:313-315`; implementations `imagesvc.cpp:1410-1513`, `imagesvc.cpp:1515-1546`, `imagesvc.cpp:1548-1577` |
| `timings_doc()` and `append_timings_row()` | § 11's ledger, answered and appended | `imagesvc.hpp:303` and `imagesvc.hpp:343`; implementations `imagesvc.cpp:1982-2005` and `imagesvc.cpp:2007-2042` |
| `resolve_file()` | The file door's name law, kinds outputs/refs/weights | `imagesvc.hpp:329-330`; implementation `imagesvc.cpp:2065-2110` |
| `run()` and `stop()` | The worker and its halt | `imagesvc.hpp:321-322`; implementations `imagesvc.cpp:1712-1828` and `imagesvc.cpp:1830-1833` |
| The `Engine` seam | `open`, `close`, `stands`, `why_not`, and the ABI calls `can_open`, `device_count`, `device_at`, `quant_count`, `quant_at`, `load`, `unload`, `loaded_info`, `generate`, `cancel`; loaded, never linked, and absence a reported state | `imagesvc.hpp:178-245`; the not-standing sentence the card carries, answered when no library opens (`imagesvc.cpp:611-618`) |
| `doors()`, `DoorSpec`, `register_doors()` | The table IS the surface; one handler per unique path, the verb gate inside | `imagesvc.hpp:111-116` and `imagesvc.hpp:336`; the table `imagesvc.cpp:852-884`; the wiring `imagesvc.cpp:2587-2625` |

The constructor keeps one fact of the old story under a new name: it reads and applies
the persisted prefs and creates no directory (`imagesvc.cpp:927-945`) — directories come
into being with the first thing written into them (`imagesvc.cpp:1645`,
`imagesvc.cpp:1851`, `imagesvc.cpp:1936`).

**Predecessor surface, not in this tree.** The table this section used to carry
described the predecessor's `ImageService.h` — a constructor and every hand the doors
called: `modelsJson`, `statusJson`, `devicesJson`, `known`, `startJob`, `jobsListJson`,
`jobStateJson`, `cancelJob`, `reorderJob`, `streamEvents`, `timingsJson`, `galleryJson`,
`galleryItemJson`, `removeOutput`, `refsJson`, `addRef`, `addRefBytes`, `removeRef`,
`lastRefError`, `prefsJson`, `setPrefs`, `unload`, `file`, `engineError`, `setHfToken`,
`setCivitaiKey`. Measured this session (git grep over `src/` and `web/`): no
declaration or definition of any of them stands in shipped code. Nineteen of the names
return zero hits in either tree; `statusJson`, `startJob`, `cancelJob` and
`streamEvents` answer only in test comments that name the predecessor
(`src/tests/test_ols_voice_conf.cpp:30`, `src/tests/test_ols_voice_conf.cpp:184-186`,
`src/tests/test_ols_voice_conf.cpp:272`, `src/tests/test_webhygiene.cpp:268`) or only
as page-side functions that are not these hands (`startJob` in `web/app.js:2716`,
`streamEvents` in `web/common.js:961`). Two names survive under their own spellings
with things they name: `unload` as `Store::unload` (`imagesvc.hpp:312`), and the
`file(kind, name, ...)` hand as `resolve_file` (`imagesvc.hpp:329-330`) behind the
`/api/image/file` door (`imagesvc.cpp:2224-2275`). The question the `known(id)` hand
asked — is this id one this machine knows — is answered inside the run's own card walk
(`imagesvc.cpp:1436-1445`) rather than by a hand of its own. The download-key hands
have no counterpart anywhere: no download door stands (matrix §E), and no key symbol
stands under `src/`.

### The job record, whole

One job stands as the `Job` struct (`imagesvc.hpp:154-169`): `id`, `model_id`, `kind`
(`still` or `clip`), `state` — one of `queued`, `running`, `cancelling`, `done`,
`failed`, `cancelled` (`imagesvc.hpp:158`) — `percent`, `stage` (the engine's word,
relayed verbatim), `output` (the file name once it exists), `error` (the engine's
sentence when the job failed), `seq` (monotonic per boot, the page's dedupe key),
`created` (ISO-8601 UTC seconds), `request` (the ask kept verbatim for the
measured-cost row), and the instant the engine took it. What the doors answer is
narrower than what the struct keeps: the queue rows and the one record answer `id`,
`model_id`, `kind`, `state`, `percent`, `stage`, `output`, `error`, `seq`, `created`
(`imagesvc.cpp:1051-1062` and `imagesvc.cpp:1951-1962`), with the running job's
`percent`, `stage` and `seq` merged from the live-progress record
(`imagesvc.cpp:1046-1050`). The fields an earlier revision of this section carried —
`ended_at`, `elapsed_ms`, `notes[]`, `done`/`max`, `urls[]`, `settings`, `queue_pos`,
and a download's `bytes`/`total_bytes`/`speed`/`avg`/`file` — stand on no field of
the struct and answer on no door; § 6 records `queue_pos` as predecessor vocabulary.

### The event stream

No event stream stands in this tree. `GET /api/jobs/<id>/events` answers 403
CapabilityUnavailable with "no event stream stands behind this server; the record door
answers the job's state", and the refusal names its own fallback — ask the record
until the state ends (`imagesvc.cpp:2371-2378`). Progress is polled, not streamed, by
the server's own design: the response type is buffered and dumped once
(`imagesvc.hpp:27-31`), and the page does exactly that — it polls the record door
every two seconds, bounded, and feeds each ending into its own event handling
(`web/app.js:2621-2677`). The frame vocabulary an earlier revision of this section
carried — `progress`, `image`, `video`, `fetch`, `error`, `cancelled` over SSE — is
predecessor surface; the page's handling still names those endings because it builds
them from the record's own state words (`web/app.js:2640-2675`).

---

## 14. The webui (web/app.js)

The studio page is `web/imagegen.html`, which boots `web/app.js` after the credential
gate, alongside `common.js` and `config.js` (`web/imagegen.html:533-534`,
`web/imagegen.html:541`, `web/imagegen.html:557`); the predecessor's `webui/app.js` is
absent (§ 0 records it, and this tree carries no `webui/` directory). What the page
does, hand by hand, each with its witness:

- **Picks a model from the cards.** It reads `/api/models` (`web/app.js:3144`) and
  draws one card per record (`web/app.js:655-724`); tapping a card puts that model in
  use by writing the page's prefs (`web/app.js:1174-1191` → `web/app.js:132-136`), not
  by asking the select door — no script under `web/` calls `/api/image/model/select`
  (measured: zero hits). The card face reads fields the shipped door does not answer —
  `specialty` (`web/app.js:683-688`), `steps`/`guidance`/`negative`
  (`web/app.js:689-697`), the `on_disk`/`unchecked` state words (`web/app.js:702-708`)
  — predecessor vocabulary; `card_json` answers `id`, `name`, `file`, `quant`,
  `quants`, `holds`, `in_use`, `vram_mib` and the conditional `since`/`why_not`/
  `unreadable` (`imagesvc.cpp:981-1003`), so those reads come back empty and the card
  degrades to name, holds and in-use marks.
- **Types the ask and turns the switches.** The ask is built at `web/app.js:1229-1254`
  and handed to `POST /api/generate` (`web/app.js:2716-2724`, `web/app.js:2754`); the
  three switches (`tiling`, `sage_attn`, `cpu` — `web/app.js:65-67`) are kept through
  `POST /api/prefs` (`web/app.js:132-136`) and never reach the engine (§ 7, § 10).
  The door reads what § 7's table names and nothing else: the negative prompt
  travels under the contract's name at both ends — the page posts it as `negative`
  (`web/app.js:1234`, and the field's page-side readers at `web/app.js:1577`,
  `web/app.js:1615`, `web/app.js:2181` and `web/app.js:3752` carry the same name)
  and the door reads `negative` (`imagesvc.cpp:1460-1462`, the name
  `engine_api.h:156` gives it). The fork carried the page-side name as
  `negative_prompt`, which the door does not read, so every negative prompt the
  page asked for was dropped; dev-x1-wire-1 closed it and pinned it from both
  ends — `src/tests/test_webhygiene.cpp:1418-1450` holds the page script to the
  contract name, and `src/tests/test_imagesvc.cpp:575-616` sends the page's
  actual body through the door and reads the run's negative back through
  `Store::queued_negative`. And `count` (`web/app.js:1241-1244`), `references`
  plural (`web/app.js:1252-1254`), `strength` (`web/app.js:1256`) and
  `tiling`/`sage_attn` (`web/app.js:1250-1251`) ride no part of the run (§ 7).
- **Watches the line.** Standing jobs are watched through the page's pending cards and
  the machine's own monitor reading (`web/app.js:3081`). There is no reorder hand: no
  reorder door stands in the table (`imagesvc.cpp:852-884`), and `web/app.js` carries
  zero hits for the word (measured this session) — the reorder story § 6 marks
  predecessor has no page-side counterpart either.
- **Follows a run.** `streamJob` polls the job's record door every two seconds,
  bounded to three hundred reads (`web/app.js:2621-2677`), following the events door's
  403 prescription (`imagesvc.cpp:2500-2507`); each ending — done, failed, cancelled —
  is fed into the page's own event handling in the machine's words
  (`web/app.js:2640-2675`). A stop is `POST /api/jobs/<id>/cancel`
  (`web/app.js:1740-1743`).
- **Keeps pictures into the reference strip.** Two hands, one door: a kept render is
  promoted by name — `POST /api/refs {"source": ...}` (`web/app.js:3680` →
  `imagesvc.cpp:2425-2426` → `Store::ref_add`, `imagesvc.cpp:1886-1914`; § 9) — and
  the bytes the browser's import carries are kept as bytes: the page reads a picked
  file (`web/app.js:4047-4067`), shrinks it on a canvas ladder — 1280, 960, 704 —
  written as JPEG at quality 0.85 inside a body budget of one MiB
  (`web/app.js:4069-4140`; the budget at `web/common.js:803`), and posts
  `{name, image_b64, format}` (`web/app.js:4136-4140`, called from
  `web/app.js:4191` and `web/app.js:4251`) — and the door reads that body
  (`imagesvc.cpp:2427-2445` → `Store::ref_add_bytes`, `imagesvc.cpp:1916-1964`;
  § 9), keeping the bytes under the name the page gave and answering the refs
  document the page's keep-readers take (`imagesvc.cpp:2452-2455`). The upload
  decision the old wording left open is made: base64 body, because the page's
  import hands the server bytes, not a path.
- **Walks the gallery.** The room is filled rather than windowed: pages of 100
  (`web/app.js:42`) fetched in batches of six concurrent asks (`web/app.js:45`,
  `web/app.js:2976-3060`), the window named `?limit=&offset=` (`web/app.js:3064-3067`).
  The picture address the page builds is `/files/outputs/<file>`
  (`web/app.js:3268-3270`, `web/app.js:3275-3279`) — a road this server does not
  stand: no `/files/` entry exists in the door table (`imagesvc.cpp:852-884`,
  measured 2026-12-12), and no gallery record carries a `url` (§ 12); the
  poster/preview branch keys on `kind`/`preview`/`poster` fields no record carries
  (`web/app.js:3286-3293`). What the server does stand is the gated file door
  `GET /api/image/file?kind=outputs&name=<file>` (door row `imagesvc.cpp:866`,
  handler `imagesvc.cpp:2224`, law `Store::resolve_file`, `imagesvc.cpp:2065`) —
  but an `<img>` or `<a download>` cannot carry the Bearer token that door
  requires, and no cookie-credential mechanism exists anywhere in the tree, so the
  page cannot use that door from a picture tag either. Landing a `/files/` door is
  a decision, not a fix, and the decision stands open (preamble status note; its
  options recorded in the gap matrix); until the engine lands, no gallery picture
  can exist at all, so nothing the decision would serve can render.
- **Batches in runs of its own fill.** The page caps one ask at 16 pictures
  (`web/app.js:1511`, `web/app.js:1223-1227`) and fills a run with 4 — one per clip
  (`web/app.js:1212-1218`). Those caps bind the page only: the generate door reads no
  `count` field at all (`imagesvc.cpp:1410-1513`; § 7), the server stands no batch
  ceiling, and the predecessor's ceiling symbol stands nowhere (§ 15). The earlier
  claim that the ceiling "binds another client that asks deeper" described a door that
  does not stand.

---

## 15. Constants

The constants this tree actually stands, each with its witness:

| Name | Value | Where it bites | Witness |
| --- | --- | --- | --- |
| run defaults | 512 × 512, 20 steps, guidance 7.0, seed 0 | The numbers a run keeps when the ask names none | `imagesvc.cpp:402-414` |
| job id | `"j"` + per-boot sequence | The receipt every generate answers | `imagesvc.cpp:1398-1400` |
| file door cap | 64 MiB (`kFileMaxBytes`) | One answer's worth of bytes through `/api/image/file` | `imagesvc.cpp:2145-2153` |
| gallery page default | 20 rows | A gallery page that names no size | `imagesvc.cpp:1089` |
| worker poll | 60 ms | The wait between passes for a runnable job | `imagesvc.cpp:1717-1722` |
| residency window | 0 stated — one model at a time | What a full window releases, and the refusal it carries | `imagesvc.cpp:997-1006, 1261-1264` |
| engine ABI | 1; 512-byte error sentence | The handshake number and the refusal room | `engine_api.h:56, 61` |
| engine rung table | 2 rungs — native, q2 | What a load may be asked for | `engine.cpp:262-277` |

**The predecessor's constants table, named and not carried.** sides 64..4096, steps
1..150, guidance 0..100, `kDefaultSide` 768, `kMaxBatchPerRun` 16, `kMaxReferenceImages`
10, frames 5..243, `kFetchSliceSeconds` 20, five stalled rounds, `kKeptRefs` 24,
`kGalleryCeilingDefault` 10 000 with `OLS_GALLERY_MAX`, `kPruneSlack` 128,
`kMaxTimingRows` 400, `kKeptJobs` 200, the 32-frame · 256-side · 8-fps preview, the
48 MiB raw-clip rule, the 2 MiB browser-picture cap, the ¾-of-heap eviction budget and
the GiB-minus-four engine budget: measured this session, none of these symbols stands
anywhere under `src/`, and the one name that survives outside this ledger is
`kDefaultSide`, page-side only at `web/app.js:961` — a browser constant no door reads.
The table describes the predecessor; it is recorded here so a reader meets the old
numbers as history and not as law.

---

## 16. Conformance pins against the recovered OLS source (suite `olsconf`)

The predecessor's image studio was recovered 2026-12-11 to `~/recovered/ols-source/`
(MANIFEST.json sha256 52721959…98eca, 59 artifacts). fleet-cpp serves two surfaces for the
same trade: its own `/api/image/*` paths, and the predecessor's page-name paths — the doors
"the restored UI calls, answering the documents it reads" (`imagesvc.cpp:869-870`). The
conformance pins live on the page-name surface, where shapes can match; the pack is
`src/tests/test_ols_conformance.cpp` (suite `olsconf`, 7 cases, NUC-gated 2026-12-11). Run
it with `make gate FILTER=olsconf` — note the bare substring `ols` also matches suite
`controlsrv`, so `olsconf` is the precise filter.

| Pin (suite.olsconf) | Behavior pinned | Predecessor witness | fleet witness |
| --- | --- | --- | --- |
| `page_name_models_door_answers_the_objects_array_shape` | `/api/models` answers an object with a `models` array | ~/recovered/ols-source/imagegen-readme.md:206 | imagesvc.cpp:2210-2212 → models_doc :1787-1791 |
| `the_two_models_paths_answer_one_card_list_under_two_envelopes` | the same card list under the fleet's bare array and the page's object | ~/recovered/ols-source/imagegen-readme.md:206 | imagesvc.cpp:2094-2096, 2210-2212 |
| `generate_answers_the_job_id_envelope_and_the_list_is_newest_first` | the `job_id` envelope; a bare newest-first array whose records carry the shared core fields | ~/recovered/ols-source/apiserver.cpp:522, :2949; ~/recovered/ols-source/imagegen-readme.md:207-210 | imagesvc.cpp:2374-2382, :1052-1061 |
| `cancel_lands_cancelled_and_unknown_or_ended_ids_are_refused_in_words` | cancel lands `cancelled`; unknown and already-ended ids are refused in words naming the job | ~/recovered/ols-source/apiserver.cpp:2029-2035, :2960-2973; ~/recovered/ols-source/imagegen-readme.md:225-227 | imagesvc.cpp:1474, :1496, :2340-2381 |
| `load_with_no_engine_is_403_carrying_the_shared_sentence` | 403 (never a blanket 400) carrying "no image engine library stands beside this server" | ~/recovered/ols-source/ImageService.cpp:579-597 | imagesvc.cpp:575, :2027-2036 |
| `prefs_round_trip_the_shared_keys_and_survive_a_rebuild` | model/tiling/sage_attn round-trip and persist across a store rebuild; a non-boolean switch is refused in words | ~/recovered/ols-source/imagegen-readme.md:220-223; ~/recovered/ols-source/ImageService.cpp:1265-1282; ~/recovered/ols-source/ui-image.test.cjs:84-86 | imagesvc.cpp:1600-1627, :1868-1883, :890-908 |
| `gallery_and_refs_answer_the_items_envelopes_with_honest_totals` | `{items,total}` and `{items}` on a fresh listing; the total honest from the listing, never guessed | ~/recovered/ols-source/imagegen-readme.md:207; ~/recovered/ols-source/ui-image.test.cjs:173 | imagesvc.cpp:2214-2228 → gallery_doc :1793-1807, refs_doc :1832-1836 |

### Divergences recorded, not pinned

Each of these is a measured difference between the predecessor and fleet-cpp. None is pinned
as conformance — an honest X beats a fake P — and each stays open until it changes:

- **File doors carry no Range/206, no 416, no 2 MiB body cap.** The predecessor served exact
  windows (206), refused past-the-end ranges (416), and refused bodies over 2 MiB (413)
  (~/recovered/ols-source/imagegen-readme.md:223-225; ~/recovered/ols-source/apiserver.cpp:1722, :1945). imagesvc.cpp has no such surface
  (measured: zero hits for Range/206/413/416); its file door caps at 64 MiB and answers over
  cap with CapabilityUnavailable (imagesvc.cpp:2145-2153).
- **generate answers 200 where the predecessor answered 202.** The `job_id` envelope matches;
  the status does not (~/recovered/ols-source/apiserver.cpp:2949, :3707 vs imagesvc.cpp:2282 +
  http.hpp:52). The predecessor's 202-and-poll pattern is named-not-owed: this tree answers
  with a receipt, and the gallery fetch carries the picture. Live finding 2026-12-12 (builder's
  capture): a run answered `{"job_id":"j1"}` with 200, and j1 sat `queued, percent 0` across
  nine polls over roughly two minutes with nothing resident and no engine-or-job line in the
  control log — the queue does not drain; whether no worker exists or a worker's start is gated
  is being measured, and scope awaits the operator's ruling. Recorded so the receipt's silence
  reads as measured rather than as success.
- **Gallery states no offset window.** The predecessor's answer "states the window it served
  and how many records the machine holds"; fleet's `gallery_doc` answers `{items,total}`
  without the window (imagesvc.cpp:1841-1855).
- **prefs lacks blur_adult/offload and adds cpu.** The predecessor's page prefs carried
  blur_adult, offload, tiling, sage_attn, model (~/recovered/ols-source/imagegen-readme.md:220-221); fleet keeps
  model, tiling, sage_attn, cpu (imagesvc.cpp:1600, :1868-1883).
- **unload of a non-held model.** The predecessor answered 404 "That model holds no memory"
  (~/recovered/ols-source/apiserver.cpp:2356); fleet's unload with nothing standing is a safe no-op (pinned in the
  imgsvc suite, test_imagesvc.cpp:501).
- **The residency answer differs in shape.** The predecessor's statusJson answers
  `{loaded[], generating[], active, resident[{model,bytes,device,quant}], budget_bytes,
  lru[]}` (~/recovered/ols-source/ImageService.cpp:3353-3395); fleet's residency door answers its own shape with
  the window_max/window_stated honesty pair (imagesvc.cpp:1025-1047; pinned by seven imgsvc
  cases).
- **The event stream does not exist.** `/api/jobs/<id>/events` refuses with 403 "no event
  stream stands behind this server" (imagesvc.cpp:2371-2378) where the predecessor streamed
  SSE frames; the refusal names the polling fallback in its own detail.

Engine-dependent behavior — real loads, real generations, quant rungs under a standing
engine — is not pinned here; those rows stay X in `specs/conformance_matrix.md` §E until an
engine stands.
