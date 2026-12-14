# `third_party/` â€” what is vendored here, and why

Authority: the G1 law (every thing the fleet runs is compiled C++ from this repo; no script
file of any kind in a deliverable or a rig). This file is documentation, not build logic; the
build logic is the `Makefile`.

## ggml â€” `third_party/llama.cpp/ggml`

| | |
|---|---|
| Upstream | `https://github.com/ggml-org/llama.cpp`, subtree `ggml/` only |
| Revision | `ff5a23376725e5a889fa0bfb987b7541dc304da0` â€” recorded in `third_party/llama.cpp/.pin` |
| Why this revision | It is the revision the recovered OLS tree pinned â€” the `.pin` recovered with it carried exactly this 41-byte hash, and the live `third_party/llama.cpp/.pin` carries the same bytes. Copying the mechanism means copying the pin. |
| How obtained | `git init` + `git remote add origin` + `git fetch --depth 1 --filter=blob:none origin <sha>` + `sparse-checkout set --no-cone ggml` + `checkout -b fleet-pin FETCH_HEAD`. `LICENSE` extracted with `git show FETCH_HEAD:LICENSE` because it sits at the repo root, outside the sparse pattern. |
| Measured content | 1,440 files / 22.0 MB. `ggml/include` 22 headers. `ggml/src` 11 base TUs (`.c`/`.cpp`). Backends present upstream: `ggml-cpu` 73 files, `ggml-vulkan` 202 files (162 `.comp` shaders). All other upstream backends (cuda, hip, metal, sycl, opencl, webgpu, rpc, cann, â€¦) are in the tree and are **not built** â€” see the law below. |
| License | MIT â€” `third_party/llama.cpp/LICENSE`, 1,102 B, first line `MIT License`, copyright line `Copyright (c) 2023-2026 The ggml authors`. |

### The rule this vendoring exists to enforce

**No external llama.cpp.** Before this, the Makefile linked the runner against
`/home/yonneh/llama.cpp/build/bin` with `-l:libggml-vulkan.so.1.1.1` and friends (the NUC build), and the
X1 build pointed at `C:\Projects\llama.cpp`. That tree is an unrelated working clone: it lives
outside this repo, it moves under another project's history, and nothing here pins it â€” so any build
depending on it silently depended on a path this repository cannot vouch for. ggml now builds from source in this tree into
`build/libggml.a`; a static archive is chosen deliberately â€” no `-rpath`, no loader search order, nothing
that can resolve to a ggml installed somewhere else.

### What is NOT vendored, and stays that way

- **CUDA, NVML, safetensors/SDXL:** dropped per the operator ruling of 2026-12-03 and per
  the P16-B review of that tree (Â§3.3).
- **prebuilt llama.cpp binaries** (the vendor CUDA build zips the operator keeps outside this
  repo, with their `cudart` companions): operator material, deliberately not carried in this
  tree, and **never** a link input.

## stable-diffusion.cpp â€” `third_party/stable-diffusion.cpp`

| | |
|---|---|
| Upstream | `https://github.com/leejet/stable-diffusion.cpp` (MIT) |
| Revision | `1f843098c1f25f432846aa7e4fc11011b53ff51c` â€” recorded in `third_party/stable-diffusion.cpp/.pin` |
| How obtained | `git clone https://github.com/leejet/stable-diffusion.cpp` + `git checkout 1f843098c1f25f432846aa7e4fc11011b53ff51c`, then drop `assets/` and every submodule gitlink the tree does not vendor (the ggml below is the one kept). The standing tree carries no `.git` and no `assets/` (measured 2026-12-12); the recipe reproduces that standing form |
| ggml submodule | `https://github.com/leejet/ggml` at `5db9ef67837ac4595b7d1470ef8070bf6c69b0f3`, recorded in `third_party/stable-diffusion.cpp/ggml/.pin`; vendored flat (no submodule gitlink) |
| Why vendored | Operator instruction 2026-12-09 names stable-diffusion.cpp vendoring as completed work to be proven by test. This SUPERSEDES the 2026-12-03 "absolutely no stable-diffusion" ruling for the library itself; the parts of that ruling that survive are the CUDA/NVML/safetensors drops and the Vulkan-only backend law below. |
| Dropped from the tree | `assets/` (116 MB of demo images, not build or runtime inputs) and every submodule gitlink except ggml above (libwebp/libwebm are video-only, cutlass is CUDA-only). |
| License | MIT â€” `LICENSE` carried verbatim. |

