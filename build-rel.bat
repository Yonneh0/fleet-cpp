@echo off
setlocal enabledelayedexpansion
rem fleet-cpp release build for Windows.
rem
rem The ols-era release laws, restored for this tree (they were written for
rem open-local-services and they carry over whole):
rem
rem   - there is no release server, no pipeline, and no version numbers, and
rem     that is the whole design. The version every artifact carries is the
rem     commit its code stands on, stamped with the moment of the build; the
rem     script reads the commit only after checking that the code is committed,
rem     because a released binary that carried a commit older than its own code
rem     would lie about what it is. An uncommitted tree is refused.
rem   - nothing is generated in the folder this script sits in: artifacts land
rem     under Release\, build roots under build\rel\, and the source trees are
rem     compiled where they stand. No source is copied or duplicated.
rem   - a build never throws a finished tree away. Its roots are kept, so a run
rem     that changed no source recompiles nothing but the one file that carries
rem     the version - the stamp TU, whose moment moves on every build - and a
rem     run that changed one file recompiles that file and the links.
rem     Rebuilding code that did not change is a defect, not a cost. Header
rem     dependency rides the clang -MMD dep files, the same mechanism the
rem     Makefile carries on the Linux side.
rem   - what this box cannot build is NAMED with its reason in the run report
rem     and in Release\build-info.txt. Silence about a missing target is the
rem     defect; the missing target itself is a fact of the box.
rem   - the archives and their hashes stand in Release\ beside a build-info
rem     note. This script never commits anything; the repository carries source,
rem     and an archive is committed with git add -f only when publishing a
rem     release is meant.
rem
rem usage: build-rel.bat                build every target this box can build
rem        build-rel.bat <target>...   build only the named targets
rem        build-rel.bat --fresh       wipe build\rel first, full recompile
rem
rem targets: zstdcat sessioncat sessionweb fleet-push memoryd memoryctl
rem          fleet-webd
rem
rem every run also builds the weather page: hasWeather/build.js is driven from
rem this door (the build-script exception, RULES R-M7) and its output is placed
rem at web/weather.html, gitignored, and travels with the pages. A box without
rem node names the miss in the build-info, as every unbuilt target is named.
rem
rem what this box does NOT build, and why - probed, not assumed:
rem   fleet-control - its collector rides src/core/sshx.cpp over libssh2, and
rem     this box has no libssh2 runtime and no crypto backend to build one
rem     with: the vendored 1.11.1 source in third_party/libssh2 is untracked
rem     recipe input, and no OpenSSL or mbedTLS stands here. The
rem     Git-for-Windows libssh2-1.dll is not a sanctioned dependency.
rem   fleet-test - it links the whole suite including test_sshx (libssh2) and
rem     the ggml archive; the engine lane is a Linux-box lane.
rem   fleet-probe - Linux-only by its own design: it reads /proc and /sys,
rem     and the collector refuses a windows probe (collector.cpp:453). The
rem     Linux door builds it - make probe.
rem   runner - its Makefile link names /home/yonneh/llama.cpp, a tree purged
rem     2026-12-04; the vendored-engine migration is queued work, not this door.
rem   safetensors2gguf - links the ggml archive (engine lane).
rem   libfleet-engine / libfleet-tts - opt-in seams (SPEC engine-opt-in law),
rem     built by the Linux door, not here.
rem   fleet-probe carries no version stamp by its own law: one self-contained
rem     TU with no fleet headers, copied to hosts that hold none of this tree.
rem     Its version is the tree it was copied from, stated by this record.

cd /d "%~dp0"

