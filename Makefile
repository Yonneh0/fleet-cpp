CXX      := g++
CXXFLAGS := -std=c++23 -O2 -Wall -Wextra -pthread
INCLUDES := -Isrc -Ithird_party/llama.cpp/ggml/src -Ithird_party/llama.cpp/ggml/include  # engine seam: ggml-quants.h and block structs in ggml/src, ggml.h in ggml/include
BUILD    := build
LIBS     := -lssh2 -lssl -lcrypto

# --- the version stamp (the version law lives in src/core/version.hpp) -------
# The version a binary carries is the commit its code stands on, stamped with
# the moment of the build. The stamp is a generated TU every binary links; the
# edge below is always fresh, so a no-change run recompiles the one stamp TU
# and relinks, and never the rest of the tree. Defined here because the rules
# that name it parse their prerequisites when the rule is read.
VERSION_STAMP     := $(BUILD)/version_stamp.cpp
VERSION_STAMP_OBJ := $(BUILD)/obj/version_stamp.o

# Object model (operator order, 2026-12-09): every TU compiles once to
# build/obj/<path>.o and every target links objects. A changed source
# recompiles its own object only; a changed header recompiles just the
# dependents, because each object carries its dependency list below. make -j
# now divides the tree across cores instead of one invocation eating all of
# it. The per-target lists below still name every TU that joins each binary —
# the silent-absent-TU traps these comments guard stay guarded, in objects.
# The dependency lists below are only as good as the find that gathers them:
# POSIX shells get find(1); on Windows find is FIND.EXE with unrelated semantics,
# so the Windows branch walks with dir /b /s instead. Without this the -include
# below silently gathers nothing on Windows and header moves stop recompiling
# dependents there (the NUC gate is Linux either way; this keeps the edit box
# honest too). Deliberately NOT $(wildcard): wildcard cannot recurse.
ifeq ($(OS),Windows_NT)
DEPFILES := $(shell dir /b /s build\obj\*.d 2>nul)
else
DEPFILES := $(shell find $(BUILD)/obj -name '*.d' 2>/dev/null)
endif
# The include sits ABOVE every rule on purpose, but an included .d file carries a
# target line of its own (build/obj/<path>.o: <source> <headers>), and make takes
# its default goal from the FIRST target it meets — which, before this line was
# added, was the first .d file's object (measured 2026-12-09: a bare make -j8
# answered "third_party/zstd/.../debug.o is up to date" and did nothing else).
# Naming the goal here pins `make` to the whole tree regardless of .d ordering.
.DEFAULT_GOAL := all
-include $(DEPFILES)

objs = $(patsubst %.cpp,$(BUILD)/obj/%.o,$(filter %.cpp,$1)) \
       $(patsubst %.c,$(BUILD)/obj/%.o,$(filter %.c,$1))

$(BUILD)/obj/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) -MMD -MP -c $< -o $@

$(BUILD)/obj/%.o: %.c
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) -MMD -MP -c $< -o $@