The engine law stands: Vulkan backend only, GGUF model format only, quant chosen at load
rather than baked into a pre-converted file (the NUC's 4 GiB ceiling and its
`shaderFloat16 = false` device are the measured reasons, Â§"Device targets" above).

## libssh2 â€” `third_party/libssh2/`

| | |
|---|---|
| Upstream | the SSH2 library libssh2, revised BSD; the tree's own README names the site `https://libssh2.org/` |
| Version | 1.11.1 â€” measured at `third_party/libssh2/include/libssh2.h:51` (`#define LIBSSH2_VERSION "1.11.1"`) |
| Standing form | the upstream release tarball `third_party/libssh2-1.11.1.tar.gz` (1,093,012 B, measured) beside the unpacked tree; no `.pin` â€” the tarball is the version record. The tree carries no `.git` and stands in generated-release-tar form (`configure` and `aclocal.m4` present) |
| Why vendored | the ssh transport rides it: `src/core/sshx.cpp`/`.hpp` plus `src/servers/collector.hpp` and `src/tools/sessionweb.cpp` (`git grep -il libssh2 -- src`, measured 2026-12-12) |
| Ignore lines | `.gitignore:16` (the tree) and `:17` (the tarball) â€” a fresh clone restores neither; the tarball beside the tree is the copy this box holds |

## qwen3-tts.cpp â€” `third_party/qwen3-tts.cpp`

| | |
|---|---|
| Upstream | `https://github.com/predict-woo/qwen3-tts.cpp` (MIT) |
| Revision | `134251fbf573036f4aebb0a2283a4fbfe7c31633` â€” recorded in `third_party/qwen3-tts.cpp/.pin` |
| How obtained | `git init` + `git remote add origin https://github.com/predict-woo/qwen3-tts.cpp` + `git fetch --depth 1 --filter=blob:none origin 134251fbf573036f4aebb0a2283a4fbfe7c31633` + `git checkout -b fleet-pin FETCH_HEAD`. The ggml recipe's form, whole-tree (no sparse-checkout: this repo builds the engine from its own `src/`, and the vendor tree's build files are not this tree's build). Recorded 2026-12-12 so a fresh clone can restore the tree mechanically; the build itself rides the root Makefile's `tts` target (Makefile:666-680), which needs this tree present before it can run |
| Why vendored | The OLS tree vendored this library for its TTS duty (recovered archive path `qwen3-tts.cpp\ggml`); the 2026-12-09 operator instruction names the TTS backend as completed work to be proven by test. Same engine law: ggml Vulkan backend, no external model server, quant at load. |
| License | MIT â€” `LICENSE` carried verbatim. |

### Vulkan backend â€” the honest state of this

The build is Vulkan-only by law, and the toolchain is **not present on X1 yet**:

- `$env:VULKAN_SDK` says `C:\VulkanSDK\1.4.363.1`; that path does not exist (measured).
- `glslc` is not on PATH. `C:\Windows\System32\vulkan-1.dll` exists â€” that is the runtime, not the SDK.
- Installers the operator pointed at are in Downloads: `vulkansdk-windows-X64-1.4.363.0.exe`,
  `vulkansdk-windows-X64-1.4.350.0.exe`. Nothing has been installed as of this writing.

So the `Makefile` builds ggml base + CPU by default and names Vulkan as an explicit opt-in
(`GGML_VULKAN=1`) that refuses with a stated reason until an SDK is installed.

