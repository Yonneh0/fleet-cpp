#!/bin/sh
# fleet-cpp release build for Linux.
#
# The ols-era release laws, restored for this tree (they were written for
# open-local-services and they carry over whole):
#
#   - there is no release server, no pipeline, and no version numbers, and
#     that is the whole design. The version every artifact carries is the
#     commit its code stands on, stamped with the moment of the build; the
#     script reads the commit only after checking that the code is committed,
#     because a released binary that carried a commit older than its own code
#     would lie about what it is. An uncommitted tree is refused.
#   - nothing is generated in the folder this script sits in: artifacts land
#     under Release/, build roots stay where the Makefile keeps them, and the
#     source trees are compiled where they stand. No source is copied or
#     duplicated: the release build compiles the trees that are here, the
#     ones the running servers run.
#   - a build never throws a finished tree away. The Makefile's roots are
#     kept, so a run that changed no source recompiles nothing but the one
#     file that carries the version - the stamp TU, whose moment moves on
#     every build - and a run that changed one file recompiles that file and
#     the links. Rebuilding code that did not change is a defect, not a cost.
#   - what this box cannot build is NAMED with its reason in the run report
#     and in Release/build-info.txt. Silence about a missing target is the
#     defect; the missing target itself is a fact of the box.
#   - the archives and their hashes stand in Release/ beside a build-info
#     note. This script never commits anything; the repository carries source,
#     and an archive is committed with git add -f only when publishing a
#     release is meant.
#
# usage: build-rel.sh                build every target this box can build
#        build-rel.sh <target>...   build only the named targets
#        build-rel.sh --fresh       make clean first, full recompile
#
# targets: fleet-test fleet-control memoryd memoryctl fleet-webd fleet-probe
#          fleet-push zstdcat sessioncat sessionweb safetensors2gguf
#
# every run also builds the weather page: hasWeather/build.js is driven from
# this door (the build-script exception, RULES R-M7) and its output is placed
# at web/weather.html, gitignored, and travels with the pages. A box without
# node names the miss in the build-info, as every unbuilt target is named.
#
# not in this door, and why:
#   runner           its Makefile link names /home/yonneh/llama.cpp, a tree
#                    purged 2026-12-04; the vendored-engine migration is
#                    queued work, not this door.
#   engine/tts       opt-in seams (the SPEC engine-opt-in law); they stand
#                    beside the servers, built by make engine / make tts when
#                    an engine is meant to stand.

cd "$(dirname "$0")" || exit 1

# ------------------------------------------------------------ arguments ----
REQUESTED=""
FRESH=""
BAD_ARG=""
for arg in "$@"; do
  case "$arg" in
    --fresh) FRESH=1 ;;
    build) ;;
    fleet-test|all) REQUESTED="$REQUESTED fleet-test" ;;
    fleet-control|control) REQUESTED="$REQUESTED fleet-control" ;;
    memoryd) REQUESTED="$REQUESTED memoryd" ;;
    memoryctl) REQUESTED="$REQUESTED memoryctl" ;;
    fleet-webd|webd) REQUESTED="$REQUESTED fleet-webd" ;;
    fleet-probe|probe) REQUESTED="$REQUESTED fleet-probe" ;;
    fleet-push) REQUESTED="$REQUESTED fleet-push" ;;
    zstdcat) REQUESTED="$REQUESTED zstdcat" ;;
    sessioncat) REQUESTED="$REQUESTED sessioncat" ;;
    sessionweb) REQUESTED="$REQUESTED sessionweb" ;;
    safetensors2gguf) REQUESTED="$REQUESTED safetensors2gguf" ;;
    *) BAD_ARG="$BAD_ARG $arg" ;;
  esac
done
if [ -n "$BAD_ARG" ]; then
  echo "this script does not know a target name(s):$BAD_ARG"
  echo "the names are: fleet-test fleet-control memoryd memoryctl fleet-webd"
  echo "               fleet-probe fleet-push zstdcat sessioncat sessionweb"
  echo "               safetensors2gguf, plus --fresh and build."
  exit 1
fi

# ------------------------------------------------ refuse dirty trees -------
# A released version is the commit its code stands on, so the code has to be
# committed before it can be released. The paths checked are the ones that
# land in an artifact: the sources, the served pages, the build definition,
# and the release doors themselves.
DIRTY=$(git status --porcelain -- src web hasWeather Makefile build-rel.sh build-rel.bat 2>/dev/null)
if [ -n "$DIRTY" ]; then
  echo "the code is not committed - the lines below name what changed."
  echo "a release version is a commit, so this build is refused. Commit the"
  echo "code, then build again."
  git status --short -- src web hasWeather Makefile build-rel.sh build-rel.bat
  exit 1
fi
CODE_VERSION=$(git rev-parse HEAD 2>/dev/null)
if [ -z "$CODE_VERSION" ]; then
  echo "this tree is not a git tree, so the release would carry no version."
  echo "commit the code in a git tree first."
  exit 1