CORE_SRCS := $(wildcard src/core/*.cpp)
TEST_SRCS := $(wildcard src/tests/*.cpp)

# src/servers/ is OUTSIDE both wildcards above, so the collector TU is named explicitly -
# otherwise build/fleet-test links and runs without the collector, and test_collector.cpp's
# 21 cases (counted 2026-12-04 by grepping lines beginning `FLEET_CASE`) never register.
COLLECTOR_SRC := src/servers/collector.cpp
STATUS_SRC    := src/servers/statussvc.cpp
# control_server.cpp owns main(): it is NEVER a fleet-test input, only a fleet-control one.
CONTROL_SRC   := src/servers/control_server.cpp
# after Makefile:54 (CONTROL_SRC line) — memoryd.cpp owns main(): NEVER a fleet-test input;
# memoryd_svc.cpp carries no main() and MUST join fleet-test explicitly:
MEMORYD_SRC     := src/servers/memoryd.cpp
MEMORYD_SVC_SRC := src/servers/memoryd_svc.cpp
# after memoryd lines — session-push successor (X1 fleet binary replacing the
# PS V0 push-sessions.ps1; laws: memoryd named caps,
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
# image doors names it too, when that wiring lands (the doors mount on the same server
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
# Voice studio (the OLS recovery track, SPEC.md#audio-studio): the /voice/* doors over the TTS seam.
# Same precedent as imagesvc and projectsvc: named once as a var, listed in the
# fleet-test prereqs AND in the fleet-control link line. voicesvc.cpp carries no
# main(); the seam is dlopen'd inside it, so nothing links the TTS library here.
VOICESVC_SRC := src/servers/voicesvc.cpp
# Settings doors for the restored chrome's config panel (web/config.js): the .env
# rows, the machine-manager question, the page-source question. Named once as a
# var, listed in the fleet-test prereqs AND in the fleet-control link line — the
# imagesvc/projectsvc/voicesvc precedent (:70-95 law).
CONFIGSVC_SRC := src/servers/configsvc.cpp
# Engine seam (src/engine/): the dynamic-quant arithmetic over the vendored ggml
# kernels (the q2_K row path first). NOT linked into any daemon — engine_api.h's
# law keeps the engine out of the server — but fleet-test links it so the quant
# path is pinned in the suite, and the future engine library takes the same
# wildcard on its own link line. src/engine/ is outside both wildcards above, so
# it is named here once, the imagesvc/projectsvc precedent (:68-86). engine.cpp
# itself is filtered OUT: it pulls the Vulkan headers, and the box law is that
# fleet-test builds where no Vulkan SDK stands — the shared library block below
# names it explicitly.
$(filter-out src/engine/engine.cpp,$(wildcard src/engine/*.cpp))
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
# CORRECTION 2026-12-06 (phase C mount pack, the mount ruling): fleet-control JOINS
# fleet-webd in linking the studio set — $(PROJECTSVC_SRC) $(IMAGESVC_SRC)
# $(GITCORE_SRCS) $(ZSTD_DEPS) with the bake defines (the rule below carries it). The
# remaining four base daemons (memoryd, memoryctl, fleet-push, fleet-probe) still keep
# their exact BASE input sets — verified by hashing the expanded `make -n all` command
# against the pin's, unchanged.
GITCORE_SRCS := $(wildcard src/gitcore/*.cpp)
# ...and the reverse trap, measured: src/core/test.cpp is the fleet-test HARNESS and also owns
# a main(), but it is inside the CORE_SRCS wildcard, so the control link must filter it out
# or ld dies with "multiple definition of `main'".
LIB_SRCS      := $(filter-out src/core/test.cpp,$(CORE_SRCS))

.PHONY: all test clean control memoryctl

all: $(BUILD)/fleet-test

$(BUILD)/fleet-test: $(call objs,$(CORE_SRCS) $(TEST_SRCS) $(GITCORE_SRCS) $(COLLECTOR_SRC) $(STATUS_SRC) $(MEMORYD_SVC_SRC) $(SESSIONPUSH_SVC) $(IMAGESVC_SRC) $(PROJECTSVC_SRC) $(VOICESVC_SRC) $(CONFIGSVC_SRC) $(ENGINE_SRCS) $(ZSTD_DEPS)) src/core/honesty.hpp src/core/test.hpp src/servers/collector.hpp src/servers/memoryd_svc.hpp \
        src/servers/imagesvc.hpp src/servers/projectsvc.hpp src/servers/voicesvc.hpp src/servers/configsvc.hpp src/servers/statussvc.hpp src/engine/engine_api.h src/tts/seam.hpp src/tts/wav.hpp $(BUILD)/libggml.a
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(filter %.o,$^) $(BUILD)/libggml.a $(LIBS) -o $@

test: all
	./$(BUILD)/fleet-test

clean:
	rm -rf $(BUILD)

# --- fleet-control: the control server (collector thread + httpsrv + MCP subset) ---
# Same compile-in-place style as the rules above; link libs are the existing $(LIBS)
# (-lssh2 -lssl -lcrypto) plus -pthread already in CXXFLAGS. Run it from the repo root:
# the loader default is config/board.toml and set_static_dir("web") is cwd-relative.
# PHASE C MOUNT PACK (the mount ruling): this daemon also carries BOTH studios' doors —
# the link set is fleet-webd's (:154-158 law) plus $(IMAGESVC_SRC): projectsvc +
# imagesvc + gitcore + the vendored zstd subset with its bake defines. No new auth:
# every studio path rides the "/api/" prefix the pre-hook already covers.
$(BUILD)/fleet-control: $(call objs,$(CONTROL_SRC) $(COLLECTOR_SRC) $(STATUS_SRC) $(LIB_SRCS) $(PROJECTSVC_SRC) $(IMAGESVC_SRC) $(VOICESVC_SRC) $(CONFIGSVC_SRC) $(GITCORE_SRCS) $(ZSTD_DEPS)) src/servers/collector.hpp \
        src/core/http_server.hpp src/core/http.hpp src/core/config.hpp src/servers/configsvc.hpp src/servers/voicesvc.hpp src/core/http_client.hpp src/core/jsonrpc.hpp \
        src/servers/projectsvc.hpp src/servers/imagesvc.hpp src/servers/voicesvc.hpp src/servers/statussvc.hpp src/tts/seam.hpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(filter %.o,$^) $(LIBS) -o $@

control: $(BUILD)/fleet-control

# after control (:90-92) — same single-line style (:92 keeps LIBS whole); LIB_SRCS now carries
# store.cpp and bm25.cpp via the wildcard — exactly the set fleet-control links, so memoryd
# links LIBS whole (brief §6: memoryd needs NO -lssh2/-lssl of its own beyond them).
$(BUILD)/memoryd: $(call objs,$(MEMORYD_SRC) $(MEMORYD_SVC_SRC) $(LIB_SRCS)) \
        src/servers/memoryd_svc.hpp src/core/http_server.hpp src/core/auth.hpp src/core/jsonrpc.hpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(filter %.o,$^) $(LIBS) -o $@

# .PHONY (probe style precedent, :125):
.PHONY: memoryd
memoryd: $(BUILD)/memoryd

# --- memoryctl: P2 memory-store CLI (fold/lint/commit) + git hook modes (tracked copies) ---
# main() law: src/servers/memoryctl.cpp is inside NEITHER wildcard and is NEVER a fleet-test
# input (the Makefile:14-15 precedent above; the :16-19 reverse trap is why the control link
# filters test.cpp, and memoryctl must not appear in fleet-test's line either). Named-TU
# rule per OQ-52 ruling (a)+(c): binary EXACTLY $(BUILD)/memoryctl.
MEMORYCTL_SRC := src/servers/memoryctl.cpp

$(BUILD)/memoryctl: $(call objs,$(MEMORYCTL_SRC) $(LIB_SRCS)) src/core/store.hpp src/core/json.hpp src/core/honesty.hpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(filter %.o,$^) $(LIBS) -o $@

memoryctl: $(BUILD)/memoryctl

# --- fleet-webd: the project-door host (port 9122) ---
# THE FIRST DAEMON TO LINK ANY GITCORE OBJECT. Makefile:70-72 said it in front of everyone
# ("No daemon links any gitcore object yet — that is P16-D's move") and src/servers/webd.cpp:15-24
# is the move, stated by its own author before anyone built it: projectsvc.cpp calls `gc::`
# throughout (projectsvc.cpp:165), so a project-door host must link the subsystem whole.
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

$(BUILD)/fleet-webd: $(call objs,$(WEBD_SRC) $(PROJECTSVC_SRC) $(LIB_SRCS) $(GITCORE_SRCS) $(ZSTD_DEPS)) \
        src/servers/projectsvc.hpp src/core/http_server.hpp src/core/auth.hpp \
        src/core/http.hpp src/core/toml.hpp src/core/honesty.hpp
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(filter %.o,$^) $(LIBS) -o $@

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
$(BUILD)/fleet-push: $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) $(SESSIONPUSH_HDR) $(ZSTD_DEPS) src/core/store.cpp src/core/json.cpp $(VERSION_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(SESSIONPUSH_MAIN) $(SESSIONPUSH_SVC) src/core/store.cpp src/core/json.cpp $(VERSION_STAMP) $(ZSTD_DEPS) -o $@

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

$(BUILD)/zstdcat: $(ZSTD_CAT_SRC) $(ZSTD_DEPS) $(ZSTD_DIR)/zstd.h $(VERSION_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(ZSTD_CAT_SRC) $(VERSION_STAMP) $(ZSTD_DEPS) -o $@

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
# external llama.cpp binary". A clone DOES exist at C:\Projects\llama.cpp
# (re-measured 2026-12-05 by scrub3) — it is an unrelated working clone, nothing
# pins it and no fleet-cpp target references it; the vendored ggml below is the
# only source the build consumes. Historical note: the pre-reset X1 build pointed The runner rule at :194-198 ($(BUILD)/runner, whose recipe ends in
# $(LLAMA_INCLUDES) $(LLAMA_LINK)) is the NUC link against /home/yonneh/llama.cpp and
# stays byte-untouched (append-only law). Both cites re-read 2026-12-04.
# WHAT: revision ff5a23376725e5a889fa0bfb987b7541dc304da0 — the SAME revision the
# recovered OLS tree pinned (vendor/llama.cpp/.pin) — subtree ggml/ only; the pin
# file third_party/llama.cpp/.pin carries the hash next to the sources.
# SHAPE: a static archive on purpose. No shared lib, no -rpath, no loader search:
# nothing here can resolve to a ggml installed outside this tree.
# TRANSFER (re-measured 2026-12-04 — it bit once, and my first
# published numbers here did not reproduce): these targets need a SECOND tar of
# third_party/llama.cpp, because the fleet-test transfer excludes that path (excludes:
# build, .git, third_party/llama.cpp, third_party/libssh2). A lane that only gets the
# fleet-test tar cannot build ANY ggml target: make answers "No rule to make target" for
# the sources — it does not skip the rule. WHAT TRAVELS: 7,571,858 B gzipped.
# WHAT LANDS, du -sb on the extract: third_party/llama.cpp whole
# 27,592,695 B; excluding its nested .git 23,055,566 B; ggml/ 23,054,423 B; .pin 41 B —
# so the subset these rules actually read is 23,054,464 B. The 4,537,129 B difference is a
# NESTED .git WORKTREE (38 files: config, config.worktree, HEAD, index, shallow, hooks/)
# carrying no source at all. It is also why my first figures here (28,789,248 B whole /
# 24,201,728 B subset) were wrong: the X1 sum behind them was taken with
# Get-ChildItem -Recurse -File WITHOUT -Force, which silently skips a hidden directory —
# so that number was neither the whole subtree nor the subset, and it was stated as if it
# were the first. Method that reproduces: du -sb on the extract, -Force on X1, and quote
# the gz size when the claim is about what crosses the wire.
# ENCODING + SCOPE: 7,571,858 B is BSDTAR's encoding —
# GNU tar 1.35 yields 7,743,847 B for byte-identical content (1,551 entries both ways,
# sum_bytes 27,592,695 both ways); the invariant is sum_bytes, never the gz size. Scope,
# read off the target graph: fleet-test needs none of this subtree — the main tar carries
# ZERO llama entries. The second tar exists for the OPT-IN ggml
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
# (measured: 14 objects had compiled before it, so this was the next wall,
# not the first).
GGML_INC  := -I$(GGML_ROOT)/include -I$(GGML_SRC) -I$(GGML_SRC)/ggml-cpu -I$(BUILD)/ggml/gen
# The NUC is a Kaby Lake i7-8809G: AVX2 only, NO AVX-512.
# x86-64-v3 is therefore the floor for both boxes; -march=native is forbidden in
# any rule that is meant to run on the fleet, because the build box is not the
# run box.
GGML_ARCH     := -march=x86-64-v3
# _GNU_SOURCE is not decoration and it is not my invention: the vendored tree's own build
# sets it for this directory (third_party/llama.cpp/ggml/src/CMakeLists.txt:154
# `add_compile_definitions(_GNU_SOURCE)`). Without it the NUC compile fails, measured:
# implicit declarations of CPU_ALLOC/CPU_ALLOC_SIZE/CPU_ZERO/CPU_ZERO_S/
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
# said $(GGML_ROOT)/.pin and make answered, measured: "No rule to make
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
# (first refusal, zero objects built): "No rule to make target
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
# Measured, make's first answer: "No rule to make target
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

# ============================================================================
# APPEND-ONLY (the law at :161-164 — every line ABOVE this block is byte-identical;
# new blocks land at file end). --- sessioncat: the SF-1 forensics CLI over .zstd
# session files (src/tools/) — index / inventory / extract / stitch. Same silent-absence
# law the collector/memoryd/session_push TUs are named under (Makefile:10-29): src/tools/
# is OUTSIDE both wildcards (Makefile:7-8), so as landed NOTHING BUILDS IT. Named-TU rule
# riding the zstdcat precedent (:258-265) — but NOT pure probe-style: sessioncat.hpp
# consumes fleet::Json, so src/core/json.cpp joins the link beside the vendored decoder
# objects. NOT added to `all` (:71) or `test` (:80) — make/make test keep their exact
# input sets; the index/inventory/extract/stitch logic is pinned instead by
# src/tests/test_sessioncat.cpp, which joins the suite through the TEST_SRCS wildcard.
SESSIONCAT_SRC := src/tools/sessioncat.cpp
JSON_SRC       := src/core/json.cpp

$(BUILD)/sessioncat: $(SESSIONCAT_SRC) src/tools/sessioncat.hpp $(JSON_SRC) $(ZSTD_DEPS) $(ZSTD_DIR)/zstd.h $(VERSION_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(SESSIONCAT_SRC) $(JSON_SRC) $(VERSION_STAMP) $(ZSTD_DEPS) -o $@

.PHONY: sessioncat
sessioncat: $(BUILD)/sessioncat

# ============================================================================
# APPEND-ONLY (same law as the sessioncat block above) -- sessionweb: the SF-3
# extraction/management host (web/sessions.html) over the sessioncat pure
# surface. Self-contained: http_server + http + honesty + json + the vendored
# zstd decoder. NO libssh2/gitcore -- $(LIBS) is NOT linked -- so it builds
# on X1 like sessioncat. Named-TU rule (src/tools/ sits outside both
# wildcards); NOT added to all/test.
SESSIONWEB_SRC  := src/tools/sessionweb.cpp
HTTP_SERVER_SRC := src/core/http_server.cpp
HTTP_SRC        := src/core/http.cpp
HONESTY_SRC     := src/core/honesty.cpp

$(BUILD)/sessionweb: $(SESSIONWEB_SRC) src/tools/sessioncat.hpp src/tools/sessionweb_policy.hpp $(HTTP_SERVER_SRC) $(HTTP_SRC) $(HONESTY_SRC) $(JSON_SRC) $(ZSTD_DEPS) $(ZSTD_DIR)/zstd.h $(VERSION_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ZSTD_DEFS) $(ZSTD_INC) $(SESSIONWEB_SRC) $(HTTP_SERVER_SRC) $(HTTP_SRC) $(HONESTY_SRC) $(JSON_SRC) $(VERSION_STAMP) $(ZSTD_DEPS) -o $@

.PHONY: sessionweb
sessionweb: $(BUILD)/sessionweb

# ============================================================================
# APPEND-ONLY (same law as the blocks above) -- the engine library: the image
# engine the server dlopens. Seam law (engine_api.h:7-13): never linked into a
# daemon, so NOT in `all`, NOT in `test`, NOT in any daemon link line; this
# block builds the shared library and nothing else. Named-TU rule: engine.cpp
# is outside both wildcards and filtered out of ENGINE_SRCS because it pulls
# the Vulkan headers; the ggml archives it links are already PIC (GGML_CFLAGS /
# GGML_CXXFLAGS carry -fPIC), so -shared links cleanly. -lvulkan is the loader
# the vulkan backend's objects call into; the box that builds this needs the
# SDK (nginx-less: glslc for the shader step, libvulkan-dev for the headers),
# which the NUC has and a plain edit box need not.
# The ggml-direct engine rule is gone with its source (operator ruling 2026-12-12:
# the backend is the vendored stable-diffusion.cpp). The seam library is built by
# the engine-seam block at the tail of this file; the phony target stays so that
# `make engine` keeps meaning "build the standing engine".

.PHONY: engine
engine: $(BUILD)/libfleet-engine.so

# ============================================================================
# APPEND-ONLY (same law as the blocks above) -- safetensors2gguf: the bridge
# from safetensors-shaped weights to the GGUF the engine reads. Named-TU rule:
# src/tools/ sits outside both wildcards, so the tool TU is named here and the
# suite pins the logic through the header (the sessioncat precedent at :560-579).
# Links the vendored ggml for the writer; not in `all`, not in any daemon.
ST2G_SRC := src/tools/safetensors2gguf.cpp

$(BUILD)/safetensors2gguf: $(ST2G_SRC) src/tools/safetensors2gguf.hpp $(JSON_SRC) $(BUILD)/libggml.a
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(ST2G_SRC) $(JSON_SRC) $(BUILD)/libggml.a -o $@

.PHONY: safetensors2gguf
safetensors2gguf: $(BUILD)/safetensors2gguf

# ============================================================================
# APPEND-ONLY (same law as the blocks above) -- the TTS backend: the vendored
# qwen3-tts.cpp pipeline compiled against THIS tree's ggml (its own ./ggml
# submodule is not checked out; GGML_INC points at the vendored ggml). The C
# API in src/qwen3tts_c_api.h is the seam surface; not in `all`, not in any
# daemon link (the engine law), and the suite dlopens it like the engine.
TTS_SRC_DIR := third_party/qwen3-tts.cpp/src
TTS_SRCS := $(TTS_SRC_DIR)/qwen3tts_c_api.cpp $(TTS_SRC_DIR)/qwen3_tts.cpp \
            $(TTS_SRC_DIR)/tts_transformer.cpp $(TTS_SRC_DIR)/text_tokenizer.cpp \
            $(TTS_SRC_DIR)/audio_tokenizer_encoder.cpp \
            $(TTS_SRC_DIR)/audio_tokenizer_codec_encoder.cpp \
            $(TTS_SRC_DIR)/audio_tokenizer_decoder.cpp \
            $(TTS_SRC_DIR)/gguf_loader.cpp $(TTS_SRC_DIR)/coreml_code_predictor_stub.cpp

$(BUILD)/libfleet-tts.so: $(TTS_SRCS) $(TTS_SRC_DIR)/qwen3tts_c_api.h $(BUILD)/libggml.a
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -fPIC -shared $(GGML_INC) -I$(TTS_SRC_DIR) $(TTS_SRCS) \
	        $(BUILD)/libggml.a -o $@

.PHONY: tts
tts: $(BUILD)/libfleet-tts.so

# ============================================================================
# APPEND-ONLY (the law above — every line above this block is byte-identical;
# new blocks land at file end) — GATE v2 (operator ruling 2026-12-11: the
# full-suite-per-change gate takes too long to run on every edit; RULES.md R5
# is now tiered). `gate` is Tier 1: build the tree in parallel, then run the
# suite RESTRICTED by FILTER — argv[1] of build/fleet-test, matched as a
# SUBSTRING of "suite.name" (src/core/test.cpp:69-71); zero matched cases is
# never a pass, so a filter that matches nothing fails loudly rather than
# passing silently. FILTER is given on the command line: make -j8 gate
# FILTER=sessioncat. `gate-full` is Tier 2: the full suite, once per unit at
# handoff. Both targets fail with the test binary's own exit status — the
# suite JSON on stdout is the authority, never the echoed status. Both targets
# also OPEN with one header line naming the user and uid that ran them, and
# flagging uid 0, where DAC-based refusal forces cannot bind: the 2026-12-12
# 07:33 root gate-full printed a false red and nothing in the output said who
# ran it, so the attribution cost ownership forensics plus an A/B re-run.
.PHONY: gate gate-full

FILTER ?=

gate:
	@u=`id -u`; echo "gate: ran-as `id -un` (uid $$u)"; [ "$$u" = 0 ] && echo "gate: root — DAC-refusal cases cannot bind" || true
	@$(MAKE) -j8 all
	./$(BUILD)/fleet-test $(FILTER)

gate-full:
	@u=`id -u`; echo "gate-full: ran-as `id -un` (uid $$u)"; [ "$$u" = 0 ] && echo "gate-full: root — DAC-refusal cases cannot bind" || true
	@$(MAKE) -j8 all
	./$(BUILD)/fleet-test

# --- engine seam library (operator ruling 2026-12-12: the image backend is ggml +
# the vendored stable-diffusion.cpp). Off the default goal: built explicitly with
#   make build/libfleet-engine.so
# The hallucinated ggml-direct implementation (engine.cpp, quant.*, sampler.*) is
# deleted in the same commit; sd_backend.cpp is a translation over the vendored
# C API, and ENGINE_SRCS drops it so fleet-test (which links libggml.a for the
# quant-path pins) never pulls sd symbols.
$(filter-out src/seam/sd_backend.cpp,$(ENGINE_SRCS))
SD_ROOT := third_party/stable-diffusion.cpp
SD_SRCS := $(shell find $(SD_ROOT)/src -name '*.cpp')
SD_GGML_SRCS := $(shell find $(SD_ROOT)/ggml/src \( -name '*.cpp' -o -name '*.c' \))
# Per-TU engine build, replacing the single-invocation shape (measured 2026-12-14:
# one g++ over ~600 TUs is serial by construction, names no TU when it fails, and
# redoes everything on every change). The object model above (operator order
# 2026-12-09) applies here too: each TU compiles once to build/obj/engine/<path>.o,
# make -j divides the tree, and a failing TU is named by its own object.
#
# The skip list is measured, not guessed (NUC, 2026-12-14):
#   - ggml-vulkan*: the vendored tree carries no ggml-vulkan.h, so the vulkan TUs
#     cannot compile here; nothing references them at link time - the registry's
#     vulkan edge is ggml_backend_load_best("vulkan",...) (ggml-backend-reg.cpp:587),
#     a runtime plugin load, and its include sits under GGML_USE_VULKAN
#     (ggml-backend-reg.cpp:45), which this build does not define.
#   - ggml-cpu/arch/{arm,arm64,riscv,s390,powerpc,loongarch,wasm}: foreign-arch
#     kernels; x86 is the box arch and stays.
#   - ggml-cpu/amx: the standing ruling at :438-442 names amx's per-file -m flags
#     as upstream's business; this build does not litigate them.
#   - ggml-cann: the Ascend headers are not on this box; an alternative backend
#     the seam does not run.
#   - ggml-blas: falls through to #include <cblas.h> (ggml-blas.cpp:19-21) and no
#     cblas.h exists on this box; same standing as cann.
# sd's own src/core/vulkan/*.cpp stay IN: they include ggml-ext-vulkan.h, which
# the tree carries (ggml/include/), and compile as host code.
SD_ENGINE_SKIP := $(SD_ROOT)/ggml/src/ggml-vulkan%
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/arm/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/arm64/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/riscv/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/s390/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/powerpc/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/loongarch/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/arch/wasm/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/amx/*)
# ggml-cpu subdirectories upstream does not build on this box (measured
# 2026-12-14): spacemit/ and kleidiai/ are referenced nowhere in
# ggml-cpu/CMakeLists.txt - grep finds neither name - and llamafile/ sits
# behind GGML_LLAMAFILE, whose default is OFF (ggml/CMakeLists.txt:114,197).
# tiled/ stays in: it is in the base source list (ggml-cpu/CMakeLists.txt:44),
# and its earlier death was the missing include path, fixed above.
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/spacemit/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/kleidiai/*)
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/ggml/src/ggml-cpu/llamafile/*)
# Every ggml backend directory except ggml-cpu: the seam library runs on the
# CPU backend, and the rest want SDK headers this box does not carry (measured
# 2026-12-14, one fatal error per backend: zdnn.h, the Ascend acl headers,
# ...). Enumerated at parse time, so a backend directory this tree has never
# heard of joins the skip without another measurement. ggml-cpu stays: it is
# the backend the library exists for.
# Two measured traps in one line, both found the hard way on 2026-12-14:
# (1) GNU Make 4.4.1's filter/filter-out treat '*' as NOT matching - '%' is
#     the cross-segment wildcard there (measured: filter a/b/* keeps a/b/c.cpp;
#     filter a/b/% keeps it) - so the skip pattern is dir/% , not dir/*;
# (2) wildcard() returns directory names WITH a trailing slash, so the
#     ggml-cpu filter-out carries the slash too - without it the CPU backend
#     would join the skip list and the library would lose its reason to exist.
SD_GGML_BACKEND_DIRS := $(filter-out $(SD_ROOT)/ggml/src/ggml-cpu/,$(wildcard $(SD_ROOT)/ggml/src/ggml-*/))
SD_ENGINE_SKIP += $(foreach d,$(SD_GGML_BACKEND_DIRS),$(d)%)
# sd's vulkan kernels include generated shader headers (rms_modulate.h and
# kin) that upstream's CMake writes at configure time
# (src/core/vulkan/CMakeLists.txt:43); the flat tree carries none of them,
# and the kernels are unreachable in this build - no Vulkan backend, and the
# backend-extension registry is empty (sd_backend_extensions.h, generated
# with no registrations). Measured 2026-12-14: the first build that included
# them died on rms_modulate.h.
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/src/core/vulkan/*)
# sd's CUDA/HIP kernels: self-contained - no .cpp outside src/core/cuda
# references them (measured 2026-12-14: zero hits) - and their headers want
# the HIP SDK (hip/hip_runtime_api.h), which this box does not carry. Same
# standing as the ggml backend skips above.
SD_ENGINE_SKIP += $(wildcard $(SD_ROOT)/src/core/cuda/*)

SD_ENGINE_SRCS   := $(filter-out $(SD_ENGINE_SKIP),$(SD_SRCS) $(SD_GGML_SRCS)) src/seam/sd_backend.cpp
# The vendored oniguruma: src/core/regex.cpp - the tree's only onig_* consumer -
# includes <oniguruma.h>, and upstream's CMake links an onig target built from
# these very sources (CMakeLists.txt:400). The door gives oniguruma its own
# lane, measured 2026-12-14: (1) regenc.h includes "config.h" - oniguruma's
# own, which CMake generates from config.h.cmake.in and the tree does not
# carry - and with none beside it, that quoted include falls through to sd's
# src/config.h, which drags in media.h and <cstdint>, and the C compiler
# dies; so the lane compiles against a generated config.h and nothing else -
# sd's src/ is not on this path. (2) Four of the seventeen .c files are not
# translation units at all: unicode.c #includes them as data tables (measured
# along the include graph), and compiled alone they die on unknown types.
# Thirteen are real.
SD_ONIG_DIR      := $(SD_ROOT)/thirdparty/oniguruma
SD_ONIG_CFG      := $(BUILD)/generated/oniguruma/config.h
SD_ONIG_SRCS     := $(filter-out $(SD_ONIG_DIR)/unicode_egcb_data.c $(SD_ONIG_DIR)/unicode_fold_data.c $(SD_ONIG_DIR)/unicode_property_data.c $(SD_ONIG_DIR)/unicode_wb_data.c,$(wildcard $(SD_ONIG_DIR)/*.c))
SD_ONIG_OBJS     := $(patsubst %.c,$(BUILD)/obj/engine/%.c.o,$(SD_ONIG_SRCS))

# utf8proc: the second vendored C library sd links beside oniguruma
# (CMakeLists.txt:400 "onig sd-utf8proc"). Measured 2026-12-14: the engine
# .so stood missing five utf8proc symbols - encode_char, errmsg, iterate,
# map, tolower - and dlopen refused the library over the first of them.
# The lane compiles the directory's one real TU as C, like onig - and
# leaves utf8proc_data.c alone: utf8proc.c:53 #includes it, and compiled
# alone it dies on unknown types (the same lesson onig's four data files
# taught, measured the same day).
SD_UTF8PROC_DIR  := $(SD_ROOT)/thirdparty/utf8proc
SD_UTF8PROC_OBJS := $(patsubst %.c,$(BUILD)/obj/engine/%.c.o,$(filter-out $(SD_UTF8PROC_DIR)/utf8proc_data.c,$(wildcard $(SD_UTF8PROC_DIR)/*.c)))

# zip.c: the tree's zip reader - and the home of the miniz implementation.
# sd's miniz.h is implementation-in-header (measured 2026-12-14: compiling
# zip.c alone yields 125 mz_ functions, mz_uncompress among them), which is
# why upstream's zip target lists zip.c and miniz.h and compiles the header
# through zip.c (thirdparty/CMakeLists.txt:2). The engine .so stood missing
# mz_uncompress - image_metadata.cpp declares it extern at :25 and calls it
# at :320 - until this lane existed.
SD_ZIP_DIR       := $(SD_ROOT)/thirdparty
SD_ZIP_OBJS      := $(patsubst %.c,$(BUILD)/obj/engine/%.c.o,$(wildcard $(SD_ZIP_DIR)/zip.c))

# The vendor tree is a C++17 tree upstream: its CMakeLists.txt:118-119 sets
# CMAKE_CXX_STANDARD 17, REQUIRED. Measured 2026-12-14: compiling the vendor
# TUs at this door's C++23 drifts - dgl/context.cpp indexes a json map with
# path::u8string(), which is std::u8string (char8_t) from C++20 on and
# plain std::string before; the vendored nlohmann json answers neither the
# C++20 type. The third-party TUs compile at 17, the way upstream compiles
# them; this door's own TU (src/seam/sd_backend.cpp) stays at C++23, the
# standard the rest of the tree is written and measured in.
SD_ENGINE_TP_SRCS := $(filter $(SD_ROOT)/%,$(SD_ENGINE_SRCS))
SD_ENGINE_OURS_SRCS := $(filter-out $(SD_ROOT)/%,$(SD_ENGINE_SRCS))
SD_ENGINE_TP_CPP_OBJS := $(patsubst %.cpp,$(BUILD)/obj/engine/%.o,$(filter %.cpp,$(SD_ENGINE_TP_SRCS)))
SD_ENGINE_TP_C_OBJS   := $(patsubst %.c,$(BUILD)/obj/engine/%.c.o,$(filter %.c,$(SD_ENGINE_TP_SRCS)))
SD_ENGINE_OURS_CPP_OBJS := $(patsubst %.cpp,$(BUILD)/obj/engine/%.o,$(filter %.cpp,$(SD_ENGINE_OURS_SRCS)))
SD_ENGINE_OURS_C_OBJS   := $(patsubst %.c,$(BUILD)/obj/engine/%.c.o,$(filter %.c,$(SD_ENGINE_OURS_SRCS)))
# The .c objects keep their extension in the name: the tree carries a
# same-basename .c/.cpp pair (ggml/src/ggml-cpu/ggml-cpu.c AND .cpp -
# measured 2026-12-14), and the extension-less model collapses both onto
# one object name, which make answers with "overriding recipe" and one
# TU silently losing its slot. CMake keeps the language in the object
# name; so does this.
SD_ENGINE_OBJS     := $(SD_ENGINE_TP_CPP_OBJS) $(SD_ENGINE_TP_C_OBJS) \
                      $(SD_ENGINE_OURS_CPP_OBJS) $(SD_ENGINE_OURS_C_OBJS)

# ggml/src/ggml-cpu joins the path because the CPU backend's own TUs include
# "ggml-cpu-impl.h" from there (measured 2026-12-14: tiled/tiled.cpp:4,
# amx/amx.h:2 die without it); upstream's ggml-cpu CMake target puts that
# directory on the path the same way.
SD_ENGINE_INCLUDES := -Isrc -I$(SD_ROOT)/src -I$(SD_ROOT)/include -I$(SD_ROOT)/thirdparty \
                      -I$(SD_ROOT)/thirdparty/utf8proc -I$(SD_ROOT)/ggml/include -I$(SD_ROOT)/ggml/src \
                      -I$(SD_ROOT)/ggml/src/ggml-cpu \
                      -I$(SD_ONIG_DIR) \
                      -I$(BUILD)/generated

# The vendored ggml defaults GGML_MAX_NAME to 64 under #ifndef (ggml.h:55-56);
# sd's core asserts at least 160 (core/ggml_extend.h:30) - measured 2026-12-14,
# the first build died on that static assertion. Upstream builds define it
# larger, so the engine TUs do too. Every engine TU must see the SAME value:
# the name is a struct member (ggml.h:542), and a TU at 64 against one at 160
# is a layout mismatch, not a warning.
SD_ENGINE_DEFS := -DGGML_MAX_NAME=160

# Measured 2026-12-14: name_conversion.cpp uses std::set without including
# <set> - upstream's older libstdc++ pulled it transitively; gcc 15's does
# not, and the TU died on "'set' in namespace 'std' does not name a template
# type". The vendor tree stays recipe-faithful (VENDORED.md), so the include
# is forced here, build-side, where the measurement lives.
SD_ENGINE_FORCED := -include set

# The .c files compile as C - the way upstream's CMake compiles them - and
# that is measured, not preferred: ggml-cpu.c stands on C11 atomics
# (<stdatomic.h>'s atomic_int) and a designated-initializer struct table,
# and g++ answers both with a wall of errors (measured 2026-12-14: 219 of
# them on that one TU). The C objects take the engine's include path and
# GGML_MAX_NAME, but NOT the C++-only forced include above: -include set is
# a C++ header fix, and a C compiler cannot read <set>.
#
# -D_GNU_SOURCE joins them measured the same day: without it glibc hides the
# CPU-affinity declarations ggml-cpu.c stands on (CPU_ZERO, pthread_getaffinity_np,
# getcpu, CPU_ALLOC_SIZE - four implicit-declaration errors). The flag matrix
# on the box: no -std, gnu11, gnu17 all FAIL; -D_GNU_SOURCE alone passes.
SD_ENGINE_C_FLAGS := $(filter-out -std=%,$(CXXFLAGS)) -std=gnu11 -D_GNU_SOURCE

# Two headers upstream generates at CMake-configure time, reproduced here so the
# make door needs no CMake (measured 2026-12-14: the first per-TU build died on
# the first of them, generation_template.cpp's include of api_templates.h).
#
# 1. api_templates.h - CMakeLists.txt:243-251 assembles it from
#    src/api/templates/*.dgl: a prelude, one raw-string map entry per template,
#    a postlude. The recipe below writes the same shape; the .dgl files are the
#    source of truth.
# 2. sd_backend_extensions.h - a fixed template with @SD_BACKEND_REGISTRATIONS@
#    substituted. This build enables no backend extensions (no metal, no
#    CUDA/HIP/MUSA, no Vulkan), so upstream's configure_file leaves the
#    placeholder empty and sed does the same. If a backend is ever enabled,
#    this rule must grow a registration list: the empty list is correct only
#    while every backend is off.
SD_API_HEADER      := $(BUILD)/generated/api_templates.h
SD_BACKEND_EXT_HDR := $(BUILD)/generated/sd_backend_extensions.h

$(SD_API_HEADER): $(wildcard $(SD_ROOT)/src/api/templates/*.dgl)
	@mkdir -p $(@D)
	@{ \
	  printf '%s\n' '#ifndef __SD_API_TEMPLATES_H__' '#define __SD_API_TEMPLATES_H__' \
	                '#include <map>' '#include <string>' '#include <string_view>' \
	                'namespace sd::api::templates {' \
	                'inline const std::map<std::string, std::string_view> sources = {'; \
	  for f in $^; do \
	    printf '{"%s", R"SD_DGL(' "$$(basename "$$f" .dgl)"; cat "$$f"; printf ')SD_DGL"},\n'; \
	  done; \
	  printf '};\n}\n#endif\n'; \
	} > $@

$(SD_BACKEND_EXT_HDR): $(SD_ROOT)/cmake/backend_extensions.h.in
	@mkdir -p $(@D)
	sed 's/@SD_BACKEND_REGISTRATIONS@//' $< > $@

# ggml-version.h: upstream generates it at configure time from
# ggml/src/ggml-version.h.in (ggml/src/CMakeLists.txt:212, configure_file
# @ONLY), with GGML_VERSION 1.0.0 (ggml/CMakeLists.txt:6-9,31) and
# GGML_BUILD_COMMIT from git rev-parse --short HEAD in the source directory
# (ggml/CMakeLists.txt:14-20, ERROR_QUIET - no git, no value). The door
# reproduces both; the commit string stands as of the build that generated
# the header, the way a configure-time value does.
$(BUILD)/generated/ggml-version.h: $(SD_ROOT)/ggml/src/ggml-version.h.in
	@mkdir -p $(@D)
	sed -e 's/@GGML_VERSION@/1.0.0/' -e 's/@GGML_BUILD_COMMIT@/$(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)/' $< > $@

# The -MMD dep files record a generated include only after a first successful
# compile, so a clean build needs these edges named up front.
$(BUILD)/obj/engine/third_party/stable-diffusion.cpp/ggml/src/ggml.o: $(BUILD)/generated/ggml-version.h

# oniguruma's config.h: the #cmakedefine lines in config.h.cmake.in are
# CMake-check variables; these are the values measured for this box
# (2026-12-14) - all thirteen oniguruma TUs syntax-check against them.
$(SD_ONIG_CFG): $(SD_ONIG_DIR)/config.h.cmake.in
	@mkdir -p $(@D)
	@{ \
	  printf '%s\n' '/* Generated by the Makefile door - see the Makefile comment' \
	                'above for the measurement behind these values. */' \
	                '#define HAVE_STDINT_H 1' \
	                '#define HAVE_UNISTD_H 1' \
	                '#define HAVE_SYS_TYPES_H 1' \
	                '#define HAVE_SYS_TIME_H 1' \
	                '#define HAVE_TIME_H 1' \
	                '#define HAVE_STDDEF_H 1' \
	                '#define HAVE_ALLOCA_H 1' \
	                '#define HAVE_ALLOCA 1'; \
	} > $@