rem ============================================================ arguments ===
set REQUESTED=
set FRESH=
set BAD_ARG=
:next_arg
if "%~1"=="" goto args_read
if /I "%~1"=="--fresh" (
  set FRESH=1
) else if /I "%~1"=="build" (
  rem accepted for symmetry with the ols script: it means "build everything"
) else (
  set KNOWN=0
  for %%T in (zstdcat sessioncat sessionweb fleet-push memoryd memoryctl fleet-webd) do if /I "%%T"=="%~1" set KNOWN=1
  if "!KNOWN!"=="0" (
    set BAD_ARG=1
  ) else (
    set "REQUESTED=!REQUESTED! %~1"
  )
)
shift
goto next_arg
:args_read
if defined BAD_ARG (
  echo this script does not know a target name - the names are:
  echo   zstdcat sessioncat sessionweb fleet-push memoryd memoryctl fleet-webd
  echo plus --fresh and build.
  exit /b 1
)

rem ================================================== refuse dirty trees ====
rem A released version is the commit its code stands on, so the code has to be
rem committed before it can be released. The paths checked are the ones that
rem land in an artifact: the sources, the served pages, the build definition,
rem and these scripts themselves.
set DIRTY=
for /f "delims=" %%L in ('git status --porcelain -- src web hasWeather Makefile build-rel.bat build-rel.sh 2^>nul') do set DIRTY=%%L
if defined DIRTY (
  echo the code is not committed - the lines below name what changed.
  echo a release version is a commit, so this build is refused. Commit the
  echo code, then build again.
  git status --short -- src web hasWeather Makefile build-rel.bat build-rel.sh
  exit /b 1
)
set CODE_VERSION=
for /f "delims=" %%L in ('git rev-parse HEAD 2^>nul') do set CODE_VERSION=%%L
if not defined CODE_VERSION (
  echo this tree is not a git tree, so the release would carry no version.
  echo commit the code in a git tree first.
  exit /b 1
)
rem ===================================================== toolchain + oracle ==
rem The compiler check comes first: the door's own oracle is C++ and must
rem be compiled before anything else can be measured.
if "%FRESH%"=="1" (
  echo --fresh: wiping build\rel
  rmdir /s /q build\rel 2>nul
)
set CXX=clang++
where %CXX% >nul 2>nul
if errorlevel 1 (
  echo clang++ is not on PATH. This door compiles with it and with nothing else.
  exit /b 1
)
rem The staleness oracle and the clock, in C++ - the law is zero scripts in
rem the tree and none used in development, and the two release doors are the
rem only exceptions. One TU, stdlib only, compiled in one invocation; the
rem shape probe has, for the same reason: it answers to the tree it builds.
if not exist build mkdir build
if not exist build\rel mkdir build\rel
if not exist build\rel\obj mkdir build\rel\obj
echo   compiling src\tools\stalecheck.cpp
%CXX% -std=c++23 -O2 -Wall -Wextra src\tools\stalecheck.cpp -o build\rel\stalecheck.exe
if errorlevel 1 (
  echo the staleness oracle did not compile. The door refuses to build what
  echo it cannot measure.
  exit /b 1
)
set MOMENT=
for /f "delims=" %%L in ('build\rel\stalecheck.exe --moment') do set MOMENT=%%L
if not defined MOMENT (
  echo the build moment could not be read - refusing to stamp a version without one.
  exit /b 1
)
echo the version every artifact here carries: %CODE_VERSION% %MOMENT%

rem ========================================================= the stamp ======
rem build/version_stamp.cpp - the same shape the Makefile rule and
rem build-rel.sh write. Delayed expansion is OFF inside this region so the C++
rem text - which carries ! and != characters - lands byte-exact.
setlocal disabledelayedexpansion
>build\version_stamp.cpp echo // generated by build-rel.bat - do not edit, do not commit
>>build\version_stamp.cpp echo // the version law: the version a binary carries is the commit its code stands
>>build\version_stamp.cpp echo // on, stamped with the moment of the build. fleet-cpp carries no version
>>build\version_stamp.cpp echo // numbers. see src/core/version.hpp.
>>build\version_stamp.cpp echo #include "core/version.hpp"
>>build\version_stamp.cpp echo.
>>build\version_stamp.cpp echo namespace fleet::version {
>>build\version_stamp.cpp echo namespace {
>>build\version_stamp.cpp echo constexpr const char* kCommit = "%CODE_VERSION%";
>>build\version_stamp.cpp echo constexpr const char* kMoment = "%MOMENT%";
>>build\version_stamp.cpp echo } // namespace
>>build\version_stamp.cpp echo.
>>build\version_stamp.cpp echo std::string commit() { return kCommit; }
>>build\version_stamp.cpp echo std::string moment() { return kMoment; }
>>build\version_stamp.cpp echo std::string version_string() { return std::string(kCommit) + " " + kMoment; }
>>build\version_stamp.cpp echo bool stamped() { return std::string(kCommit) != "unknown"; }
>>build\version_stamp.cpp echo.
>>build\version_stamp.cpp echo } // namespace fleet::version
endlocal

