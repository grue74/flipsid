# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Build, test and package a flipSID release on Windows, from Windows PowerShell 5.1 or
# PowerShell 7 (scripts/release.sh does the same from Git Bash / MSYS2, macOS and Linux).
#
#   scripts\release.ps1                  build windows-release, test it, package it
#   scripts\release.ps1 --clean          from an empty build\windows-release
#   scripts\release.ps1 --skip-tests     package without running the tests
#   scripts\release.ps1 --allow-dirty    package uncommitted changes (a test package)
#
# If the execution policy blocks scripts, run it as
#   powershell -ExecutionPolicy Bypass -File scripts\release.ps1
#
# What it does:
#   1. Checks what can fail cheaply first: the lib\ clones, git, a tree without
#      uncommitted changes to tracked files (the package carries this commit's source),
#      the Visual Studio environment, cmake and ninja.
#   2. Configures and builds the windows-release preset (MSVC, /MT: the exe needs no
#      runtime DLLs), then runs its tests (ctest, about 5 minutes).
#   3. Packages it with cmake\package_release.cmake into build\dist\:
#      flipSID-<version>[-g<commit>]-windows-x64.zip and its .sha256. The zip holds the
#      app, roms\, themes\, README.txt, COPYING.txt and licenses\. Beside it, each with a
#      .sha256: -symbols.zip, the same package with flipsid.pdb beside the exe (keep it
#      with the release to read crash reports, don't hand it out), and
#      flipSID-<version>[-g<commit>]-source.zip, the repo with every lib\ clone, which
#      builds as it is.
#      A build of the tag v<version> is named by the version alone.
#
# The Visual Studio environment is set up as scripts\run.ps1 does: from a developer prompt
# (cl.exe on PATH) as it is, otherwise through vswhere and vcvars64.bat.
#
# Exit codes: 0 packaged, 1 a check, the build, a test or the packaging failed, 2 bad
# usage.

$ErrorActionPreference = 'Stop'

function Show-Usage {
    # This header, without the comment markers.
    foreach ($line in Get-Content -LiteralPath $PSCommandPath) {
        if ($line -notmatch '^#') { break }
        $line -replace '^# ?', ''
    }
}

function Fail([string[]] $Lines) {
    [Console]::Error.WriteLine("release.ps1: $($Lines[0])")
    foreach ($line in ($Lines | Select-Object -Skip 1)) {
        [Console]::Error.WriteLine("            $line")
    }
    exit 1
}

# Hand-parsed, as in run.ps1, so the options are spelled as in release.sh and an unknown
# one exits 2.
$Clean = $false
$SkipTests = $false
$AllowDirty = $false
foreach ($arg in $args) {
    switch -CaseSensitive ([string]$arg) {
        { $_ -in '--clean', '-Clean' } { $Clean = $true; continue }
        { $_ -in '--skip-tests', '-SkipTests' } { $SkipTests = $true; continue }
        { $_ -in '--allow-dirty', '-AllowDirty' } { $AllowDirty = $true; continue }
        { $_ -in '-h', '--help', '-Help' } { Show-Usage; exit 0 }
        default {
            [Console]::Error.WriteLine("release.ps1: unknown option '$arg' (see --help)")
            exit 2
        }
    }
}

$Root = Split-Path -Parent $PSScriptRoot
$Preset = 'windows-release'
$Platform = 'windows-x64'
$BuildDir = Join-Path $Root "build\$Preset"

# The time since the start tells how long each step took; a blank line before each.
$Clock = [System.Diagnostics.Stopwatch]::StartNew()
function Step([string] $Message) {
    Write-Host ''
    Write-Host ">>> $Message (at $([int]$Clock.Elapsed.TotalSeconds) s)"
}

# Runs a native command; a non-zero exit fails the release with $What. 'Continue' in
# here because Windows PowerShell 5.1 turns a native command's stderr (cmake and git
# progress) into error records, which 'Stop' would make fatal.
function Invoke-Native([string] $What, [string] $FilePath, [string[]] $ArgumentList) {
    $ErrorActionPreference = 'Continue'
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) { Fail @("$What failed (exit code $LASTEXITCODE).") }
}