# The -MMD dep files record a generated include only after a first successful
# compile, so a clean build needs these two edges named up front.
$(BUILD)/obj/engine/third_party/stable-diffusion.cpp/src/api/generation_template.o: $(SD_API_HEADER)
$(BUILD)/obj/engine/third_party/stable-diffusion.cpp/src/core/ggml_extensions.o: $(SD_BACKEND_EXT_HDR)

$(SD_ENGINE_TP_CPP_OBJS): $(BUILD)/obj/engine/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -std=c++17 -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) $(SD_ENGINE_FORCED) -MMD -MP -c $< -o $@

$(SD_ENGINE_TP_C_OBJS): $(BUILD)/obj/engine/%.c.o: %.c
	@mkdir -p $(@D)
	$(CC) $(SD_ENGINE_C_FLAGS) -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) -MMD -MP -c $< -o $@

$(SD_ENGINE_OURS_CPP_OBJS): $(BUILD)/obj/engine/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) $(SD_ENGINE_FORCED) -MMD -MP -c $< -o $@

$(SD_ENGINE_OURS_C_OBJS): $(BUILD)/obj/engine/%.c.o: %.c
	@mkdir -p $(@D)
	$(CC) $(SD_ENGINE_C_FLAGS) -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) -MMD -MP -c $< -o $@

