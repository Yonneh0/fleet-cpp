# image_studio_spec.md — Image Studio

The image side of this machine: the models it knows, the weights it holds, the runs it makes, and every door a page or a program walks through to ask for any of it. **What it is for is wider than making pictures** — operator ruling 2026-12-11: this surface exists to examine what image models can do and how they are built, which is why the weights held here are full-precision originals quantized at load (`src/engine/quant.hpp:3-5`): the subject is the architecture, not only the output.
That direction is named, not owed. The operator's stated next steps are LoRA wiring and automated image-product pipelines; neither is built, no door claims either, and nothing is reserved for them until a ruling funds them — recorded here so their absence reads as not-yet-built rather than omitted.

This file states the image module whole — its tables, its jobs, its files on disk, and its
doors. The law shared by every module (transport, credential, rate gate, job law, cache
law, the file doors, the pages) lives in **spec.md** and is not restated here; where this
file needs it, it points there. The voice side is **audio_studio_spec.md**; the project
side is **project_studio_spec.md**. Where code and this file disagree, one of them is
wrong.

**Shipped (measured 2026-12-11)**: the door tables live in `src/servers/imagesvc.cpp:816-846`
— 16 `/api/image/*` doors plus 13 page-name aliases (counting method: the table carries 29
entries in all; of the 13 aliases, 4 are trailing-slash prefix doors — `/api/jobs/`
(`imagesvc.cpp:843`), the two `/api/gallery/` entries (`imagesvc.cpp:844-845`) and
`/api/refs/` DELETE (`imagesvc.cpp:846`) — which `register_page_names` (`imagesvc.cpp:2339`)
attaches as prefix handlers and `register_doors` (`imagesvc.cpp:2466-2468`) skips, so the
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
the design of record, not a shipped door: the door table (`imagesvc.cpp:815-847`) carries no
such route, and the load door the service actually stands is `POST /api/image/model/load`
(`imagesvc.cpp:818`, handler `imagesvc.cpp:2260-2269`), which names the card's `id`
(optionally `quant`) and answers `{"ok":true}` or its own refusal words - it is not a job
door, and answers no 202 and no job id. The page's load hands asked the design row until
B15 retargeted them to the real door (`web/app.js`, `web/monitor.js`); the download door
remains the shipped gap stated in §2, and §4.4 below describes its design.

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
  (`loaded_info`, imagesvc.cpp:753-774); where a file's own form *is* a named rung, that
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

`openContext` opens a model's weights or takes the one already standing. It is the one
place the engine is asked for a context, and the law it keeps:

- **The form is resolved once, out here** — the ask's chosen quant, else what the files
  standing here answer with (§ 2). Every file of every slot must be here before the engine
  is asked for anything; the engine is handed the first of a shard set, which is the one
  it reads the rest from.
- **Slots** the tables may name: `model`, `clip_l`, `clip_g`, `t5xxl`, `diffusion_model`,
  `vae`, `llm`, `llm_vision`, `audio_vae`. A table naming a part the engine has no door
  for logs "names a part this machine cannot hand on" rather than loading short and never
  saying so.
- **The device**: the card of this machine, named in the engine's words (hip/vulkan
  preferred over others), or `cpu` when the run asks for it or no card answers. mmap on;
  threads from `OLS_THREADS`. MiniMax H3 takes its noise from the cpu (`CPU_RNG`), as both
  of its pages name. Flash-attention is turned off for cards under compute 7.5 — the
  engine's kernel has no device code for them and aborts the whole process; the rule is
  held to the cards the abort was ever seen on, and the card is asked once.
- **The vram budget** the engine cuts its graphs against: the card's GiB minus four, floor
  four, and six for an 8 GiB card (measured: the manager counts its runtime buffers, and
  four GiB starved a twelve-frame clip while the card stood 6.6 GiB free).
- **Standing weights move** when the ask names another device or another form than the
  context that stands — a run is never answered with a device it did not ask for.
- **Room is made after the new weights stand, never before**, and asked for on reuse too:
  idle models close least-recently-used first until the resident weights fit three
  quarters of the card's heap (floor: ¾ of 24 GiB when no card answers). A model that is
  drawing is never the victim.