rem ===================================================== the weather page ====
rem The weather page is built from hasWeather/ by its own build script — the
rem build-script exception the doors drive (RULES R-M7). Node is found on PATH,
rem by FLEET_NODE, or at the DSH runtime's node; a box with none names the miss
rem in the build-info, as every unbuilt target is named. The page is placed at
rem web/weather.html — gitignored, built here, and carried by the pages copy
rem below — so the collect phase needs no new door of its own.
set WEATHER=missing
set NODE_EXE=
where node >nul 2>nul && set NODE_EXE=node
if not defined NODE_EXE if defined FLEET_NODE if exist "%FLEET_NODE%" set NODE_EXE=%FLEET_NODE%
if not defined NODE_EXE if exist "%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\node\bin\node.exe" set NODE_EXE=%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\node\bin\node.exe
if defined NODE_EXE (
  echo   building the weather page: hasWeather\build.js
  "%NODE_EXE%" hasWeather\build.js
  if errorlevel 1 (
    echo the weather build failed - its own words are above. Refusing.
    exit /b 1
  )
  if exist hasWeather\build\weather-full.html (
    copy /Y hasWeather\build\weather-full.html web\weather.html >nul
    echo   placed: web\weather.html
    set WEATHER=placed
  ) else (
    echo the weather build wrote no weather-full.html - the page is not placed. Refusing.
    exit /b 1
  )
) else (
  echo no node on this box - the weather page is not built. Named in the build-info.
)