fi
MOMENT=$(date -u +%Y-%m-%dT%H:%M:%SZ)
echo "the version every artifact here carries: $CODE_VERSION $MOMENT"

# ------------------------------------------------------------ the stamp ----
# build/version_stamp.cpp - the same shape build-rel.bat and the Makefile
# rule write. The stamp edge in the Makefile is always fresh: the moment moves
# on every build, so a no-change run recompiles the one stamp TU and relinks.
mkdir -p build
cat > build/version_stamp.cpp <<EOF
// generated by build-rel.sh - do not edit, do not commit
// the version law: the version a binary carries is the commit its code stands
// on, stamped with the moment of the build. fleet-cpp carries no version
// numbers. see src/core/version.hpp.
#include "core/version.hpp"

namespace fleet::version {
namespace {
constexpr const char* kCommit = "$CODE_VERSION";
constexpr const char* kMoment = "$MOMENT";
} // namespace

std::string commit() { return kCommit; }
std::string moment() { return kMoment; }
std::string version_string() { return std::string(kCommit) + " " + kMoment; }
bool stamped() { return std::string(kCommit) != "unknown"; }

} // namespace fleet::version
EOF

# ---------------------------------------------------- the weather page ------
# The weather page is built from hasWeather/ by its own build script - the
# build-script exception the doors drive (RULES R-M7). Node is found on PATH,
# by FLEET_NODE, or at the DSH runtime's node; a box with none names the miss
# in the build-info, as every unbuilt target is named. The page is placed at
# web/weather.html - gitignored, built here, and carried by the pages copy
# below - so the collect phase needs no new door of its own.
WEATHER=missing
NODE_EXE=""
if command -v node >/dev/null 2>&1; then
  NODE_EXE=node
elif [ -n "$FLEET_NODE" ] && [ -x "$FLEET_NODE" ]; then
  NODE_EXE="$FLEET_NODE"
elif [ -x "$HOME/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/node/bin/node" ]; then
  NODE_EXE="$HOME/.dsh/dsh-runtimes/dsh-primary-runtime/dependencies/node/bin/node"
fi
if [ -n "$NODE_EXE" ]; then
  echo "  building the weather page: hasWeather/build.js"
  if ! "$NODE_EXE" hasWeather/build.js; then
    echo "the weather build failed - its own words are above. Refusing."
    exit 1
  fi
  if [ -f hasWeather/build/weather-full.html ]; then
    cp -f hasWeather/build/weather-full.html web/weather.html
    echo "  placed: web/weather.html"
    WEATHER=placed
  else
    echo "the weather build wrote no weather-full.html - the page is not placed. Refusing."
    exit 1
  fi
else
  echo "no node on this box - the weather page is not built. Named in the build-info."
fi

# ------------------------------------------------------------ toolchain ----
if ! command -v make >/dev/null 2>&1; then
  echo "make was not found on this machine. This door drives the Makefile."
  exit 1
fi
if ! command -v g++ >/dev/null 2>&1; then
  echo "g++ was not found on this machine. The Makefile's door is CXX := g++."
  exit 1
fi
echo "toolchain: $(g++ --version | head -n 1), $(make --version | head -n 1)"

if [ -n "$FRESH" ]; then
  echo "--fresh: make clean"
  make clean || exit 1
fi

# ------------------------------------------------------------ the build ----
# One make invocation per target, so a failure names its own target instead
# of stopping the whole run at the first one. The Makefile is the door; this
# script asks it, one target at a time, and records what answered.
ALL_TARGETS="fleet-test fleet-control memoryd memoryctl fleet-webd fleet-probe fleet-push zstdcat sessioncat sessionweb safetensors2gguf"
if [ -z "$REQUESTED" ]; then
  REQUESTED="$ALL_TARGETS"
fi
JN=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)

BUILT=""
FAILED=""
for T in $REQUESTED; do
  echo ""
  echo "== $T =="
  # The door's names are the artifact names; the Makefile's phony targets are
  # not always the same words. Measured on the NUC, 2026-12-14: `make
  # fleet-control` answers "No rule to make target" because the Makefile's
  # target is `control` (and `webd`, and `probe`, and `all` for the suite).
  # The mapping lives here, in the open, so the door never asks for a name
  # the Makefile does not know.
  case "$T" in
    fleet-test)    MAKE_TARGET="all" ;;
    fleet-control) MAKE_TARGET="control" ;;
    fleet-webd)    MAKE_TARGET="webd" ;;
    fleet-probe)   MAKE_TARGET="probe" ;;
    *)             MAKE_TARGET="$T" ;;
  esac
  if make -j"$JN" "$MAKE_TARGET"; then
    BUILT="$BUILT $T"
  else
    FAILED="$FAILED $T"
    echo "$T did not build - see the lines above for its own words."
  fi
