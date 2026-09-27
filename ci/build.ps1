# The CI build on Windows: sets up the MSVC developer environment, fetches the externals,
# configures, builds and tests one CMake preset, then copies what we ship into dist\ for
# the job's artifacts. ci/build.sh does the same on Linux and macOS.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File ci\build.ps1 [-Preset windows-release]
#
# Writes dist\ (flipsid.exe, flipsid-render.exe when the build has one, COPYING) and
# ctest-junit.xml (the test report GitLab shows in merge requests), both at the top of the
# checkout.
#
# Written for Windows PowerShell 5.1, which every Windows has; the runner's own shell may
# be PowerShell 7. Run it as its own process (-File) so a failure is its exit code.
#
# MSVC with Ninja needs a Visual Studio developer environment. Import-MsvcEnvironment is
# scripts/run.ps1's, copied rather than shared so the CI doesn't break when the run script
# changes: vswhere finds Visual Studio (the runner image has the 2022 Build Tools with the
# C++ workload), vcvars64.bat sets up the environment in cmd.exe, and its variables are
# copied into this process. vcvars also puts Visual Studio's cmake and ninja on PATH.
#
# The fetch script uses git@gitlab.com: URLs, and CI has no SSH key. Our mirrors are
# public, so in CI ($env:CI set) git is told to use HTTPS for them instead.

param(
    [string] $Preset = 'windows-release'
)

$ErrorActionPreference = 'Stop'

$Root = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $Root "build\$Preset"
$Dist = Join-Path $Root 'dist'

# The time since the start tells how long each step took.
$Clock = [System.Diagnostics.Stopwatch]::StartNew()
function Step([string] $Message) {
    Write-Host ''
    Write-Host ">>> $Message (at $([int]$Clock.Elapsed.TotalSeconds) s)"
}

# Runs a native command and throws when it exits non-zero. 'Continue' in here because
# Windows PowerShell 5.1 can turn a native command's stderr (git and cmake progress) into
# error records, which 'Stop' would make fatal.
function Invoke-Native {
    param(
        [Parameter(Mandatory = $true)] [string] $FilePath,
        [string[]] $ArgumentList = @()
    )
    $null = Get-Command $FilePath -ErrorAction Stop
    $ErrorActionPreference = 'Continue'
    & $FilePath @ArgumentList
    if ($LASTEXITCODE -ne 0) {
        throw "$FilePath $($ArgumentList -join ' ') failed (exit code $LASTEXITCODE)."
    }
}