# Runs vcvars64.bat and copies the environment it sets up into this session. Through a
# temporary batch file, so the quoting of a path with spaces is cmd.exe's own. As in
# run.ps1.
function Import-MsvcEnvironment {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        Fail @("cl.exe isn't on PATH and Visual Studio's vswhere.exe wasn't found.",
               'Install Visual Studio 2019 16.10+ or 2022 with "Desktop development with C++",',
               'or run this from a "x64 Native Tools Command Prompt".')
    }
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        Select-Object -First 1
    if (-not $vs) {
        Fail @('no Visual Studio with the C++ x64 tools found (vswhere).',
               'Add the "Desktop development with C++" workload in the Visual Studio Installer.')
    }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { Fail @("$vcvars not found.") }

    Step "importing the MSVC environment ($vcvars)"
    $bat = Join-Path ([IO.Path]::GetTempPath()) "flipsid-vcvars-$PID.cmd"
    Set-Content -LiteralPath $bat -Encoding ASCII -Value "@call `"$vcvars`" >nul 2>&1 || exit /b 1`r`n@set"
    try {
        $lines = & $bat
        if ($LASTEXITCODE -ne 0) { Fail @('vcvars64.bat failed.') }
    } finally {
        Remove-Item -LiteralPath $bat -ErrorAction SilentlyContinue
    }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') {
            Set-Item -LiteralPath "Env:$($Matches[1])" -Value $Matches[2]
        }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        Fail @("vcvars64.bat ran, but cl.exe still isn't on PATH.")
    }
}

# ---------------------------------------------------------------------------------------
# Pre-flight
# ---------------------------------------------------------------------------------------
Step 'checking the tools and the tree'
& (Join-Path $Root 'lib\fetch_externals.cmd') --check | Out-Null
if ($LASTEXITCODE -ne 0) {
    Fail @('external libraries are missing; run lib\fetch_externals.cmd first.')
}
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Fail @('git not found: the package carries the source as git archive makes it.')
}
if (-not $AllowDirty) {
    $changes = & git -C $Root status --porcelain --untracked-files=no
    if ($changes) {
        Fail (@('tracked files have uncommitted changes, so the source in the package',
                "wouldn't be this build's. Commit them, or pass --allow-dirty for a test package.") + $changes)
    }
}
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    Import-MsvcEnvironment
}
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    Fail @('cmake not found (3.25 or newer is needed).')
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    Fail @('ninja not found (the presets use the Ninja generator).')
}

# ---------------------------------------------------------------------------------------
# Build, test, package
# ---------------------------------------------------------------------------------------
Push-Location -LiteralPath $Root
try {
    if ($Clean -and (Test-Path -LiteralPath $BuildDir)) {
        Step "removing build\$Preset"
        Remove-Item -LiteralPath $BuildDir -Recurse -Force
    }
    Step "configuring ($Preset)"
    Invoke-Native 'configure' cmake @('--preset', $Preset)
    Step "building ($Preset)"
    Invoke-Native 'the build' cmake @('--build', '--preset', $Preset)
    if ($SkipTests) {
        Step 'tests skipped (--skip-tests)'
    } else {
        # Without HVSC, flipsid_hvsc_tests reports Skipped, which doesn't fail the run.
        Step "testing ($Preset)"
        Invoke-Native 'the tests' ctest @('--preset', $Preset)
    }
    Step 'packaging'
    $package = @("-DBUILD_DIR=build/$Preset", "-DPLATFORM=$Platform")
    if ($AllowDirty) { $package += '-DALLOW_DIRTY=ON' }
    Invoke-Native 'packaging' cmake ($package + @('-P', 'cmake/package_release.cmake'))
} finally {
    Pop-Location
}
Step 'done'