- **When the card refuses**: close the LRU idle model and try again; if nothing else
  stands in the way and this is a video model, ask once with the engine's streaming recipe
  (`params_backend "*=cpu"` — weights on the cpu, the card holding the working set).
  Still refused, the words are "No room for X on this machine: closing the loaded models
  did not free enough" or "This machine cannot hold X even with nothing else loaded".
- **The engine's own last complaint** is kept from its log callback; a failed run speaks
  it (§ 8).

Every open, close, and draw stands on `ols::deviceCard()` — the one global mutex the
voice engine shares (spec.md §12): the device does not know which module asked.

---

## 6. The card and the line

**Labelling note — predecessor behaviour, with this tree's worker named (measured
2026-12-11).** The turnstile this section names — `gJobOrder`, `waitForTurn`, the reorder
door — is predecessor behaviour, none of it living in this tree (`git grep` over `src/` and
`web/` returns zero hits for `gJobOrder` and `waitForTurn`, and no reorder door stands in
the door table at `src/servers/imagesvc.cpp:815-847`). What does stand is one worker,
`Store::run` (`imagesvc.cpp:1664-1780`), which claims a queued job only when its model is
already resident (`imagesvc.cpp:1686-1687`) — so a queued job whose model was never loaded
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

`POST /api/generate` takes a json body and answers 200 with `{"job_id": "j1"}` — the id is
`"j"` plus a per-boot sequence (`imagesvc.cpp:1398-1400`). The
body's fields, and what they mean:

