CXX      := g++
CXXFLAGS := -std=c++23 -O2 -Wall -Wextra -pthread
INCLUDES := -Isrc
BUILD    := build
LIBS     := -lssh2 -lssl -lcrypto

CORE_SRCS := $(wildcard src/core/*.cpp)
TEST_SRCS := $(wildcard src/tests/*.cpp)

# src/servers/ is OUTSIDE both wildcards above, so the collector TU is named explicitly -
# otherwise build/fleet-test links and runs without the collector, and test_collector.cpp's
# 21 cases (counted 2026-12-04 by grepping lines beginning `FLEET_CASE`) never register.
COLLECTOR_SRC := src/servers/collector.cpp
# control_server.cpp owns main(): it is NEVER a fleet-test input, only a fleet-control one.
CONTROL_SRC   := src/servers/control_server.cpp
# after Makefile:15 (CONTROL_SRC line) — memoryd.cpp owns main(): NEVER a fleet-test input;
# memoryd_svc.cpp carries no main() and MUST join fleet-test explicitly:
MEMORYD_SRC     := src/servers/memoryd.cpp
MEMORYD_SVC_SRC := src/servers/memoryd_svc.cpp
# after memoryd lines — session-push successor (X1 fleet binary replacing the
# PS V0 push-sessions.ps1; laws: memory\pusher\notes.md + memoryd named caps,
# max_text_bytes = 16384 at store.hpp:84). session_push_svc.cpp carries NO main()
# and MUST join fleet-test explicitly (the memoryd_svc precedent above: without
# it the chunker/state/zstd-decode cases never register — silent suite-count gap).
# session_push.cpp owns main() and is NEVER a fleet-test input; its test TU joins
# via the TEST_SRCS wildcard (no rule needed, test_collector.cpp integration note :18-20).
SESSIONPUSH_MAIN := src/servers/session_push.cpp
SESSIONPUSH_SVC  := src/servers/session_push_svc.cpp
SESSIONPUSH_HDR  := src/servers/session_push_svc.hpp
# P16-E image server. src/servers/imagesvc.cpp is OUTSIDE both wildcards (:7-8) and
# src/tests/test_imagesvc.cpp joins through TEST_SRCS and calls into it, so without this
# line the suite fails to LINK (undefined reference to the door table) — the loud version
# of the collector trap at :10-12, and the correct outcome either way: an input outside the
# wildcards that is not named is silently absent or openly missing, never half-present.
# imagesvc.cpp carries NO main(), so it joins fleet-test. The daemon that will host the
# image doors names it too, when that wiring lands (V33: the doors mount on the same server
# as /api/board, so it goes into the fleet-control input set — not yet true, so not written).
IMAGESVC_SRC := src/servers/imagesvc.cpp
# P16-D project service. src/servers/projectsvc.cpp is the third input outside both
# wildcards (:7-8) and rides the EXACT imagesvc precedent above: named once as a var,
# listed in the fleet-test prereqs, AND named in the link line — missing any one is the
# silent-absence trap (Makefile:10-12 law) or the loud undefined-reference version.
# It calls FleetHttpFetch for the five remote doors — the FIRST production use of that
# seam (test_gitcore_fetch.cpp used it before; no shipped binary called it until now).
# projectsvc.cpp carries NO main(), so it joins fleet-test. The daemon that will host
# the project doors names it too, when that wiring lands — the :60-62 note stands: no
# daemon links gitcore objects yet, so nothing here names a daemon input set.
PROJECTSVC_SRC := src/servers/projectsvc.cpp
# Vendored zstd: upstream v1.5.7 DECOMPRESSOR-ONLY subset (third_party/zstd/;
# recipe = upstream build/single_file_libs/zstddeclib-in.c; BSD-2 + GPLv2 —
# LICENSE and COPYING shipped in the dir). libzstd-dev is NOT installed on the
# box (apt-cache policy shows Installed: (none); no installs allowed) and the
# mingw sysroot has no libzstd → vendored source is the only zero-install path
# for BOTH targets; probed 2026-12-02 on NUC: NAT-LINK-OK + XWIN-LINK-OK with
# exactly these bake defines (without them ld dies: bare ZSTD_XXH64 undefined
# + external HUF fast asm loop undefined).
ZSTD_DIR  := third_party/zstd/lib
ZSTD_DEPS := $(ZSTD_DIR)/common/debug.c $(ZSTD_DIR)/common/entropy_common.c \
        $(ZSTD_DIR)/common/error_private.c $(ZSTD_DIR)/common/fse_decompress.c \
        $(ZSTD_DIR)/common/zstd_common.c $(ZSTD_DIR)/decompress/huf_decompress.c \
        $(ZSTD_DIR)/decompress/zstd_ddict.c $(ZSTD_DIR)/decompress/zstd_decompress.c \
        $(ZSTD_DIR)/decompress/zstd_decompress_block.c
ZSTD_INC  := -I$(ZSTD_DIR)
ZSTD_DEFS := -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM
# --- P16-C: the gitcore subsystem (the recovered OLS library; library only) ---
# src/gitcore/ stands OUTSIDE both wildcards above — CORE_SRCS is src/core/*.cpp and
# TEST_SRCS is src/tests/*.cpp, Makefile:7-8, byte-untouched by this pack — so the
# subsystem is named explicitly the way the collector TU is (the :11 law: an input
# outside the wildcards that is not named is silently absent from the suite).
# LIB_SRCS is deliberately NOT touched: gitcore joins the fleet-test link ALONE, so
# fleet-control, memoryd, memoryctl, fleet-push and fleet-probe keep their exact
# BASE input sets. NO DAEMON LINKED ANY GITCORE OBJECT — that sentence stood until
# fleet-webd (:131-158) and is now FALSE on purpose: fleet-webd is the first daemon to
# link $(GITCORE_SRCS) (with the zstd set), because projectsvc's doors call `gc::`.
# The five base daemons still keep their exact BASE input sets — verified by hashing
# the expanded `make -n all` command against the pin's, unchanged.
GITCORE_SRCS := $(wildcard src/gitcore/*.cpp)
# ...and the reverse trap, measured: src/core/test.cpp is the fleet-test HARNESS and also owns
# a main(), but it is inside the CORE_SRCS wildcard, so the control link must filter it out
# or ld dies with "multiple definition of `main'".
LIB_SRCS      := $(filter-out src/core/test.cpp,$(CORE_SRCS))

.PHONY: all test clean control memoryctl

all: $(BUILD)/fleet-test

$(BUILD)/fleet-test: $(CORE_SRCS) $(TEST_SRCS) $(GITCORE_SRCS) $(COLLECTOR_SRC) $(MEMORYD_SVC_SRC) \
        $(SESSIONPUSH_SVC) $(IMAGESVC_SRC) $(PROJECTSVC_SRC) $(ZSTD_DEPS) \
        src/core/honesty.hpp src/core/test.hpp src/servers/collector.hpp src/servers/memoryd_svc.hpp \
        src/servers/imagesvc.hpp src/servers/projectsvc.hpp src/engine/engine_api.h
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(CORE_SRCS) $(TEST_SRCS) $(GITCORE_SRCS) $(COLLECTOR_SRC) $(MEMORYD_SVC_SRC) $(SESSIONPUSH_SVC) $(IMAGESVC_SRC) $(PROJECTSVC_SRC) $(ZSTD_DEPS) $(LIBS) -o $@

test: all
	./$(BUILD)/fleet-test

clean:
	rm -rf $(BUILD)

# --- fleet-control: the control server (collector thread + httpsrv + MCP subset) ---
# Same compile-in-place style as the rules above; link libs are the existing $(LIBS)
# (-lssh2 -lssl -lcrypto) plus -pthread already in CXXFLAGS. Run it from the repo root:
# the loader default is config/board.toml and set_static_dir("web") is cwd-relative.
$(BUILD)/fleet-control: $(CONTROL_SRC) $(COLLECTOR_SRC) $(LIB_SRCS) src/servers/collector.hpp src/core/http_server.hpp src/core/http_client.hpp src/core/jsonrpc.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(CONTROL_SRC) $(COLLECTOR_SRC) $(LIB_SRCS) $(LIBS) -o $@

control: $(BUILD)/fleet-control

# after control (:90-92) — same single-line style (:92 keeps LIBS whole); LIB_SRCS now carries
# store.cpp and bm25.cpp via the wildcard — exactly the set fleet-control links, so memoryd
# links LIBS whole (brief §6: memoryd needs NO -lssh2/-lssl of its own beyond them).
$(BUILD)/memoryd: $(MEMORYD_SRC) $(MEMORYD_SVC_SRC) $(LIB_SRCS) \
        src/servers/memoryd_svc.hpp src/core/http_server.hpp src/core/auth.hpp src/core/jsonrpc.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(MEMORYD_SRC) $(MEMORYD_SVC_SRC) $(LIB_SRCS) $(LIBS) -o $@

# .PHONY (probe style precedent, :125):
.PHONY: memoryd
memoryd: $(BUILD)/memoryd

# --- memoryctl: P2 memory-store CLI (fold/lint/commit) + git hook modes (tracked copies) ---
# main() law: src/servers/memoryctl.cpp is inside NEITHER wildcard and is NEVER a fleet-test
# input (the Makefile:14-15 precedent above; the :16-19 reverse trap is why the control link
# filters test.cpp, and memoryctl must not appear in fleet-test's line either). Named-TU
# rule per OQ-52 ruling (a)+(c): binary EXACTLY $(BUILD)/memoryctl — name from PLAN.md:116 (§3); PLAN gives no build path.
MEMORYCTL_SRC := src/servers/memoryctl.cpp

$(BUILD)/memoryctl: $(MEMORYCTL_SRC) $(LIB_SRCS) src/core/store.hpp src/core/json.hpp src/core/honesty.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(MEMORYCTL_SRC) $(LIB_SRCS) $(LIBS) -o $@

memoryctl: $(BUILD)/memoryctl

# --- fleet-webd: the project-door host (port 9122; design-5 OQ-C1 RULED 2026-12-04) ---
# THE FIRST DAEMON TO LINK ANY GITCORE OBJECT. Makefile:70-72 said it in front of everyone
# ("No daemon links any gitcore object yet — that is P16-D's move") and src/servers/webd.cpp:15-24
# is the move, stated by its own author before anyone built it: projectsvc.cpp calls `gc::`
# throughout (projectsvc.cpp:116), so a project-door host must link the subsystem whole.
# main() law: webd.cpp carries main(), so it joins NEITHER wildcard (:7-8) NOR the fleet-test
# line — the :14-15 law, and the same reason LIB_SRCS filters src/core/test.cpp at :77.
# LINK SET = the input set fleet-test measures at :83-88 MINUS the suite: webd + projectsvc +
# LIB_SRCS (src/core minus the harness) + GITCORE_SRCS + the vendored zstd decompressor subset,
# with $(ZSTD_DEFS) $(ZSTD_INC) $(LIBS) whole. zstd travels because projectsvc's packfile reads
# travel with it — the bake defines are not optional (the :49-56 probe: without them ld dies on
# bare ZSTD_XXH64 and the external HUF asm loop).
# WHAT IS DELIBERATELY NOT AN INPUT HERE: imagesvc and the engine. webd does not call
# imagesvc::register_doors (webd.cpp:26-28), because hosting those doors means constructing
# imagesvc's Store AND its Engine — a later pack names its own link line, and guessing it here
# would put an unmeasured edge into a daemon build. Run from the repo root: like fleet-control,
# the static dir and the config default are cwd-relative.
WEBD_SRC := src/servers/webd.cpp

$(BUILD)/fleet-webd: $(WEBD_SRC) $(PROJECTSVC_SRC) $(LIB_SRCS) $(GITCORE_SRCS) $(ZSTD_DEPS) \
        src/servers/projectsvc.hpp src/core/http_server.hpp src/core/auth.hpp \
        src/core/http.hpp src/core/toml.hpp src/core/honesty.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(WEBD_SRC) $(PROJECTSVC_SRC) $(LIB_SRCS) $(GITCORE_SRCS) $(ZSTD_DEPS) $(LIBS) -o $@

# .PHONY (memoryd precedent, :114-116):
.PHONY: webd
webd: $(BUILD)/fleet-webd

# --- fleet-probe: standalone collector, no fleet sources/libs (copied to remote hosts) ---
PROBE          ?= $(BUILD)/fleet-probe
PROBE_CXXFLAGS ?= -std=c++23 -O2 -Wall -Wextra

.PHONY: probe probe-clean

probe: $(PROBE)

# --- fleet-push: the X1 session-push successor — native (test) + .exe (handover) ---
# main() law restated: MAIN owns main(); SVC + vendored zstd link into BOTH; no $(LIBS)
# (self-contained std + vendored zstd — probe-style, must run on X1 with nothing installed).
$(BUILD)/fleet-push: $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) $(SESSIONPUSH_HDR) $(ZSTD_DEPS) src/core/store.cpp src/core/json.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) src/core/store.cpp src/core/json.cpp $(ZSTD_DEPS) -o $@

# X1 handover build (cross from NUC; -static law: X1 has no mingw DLLs — repo binaries
# are dynamic NUC natives, this exe runs standalone on X1 under the re-pointed schtasks).
# -lmincore = Debian-mingw import stubs for the six winsock BSD imports (socket/connect/
# send/recv/closesocket/htons); NO package install: the winlibs ship with the existing
# mingw toolchain on NUC.
XWIN_CROSS ?= x86_64-w64-mingw32-g++

$(BUILD)/fleet-push.exe: $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) $(SESSIONPUSH_HDR) $(ZSTD_DEPS) src/core/store.cpp src/core/json.cpp
	@mkdir -p $(@D)
	$(XWIN_CROSS) -std=c++23 -O2 -Wall -Wextra -static $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) src/core/store.cpp src/core/json.cpp $(ZSTD_DEPS) -lmincore -o $@

.PHONY: fleet-push
fleet-push: $(BUILD)/fleet-push

# probe.cpp is self-contained by design: one translation unit, no fleet headers, no fleet
# objects, no LDLIBS beyond the implicit libstdc++/libc. It is copied to remote hosts and
# run there, so it must stay linkable alone.
$(PROBE): src/probe/probe.cpp
	@mkdir -p $(@D)
	$(CXX) $(PROBE_CXXFLAGS) -o $@ $<

probe-clean:
	rm -f $(PROBE)
# ============================================================================
# P4 runner (p4exec, 2026-12-02): the fleet-extract runner CLI — the missing
# spawn target p10judge MEASURE 2 named ("no runner binary anywhere"). APPEND-ONLY
# LAW (lead, chain law 2026-12-02): every line ABOVE this block is byte-identical
# to cb7996f; these lines ONLY append at file end (another lane stages a Makefile
# change concurrently — this file must stay merge-trivial from the tail).
#
# main()-TU law generalization (COLLECTOR/CONTROL/MEMORYD/session_push precedent,
# Makefile:10-29 + spec §1): src/runner/ sits OUTSIDE both wildcards (:7-8);
# main.cpp owns main() and is NEVER a fleet-test input; route.cpp/window.cpp join
# ONLY the runner link (they carry llama symbols); the PURE runner surface lives
# inline in src/runner/*.hpp, reached by src/tests/test_runner_{route,window}.cpp
# through the untouched TEST_SRCS wildcard WITHOUT any llama link (spec §4(v)).
#
# llama link surface MEASURED 2026-12-02 at the pinned NUC build (~/llama.cpp HEAD
# 918fe468dbaae80bcdaf975c1b368023f2578ead, GGML_VULKAN=ON): ldconfig has zero
# ggml/llama entries, so the -rpath is mandatory; the -l: pins mirror
# build/tools/llama-bench/CMakeFiles/llama-bench.dir/link.txt + readelf RUNPATH.
# ck-1 proof (pack proof/ck1): compile 0 warnings, link 0 warnings, 20/20 nm
# symbols resolve against exactly these inputs, ONE greedy token, exit 0.
LLAMA_ROOT      := /home/yonneh/llama.cpp
LLAMA_INCLUDES  := -I$(LLAMA_ROOT)/include -I$(LLAMA_ROOT)/common \
        -I$(LLAMA_ROOT)/vendor/nlohmann/.. -I$(LLAMA_ROOT)/vendor/sheredom/.. \
        -I$(LLAMA_ROOT)/ggml/include
LLAMA_LINK      := -L$(LLAMA_ROOT)/build/bin -Wl,-rpath,$(LLAMA_ROOT)/build/bin \
        -l:libllama.so.1.1.0 -l:libllama-common.so.1.1.0 -l:libggml.so.1.1.1 \
        -l:libggml-base.so.1.1.1 -l:libggml-cpu.so.1.1.1 -l:libggml-vulkan.so.1.1.1 \
        $(LLAMA_ROOT)/build/common/libllama-common-base.a
RUNNER_MAIN_SRC := src/runner/main.cpp
RUNNER_LIB_SRCS := src/runner/route.cpp src/runner/window.cpp
# $(LIBS) whole (memoryd precedent :99-102) — no new third-party link deps; the
# vendored zstd is NOT needed here (the runner reads framed fuel from stdin).
$(BUILD)/runner: $(RUNNER_MAIN_SRC) $(RUNNER_LIB_SRCS) $(LIB_SRCS) \
        src/runner/route.hpp src/runner/window.hpp \
        src/core/scrub.hpp src/core/extract.hpp src/core/job.hpp src/core/ingest.hpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(RUNNER_MAIN_SRC) $(RUNNER_LIB_SRCS) $(LIB_SRCS) $(LLAMA_INCLUDES) $(LLAMA_LINK) $(LIBS) -o $@

# .PHONY (probe style precedent :125):
.PHONY: runner

runner: $(BUILD)/runner

# ============================================================================
# APPEND-ONLY (the law at Makefile:161-164 says everything after that block is
# appended at file end and the head stays byte-identical): this block is new.
# --- zstdcat: the .zstd -> stdout decoder (src/tools/) ----------------------
# Finding F8, measured against this file: src/tools/ is OUTSIDE both wildcards
# (Makefile:7-8 — CORE_SRCS is src/core/*.cpp, TEST_SRCS is src/tests/*.cpp) and
# no rule names src/tools/zstdcat.cpp, so as landed NOTHING BUILDS IT — the same
# silent-absence law the collector/memoryd/session_push TUs are named under
# (Makefile:10-29). Named-TU rule per that precedent; probe-style link (the
# :150-152 law: self-contained TU, no fleet objects, no $(LIBS)) plus the vendored
# decoder objects, which is exactly what zstdcat.cpp's header comment now cites.
# NOT added to `all` (:71 all: $(BUILD)/fleet-test) and NOT added to `test`
# (:80) — `make` and `make test` keep their exact input sets and behaviour.
ZSTD_CAT_SRC := src/tools/zstdcat.cpp

$(BUILD)/zstdcat: $(ZSTD_CAT_SRC) $(ZSTD_DEPS) $(ZSTD_DIR)/zstd.h
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(ZSTD_CAT_SRC) $(ZSTD_DEPS) -o $@

.PHONY: zstdcat
zstdcat: $(BUILD)/zstdcat

# ============================================================================
# APPEND-ONLY (the law at :161-164 — "every line ABOVE this block is byte-identical to
# cb7996f"; the block moved down the file as sections were appended, this cite was written
# against :151-154 and re-read at :161-164 on 2026-12-04). ggml, vendored 2026-12-03 —
# provenance, license, measured content and the device facts are in
# third_party/VENDORED.md.
# --- ggml: the vendored tensor/GGUF library (third_party/llama.cpp/ggml) ----
# WHY (measured, not recalled): the operator ruled "setup a similar solution - no
# external llama.cpp binary", and the external tree is gone — `git -C
# C:\Projects\llama.cpp` answers "cannot change to 'C:\Projects\llama.cpp': No
# such file or directory", which is exactly what the X1 build used for
# -I .../ggml/include. The runner rule at :194-198 ($(BUILD)/runner, whose recipe ends in
# $(LLAMA_INCLUDES) $(LLAMA_LINK)) is the NUC link against /home/yonneh/llama.cpp and
# stays byte-untouched (append-only law). Both cites re-read 2026-12-04.
# WHAT: revision ff5a23376725e5a889fa0bfb987b7541dc304da0 — the SAME revision the
# recovered OLS tree pinned (vendor/llama.cpp/.pin) — subtree ggml/ only; the pin
# file third_party/llama.cpp/.pin carries the hash next to the sources.
# SHAPE: a static archive on purpose. No shared lib, no -rpath, no loader search:
# nothing here can resolve to a ggml installed outside this tree.
# TRANSFER (re-measured 2026-12-04 on the fcb-e run-03 extract — it bit once, and my first
# published numbers here did not reproduce): these targets need a SECOND tar of
# third_party/llama.cpp, because the fleet-test transfer excludes that path (excludes:
# build, .git, third_party/llama.cpp, third_party/libssh2). A lane that only gets the
# fleet-test tar cannot build ANY ggml target: make answers "No rule to make target" for
# the sources — it does not skip the rule. WHAT TRAVELS: 7,571,858 B gzipped
# (llama-r03.tar.gz). WHAT LANDS, du -sb on the extract: third_party/llama.cpp whole
# 27,592,695 B; excluding its nested .git 23,055,566 B; ggml/ 23,054,423 B; .pin 41 B —
# so the subset these rules actually read is 23,054,464 B. The 4,537,129 B difference is a
# NESTED .git WORKTREE (38 files: config, config.worktree, HEAD, index, shallow, hooks/)
# carrying no source at all. It is also why my first figures here (28,789,248 B whole /
# 24,201,728 B subset) were wrong: the X1 sum behind them was taken with
# Get-ChildItem -Recurse -File WITHOUT -Force, which silently skips a hidden directory —
# so that number was neither the whole subtree nor the subset, and it was stated as if it
# were the first. Method that reproduces: du -sb on the extract, -Force on X1, and quote
# the gz size when the claim is about what crosses the wire.
# ENCODING + SCOPE (r05 forensics, build2, 2026-12-04): 7,571,858 B is BSDTAR's encoding —
# GNU tar 1.35 yields 7,743,847 B for byte-identical content (1,551 entries both ways,
# sum_bytes 27,592,695 both ways); the invariant is sum_bytes, never the gz size. Scope,
# measured on the same run: the r05 gate built 777/777 with ZERO llama entries in the main
# tar — fleet-test needs none of this subtree. The second tar exists for the OPT-IN ggml
# targets only, which plain `make -j8` never reaches (all: is fleet-test); exercising those
# is a separate pass on the extract, reported apart from the suite totals.
CC ?= gcc
GGML_ROOT := third_party/llama.cpp/ggml
GGML_SRC  := $(GGML_ROOT)/src
# The ggml-cpu directory is part of the include surface, not an implementation detail: the
# vendored build adds it itself (third_party/llama.cpp/ggml/src/ggml-cpu/CMakeLists.txt:62
# `target_include_directories(${GGML_CPU_NAME} PRIVATE . ggml-cpu)`, where the two entries
# resolve to ggml/src and ggml/src/ggml-cpu). Without it the NUC compile stops at
# "ggml-cpu/amx/amx.h:2:10: fatal error: ggml-cpu-impl.h: No such file or directory"
# (measured in ggml-04.log; 14 objects had compiled before it, so this was the next wall,
# not the first).
GGML_INC  := -I$(GGML_ROOT)/include -I$(GGML_SRC) -I$(GGML_SRC)/ggml-cpu -I$(BUILD)/ggml/gen
# NUC (docs/hardware/NUC.md) is a Kaby Lake i7-8809G: AVX2 only, NO AVX-512.
# x86-64-v3 is therefore the floor for both boxes; -march=native is forbidden in
# any rule that is meant to run on the fleet, because the build box is not the
# run box.
GGML_ARCH     := -march=x86-64-v3
# _GNU_SOURCE is not decoration and it is not my invention: the vendored tree's own build
# sets it for this directory (third_party/llama.cpp/ggml/src/CMakeLists.txt:154
# `add_compile_definitions(_GNU_SOURCE)`). Without it the NUC compile fails, measured in
# ggml-02.log: implicit declarations of CPU_ALLOC/CPU_ALLOC_SIZE/CPU_ZERO/CPU_ZERO_S/
# CPU_SET_S/CPU_FREE/CPU_SET/pthread_getaffinity_np/pthread_setaffinity_np/getcpu,
# "'SCHED_BATCH' undeclared", and "unknown type name 'uint'" - all glibc extensions that
# -std=c11 keeps hidden until the feature macro is asked for.
GGML_CFLAGS   := -std=c11  -O2 -Wall -fPIC $(GGML_ARCH)
GGML_CXXFLAGS := -std=c++23 -O2 -Wall -fPIC $(GGML_ARCH)
GGML_DEFS     := -DGGML_USE_CPU -DGGML_STATIC -D_GNU_SOURCE
# ggml-version.h is a CONFIGURED header: it does not exist in the checkout. The vendored
# tree ships ggml/src/ggml-version.h.in and CMake writes the real header into its build
# directory (src/CMakeLists.txt:216 `configure_file(ggml-version.h.in
# ${CMAKE_CURRENT_BINARY_DIR}/ggml-version.h @ONLY)`); the first compile answered
# "ggml.c:4:10: fatal error: ggml-version.h: No such file or directory". So this rule
# configures it too - INTO build/, never into third_party/ (vendored, read-only by law) -
# and the two substitutions are the values of the two @VARS@ the template needs:
#   @GGML_VERSION@      <- 0.27.0, from ggml/CMakeLists.txt:6-9,31 (MAJOR.MINOR.PATCH).
#   @GGML_BUILD_COMMIT@ <- the tree's own pin, third_party/llama.cpp/.pin. CMake derives
#                          this from git (ggml/CMakeLists.txt:18) and falls back to the
#                          literal "unknown" when git gives nothing (:33-34); a vendored
#                          subtree has no .git of its own, so the pin file is the honest
#                          source and "unknown" is the honest fallback, never a guess.
GGML_GEN_DIR  := $(BUILD)/ggml/gen
GGML_VERSION  := 0.27.0
# One variable for the pin path so the prerequisite and the read can never disagree. It is
# $(GGML_ROOT)/../.pin, i.e. third_party/llama.cpp/.pin - NOT under ggml/ (my first spelling
# said $(GGML_ROOT)/.pin and make answered, measured in ggml-03.log line 1: "No rule to make
# target 'third_party/llama.cpp/ggml/.pin', needed by 'build/ggml/gen/ggml-version.h'").
GGML_PIN      := $(GGML_ROOT)/../.pin
GGML_COMMIT   := $(shell cat $(GGML_PIN) 2>/dev/null || echo unknown)
# Base TUs measured at this pin: 11 .c/.cpp directly under ggml/src (ggml.c, ggml.cpp,
# ggml-alloc.c, ggml-backend{,-reg,-meta,-dl}.cpp/c, ggml-opt.cpp, ggml-threading.cpp,
# gguf.cpp), plus the CPU backend's 10 files at one level under ggml/src/ggml-cpu/. The
# "(73 files)" that stood here was written before anything had ever compiled and counts
# nothing this archive contains, so it is gone; the archive's real contents are counted
# in the build log, not in a comment.
# SCOPED EXPANSION (lead ruling 2026-12-04, after the link named its symbols): the CPU
# sources also take ggml-cpu/arch/x86/ and ggml-cpu/tiled/, because the probe link said
# those are the members a working x86 CPU backend needs. Verbatim from that link
# (/tmp/lt_err.txt, 31 unique undefined symbols, unchanged by -Wl,--start-group, so they
# are missing MEMBERS and not an archive-order artifact):
#   quantize_row_q8_0 / quantize_row_q8_1 / quantize_row_q8_K / ggml_vec_dot_q4_0_q8_0 /
#   ggml_vec_dot_q8_0_q8_0 / ggml_vec_dot_q2_K_q8_K .. ggml_vec_dot_iq1_m_q8_K /
#   ggml_vec_dot_tq1_0_q8_K / ggml_vec_dot_mxfp4_q8_0 / ggml_vec_dot_nvfp4_q8_0 ...
#     -> defined in ggml-cpu/arch/x86/quants.c (measured by grep in the vendored tree;
#     ggml-quants.c is in the set and compiled with 79 external symbols, and does NOT
#     define these - on x86 the ISA versions live in arch/x86).
#   ggml_tiled_wdata_size / ggml_compute_forward_mul_mat_tiled /
#   ggml_compute_forward_mul_mat_id_tiled
#     -> defined in ggml-cpu/tiled/tiled.cpp.
# DELIBERATELY NOT ADDED, per the same ruling: the other arch/* directories
# (arm, riscv, s390, powerpc, loongarch, wasm) - wrong-ISA members in an x86 archive are
# a new class of lie - and amx/, whose files need per-file -m flags upstream sets in
# CMake; if a rebuilt link still names amx symbols, that goes back to the lead with the
# CMake lines quoted rather than being compiled here with guessed flags.
GGML_C_SRCS   := $(wildcard $(GGML_SRC)/*.c) $(wildcard $(GGML_SRC)/ggml-cpu/*.c) \
                 $(wildcard $(GGML_SRC)/ggml-cpu/arch/x86/*.c)
GGML_CPP_SRCS := $(wildcard $(GGML_SRC)/*.cpp) $(wildcard $(GGML_SRC)/ggml-cpu/*.cpp) \
                 $(wildcard $(GGML_SRC)/ggml-cpu/arch/x86/*.cpp) \
                 $(wildcard $(GGML_SRC)/ggml-cpu/tiled/*.cpp)
# The two patsubsts must CONSUME the suffix they re-add. As first landed they were
# $(patsubst $(GGML_SRC)/%,build/ggml/%.c.o,...), which leaves the stem as "ggml-alloc.c"
# and so asks for build/ggml/ggml-alloc.c.c.o; the pattern rule below then looks for a
# prerequisite named .../ggml/src/ggml-alloc.c.c and make answers, measured on the NUC
# (ggml-01.log, line 1, zero objects built): "No rule to make target
# 'build/ggml/ggml-alloc.c.c.o', needed by 'build/libggml.a'. Stop." Matching %.c -> %.c.o
# (and %.cpp -> %.cpp.o) keeps the intended build/ggml/<relpath>.c.o naming and is the only
# change here.
GGML_C_OBJS   := $(patsubst $(GGML_SRC)/%.c,build/ggml/%.c.o,$(GGML_C_SRCS))
GGML_CPP_OBJS := $(patsubst $(GGML_SRC)/%.cpp,build/ggml/%.cpp.o,$(GGML_CPP_SRCS))

# The configure_file equivalent, in make: one substitution pass over the vendored template,
# written into build/ (never into third_party/). $< is the template; the two @VARS@ are the
# only substitutions the template contains (ggml-version.h.in is 4 lines, read: it defines
# GGML_VERSION and GGML_COMMIT and nothing else).
$(GGML_GEN_DIR)/ggml-version.h: $(GGML_SRC)/ggml-version.h.in $(GGML_PIN)
	@mkdir -p $(@D)
	sed -e 's/@GGML_VERSION@/$(GGML_VERSION)/' -e 's/@GGML_BUILD_COMMIT@/$(GGML_COMMIT)/' $< > $@

build/ggml/%.c.o: $(GGML_SRC)/%.c $(GGML_GEN_DIR)/ggml-version.h
	@mkdir -p $(@D)
	$(CC) $(GGML_CFLAGS) $(GGML_DEFS) $(GGML_INC) -c $< -o $@

build/ggml/%.cpp.o: $(GGML_SRC)/%.cpp $(GGML_GEN_DIR)/ggml-version.h
	@mkdir -p $(@D)
	$(CXX) $(GGML_CXXFLAGS) $(GGML_DEFS) $(GGML_INC) -c $< -o $@

$(BUILD)/libggml.a: $(GGML_C_OBJS) $(GGML_CPP_OBJS)
	@mkdir -p $(@D)
	rm -f $@
	ar rcs $@ $^

.PHONY: ggml
ggml: $(BUILD)/libggml.a

# --- ggml-vulkan: the image engine's backend. OPT-IN, because it cannot build ON X1
# yet (that is the "here": $env:VULKAN_SDK names C:\VulkanSDK\1.4.363.1 and that path
# DOES NOT EXIST; glslc is not on PATH; C:\Windows\System32\vulkan-1.dll is present,
# which is the runtime, not the SDK). On the NUC the guard below stands as the refusal
# law, not as a blocker: /usr/bin/glslc answers "shaderc 2026.3-1" (measured 2026-12-04).
# No script file is involved anywhere in this path, and that was checked rather
# than assumed: at this pin the SPIR-V comes from upstream's OWN C++ generator
# (ggml/src/ggml-vulkan/vulkan-shaders/vulkan-shaders-gen.cpp, included by the
# backend as ggml-vulkan-types.h:95 `#include "ggml-vulkan-shaders.hpp"`), so G1
# is satisfied by construction — there is no generate_spv.py to replace.
GGML_VULKAN ?= 0
GGML_VK_DIR   := $(GGML_SRC)/ggml-vulkan
GGML_VK_GEN   := $(GGML_VK_DIR)/vulkan-shaders/vulkan-shaders-gen.cpp
# The wildcard keeps the ".comp" extension, so it is stripped here: GGML_VK_GENCP below
# appends ".comp.cpp", and with the extension still on the stem the generated target came
# out doubled - build/ggml-vulkan/gen/acc.comp.comp.cpp - which no pattern rule can match,
# because the rule at the bottom of this block is gen/%.comp.cpp with the prerequisite
# vulkan-shaders/%.comp, so a stem of "acc.comp" asks for a source named acc.comp.comp.
# Measured, ggmvulkan-01.log line 1: "No rule to make target
# 'build/ggml-vulkan/gen/acc.comp.comp.cpp', needed by
# 'build/ggml-vulkan/obj/acc.comp.comp.cpp.o'. Stop." (the generator itself had already
# compiled clean by then, so this was the next wall, not the first). Same defect class as
# the GGML_C_OBJS patsubst above: a suffix consumed twice never matches its own rule.
GGML_VK_SHAD  := $(basename $(notdir $(wildcard $(GGML_VK_DIR)/vulkan-shaders/*.comp)))
GGML_VK_HPP   := $(BUILD)/ggml-vulkan/ggml-vulkan-shaders.hpp
GGML_VK_SPVD  := $(BUILD)/ggml-vulkan/vulkan-shaders.spv
GGML_VK_GENCP := $(patsubst %,$(BUILD)/ggml-vulkan/gen/%.comp.cpp,$(GGML_VK_SHAD))
# The extension-support defines upstream forwards to the generator
# (GGML_VULKAN_COOPMAT[2]_GLSLC_SUPPORT, _INTEGER_DOT, _BFLOAT16, _FLOAT_E2M1/E4M3,
# probed by running glslc at ggml-vulkan/CMakeLists.txt:40) are deliberately NOT
# set: the NUC device is gfx8_0 (RX Vega M GH, 4 GiB HBM2, mesa RADV) where
# cooperative matrix is not available, and `shaderFloat16 = false` there. The
# plain vulkan1.3 baseline is the path both the NUC card and the X1 3090 run.
GLSLC ?= glslc

ifeq ($(GGML_VULKAN),1)
ifeq ($(shell $(GLSLC) --version 2>/dev/null),)
$(error GGML_VULKAN=1 needs glslc and none answers as "$(GLSLC)". Install a Vulkan SDK (Downloads has vulkansdk-windows-X64-1.4.363.0.exe / 1.4.350.0.exe) or pass GLSLC=/path/to/glslc. See third_party/VENDORED.md)
endif
endif

$(BUILD)/ggml-vulkan/vulkan-shaders-gen: $(GGML_VK_GEN)
	@mkdir -p $(@D)
	$(CXX) -std=c++23 -O2 -Wall -pthread $< -o $@ -pthread

# First pass creates the shared header; upstream runs it with only --output-dir
# and --target-hpp (ggml-vulkan/CMakeLists.txt:227-235).
$(GGML_VK_HPP): $(BUILD)/ggml-vulkan/vulkan-shaders-gen
	@mkdir -p $(@D)
	$(BUILD)/ggml-vulkan/vulkan-shaders-gen --output-dir $(GGML_VK_SPVD) --target-hpp $@

# Then ONE invocation per .comp, exactly as :242-255 does it. They all append to
# the same --target-hpp, so they must not run concurrently: .NOTPARALLEL below is
# what keeps that honest instead of a race that produces a truncated header.
$(BUILD)/ggml-vulkan/gen/%.comp.cpp: $(GGML_VK_DIR)/vulkan-shaders/%.comp $(GGML_VK_HPP) $(BUILD)/ggml-vulkan/vulkan-shaders-gen
	@mkdir -p $(@D)
	$(BUILD)/ggml-vulkan/vulkan-shaders-gen --glslc $(GLSLC) --source $< --output-dir $(GGML_VK_SPVD) --target-hpp $(GGML_VK_HPP) --target-cpp $@

.NOTPARALLEL: $(GGML_VK_GENCP)

GGML_VK_SRCS := $(wildcard $(GGML_VK_DIR)/*.cpp)
GGML_VK_SRC_OBJS := $(patsubst $(GGML_VK_DIR)/%.cpp,$(BUILD)/ggml-vulkan/obj/%.cpp.o,$(GGML_VK_SRCS))
GGML_VK_GEN_OBJS := $(patsubst $(BUILD)/ggml-vulkan/gen/%,$(BUILD)/ggml-vulkan/obj/%.o,$(GGML_VK_GENCP))
# Pattern rules, not a shell loop: the build definition stays free of shell
# control flow, so nothing in this repo is a script pretending to be config.
$(BUILD)/ggml-vulkan/obj/%.cpp.o: $(GGML_VK_DIR)/%.cpp $(GGML_VK_HPP)
	@mkdir -p $(@D)
	$(CXX) $(GGML_CXXFLAGS) $(GGML_DEFS) -DGGML_USE_VULKAN $(GGML_INC) -I$(@D)/.. -c $< -o $@

$(BUILD)/ggml-vulkan/obj/%.comp.cpp.o: $(BUILD)/ggml-vulkan/gen/%.comp.cpp $(GGML_VK_HPP)
	@mkdir -p $(@D)
	$(CXX) $(GGML_CXXFLAGS) $(GGML_DEFS) -DGGML_USE_VULKAN $(GGML_INC) -I$(@D)/.. -c $< -o $@

# $(BUILD)/libggml.a is an ORDERING prerequisite here, never an `ar` operand, and that is a
# measured finding rather than a style choice. With it in $^, `ar rcs` did not merge it: it
# stored an archive INSIDE the archive as a member literally named libggml.a - `ar t` counted
# 159 members for 158 objects - binutils then refused to read it
# ("nm: libggml.a: file format not recognized"), and ld does not scan a nested archive either:
# probing against this artifact ALONE left exactly one undefined reference,
# `ggml_backend_dev_count`, which is precisely the symbol the fold was supposed to supply. So
# the contract stated in third_party/VENDORED.md terms is the honest one: this archive holds
# the vulkan objects, and a consumer links BOTH archives. Order is not load-bearing (measured
# both ways, `libggml-vulkan.a libggml.a` and the reverse: 0 undefined each), because each
# archive's needed symbols come from objects the other one pulls. What the pair probe does NOT
# prove: vulkan device registration. That probe referenced only ggml_backend_dev_count, so the
# linker took nothing out of the vulkan archive and the run printed CPU only - "register_backend:
# registered backend CPU (1 devices)" / "register_device: registered device CPU (Intel(R) Core(TM)
# i7-8809G CPU @ 3.10GHz)". The vulkan path stays unproven at runtime until something on the NUC's
# gfx8_0 card (mesa RADV; /usr/share/vulkan/icd.d/radeon_icd.json present, measured) asks for a vk
# symbol; a refusal from that ICD will be quoted as an observation, not chased as a defect.
$(BUILD)/libggml-vulkan.a: $(GGML_VK_SRC_OBJS) $(GGML_VK_GEN_OBJS) $(BUILD)/libggml.a
	@mkdir -p $(@D)
	rm -f $@
	ar rcs $@ $(GGML_VK_SRC_OBJS) $(GGML_VK_GEN_OBJS)

.PHONY: ggml-vulkan
ggml-vulkan: $(BUILD)/libggml-vulkan.a