**No script is needed for the shaders** â€” this was checked, not assumed: at this revision the SPIR-V is
generated by upstream's own C++ tool `ggml/src/ggml-vulkan/vulkan-shaders/vulkan-shaders-gen.cpp`, which
drives `glslc` and emits the source the backend includes (`ggml-vulkan-types.h:95` â†’
`#include "ggml-vulkan-shaders.hpp"`). Running a compiled generator satisfies G1; a Python or shell
generator would not have.

### Device targets the flags are written for

- **NUC** (all measured on the box itself): AMD **RX Vega M GH** `[1002:694c]`, gfx8_0,
  **4 GiB HBM2**, `amdgpu`, compute via **mesa RADV Vulkan 1.4.354** (`AMD Radeon RX Vega M GH Graphics
  (RADV VEGAM)`), **`shaderFloat16 = false`**, no ROCm userspace, no CUDA. CPU is a Kaby Lake i7-8809G,
  **AVX2 only â€” no AVX-512**. Consequences: fp16 shader paths cannot be assumed on the NUC device, CPU
  code is compiled for `x86-64-v3` and never `-march=native` from a foreign box, and 4 GiB of VRAM is the
  real ceiling for an image model â€” which is why quant is chosen at load rather than baked into a
  pre-converted file.
- **X1** (this box): RTX 3090, 24 GiB â€” the test bench for the same binary.

## Mbed TLS + TF-PSA-Crypto â€” `third_party/mbedtls/` + `third_party/tf-psa-crypto/`

| | |
|---|---|
| Upstream | `https://github.com/Mbed-TLS/mbedtls` (TLS/X.509 stack) + `https://github.com/Mbed-TLS/TF-PSA-Crypto` (PSA cryptography: bignum, RSA, EC, hashes, ciphers). The 4.x line splits the crypto out: mbedtls carries TF-PSA-Crypto as the `tf-psa-crypto` submodule; both are vendored here flat, side by side â€” the same form the stable-diffusion.cpp ggml pin uses |
| Revision | mbedtls: `eafb4a72592addfd5ba1326caad2f3e9adef49ad`, tag `mbedtls-4.3.0`. tf-psa-crypto: `1161f3fc92b07e4d9f88a80ea735891de20308a7` â€” the exact commit mbedtls-4.3.0 pins as its submodule (measured via `git ls-tree`). Both recorded in their `.pin` files |
| Why this revision | The current stable major at vendoring time; the 3.6 LTS window is closing and this tree carries no legacy API constraint. Re-pinning is a `.pin` edit |
| How obtained | `git clone --depth 1 --branch mbedtls-4.3.0 --single-branch` for mbedtls; `git init` + `git remote add origin` + `git fetch --depth 1 origin <sha>` + `git checkout FETCH_HEAD` for tf-psa-crypto (the ggml recipe). The standing trees carry no `.git` |
| What is vendored | mbedtls: `library/`, `include/`, `LICENSE`. tf-psa-crypto: `core/`, `drivers/`, `platform/`, `include/`, `LICENSE`. NOT vendored: `tests/`, `docs/`, `programs/`, `scripts/`, CI, CMake/MSVC trees, `framework/` (the test-framework submodule), `utilities/`, `extras/`, `dispatch/` â€” the tree's no-scripts law keeps the vendored surface to the C sources the build compiles |
| Why vendored | R-15 (forge-requirement-15) demands full in-process TLS on the API with modern certs and automatic self-signed generation; the spec leaves the library open (tls-wrapping: "the wrapping choice stays open"). Mbed TLS is the choice: TLS 1.3 with a 1.2 floor and AEAD-only config, X.509 generation for the local-CA+leaf law (remotes-tls-api), pure C, and it builds with the X1 door's clang++ |
| License | Both repos are dual Apache-2.0 OR GPL-2.0-or-later; the tree takes the **Apache-2.0** branch. Both LICENSE files carried verbatim |