rem ======================================================== toolchain ========
rem the dumpbin that verifies the runtime carry, found the way the ols script
rem found its compiler: named by env, else the studio scan, else refusal.
rem the studio root is named by vswhere where it stands, else the first
rem edition directory under the studio folder. The MSVC tool directory is
rem read with dir /b /ad one level at a time: for /d does not walk a pattern
rem with wildcards mid-path - measured, it answers nothing for a pattern of
rem that shape, and a scan that silently finds nothing is the refusal this
rem script exists to avoid.
set DUMPBIN=
if defined FLEET_MSVC_DIR if exist "%FLEET_MSVC_DIR%\dumpbin.exe" set DUMPBIN=%FLEET_MSVC_DIR%\dumpbin.exe
set VSROOT=
if exist "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" (
  for /f "usebackq delims=" %%P in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath 2^>nul`) do set VSROOT=%%P
)
if not defined VSROOT (
  for /f "delims=" %%P in ('dir /b /ad "C:\Program Files\Microsoft Visual Studio" 2^>nul') do if not defined VSROOT set VSROOT=C:\Program Files\Microsoft Visual Studio\%%P
)
if not defined DUMPBIN if defined VSROOT (
  for /f "delims=" %%M in ('dir /b /ad "%VSROOT%\VC\Tools\MSVC" 2^>nul') do (
    if exist "%VSROOT%\VC\Tools\MSVC\%%M\bin\Hostx64\x64\dumpbin.exe" set "DUMPBIN=%VSROOT%\VC\Tools\MSVC\%%M\bin\Hostx64\x64\dumpbin.exe"
  )
)
if not defined DUMPBIN (
  echo no dumpbin.exe found - the runtime carry cannot be verified without it.
  echo name one with FLEET_MSVC_DIR or install a studio. Refusing.
  exit /b 1
)
echo compiler:
%CXX% --version 2>nul | findstr /B "clang"
echo   dumpbin: %DUMPBIN%

rem ======================================================== build roots =====
if not exist build\rel\obj mkdir build\rel\obj
if exist build\rel\built.txt del build\rel\built.txt
if not exist Release mkdir Release

set T_FLAGS_BASE=-std=c++23 -O2 -Wall -Wextra -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Isrc
set T_ZSTD=-Ithird_party\zstd\lib -DXXH_NAMESPACE=ZSTD_ -DXXH_INLINE_ALL -DZSTD_DISABLE_ASM
set STAMP_OBJ=build\rel\obj\version_stamp.cpp.obj

rem ================================================= shared object sets =====
rem the vendored zstd decompressor subset - the Makefile's ZSTD_DEPS list,
rem verbatim - compiles once and is shared by every target that links it.
>build\rel\zstd.srcs echo third_party\zstd\lib\common\debug.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\common\entropy_common.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\common\error_private.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\common\fse_decompress.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\common\zstd_common.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\decompress\huf_decompress.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\decompress\zstd_ddict.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\decompress\zstd_decompress.c
>>build\rel\zstd.srcs echo third_party\zstd\lib\decompress\zstd_decompress_block.c
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
call :compile_targets zstd
if errorlevel 1 exit /b 1
set ZSTD_OBJS=
for /f "usebackq delims=" %%S in ("build\rel\zstd.srcs") do (
  set "M=%%S"
  set "M=!M:/=_!"
  set "M=!M:\=_!"
  set "ZSTD_OBJS=!ZSTD_OBJS! build\rel\obj\!M!.obj"
)

rem --- the version stamp TU: compiled once, linked into every stamped binary ---
echo   compiling build\version_stamp.cpp
%CXX% %T_FLAGS_BASE% -MMD -MP -c build\version_stamp.cpp -o %STAMP_OBJ%
if errorlevel 1 (
  echo the version stamp TU did not compile.
  exit /b 1
)

rem ========================================================= the targets ====

call :want zstdcat
if errorlevel 1 goto done_zstdcat
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
>build\rel\zstdcat.srcs echo src\tools\zstdcat.cpp
call :compile_targets zstdcat
if errorlevel 1 exit /b 1
echo   linking zstdcat
%CXX% %T_FLAGS% build\rel\obj\src_tools_zstdcat.cpp.obj !ZSTD_OBJS! %STAMP_OBJ% -o build\zstdcat.exe
if errorlevel 1 exit /b 1
call :mark_built zstdcat
:done_zstdcat

call :want sessioncat
if errorlevel 1 goto done_sessioncat
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
>build\rel\sessioncat.srcs echo src\tools\sessioncat.cpp
>>build\rel\sessioncat.srcs echo src\core\json.cpp
call :compile_targets sessioncat
if errorlevel 1 exit /b 1
echo   linking sessioncat
%CXX% %T_FLAGS% build\rel\obj\src_tools_sessioncat.cpp.obj build\rel\obj\src_core_json.cpp.obj !ZSTD_OBJS! %STAMP_OBJ% -o build\sessioncat.exe
if errorlevel 1 exit /b 1
call :mark_built sessioncat
:done_sessioncat

call :want sessionweb
if errorlevel 1 goto done_sessionweb
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
>build\rel\sessionweb.srcs echo src\tools\sessionweb.cpp
>>build\rel\sessionweb.srcs echo src\core\http_server.cpp
>>build\rel\sessionweb.srcs echo src\core\http.cpp
>>build\rel\sessionweb.srcs echo src\core\honesty.cpp
>>build\rel\sessionweb.srcs echo src\core\json.cpp
call :compile_targets sessionweb
if errorlevel 1 exit /b 1
echo   linking sessionweb
%CXX% %T_FLAGS% build\rel\obj\src_tools_sessionweb.cpp.obj build\rel\obj\src_core_http_server.cpp.obj build\rel\obj\src_core_http.cpp.obj build\rel\obj\src_core_honesty.cpp.obj build\rel\obj\src_core_json.cpp.obj !ZSTD_OBJS! %STAMP_OBJ% -lws2_32 -o build\sessionweb.exe
if errorlevel 1 exit /b 1
call :mark_built sessionweb
:done_sessionweb

call :want fleet-push
if errorlevel 1 goto done_fleetpush
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
>build\rel\fleet-push.srcs echo src\servers\session_push.cpp
>>build\rel\fleet-push.srcs echo src\servers\session_push_svc.cpp
>>build\rel\fleet-push.srcs echo src\core\store.cpp
>>build\rel\fleet-push.srcs echo src\core\json.cpp
call :compile_targets fleet-push
if errorlevel 1 exit /b 1
echo   linking fleet-push
%CXX% %T_FLAGS% build\rel\obj\src_servers_session_push.cpp.obj build\rel\obj\src_servers_session_push_svc.cpp.obj build\rel\obj\src_core_store.cpp.obj build\rel\obj\src_core_json.cpp.obj !ZSTD_OBJS! %STAMP_OBJ% -lws2_32 -o build\fleet-push.exe
if errorlevel 1 exit /b 1
call :mark_built fleet-push
:done_fleetpush

call :want memoryd
if errorlevel 1 goto done_memoryd
set T_FLAGS=%T_FLAGS_BASE%
>build\rel\memoryd.srcs echo src\servers\memoryd.cpp
>>build\rel\memoryd.srcs echo src\servers\memoryd_svc.cpp
call :add_core_srcs build\rel\memoryd.srcs
call :compile_targets memoryd
if errorlevel 1 exit /b 1
echo   linking memoryd
call :link_daemon memoryd
if errorlevel 1 exit /b 1
call :mark_built memoryd
:done_memoryd

call :want memoryctl
if errorlevel 1 goto done_memoryctl
set T_FLAGS=%T_FLAGS_BASE%
>build\rel\memoryctl.srcs echo src\servers\memoryctl.cpp
call :add_core_srcs build\rel\memoryctl.srcs
call :compile_targets memoryctl
if errorlevel 1 exit /b 1
echo   linking memoryctl
call :link_daemon memoryctl
if errorlevel 1 exit /b 1
call :mark_built memoryctl
:done_memoryctl

call :want fleet-webd
if errorlevel 1 goto done_webd
set T_FLAGS=%T_FLAGS_BASE% %T_ZSTD%
>build\rel\fleet-webd.srcs echo src\servers\webd.cpp
>>build\rel\fleet-webd.srcs echo src\servers\projectsvc.cpp
call :add_core_srcs build\rel\fleet-webd.srcs
call :add_gitcore_srcs build\rel\fleet-webd.srcs
call :compile_targets fleet-webd
if errorlevel 1 exit /b 1
echo   linking fleet-webd
call :link_daemon fleet-webd
if errorlevel 1 exit /b 1
call :mark_built fleet-webd
:done_webd

rem ================================================ collect the artifacts ===
set OUT=Release\win-x64
if not exist "%OUT%" mkdir "%OUT%"
for /f "usebackq delims=" %%T in ("build\rel\built.txt") do (
  copy /Y "build\%%T.exe" "%OUT%\" >nul
)
rem the pages travel with the binaries: sessionweb serves web/ from cwd, so a
rem release folder holds the live structure the development folder holds.
if exist "%OUT%\web" rmdir /s /q "%OUT%\web"
xcopy /Y /E /Q /I "web" "%OUT%\web\" >nul
rem the microsoft c++ runtime the binaries import travels beside them: a
rem machine that never held a studio has none of its own. The folder is read
rem off the studio's redist when it keeps one, and off the system when the
rem studio installed into the system instead - the same rule the ols script
rem carried, and the same reason: the release runs where nothing was installed.
set REDIST=
if defined VSROOT (
  for /f "delims=" %%V in ('dir /b /ad "%VSROOT%\VC\Redist\MSVC" 2^>nul') do (
    for /f "delims=" %%C in ('dir /b /ad /s "%VSROOT%\VC\Redist\MSVC\%%V" 2^>nul ^| findstr /I /C:".CRT"') do (
      if exist "%%C\msvcp140.dll" set "REDIST=%%C"
    )
  )
)
for %%R in (vcruntime140.dll vcruntime140_1.dll msvcp140.dll msvcp140_codecvt_ids.dll) do (
  if exist "!REDIST!\%%R" (
    copy /Y "!REDIST!\%%R" "%OUT%\" >nul
    echo   carried: %%R from the studio redist
  ) else if exist "C:\Windows\System32\%%R" (
    copy /Y "C:\Windows\System32\%%R" "%OUT%\" >nul
    echo   carried: %%R from the system runtime the compiler installed
  )
)
rem the carrying is not done until it is true: every import a release machine
rem cannot be assumed to hold must stand in the folder, and no artifact may
rem carry the debug runtime - a debug-shaped object in a release folder is the
rem fail-fast the ols script refused, by the same law.
for /f "usebackq delims=" %%T in ("build\rel\built.txt") do (
  "%DUMPBIN%" /DEPENDENTS "%OUT%\%%T.exe" > "build\rel\deps-%%T.txt" 2>nul
  findstr /L /C:"ucrtbased.dll" "build\rel\deps-%%T.txt" >nul
  if not errorlevel 1 (
    echo %%T.exe imports ucrtbased.dll - a debug runtime in a release folder.
    echo refusing the release.
    exit /b 1
  )
)

rem ================================================= the archive and sums ===
set VER7=%CODE_VERSION:~0,7%
set ARCHIVE=Release\fleet-cpp-%VER7%-win-x64.zip
if exist "%ARCHIVE%" del "%ARCHIVE%"
if exist "Release\SHA256SUMS-win.txt" del "Release\SHA256SUMS-win.txt"
tar -a -c -f "%ARCHIVE%" -C Release win-x64
if errorlevel 1 (
  echo could not write the archive - the folder stands, unarchived.
  exit /b 1
)
certutil -hashfile "%ARCHIVE%" SHA256 2>nul | findstr /R "^[0-9A-Fa-f][0-9A-Fa-f]*$" > build\rel\archive-hash.txt
set ARCH_HASH=
for /f "usebackq delims=" %%H in ("build\rel\archive-hash.txt") do set ARCH_HASH=%%H
if not defined ARCH_HASH (
  echo could not read the sha256 of the archive - certutil answered with nothing.
  exit /b 1
)
>>"Release\SHA256SUMS-win.txt" echo %ARCH_HASH%  fleet-cpp-%VER7%-win-x64.zip

rem ================================================== build-info.txt ========
rem no parentheses inside this block: cmd parses them as block ends. The text
rem says the same words with dashes instead.
(
  echo the release artifacts of fleet-cpp, built by build-rel.bat
  echo version: the code of every artifact here is the commit %CODE_VERSION%
  echo built at: %MOMENT%
  echo compiler: clang++ on this box, x64
  echo.
  echo what stands in win-x64:
  echo   zstdcat.exe        .zstd to stdout, exit law 2/1/0
  echo   sessioncat.exe     the session-forensics scan/stitch surface
  echo   sessionweb.exe     the forensics host for web/sessions.html
  echo   fleet-push.exe     the session pusher
  echo   memoryd.exe        the memory server
  echo   memoryctl.exe      claim init/lint/fold/commit from the CLI
  echo   fleet-webd.exe     the dev-only studio host - never deployed
  echo   web\               the pages they serve, as they stand in this tree
  if "%WEATHER%"=="placed" echo   web\weather.html   the generated weather page - built this run from hasWeather\ by build.js
  if "%WEATHER%"=="missing" echo   web\weather.html   NOT built this run - no node on this box; the page stands as it last stood, or not at all
  echo   the microsoft c++ runtime dlls the binaries import, read off the
  echo     studio redist, carried beside them
  echo.
  echo what this box does not build, and why:
  echo   fleet-control   its collector rides src/core/sshx.cpp over libssh2; this
  echo     box has no libssh2 runtime and no crypto backend to build one with -
  echo     the vendored 1.11.1 source is untracked recipe input and neither
  echo     OpenSSL nor mbedTLS stands here. The Git-for-Windows libssh2-1.dll is
  echo     not a sanctioned dependency.
  echo   fleet-test      links the whole suite including test_sshx ^(libssh2^) and
  echo     the ggml archive; the engine lane is a Linux-box lane.
  echo   fleet-probe      Linux-only by its own design - it reads /proc and /sys
  echo     and the collector refuses a windows probe; the Linux door builds it.
  echo   runner          its Makefile link names /home/yonneh/llama.cpp, purged
  echo     2026-12-04; the vendored-engine migration is queued work.
  echo   safetensors2gguf links the ggml archive ^(engine lane^).
  echo   libfleet-engine / libfleet-tts - opt-in seams under the SPEC
  echo     engine-opt-in law, built by the Linux door.
  echo.
  echo the version every artifact carries is the commit above: the commit hash is
  echo the version, stamped with the build moment, and it is embedded in every
  echo binary by build\version_stamp.cpp. A binary states it at startup and the
  echo board states it at /api/system.
  echo.
  echo the release of this box is one archive beside this file:
  echo   fleet-cpp-%VER7%-win-x64.zip
  echo and the sha256 of the archive stands in SHA256SUMS-win.txt. Inside the
  echo folder: open it where it stands and run it; nothing is compiled and
  echo nothing is fetched on the machine that receives it. The archives are not
  echo committed by this script - the repository carries source; commit an
  echo archive with git add -f only when publishing a release is meant.
) > "Release\build-info.txt"

echo.
echo Release\build-info.txt now says what every artifact here carries.
echo.
echo built and staged into Release\win-x64:
for /f "usebackq delims=" %%T in ("build\rel\built.txt") do echo   %%T.exe
if "%WEATHER%"=="placed" echo   web\weather.html - the generated weather page - built this run
if "%WEATHER%"=="missing" echo   web\weather.html - NOT built this run: no node on this box
echo.
echo not built here, and why - the full words are in Release\build-info.txt:
echo   fleet-control    libssh2 has no runtime and no crypto backend on this box
echo   fleet-test       needs libssh2 (test_sshx) and the ggml archive
echo   fleet-probe      Linux-only by design - the Linux door builds it
echo   runner           its link names a tree purged 2026-12-04
echo   safetensors2gguf needs the ggml archive (engine lane)
echo   engine/tts seams opt-in, built by the Linux door
exit /b 0

rem ======================================================= subroutines ======
rem :want <name> - errorlevel 0 when the name was asked for, or when nothing
rem was named - meaning build all; errorlevel 1 when a specific set was named
rem and this target is not in it.
:want
if "%REQUESTED%"=="" exit /b 0
echo %REQUESTED% | findstr /I /C:"%~1" >nul
if errorlevel 1 exit /b 1
exit /b 0

rem :add_core_srcs <listfile> - the fleet core set: every src/core TU except
rem test.cpp - the harness owns a main - and sshx.cpp - libssh2, and this box
rem has no runtime for it. The exclusion is the same one every X1 link has
rem always made, and it is why fleet-control is not in this door's target set.
:add_core_srcs
>>%~1 echo src\core\auth.cpp
>>%~1 echo src\core\bm25.cpp
>>%~1 echo src\core\config.cpp
>>%~1 echo src\core\crypto.cpp
>>%~1 echo src\core\d2.cpp
>>%~1 echo src\core\extract.cpp
>>%~1 echo src\core\honesty.cpp
>>%~1 echo src\core\http.cpp
>>%~1 echo src\core\http_client.cpp
>>%~1 echo src\core\http_server.cpp
>>%~1 echo src\core\ingest.cpp
>>%~1 echo src\core\job.cpp
>>%~1 echo src\core\json.cpp
>>%~1 echo src\core\jsonrpc.cpp
>>%~1 echo src\core\memory_proxy.cpp
>>%~1 echo src\core\ops.cpp
>>%~1 echo src\core\scrub.cpp
>>%~1 echo src\core\store.cpp
>>%~1 echo src\core\toml.cpp
exit /b 0

rem :add_gitcore_srcs <listfile> - every gitcore TU. Stdlib-only library;
rem the same set the Makefile links into fleet-webd and fleet-control.
:add_gitcore_srcs
>>%~1 echo src\gitcore\blame.cpp
>>%~1 echo src\gitcore\bundle.cpp
>>%~1 echo src\gitcore\diff.cpp
>>%~1 echo src\gitcore\fetch.cpp
>>%~1 echo src\gitcore\fetch_http_fleet.cpp
>>%~1 echo src\gitcore\fetch_wire.cpp
>>%~1 echo src\gitcore\merge.cpp
>>%~1 echo src\gitcore\objects.cpp
>>%~1 echo src\gitcore\objectstore.cpp
>>%~1 echo src\gitcore\packfile.cpp
>>%~1 echo src\gitcore\receive.cpp
>>%~1 echo src\gitcore\refs.cpp
>>%~1 echo src\gitcore\sendpack_ask.cpp
>>%~1 echo src\gitcore\sendpack_wire.cpp
>>%~1 echo src\gitcore\serve.cpp
>>%~1 echo src\gitcore\serve_receive.cpp
>>%~1 echo src\gitcore\wire.cpp
>>%~1 echo src\gitcore\zip_store.cpp
>>%~1 echo src\gitcore\zlibwrap.cpp
exit /b 0

rem :compile_targets <name> - compile every stale source in build\rel\<name>.srcs
rem with %T_FLAGS%, tracking header dependency through the -MMD dep files.
rem The oracle is the C++ tool this door compiled at the top; its output
rem goes through a file and its exit code is checked: an oracle that fails
rem must not read as "nothing is stale" - a lint that scans nothing
rem reporting a clean tree is the defect this tree refuses.
:compile_targets
set "TLIST=build\rel\%~1.srcs"
build\rel\stalecheck.exe "!TLIST!" build\rel\obj > build\rel\stale-out.txt 2> build\rel\stale-err.txt
if errorlevel 1 (
  echo the staleness oracle failed on %~1 - refusing to guess what is stale:
  type build\rel\stale-err.txt
  exit /b 1
)
for /f "usebackq tokens=1,2" %%P in ("build\rel\stale-out.txt") do (
  echo   compiling %%P
  %CXX% %T_FLAGS% -MMD -MP -c "%%P" -o "%%Q"
  if errorlevel 1 (
    echo compile failed: %%P
    exit /b 1
  )
)
exit /b 0

rem :link_daemon <name> - link a daemon-class target from its srcs list: every
rem object the list names, plus the version stamp, plus the two system libs the
rem ACL seam and the socket layer need on Windows.
:link_daemon
set "DLIST=build\rel\%~1.srcs"
set "DLNK="
for /f "usebackq delims=" %%S in ("!DLIST!") do (
  set "M=%%S"
  set "M=!M:/=_!"
  set "M=!M:\=_!"
  set "DLNK=!DLNK! build\rel\obj\!M!.obj"
)
%CXX% %T_FLAGS% !DLNK! %STAMP_OBJ% -ladvapi32 -lws2_32 -o build\%~1.exe
if errorlevel 1 (
  echo link failed: %~1
  exit /b 1
)
exit /b 0

rem :mark_built <name> - record that the target stood, so the collect phase
rem copies only what THIS run built, never a stale exe from an earlier one.
:mark_built
>>build\rel\built.txt echo %~1
exit /b 0