# The onig lane: oniguruma's own directory and its generated config.h, and
# nothing else - sd's src/ is not on this path, so the "config.h" quoted
# include inside regenc.h can only resolve to the generated one.
$(SD_ONIG_OBJS): $(BUILD)/obj/engine/%.c.o: %.c $(SD_ONIG_CFG)
	@mkdir -p $(@D)
	$(CC) $(SD_ENGINE_C_FLAGS) -fPIC -I$(SD_ONIG_DIR) -I$(BUILD)/generated/oniguruma -MMD -MP -c $< -o $@

$(SD_UTF8PROC_OBJS): $(BUILD)/obj/engine/%.c.o: %.c
	@mkdir -p $(@D)
	$(CC) $(SD_ENGINE_C_FLAGS) -fPIC -I$(SD_UTF8PROC_DIR) -MMD -MP -c $< -o $@

$(SD_ZIP_OBJS): $(BUILD)/obj/engine/%.c.o: %.c
	@mkdir -p $(@D)
	$(CC) $(SD_ENGINE_C_FLAGS) -fPIC -I$(SD_ZIP_DIR) -MMD -MP -c $< -o $@

$(BUILD)/libfleet-engine.so: $(SD_ENGINE_OBJS) $(SD_ONIG_OBJS) $(SD_UTF8PROC_OBJS) $(SD_ZIP_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -fPIC -shared $(SD_ENGINE_OBJS) $(SD_ONIG_OBJS) $(SD_UTF8PROC_OBJS) $(SD_ZIP_OBJS) -o $@ $(LIBS) -lpthread -ldl

# ============================================================================
# APPEND-ONLY (the law at :266-269 — new blocks land at file end) — runner
# prerequisite union. The rule at :296-298 lists route.hpp/window.hpp plus
# scrub/extract/job/ingest.hpp, but NOT the headers main.cpp and window.cpp
# also include: engine.hpp, honesty.hpp, store.hpp (and json.hpp under it),
# and the win_posix.hpp seam both TUs take fleet::net from. Without this, an
# edit to any of those left build/runner "up to date" with a stale binary.
# Make unions prerequisites across rules for one target (only the original
# rule carries the recipe), so the gap closes without touching the frozen line.
$(BUILD)/runner: src/runner/engine.hpp src/core/honesty.hpp src/core/store.hpp \
        src/core/json.hpp src/core/compat/win_posix.hpp

# ============================================================================
# APPEND-ONLY (same law) — the version stamp. The law itself lives in
# src/core/version.hpp: the version is the commit the code stands on, stamped
# with the moment of the build; there are no version numbers. This block is
# the Makefile door's half of that law; build-rel.bat and build-rel.sh write
# the same file the same way, so every door stamps the same shape.
#
# The edge is deliberately always fresh (the force prerequisite): the moment
# moves on every build, so a no-change run recompiles the one stamp TU and
# relinks the binaries — never the rest of the tree. A build door that cannot
# reach git stamps "unknown" and the binary says so out loud.
#
# probe is the one binary this law does not reach: one self-contained TU with
# no fleet headers by its own design (SPEC entry-points), so it carries no
# stamp; its version is the tree it was copied from, stated by the release
# record instead.
.PHONY: version-stamp-force
version-stamp-force:

$(VERSION_STAMP): version-stamp-force
	@mkdir -p $(@D)
	@commit=$$(git rev-parse HEAD 2>/dev/null); [ -n "$$commit" ] || commit=unknown; \
	 moment=$$(date -u +%Y-%m-%dT%H:%M:%SZ); \
	 printf '// generated by the build door - do not edit, do not commit\n// the version law: the version a binary carries is the commit its code stands\n// on, stamped with the moment of the build. fleet-cpp carries no version\n// numbers. see src/core/version.hpp.\n#include "core/version.hpp"\n\nnamespace fleet::version {\nnamespace {\nconstexpr const char* kCommit = "%s";\nconstexpr const char* kMoment = "%s";\n} // namespace\n\nstd::string commit() { return kCommit; }\nstd::string moment() { return kMoment; }\nstd::string version_string() { return std::string(kCommit) + " " + kMoment; }\nbool stamped() { return std::string(kCommit) != "unknown"; }\n\n} // namespace fleet::version\n' "$$commit" "$$moment" > $@

$(VERSION_STAMP_OBJ): $(VERSION_STAMP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

# The object-based links take the stamp through the prereq union above: each
# recipe filters %.o out of $^, so naming the object here joins it to the link
# without touching the frozen lines. The single-invocation links (fleet-push,
# zstdcat, sessioncat, sessionweb) name $(VERSION_STAMP) in their own rules.
$(BUILD)/fleet-test: $(VERSION_STAMP_OBJ)
$(BUILD)/fleet-control: $(VERSION_STAMP_OBJ)
$(BUILD)/memoryd: $(VERSION_STAMP_OBJ)
$(BUILD)/memoryctl: $(VERSION_STAMP_OBJ)
$(BUILD)/fleet-webd: $(VERSION_STAMP_OBJ)

# ============================================================================
# APPEND-ONLY (same law) — the recording fake. The imgsvc pin cases dlopen it
# and SKIP when it is not built, so on a clean checkout the fake cases skip
# and imgsvc can never go green by itself. This rule builds it where make
# runs, and the gate union below (the prerequisite-union pattern this file
# already uses for the runner) makes the gate build it with the suite. The
# MSVC door builds the DLL: src/tests/support/build_fake_engine.ps1.
.PHONY: fake-engine
fake-engine: $(BUILD)/libfake_engine.so

$(BUILD)/libfake_engine.so: src/tests/support/fake_engine.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -fPIC -shared src/tests/support/fake_engine.cpp -o $@

gate: fake-engine
gate-full: fake-engine

# ============================================================================
# APPEND-ONLY (same law) — the install target. Carried over whole from the
# NUC's main branch (commit 0e29dc1, 2026-12-13), where the operator law of
# that day first wrote it: every service runs from /usr/local as a systemd
# unit, nothing runs from the build tree or from /home. SPEC's deployment-law
# row states the same law; this is its Makefile door. The two branches share
# no history, so the block is transcribed, not merged - same eight binaries,
# same share-dir law (fleet-control and sessionweb resolve web/ cwd-relative,
# so the units carry WorkingDirectory=$(PREFIX)/share/fleet), same refusal to
# touch /etc/fleet (operator state, seeded by hand from config/*.example).

# --- install: system deployment (operator law 2026-12-13: every service runs from
# /usr/local as a systemd unit whose ExecStart is a real ELF; nothing runs from the
# build tree or from /home). Depends on the whole deployable set, then installs the
# eight service/tool binaries into $(DESTDIR)$(PREFIX)/bin and the static asset root
# into $(DESTDIR)$(PREFIX)/share/fleet. The share dir is load-bearing beyond storage:
# fleet-control and sessionweb resolve their static root cwd-relative as "web" with no
# chdir in the binaries, so the units carry WorkingDirectory=$(PREFIX)/share/fleet and
# the web/ tree must sit under it. Configs are NOT installed: /etc/fleet is operator
# state (live toml + tokens), seeded once by hand from config/*.example — never
# overwritten by a build. Use: sudo make install (or DESTDIR= for packaging).
PREFIX  ?= /usr/local
BINDIR  := $(DESTDIR)$(PREFIX)/bin
DATADIR := $(DESTDIR)$(PREFIX)/share/fleet
.PHONY: install
install: control memoryd sessionweb memoryctl sessioncat zstdcat probe fleet-push
	install -d $(BINDIR) $(DATADIR)/web
	install -m 0755 $(BUILD)/fleet-control $(BUILD)/memoryd $(BUILD)/sessionweb \
	    $(BUILD)/memoryctl $(BUILD)/sessioncat $(BUILD)/zstdcat \
	    $(BUILD)/fleet-probe $(BUILD)/fleet-push $(BINDIR)/
	rm -rf $(DATADIR)/web
	cp -a web/. $(DATADIR)/web/

# ============================================================================
# APPEND-ONLY (same law) — the engine's vulkan lane. SD_VULKAN=1 compiles the
# sd tree's own ggml-vulkan backend (four TUs plus the generated shader TUs)
# into libfleet-engine.so and defines GGML_USE_VULKAN across EVERY engine TU,
# so ggml-backend-reg.cpp:129 registers the backend at runtime. Mirrors the
# llama-ggml door at :492-588 against $(SD_ROOT): same gen CLI, measured at
# vulkan-shaders-gen.cpp:1439-1452 of THIS tree's gen (--glslc/--source/
# --output-dir/--target-hpp/--target-cpp), same .NOTPARALLEL shape because
# every per-shader invocation appends to the one --target-hpp.
#
# DOOR LAW: SD_VULKAN flips SD_ENGINE_DEFS, and defs are not prerequisites -
# a flag flip recompiles nothing by itself, and a half-defined .so links TUs
# at one setting against TUs at the other. Before flipping either way:
#   find build/obj/engine build/obj/engine-vk -name '*.o' -delete
#
# X1 refusal law rides along: glslc is not on X1's PATH, so the door refuses
# SD_VULKAN=1 there by the guard below, exactly as the llama door does.
SD_VULKAN ?= 0
SD_VK_DIR  := $(SD_ROOT)/ggml/src/ggml-vulkan
SD_VK_GEN  := $(SD_VK_DIR)/vulkan-shaders/vulkan-shaders-gen.cpp
SD_VK_SHAD := $(basename $(notdir $(wildcard $(SD_VK_DIR)/vulkan-shaders/*.comp)))
SD_VK_BLD  := $(BUILD)/sdggml-vulkan
SD_VK_HPP  := $(SD_VK_BLD)/ggml-vulkan-shaders.hpp
SD_VK_SPVD := $(SD_VK_BLD)/vulkan-shaders.spv
SD_VK_GENCP := $(patsubst %,$(SD_VK_BLD)/gen/%.comp.cpp,$(SD_VK_SHAD))

ifeq ($(SD_VULKAN),1)
ifeq ($(shell $(GLSLC) --version 2>/dev/null),)
$(error SD_VULKAN=1 needs glslc and none answers as "$(GLSLC)". Install a Vulkan SDK or pass GLSLC=/path/to/glslc.)
endif
endif

$(SD_VK_BLD)/vulkan-shaders-gen: $(SD_VK_GEN)
	@mkdir -p $(@D)
	$(CXX) -std=c++23 -O2 -Wall -pthread $< -o $@ -pthread

# First pass creates the shared header; upstream runs it with only
# --output-dir and --target-hpp (the llama door's precedent, :537-541).
$(SD_VK_HPP): $(SD_VK_BLD)/vulkan-shaders-gen
	@mkdir -p $(@D)
	$(SD_VK_BLD)/vulkan-shaders-gen --output-dir $(SD_VK_SPVD) --target-hpp $@

# One invocation per .comp; they all append to the same --target-hpp, so
# .NOTPARALLEL below keeps that honest instead of a truncated header.
$(SD_VK_BLD)/gen/%.comp.cpp: $(SD_VK_DIR)/vulkan-shaders/%.comp $(SD_VK_HPP) $(SD_VK_BLD)/vulkan-shaders-gen
	@mkdir -p $(@D)
	$(SD_VK_BLD)/vulkan-shaders-gen --glslc $(GLSLC) --source $< --output-dir $(SD_VK_SPVD) --target-hpp $(SD_VK_HPP) --target-cpp $@

.NOTPARALLEL: $(SD_VK_GENCP)

SD_VK_SRCS := $(wildcard $(SD_VK_DIR)/*.cpp)
SD_VK_OBJS := $(patsubst $(SD_VK_DIR)/%.cpp,$(BUILD)/obj/engine-vk/%.o,$(SD_VK_SRCS)) \
              $(patsubst $(SD_VK_BLD)/gen/%.comp.cpp,$(BUILD)/obj/engine-vk/gen/%.o,$(SD_VK_GENCP))

# The backend TUs compile at the engine's own settings - c++17, the engine's
# includes and defs, the forced <set> - because they link INTO the engine, not
# beside it. -I$(SD_VK_BLD) is where the generated header lands; the backend
# includes it by the name upstream gives it.
$(BUILD)/obj/engine-vk/%.o: $(SD_VK_DIR)/%.cpp $(SD_VK_HPP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -std=c++17 -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) $(SD_ENGINE_FORCED) -I$(SD_VK_BLD) -MMD -MP -c $< -o $@

$(BUILD)/obj/engine-vk/gen/%.o: $(SD_VK_BLD)/gen/%.comp.cpp $(SD_VK_HPP)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -std=c++17 -fPIC $(SD_ENGINE_INCLUDES) $(SD_ENGINE_DEFS) $(SD_ENGINE_FORCED) -I$(SD_VK_BLD) -MMD -MP -c $< -o $@

ifeq ($(SD_VULKAN),1)
SD_ENGINE_DEFS += -DGGML_USE_VULKAN
SD_ENGINE_OBJS += $(SD_VK_OBJS)
LIBS += -lvulkan
endif

# Recipe-less prereq union so the engine .so waits on the lane's objects.
$(BUILD)/libfleet-engine.so: $(SD_VK_OBJS)

# ============================================================================
# APPEND-ONLY (same law) — the footprint instrument's door. R-12: speccheck is
# a C++ tool, not a script; it reports facts, never a verdict. This target
# builds it and runs it over SPEC.md and stops — wiring it into a gate remains
# a separate ruling, and is not taken here.
.PHONY: speccheck
speccheck: $(BUILD)/speccheck
	$(BUILD)/speccheck SPEC.md

$(BUILD)/speccheck: src/tools/speccheck.cpp
	@mkdir -p $(@D)
	$(CXX) -std=c++23 -O2 -Wall -Wextra $< -o $@
