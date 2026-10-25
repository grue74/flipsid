# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Build flipSID and (re)launch it in one go, from Windows PowerShell 5.1 or PowerShell 7
# (scripts/run.sh does the same from Git Bash / MSYS2, macOS and Linux).
#
#   scripts\run.ps1                            build the Debug preset and launch
#   scripts\run.ps1 '--' --subtune 2 a.sid     everything after '--' goes to the app
#   scripts\run.ps1 -Run                       relaunch the existing build, no build
#   scripts\run.ps1 -Release                   the release preset instead (-Debug: debug)
#   $env:BUILD_TYPE = 'Release'; scripts\run.ps1   the same as -Release
#
# Quote the '--': PowerShell swallows a bare -- before the script sees it. --run works
# as well as -Run. If the execution policy blocks scripts, run it as
#   powershell -ExecutionPolicy Bypass -File scripts\run.ps1
#
# What it does:
#   1. Checks what can fail cheaply first (the lib\ clones, the Visual Studio
#      environment, cmake, ninja), so a missing tool doesn't close a running flipSID for
#      nothing.
#   2. Closes the running flipsid.exe (WM_CLOSE, so it saves its window layout; killed
#      after 3 s). Before the build: a running exe locks its file and the link would fail.
#   3. Configures build\windows-<config> unless it's already generated. It looks for
#      build.ninja, not CMakeCache.txt: a failed first configure leaves the cache behind,
#      and skipping configure then would fail every later build. Then builds the flipsid
#      target.
#   4. Launches the exe from the current directory (so relative paths in the app
#      arguments work) and prints the log file's path. flipsid.exe is a GUI app with no
#      console: its log, %APPDATA%\flipSID\logs\flipsid.log, is where its output goes.
#      Follow it with scripts\watch-logs.ps1.
#
# $env:BUILD_TYPE is Debug (default) or Release: the windows-debug or windows-release
# preset (MSVC + Ninja).
#
# MSVC with Ninja needs a Visual Studio developer environment. From a developer prompt
# (cl.exe on PATH) the script uses it as is. Otherwise it finds Visual Studio with
# vswhere, runs vcvars64.bat and imports the resulting environment into this session,
# so cmake and ninja then run as they would in a developer prompt. That needs the
# "Desktop development with C++" workload; its "C++ CMake tools for Windows" component
# brings cmake and ninja if they aren't installed separately.
#
# Exit codes: 0 launched, 1 a check, the build or the launch failed, 2 bad usage.

$ErrorActionPreference = 'Stop'

function Show-Usage {
    # This header, without the comment markers.
    foreach ($line in Get-Content -LiteralPath $PSCommandPath) {
        if ($line -notmatch '^#') { break }
        $line -replace '^# ?', ''
    }
}

function Fail([string[]] $Lines) {
    [Console]::Error.WriteLine("run.ps1: $($Lines[0])")
    foreach ($line in ($Lines | Select-Object -Skip 1)) {
        [Console]::Error.WriteLine("        $line")
    }
    exit 1
}

# Hand-parsed rather than param([switch]$Run), so --run and --help work as in run.sh and
# an unknown option exits 2.
$RunOnly = $false
$AppArgs = @()
$BuildType = if ($env:BUILD_TYPE) { $env:BUILD_TYPE } else { 'Debug' }
for ($i = 0; $i -lt $args.Count; $i++) {
    $arg = [string]$args[$i]
    if ($arg -eq '--') {
        $AppArgs = @($args | Select-Object -Skip ($i + 1) | ForEach-Object { [string]$_ })
        break
    } elseif ($arg -eq '-Run' -or $arg -eq '--run') {
        $RunOnly = $true
    } elseif ($arg -eq '-Release' -or $arg -eq '--release') {
        $BuildType = 'Release'
    } elseif ($arg -eq '-Debug' -or $arg -eq '--debug') {
        $BuildType = 'Debug'
    } elseif ($arg -eq '-h' -or $arg -eq '--help' -or $arg -eq '-Help') {
        Show-Usage
        exit 0
    } elseif ($arg.StartsWith('-')) {
        [Console]::Error.WriteLine("run.ps1: unknown option '$arg' (see --help)")
        exit 2
    } else {
        [Console]::Error.WriteLine("run.ps1: unexpected '$arg'; app arguments go after a quoted '--' (PowerShell drops a bare --)")
        exit 2
    }
}