| Field | Default | Meaning |
| --- | --- | --- |
| `model` | — | Which model to draw with (required; may ride the door's `<id>`). |
| `prompt` | "a quiet street at dusk" | The words. |
| `negative_prompt` | the model's shipped negative | What to keep out. |
| `width` / `height` | the model's card size, else 768 | The sides. 64..4096. |
| `steps` | the model's card | 1..150. |
| `guidance` | the model's card | 0..100, finite. 0 is answered as 1.0 — the same sentence in the engine's words for a distilled model. |
| `seed` | -1 | -1 draws a fresh one. |
| `count` | 1 | Pictures in one run, clamped to 16. A video model is always 1. |
| `frames` | the model's card | A clip's length, 5..243 (the engine keeps counts on its 17n+5 grid; the ceiling is the last grid point under it). |
| `fps` | — | Recorded; the engine keeps the rate its weights were trained at and reports the one it encoded with. |
| `strength` | 0.6 (redraw) / engine's own (video) | How far an opening picture is followed. |
| `references` / `reference` | — | Names of kept pictures or paths, in order (§ 9). |
| `tiling` | the page's switch | The vae road. Forced on for `z-image-turbo`, `qwen-image-2.1`, `qwen-image-2.1-turbo` unless the run names `false` — their untiled decode crawls on this driver (725 s against 241 tiled). |
| `cache` | true (where the card allows) | The step cache; a run may name `false` to compare the same generation with and without it. |
| `sage_attn` / `cpu` | the page's switches | Which part of the machine works, and the sage-attention switch. |
| `quant` | the held choice | The form to open as; a name the model is not offered as is refused at the door with the names it can be opened as. |

The bounds are named once and the refusal words are built from the same numbers: "the
side asked for is outside 64..4096", "the steps asked for are outside 1..150", "the
guidance asked for is outside 0..100", "the clip asked for is outside 5..243 frames".

**The card's window for a clip.** A card holds only so many picture-frames at once — the
maker's own recipe runs 56 frames of 864×480 on a 24 GiB card, so that many scaled by the
card's size is the window (two thirds of it when the clip starts from a picture — the
picture's features cost more per frame). An ask past the window bends: without a source
picture, the length comes down (to a multiple of four, floor five); with one, the
**picture bends before the length** — a five-frame clip reads as a still no matter what
the model drew, so the sides shrink (floor 256, quarter grid kept) until twenty-two whole
moved-from frames fit, and the length follows the grid. What was asked and what stands
are both kept in the record (`frames_asked` beside `frames`), and the log says the bend
out loud.

**The sampler and scheduler** the card names are asked in the engine's words; the
engine's choice for the family stands where the card names nothing, and a name the engine
does not know is kept as a note — "the card names a sampler the engine does not know (X);
the engine's own choice stands" — rather than a failure. The scheduler's default is asked
*after* the solver is settled, because the grid a solver walks belongs to the solver. The
solver and grid this run really sampled with are kept beside it, so a run's cost is filed
under the solver that did the work.

**Progress.** The engine's one hook hears every phase, and every phase climbs a ladder of
its own — weights count tensors, tiles count tile passes. Only the ladder whose total
reads the number of steps the ask named, seen from its first step, is the sampling; every
other ladder never teaches the page. The bar holds at zero rather than lying about a step
it never took, and moves forward only — except the engine's own zero tick, which lifts
the bar off whatever the loading left it at. A batch's window is `steps × pictures`.

**Stopping.** A stop asked after a run has drawn pictures of its batch is believed from
the start of the next picture, so what came out stays; a stop before the first picture is
believed at once. A stop asked while the job waited behind the run before it is believed
before the engine starts at all.

**When the engine says no**, the job carries what the engine last complained of: "the
picture did not come out: <the engine's words>" (or "the clip did not come out").

---

## 8. What a run leaves on disk

### 8.1 Pictures

`outputs/gen-<job>-<n>.png`, each with its record `gen-<job>-<n>.png.json`:
`id, file, kind:"image", created, model, name, width, height, prompt, steps, seed,
references, quant, device, machine, vram_bytes, sampler, scheduler, tiling, ms, open_ms`.
The words are the same readings the job record carries, so a file and its record can
never tell two different stories about one run. Each picture lands as an `image` event
with its `/files/outputs/…` url.

### 8.2 Clips

One video run stands as five files, named from the clip (`gen-<job>-0`), each the thing a
different hand needs:

| File | What it is |
| --- | --- |
| `.avi` | The clip: MJPEG frames (JPEG quality capped at 90 — above it the encoder's sampling breaks MJPG playback) with the model's stereo sound muxed in. What a person saves. |
| `.raw.avi` | The same frames with no codec to know — raw bottom-up rows. Only stood under 48 MiB, where a person can still carry the file. |
| `.poster.png` | The first frame, so a room of clips can be named by its pictures. |
| `.preview.apng` | A small animated copy — 256 side, 8 fps, at most 32 frames spread across the whole clip — that a browser draws as an image. Stored deflate blocks, no compressor in this machine; fcTL/fdAT numbered in one ascending sequence with no gaps. |
| `.wav` | The clip's sound on its own, PCM 16-bit at the rate the engine carried it. Browsers play WAV natively. |

The parts are **not outputs of their own**: the gallery never lists them, and every
removal that drops a clip drops them with it. A clip's audio is part of what the model
made, not something added afterwards, so the track is written rather than dropped, and a
clip that came without sound says so in its record instead of standing as a silent one.

The clip record adds `frames, motion, fps, duration_ms, poster, preview, audio, raw,
channels, sample_rate, frames_asked` to the picture's fields. **motion** is the one
number that says whether a clip moves — the mean change of a picture between the frames
it stands between, read off the pixels the run made. Measured: clips that move stand at
three to twelve of 255 between neighbours; a still sits at zero.

The AVI is written by this machine, byte for byte, following the vendored engine's own
example writer's layout; every size field is read off the bytes that were built, so a
field count cannot drift from the size a reader is told.

### 8.3 The room's depth

The newest `gKeptMax` outputs stay (default 10 000, set by `OLS_GALLERY_MAX`); the room is
trimmed once it stands 128 past its ceiling, oldest slack off in one pass. A job's
exception on its own thread becomes the job's error state — "the run stopped without
words" — never the process's end.

---

## 9. Kept pictures (refs)

A working set of pictures a later run can start from, in `data/refs` (the folder beside
the outputs). The newest **24** stay.

- `GET /api/refs` → `{items: [{id, file, name, created, source, url}]}`, newest first.
- `POST /api/refs` takes either `{source, name}` — a gallery id, a clip id, or any image
  path on this machine — or `{name, image_b64, format}` for a picture the browser is
  holding and sends as its own bytes.
  A kept picture comes as a png, a jpg or a webp, and the bytes are capped at 2 MB.
  Keeping a **clip** keeps its poster — what a model that moves can start from is the
  still, not the container — and the record names the clip it came from. A browser-kept
  picture records `source: "kept in the browser"`.
  Refusals: "what to keep was not named", "nothing by that name is here to keep",
  "a kept picture comes as a png, a jpg or a webp", "no picture came with the ask",
  "Picture exceeds the keep limit (2 MB)", and the folder/copy/record failures.
- `DELETE /api/refs/<id>` tries every ending a kept thing can stand under.

**How a run resolves a reference name** (`resolveReference`): the refs folder → the
outputs folder (`.png/.jpg/.jpeg/.webp`) → a clip's poster or preview, when the name
stands as a clip → any absolute path on this machine. So a page can name a gallery
picture, a kept picture, or a clip's still, and one answer serves every door.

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

The honest answer to "what will this draw take" is what these same settings cost here
before. Every run that finished every step of its window is filed in the ledger
(`.run-timings.json`, at most 400 rows, oldest-touched off the end) under a key of
`kind|model|settings` — the sides, steps, guidance as used, the form really opened, the
solver and grid really sampled with, the cache, the tiling road really taken, the device
in its own name, the sage switch, the batch, the reference count, and for a clip the
length. **The seed is in no key**: another seed is the same work at these settings. A run
that was cancelled or failed is not filed.

`GET /api/timings` → `{generations: [...], loads: [...], row_count}`, newest first, each
row carrying `count, mean_ms, min_ms, max_ms, last_ms, mean_ms_per_step` (the mean over
the steps the run really sampled — steps × pictures — so a batch never prices a step four
times over) and `mean_ms_per_picture`. A set of settings nobody has run is simply not in
the answer, and a page says that rather than inventing a number.

---

## 12. The gallery

`GET /api/gallery?limit=&offset=` → `{total, offset, items: [record…]}`, newest first.
The records are ordered by the moment each was written; a page that starts deep in the
room still costs one directory listing and only the reads of the window it asked for, so
a gallery of ten thousand pictures costs the same handful of file reads per page as one
of forty. `limit` is clamped to what the machine keeps; `total` is stated from the
listing, so a reader that took a shorter window can say what it left out rather than look
like it had seen everything. Every item carries its `/files/outputs/<id>` url.

`GET /api/gallery/<id>` answers one record by its id — looked up behind each ending a
record can hang under, since a page that holds an id does not say whether it named a
picture or a clip. `DELETE /api/gallery/<id>` takes the output, its record, and a clip's
parts.

A name a page gives is checked by the one rule every door that names a file uses
(`safeItemName`): no step out through `..`, no backslash, no colon, no dot at the start.

---

## 13. The module's hands (ImageService.h)

The whole public surface, and what each hand answers:

| Hand | Answers |
| --- | --- |
| `ImageService(weightsDir, outputDir, threads, hfToken, civitaiKey, keptMax)` | Stands the module up. Makes no folders itself — they come into being with the first thing written into them. |
| `modelsJson()` | `{models: [row…]}` — every known model: `id, name, repo, steps, guidance, width, height, sampler, scheduler, cache, clip_skip, flow_shift (-1 for "the family's own"), prompt, specialty, negative, sigmas, edit, redraw, refs, video, frames, fps, files, on_disk, bytes, present_bytes, unchecked, quants[{name, here, present, bytes?}], default_quant, asked_quant, uses_quant`. `on_disk` says the files stand **proved**; `present_bytes` says what physically sits in the room whether or not anything proved it; `unchecked` says some of it stands with nothing behind it. A machine holding the bytes is never called a machine without them. |
| `statusJson()` | `{loaded[], generating[], active, resident_bytes, resident[{model, bytes, device: cpu|card, quant}], budget_bytes, lru[]}`. There is no door of its own for this: the whole block rides `/api/system` as its `loaded` answer (spec.md §10), and the page reads it there. |
| `devicesJson()` | The engine's device list: `{name, description, type: cpu|gpu}`. Likewise no door of its own — it feeds the devices array of `/api/system` beside the readings of the other engines (spec.md §10). |
| `known(id)` | Whether the tables name the model. |
| `startJob(kind, modelId, payloadJson)` | `generate` \| `download` \| `load`. Refusals ride `engineError()`: "the body of the ask is not one this machine can read", "that kind of work is not one this machine runs: X", "no model was named: the picture tables list what this machine holds", "that model is not one this machine knows: X", "that model is not offered in quants: it comes as one package", "that name is not one X is offered as: it can be opened as <names>". A standing job's record carries `id, kind, model, state, started_at`, the chosen `quant`, and for a generate the `ask` — the words, settings and reference urls as they were made, so a page can draw the picture's card while its run still stands in the line. |
| `jobsListJson()` / `jobStateJson(id)` | The job tables; an unknown id answers `{id, state: "unknown"}`. |
| `cancelJob(id)` / `reorderJob(id, shift)` | The stop and the move of § 6/§ 7. |
| `streamEvents(client, jobId)` | The SSE pump (spec.md §6): frames as `data: {…}`; an unknown id gets `{"type":"error","message":"no such job: <id>"}` rather than a stream that ends without a word. |
| `timingsJson()` | § 11. |
| `galleryJson(limit, offset)` / `galleryItemJson(id)` / `removeOutput(id)` | § 12. |
| `refsJson()` / `addRef(source, name)` / `addRefBytes(name, b64, format)` / `removeRef(id)` / `lastRefError()` | § 9. |
| `prefsJson()` / `setPrefs(bodyJson)` | § 10. |
| `unload(modelId)` | Lets a model go — on the card. A model that is drawing is marked pending and closes when its run ends, never from under it. |
| `file(kind, name, path, contentType)` | The `/files/` resolver: kinds `outputs`, `refs`, `weights`; any other word names no folder. Content types: png, jpeg, webp, apng (`image/apng`), avi (`video/x-msvideo`), wav, else octet-stream. |
| `engineError()` | Why the last call **this thread** made was refused — one per thread, so two requests refused at the same moment never write over each other's words. |
| `setHfToken` / `setCivitaiKey` | The download keys, read under their own lock. |

### The job record, whole

Beyond `id/kind/model/state/started_at`: `ended_at`, `elapsed_ms`, `error` (only when the
job stopped), `notes[]` (words about a step that did not stop the job — a sampler the
engine replaced, a fetch that stopped with bytes down), `done`/`max` (progress, forward
only; a job that finished finished every step of its own count), `urls[]` and `url` (the
first), `settings` (what the run resolved to, § 11), `queue_pos` (in the list answer),
and for a download `bytes/total_bytes/speed/avg/file`.

### The event stream

Every frame is one json object: `progress {done,max}` · `image {url}` · `video {clip,
poster, preview, audio, raw, frames, fps}` · `fetch {bytes,total,speed}` · `error
{message}` · `cancelled`. The stream's framing and end are spec.md §6.

---

## 14. The webui (app.js)

The image studio page (`webui/app.js`, mounted in the shell of spec.md §13) is where a
person: picks a model from the cards (specialty, size, quants and what is on disk, all
read from `/api/models`); types the ask and turns the switches; watches the line and
reorders it; follows a run through its event stream; keeps pictures into the reference
strip; and walks the gallery — posters and previews drawn from the record's own urls.
The page shrinks a browser-held picture before sending it as a kept reference, so what
arrives fits one request body. It hands its batches in runs of its own fill, which is why
the per-run batch ceiling only binds another client that asks deeper.

---

## 15. Constants

| Name | Value | Where it bites |
| --- | --- | --- |
| `kDefaultSide` | 768 | The last-resort side when neither the ask nor the card names one. |
| sides | 64..4096 | One run's width and height. |
| steps | 1..150 | One run's sampling. |
| guidance | 0..100, finite | Refused before the sampler, not-a-number included. |
| `kMaxBatchPerRun` | 16 | Pictures in one run (video: 1). |
| `kMaxReferenceImages` | 10 | References one run may take, whatever a card allows. |
| frames | 5..243 | A clip's length (the 17n+5 grid's last point under the ceiling). |
| `kFetchSliceSeconds` | 20 | One round of an internet fetch. |
| stalls | 5 | Rounds that carry nothing before a file is given up on. |
| `kKeptRefs` | 24 | Kept pictures. |
| `kGalleryCeilingDefault` | 10 000 | Outputs kept, and the deepest the gallery answers (`OLS_GALLERY_MAX`). |
| `kPruneSlack` | 128 | How far past the ceiling before the room is trimmed. |
| `kMaxTimingRows` | 400 | Rows in the timings ledger. |
| `kKeptJobs` | 200 | Jobs this engine remembers (spec.md §6). |
| preview | 32 frames · 256 side · 8 fps | The APNG a gallery card moves. |
| raw clip | < 48 MiB | When the codec-free copy is stood. |
| kept bytes | 2 MiB | A browser-sent picture. |
| vram budget | ¾ of the card's heap (floor ¾ of 24 GiB) | When resident weights get evicted. |
| engine budget | GiB − 4, floor 4, 8 GiB cards → 6 | What the engine cuts its graphs against. |

---

## 16. Conformance pins against the recovered OLS source (suite `olsconf`)

The predecessor's image studio was recovered 2026-12-11 to `~/recovered/ols-source/`
(MANIFEST.json sha256 52721959…98eca, 59 artifacts). fleet-cpp serves two surfaces for the
same trade: its own `/api/image/*` paths, and the predecessor's page-name paths — the doors
"the restored UI calls, answering the documents it reads" (`imagesvc.cpp:832-833`). The
conformance pins live on the page-name surface, where shapes can match; the pack is
`src/tests/test_ols_conformance.cpp` (suite `olsconf`, 7 cases, NUC-gated 2026-12-11). Run
it with `make gate FILTER=olsconf` — note the bare substring `ols` also matches suite
`controlsrv`, so `olsconf` is the precise filter.

| Pin (suite.olsconf) | Behavior pinned | Predecessor witness | fleet witness |
| --- | --- | --- | --- |
| `page_name_models_door_answers_the_objects_array_shape` | `/api/models` answers an object with a `models` array | ~/recovered/ols-source/imagegen-readme.md:206 | imagesvc.cpp:2210-2212 → models_doc :1787-1791 |
| `the_two_models_paths_answer_one_card_list_under_two_envelopes` | the same card list under the fleet's bare array and the page's object | ~/recovered/ols-source/imagegen-readme.md:206 | imagesvc.cpp:2094-2096, 2210-2212 |
| `generate_answers_the_job_id_envelope_and_the_list_is_newest_first` | the `job_id` envelope; a bare newest-first array whose records carry the shared core fields | ~/recovered/ols-source/apiserver.cpp:522, :2949; ~/recovered/ols-source/imagegen-readme.md:207-210 | imagesvc.cpp:2276-2283, :1052-1061 |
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
  without the window (imagesvc.cpp:1793-1807).
- **prefs lacks blur_adult/offload and adds cpu.** The predecessor's page prefs carried
  blur_adult, offload, tiling, sage_attn, model (~/recovered/ols-source/imagegen-readme.md:220-221); fleet keeps
  model, tiling, sage_attn, cpu (imagesvc.cpp:1600, :1868-1883).
- **unload of a non-held model.** The predecessor answered 404 "That model holds no memory"
  (~/recovered/ols-source/apiserver.cpp:2356); fleet's unload with nothing standing is a safe no-op (pinned in the
  imgsvc suite, test_imagesvc.cpp:501).
- **The residency answer differs in shape.** The predecessor's statusJson answers
  `{loaded[], generating[], active, resident[{model,bytes,device,quant}], budget_bytes,
  lru[]}` (~/recovered/ols-source/ImageService.cpp:3353-3395); fleet's residency door answers its own shape with
  the window_max/window_stated honesty pair (imagesvc.cpp:988-1010; pinned by seven imgsvc
  cases).
- **The event stream does not exist.** `/api/jobs/<id>/events` refuses with 403 "no event
  stream stands behind this server" (imagesvc.cpp:2371-2378) where the predecessor streamed
  SSE frames; the refusal names the polling fallback in its own detail.

Engine-dependent behavior — real loads, real generations, quant rungs under a standing
engine — is not pinned here; those rows stay X in `specs/conformance_matrix.md` §E until an
engine stands.
