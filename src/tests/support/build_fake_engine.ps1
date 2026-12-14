# src/tests/support/build_fake_engine.ps1 — the MSVC door for the recording fake.
#
# Builds src/tests/support/fake_engine.cpp into build\fake_engine.dll and then
# PROVES the exports with dumpbin: the twelve iea_* symbols must all be present,
# and no thirteenth iea_* may appear. The proof can fail: a renamed symbol, a
# dropped export, or a stray one exits non-zero. The earlier proof this replaces
# ran llvm-nm --extern-only, which printed "no symbols" for this DLL — a check
# that cannot fail proves nothing, and the tree carries no check that cannot
# fail.
#
# usage:  pwsh -File src\tests\support\build_fake_engine.ps1
#         (run from anywhere; paths resolve from the script's own location)
#
# The Linux door is the Makefile: `make fake-engine` builds
# build/libfake_engine.so from the same TU.

$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
$src      = Join-Path $PSScriptRoot 'fake_engine.cpp'
$outDir   = Join-Path $repoRoot 'build'
$dll      = Join-Path $outDir 'fake_engine.dll'
$obj      = Join-Path $outDir 'fake_engine.obj'

if (-not (Test-Path $src)) { throw "fake engine source not found: $src" }
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir | Out-Null }

# ---- the compiler: clang-cl first (it finds the MSVC toolchain by itself),
# ---- cl as the fallback. Neither present is a named failure, not a silent one.
$compiler = $null
$clangCl = Get-Command clang-cl -ErrorAction SilentlyContinue
$cl      = Get-Command cl -ErrorAction SilentlyContinue
if ($clangCl) { $compiler = 'clang-cl' }
elseif ($cl)  { $compiler = 'cl' }
if (-not $compiler) {
  Write-Error 'no C++ compiler found: install clang-cl or the MSVC build tools, or put them on PATH'
  exit 1
}

Write-Host "building the recording fake with $compiler"
# /std:c++latest, not /std:c++23: clang-cl does not know /std:c++23 (it warns
# "argument unused" and falls back to C++14, where std::filesystem does not
# exist - measured), and MSVC cl knows /std:c++latest, not /std:c++23. The
# fake needs C++17 library features; latest carries them on both doors.
if ($compiler -eq 'clang-cl') {
  & clang-cl /std:c++latest /O2 /LD /I (Join-Path $repoRoot 'src') $src /Fe:$dll /Fo:$obj
} else {
  & cl /std:c++latest /O2 /LD /I (Join-Path $repoRoot 'src') $src /Fe:$dll /Fo:$obj
}
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $dll)) {
  Write-Error "the fake did not build (compiler exit $LASTEXITCODE)"
  exit 1
}

# ---- dumpbin: located via vswhere when it is not already on PATH.
$dumpbin = Get-Command dumpbin -ErrorAction SilentlyContinue
if (-not $dumpbin) {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path $vswhere) {
    $installs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    foreach ($inst in $installs) {
      $cand = Get-ChildItem -Path (Join-Path $inst 'VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe') -ErrorAction SilentlyContinue |
              Select-Object -First 1
      if ($cand) { $dumpbin = $cand; break }
    }
  }
}
if (-not $dumpbin) {
  Write-Error 'dumpbin not found: install the MSVC build tools component that carries it'
  exit 1
}
$dumpbinPath = if ($dumpbin -is [System.IO.FileInfo]) { $dumpbin.FullName } else { $dumpbin.Source }

Write-Host "proving the exports with $dumpbinPath"
$exports = & $dumpbinPath /exports $dll
$names = @($exports | ForEach-Object { [regex]::Matches($_, '\biea_[A-Za-z0-9_]+\b') } |
           ForEach-Object { $_.Value } | Sort-Object -Unique)

$expected = @(
  'iea_abi', 'iea_can_open', 'iea_device_count', 'iea_device_at',
  'iea_quant_count', 'iea_quant_at', 'iea_load', 'iea_unload',
  'iea_loaded_info', 'iea_generate', 'iea_cancel', 'iea_last_error'
)

$missing = @($expected | Where-Object { $names -notcontains $_ })
$extra   = @($names | Where-Object { $expected -notcontains $_ })

if ($missing.Count -gt 0) {
  Write-Error ("export proof FAILED: missing exports: " + ($missing -join ', '))
  exit 1
}
if ($extra.Count -gt 0) {
  Write-Error ("export proof FAILED: unexpected iea_* exports: " + ($extra -join ', '))
  exit 1
}
if ($names.Count -ne 12) {
  Write-Error ("export proof FAILED: expected 12 iea_* exports, found " + $names.Count)
  exit 1
}

Write-Host ("export proof OK: all 12 iea_* exports present, no strays -> " + $dll)
exit 0