switch ($BuildType) {
    'Debug' { $Preset = 'windows-debug' }
    'Release' { $Preset = 'windows-release' }
    default {
        [Console]::Error.WriteLine("run.ps1: BUILD_TYPE must be Debug or Release, got '$BuildType'")
        exit 2
    }
}

$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build\$Preset"
$Exe = Join-Path $BuildDir 'apps\flipsid\flipsid.exe'
# SDL_GetPrefPath("", "flipSID") + logs\
$Log = Join-Path $env:APPDATA 'flipSID\logs\flipsid.log'

# A blank line before every ">>>" step but the first.
$script:stepped = $false
function Step([string] $Message) {
    if ($script:stepped) { Write-Host '' }
    Write-Host ">>> $Message"
    $script:stepped = $true
}

# Runs vcvars64.bat and copies the environment it sets up into this session. Through a
# temporary batch file, so the quoting of a path with spaces is cmd.exe's own.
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
if ($RunOnly) {
    if (-not (Test-Path -LiteralPath $Exe)) {
        Fail @("$Exe not found; -Run needs an existing build.",
               'Run without -Run once to configure and build.')
    }
    Step "-Run: relaunching the existing $Preset build"
} else {
    & (Join-Path $Root 'lib\fetch_externals.cmd') --check | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Fail @('external libraries are missing; run lib\fetch_externals.cmd first.')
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
}

# ---------------------------------------------------------------------------------------
# Close, build, launch
# ---------------------------------------------------------------------------------------
$running = @(Get-Process -Name flipsid -ErrorAction SilentlyContinue)
if ($running) {
    Step "closing the running flipsid.exe (pid $($running.Id -join ', '))"
    foreach ($p in $running) {
        [void]$p.CloseMainWindow() # WM_CLOSE: a clean quit
        if (-not $p.WaitForExit(3000)) {
            Write-Host '    still running after 3 s; killing it'
            Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
            [void]$p.WaitForExit(2000)
        }
    }
}

if (-not $RunOnly) {
    Push-Location -LiteralPath $Root
    try {
        if (-not (Test-Path -LiteralPath (Join-Path $BuildDir 'build.ninja'))) {
            Step "configuring build\$Preset"
            & cmake --preset $Preset
            if ($LASTEXITCODE -ne 0) { Fail @('configure failed.') }
        }
        Step "building flipsid ($Preset)"
        & cmake --build --preset $Preset --target flipsid
        if ($LASTEXITCODE -ne 0) { Fail @('build failed.') }
    } finally {
        Pop-Location
    }
    if (-not (Test-Path -LiteralPath $Exe)) {
        Fail @("the build finished, but $Exe isn't there.")
    }
}

# Start-Process joins -ArgumentList with spaces and quotes nothing, so quote here, the way
# the C runtime (and SDL's WinMain) splits a command line.
function ConvertTo-CommandLineArgument([string] $Arg) {
    if ($Arg -ne '' -and $Arg -notmatch '[\s"]') { return $Arg }
    $escaped = [regex]::Replace($Arg, '(\\*)"', { param($m) $m.Groups[1].Value * 2 + '\"' })
    $escaped = [regex]::Replace($escaped, '(\\+)$', { param($m) $m.Groups[1].Value * 2 })
    return '"' + $escaped + '"'
}

$workDir = (Get-Location -PSProvider FileSystem).ProviderPath
Step "launching $Exe $($AppArgs -join ' ')"
if ($AppArgs.Count -gt 0) {
    $argLine = ($AppArgs | ForEach-Object { ConvertTo-CommandLineArgument $_ }) -join ' '
    $process = Start-Process -FilePath $Exe -ArgumentList $argLine -WorkingDirectory $workDir -PassThru
} else {
    $process = Start-Process -FilePath $Exe -WorkingDirectory $workDir -PassThru
}
# Holding the handle keeps ExitCode readable after the process is gone.
$null = $process.Handle

# A crash at startup would otherwise go unnoticed: the exe has no console.
Start-Sleep -Seconds 1
if ($process.HasExited) {
    [Console]::Error.WriteLine("run.ps1: flipsid.exe exited right away (exit code $($process.ExitCode)); the end of its log:")
    if (Test-Path -LiteralPath $Log) {
        Get-Content -LiteralPath $Log -Tail 15 | ForEach-Object { [Console]::Error.WriteLine($_) }
    }
    exit 1
}
Write-Host "    log: $Log"
Write-Host '    follow it with scripts\watch-logs.ps1'