done

# ---------------------------------------------- collect the artifacts ------
OUT=Release/linux-x86_64
mkdir -p "$OUT"
copy_one() {
  # $1 = the make target, $2 = the binary name it stands in build/
  case "$1" in
    fleet-test) BIN=fleet-test ;;
    fleet-control) BIN=fleet-control ;;
    memoryd) BIN=memoryd ;;
    memoryctl) BIN=memoryctl ;;
    fleet-webd) BIN=fleet-webd ;;
    fleet-probe) BIN=fleet-probe ;;
    fleet-push) BIN=fleet-push ;;
    zstdcat) BIN=zstdcat ;;
    sessioncat) BIN=sessioncat ;;
    sessionweb) BIN=sessionweb ;;
    safetensors2gguf) BIN=safetensors2gguf ;;
    *) return 0 ;;
  esac
  if [ -f "build/$BIN" ]; then
    cp -f "build/$BIN" "$OUT/$BIN"
    echo "  staged: $BIN"
  fi
}
for T in $BUILT; do
  copy_one "$T"
done
# the pages travel with the binaries: the hosts serve web/ from cwd, so a
# release folder holds the live structure the development folder holds.
rm -rf "$OUT/web"
cp -r web "$OUT/web"

# what the binaries really ask of the system is read off them, never assumed:
# the newest glibc symbol any of them asks for is the floor of systems it can
# run on. Built on the same release as the machines that run it, it reads as
# that release's own version - which is the whole point of building linux
# artifacts on the box that will run them.
FLOOR=$(objdump -T "$OUT"/* 2>/dev/null |
        sed -n 's/.*\(GLIBC_[0-9][0-9.]*\).*/\1/p' | sort -uV | tail -n 1)
if [ -n "$FLOOR" ]; then
  echo "the newest glibc symbol any of it asks for: $FLOOR"
fi

# ------------------------------------------------- archive and sums ---------
VER7=$(echo "$CODE_VERSION" | cut -c1-7)
ARCHIVE="Release/fleet-cpp-$VER7-linux-x86_64.tar.gz"
rm -f "$ARCHIVE" "Release/SHA256SUMS-linux.txt"
if tar -c -z -f "$ARCHIVE" -C Release linux-x86_64; then
  ( cd Release && sha256sum "$(basename "$ARCHIVE")" >> SHA256SUMS-linux.txt )
  echo "wrote Release/$(basename "$ARCHIVE")"
else
  echo "could not write the archive - the folder stands, unarchived."
  FAILED="$FAILED archive"
fi

# ---------------------------------------------------- build-info.txt --------
{
  echo "the release artifacts of fleet-cpp, built by build-rel.sh"
  echo "version: the code of every artifact here is the commit $CODE_VERSION"
  echo "built at: $MOMENT"
  echo "on $(uname -s) $(uname -r), $(g++ --version | head -n 1), $(make --version | head -n 1)"
  echo ""
  echo "what stands in linux-x86_64:"
  for T in $BUILT; do
    echo "  $T"
  done
  echo "  web/               the pages the hosts serve, as they stand in this tree"
  if [ "$WEATHER" = placed ]; then
    echo "  web/weather.html   the generated weather page - built this run from hasWeather/ by build.js"
  else
    echo "  web/weather.html   NOT built this run - no node on this box; the page stands as it last stood, or not at all"
  fi
  echo ""
  if [ -n "$FAILED" ]; then
    echo "what did not build, and why - the lines above are its own words:"
    for T in $FAILED; do
      echo "  $T"
    done
    echo ""
  fi
  echo "what is not in this door at all:"
  echo "  runner             its Makefile link names /home/yonneh/llama.cpp, a tree"
  echo "                     purged 2026-12-04; the vendored-engine migration is"
  echo "                     queued work, not this door."
  echo "  engine/tts         opt-in seams under the SPEC engine-opt-in law; they"
  echo "                     stand beside the servers, built on request."
  echo ""
  echo "the version every artifact carries is the commit above: the commit hash is"
  echo "the version, stamped with the build moment, and it is embedded in every"
  echo "binary by build/version_stamp.cpp. A binary states it at startup and the"
  echo "board states it at /api/system."
  echo ""
  echo "the release of this box is one archive beside this file:"
  echo "  fleet-cpp-$VER7-linux-x86_64.tar.gz"
  echo "and the sha256 of the archive stands in SHA256SUMS-linux.txt. The glibc"
  echo "floor the binaries ask for: ${FLOOR:-not read}. The archives are not"
  echo "committed by this script - the repository carries source; commit an"
  echo "archive with git add -f only when publishing a release is meant."
} > Release/build-info.txt

echo ""
echo "Release/build-info.txt now says what every artifact here carries."
if [ -n "$FAILED" ]; then
  echo "these did not finish:$FAILED"
  exit 1
fi
exit 0