# Runs vcvars64.bat and copies the environment it sets up into this process. Through a
# temporary batch file, so the quoting of a path with spaces is cmd.exe's own. Unlike
# run.ps1 it shows vcvars' own output, and it judges success by cl.exe being on PATH
# afterwards rather than by vcvars' exit code.
function Import-MsvcEnvironment {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw "cl.exe isn't on PATH and Visual Studio's vswhere.exe wasn't found."
    }
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        Select-Object -First 1
    if (-not $vs) {
        throw 'No Visual Studio with the C++ x64 tools found (vswhere).'
    }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { throw "$vcvars not found." }

    Step "importing the MSVC environment ($vcvars)"
    $marker = '--- flipsid: environment ---'
    $bat = Join-Path ([IO.Path]::GetTempPath()) "flipsid-vcvars-$PID.cmd"
    Set-Content -LiteralPath $bat -Encoding ASCII -Value "@call `"$vcvars`"`r`n@echo $marker`r`n@set"
    $ErrorActionPreference = 'Continue'
    try {
        $lines = @(& $bat)
    } finally {
        Remove-Item -LiteralPath $bat -ErrorAction SilentlyContinue
    }
    $inEnvironment = $false
    foreach ($line in $lines) {
        if ($inEnvironment) {
            if ($line -match '^([^=]+)=(.*)$') {
                Set-Item -LiteralPath "Env:$($Matches[1])" -Value $Matches[2]
            }
        } elseif ($line -eq $marker) {
            $inEnvironment = $true
        } else {
            Write-Host $line
        }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        throw "vcvars64.bat ran, but cl.exe still isn't on PATH."
    }
}

# --- Tools ----------------------------------------------------------------------------

if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    Import-MsvcEnvironment
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    # Only without Visual Studio's "C++ CMake tools" component. The runner has Chocolatey
    # and runs jobs as an administrator.
    Step 'installing ninja (Chocolatey)'
    Invoke-Native choco @('install', 'ninja', '-y', '--no-progress')
}
if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw 'cmake not found (3.25 or newer is needed).'
}

Step 'tools'
Write-Host "cl.exe: $((Get-Command cl.exe).Source) (MSVC $env:VCToolsVersion)"
Invoke-Native cmake @('--version')
Write-Host "ninja: $((Get-Command ninja).Source)"
Invoke-Native ninja @('--version')
Invoke-Native git @('--version')

# --- Externals ------------------------------------------------------------------------

if ($env:CI) {
    Invoke-Native git @('config', '--global', 'url.https://gitlab.com/.insteadOf', 'git@gitlab.com:')
    # SDL's and ImGui's deepest paths plus the runner's build directory get close to
    # Windows' 260-character limit.
    Invoke-Native git @('config', '--global', 'core.longpaths', 'true')
    # A mirror that stops being public should fail the fetch, not wait for a password: Git
    # for Windows' Credential Manager would otherwise try to ask for one.
    $env:GIT_TERMINAL_PROMPT = '0'
    $env:GCM_INTERACTIVE = 'never'
}

# Clones restored from the CI cache are moved to their pins here too, and configure checks
# the pins again (flipsid_check_external_pins).
Step 'fetching externals'
Invoke-Native (Join-Path $Root 'lib\fetch_externals.cmd')

# --- Configure, build, test -----------------------------------------------------------

Push-Location -LiteralPath $Root
try {
    Step "configuring ($Preset)"
    Invoke-Native cmake @('--preset', $Preset)

    Step "building ($Preset)"
    Invoke-Native cmake @('--build', '--preset', $Preset)

    # Without HVSC, flipsid_hvsc_tests reports Skipped, which doesn't fail the run.
    Step "testing ($Preset)"
    Invoke-Native ctest @('--preset', $Preset, '--output-junit', (Join-Path $Root 'ctest-junit.xml'))
} finally {
    Pop-Location
}

# --- Artifacts ------------------------------------------------------------------------

Step 'collecting dist\'
if (Test-Path -LiteralPath $Dist) { Remove-Item -LiteralPath $Dist -Recurse -Force }
$null = New-Item -ItemType Directory -Path $Dist
Copy-Item -LiteralPath (Join-Path $Root 'COPYING') -Destination $Dist
$exe = Join-Path $BuildDir 'apps\flipsid\flipsid.exe'
Copy-Item -LiteralPath $exe -Destination $Dist
# The DLLs it needs, e.g. whether it depends on the Visual C++ runtime (VCRUNTIME140.dll).
if (Get-Command dumpbin -ErrorAction SilentlyContinue) {
    Invoke-Native dumpbin @('/nologo', '/dependents', $exe)
}

# Not every revision has flipsid-render, and where CMake puts it isn't settled; take it
# from wherever the build wrote it.
$render = Get-ChildItem -LiteralPath $BuildDir -Recurse -File -Filter 'flipsid-render.exe' |
    Where-Object { $_.FullName -notmatch '[\\/]CMakeFiles[\\/]' } |
    Select-Object -First 1
if ($render) {
    Copy-Item -LiteralPath $render.FullName -Destination $Dist
}

# The exe has to start at all; --version exits before any window or audio device. It's a
# GUI-subsystem exe, so read its stdout through a pipe and wait for it explicitly. With a
# time limit: a GUI exe that hangs (say, on an error message box nobody can close) would
# otherwise hold the job until its own timeout. The read runs in the background so the
# limit applies even while stdout stays open.
$versionSeconds = 30
$startInfo = New-Object System.Diagnostics.ProcessStartInfo
$startInfo.FileName = Join-Path $Dist 'flipsid.exe'
$startInfo.Arguments = '--version'
$startInfo.UseShellExecute = $false
$startInfo.RedirectStandardOutput = $true
$process = [System.Diagnostics.Process]::Start($startInfo)
$versionRead = $process.StandardOutput.ReadToEndAsync()
if (-not $process.WaitForExit($versionSeconds * 1000)) {
    $process.Kill()
    throw "flipsid.exe --version didn't exit within $versionSeconds s."
}
$versionText = $versionRead.GetAwaiter().GetResult()
Write-Host $versionText.Trim()
if ($process.ExitCode -ne 0 -or $versionText -notmatch '^flipSID ') {
    throw "flipsid.exe --version failed (exit code $($process.ExitCode))."
}

# The size budget is 5 MB per platform (DESIGN 2.5); report it, don't enforce it yet.
Write-Host 'dist\:'
Get-ChildItem -LiteralPath $Dist -Recurse -File | Sort-Object FullName | ForEach-Object {
    Write-Host ('  {0,10} bytes  {1}' -f $_.Length, $_.FullName.Substring($Dist.Length + 1))
}
