# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#
# Follow flipSID's log live, from Windows PowerShell 5.1 or PowerShell 7
# (scripts/watch-logs.sh does the same from Git Bash / MSYS2, macOS and Linux).
#
#   scripts\watch-logs.ps1              everything, from the latest launch on
#   scripts\watch-logs.ps1 'open ('     only lines containing "open (" (plus launch markers)
#
# flipsid.exe has no console; it writes its log to %APPDATA%\flipSID\logs\flipsid.log
# however it's started. Output starts at the most recent "==== flipsid launched ..."
# marker rather than the top of a file that may hold several sessions, and keeps
# following across relaunches. Markers always show, filter or not, so each relaunch is
# visible.
#
# The filter is a case-sensitive substring, not a regex, so [ ] ( ) need no escaping.
# Quote it so PowerShell passes it intact.
#
# A hand-rolled follow loop rather than Get-Content -Wait: that one splits a line the app
# is still writing into separate items (so a filter sees only half of it), keeps the file
# open, and doesn't notice the file being replaced. This loop reopens the file on every
# poll (sharing read, write and delete with the app), so the app can rotate the log at
# launch (past 1 MB) or the file can be deleted, and a shrunk or replaced file is read
# again from the start.

$ErrorActionPreference = 'Stop'

if ($args.Count -gt 0 -and ($args[0] -eq '-h' -or $args[0] -eq '--help' -or $args[0] -eq '-Help')) {
    foreach ($line in Get-Content -LiteralPath $PSCommandPath) {
        if ($line -notmatch '^#') { break }
        $line -replace '^# ?', ''
    }
    exit 0
}
if ($args.Count -gt 1) {
    [Console]::Error.WriteLine('watch-logs.ps1: one filter at most (quote it if it has spaces); see --help')
    exit 2
}

# SDL_GetPrefPath("", "flipSID") + logs\
$Log = Join-Path $env:APPDATA 'flipSID\logs\flipsid.log'
$Marker = '==== flipsid '

$Filter = if ($args.Count -gt 0) { [string]$args[0] } else { '' }
if (-not $Filter) {
    [Console]::Error.WriteLine("tip: pass a substring to filter, e.g. $(Split-Path -Leaf $PSCommandPath) 'open ('")
}

if (-not (Test-Path -LiteralPath $Log)) {
    [Console]::Error.WriteLine("waiting for $Log (start flipSID)")
    while (-not (Test-Path -LiteralPath $Log)) { Start-Sleep -Milliseconds 500 }
}

$offset = 0L
$decoder = [Text.Encoding]::UTF8.GetDecoder()
$bytes = New-Object byte[] 65536
$chars = New-Object char[] ([Text.Encoding]::UTF8.GetMaxCharCount($bytes.Length))
$warned = $false

# Returns the text appended since the last call ('' if none).
function Read-New {
    try {
        $stream = [IO.File]::Open($Log, 'Open', 'Read', 'ReadWrite, Delete')
    } catch {
        if (-not [IO.File]::Exists($Log)) {
            # Deleted or mid-rotation: read its successor from the top.
            $script:offset = 0L
            [void]$script:decoder.Reset()
        } elseif (-not $script:warned) {
            [Console]::Error.WriteLine("can't read $Log ($($_.Exception.InnerException.Message)); retrying")
            $script:warned = $true
        }
        return ''
    }
    $script:warned = $false
    try {
        # Shorter than what was read: rotated or cleared. (Creation times can't tell a
        # new file from the old one: NTFS gives a file created under a just-renamed name
        # the old creation time.)
        if ($stream.Length -lt $script:offset) {
            $script:offset = 0L
            [void]$script:decoder.Reset()
        }
        [void]$stream.Seek($script:offset, 'Begin')
        $text = New-Object Text.StringBuilder
        while (($n = $stream.Read($bytes, 0, $bytes.Length)) -gt 0) {
            [void]$text.Append($chars, 0, $script:decoder.GetChars($bytes, 0, $n, $chars, 0))
        }
        $script:offset = $stream.Position
        return $text.ToString()
    } finally {
        $stream.Dispose()
    }
}

function Write-Lines([string] $Text) {
    foreach ($line in $Text.Split("`n")) {
        $line = $line.TrimEnd("`r")
        if ($line.StartsWith($Marker) -or $line.Contains($Filter)) {
            Write-Output $line
        }
    }
}

# Start at the latest launch marker.
$pending = Read-New
$at = $pending.LastIndexOf("`n$Marker")
if ($at -ge 0) { $pending = $pending.Substring($at + 1) }

while ($true) {
    # Only complete lines; a partial one waits for the rest.
    $nl = $pending.LastIndexOf("`n")
    if ($nl -ge 0) {
        Write-Lines $pending.Substring(0, $nl)
        $pending = $pending.Substring($nl + 1)
    }
    $new = Read-New
    if ($new) {
        $pending += $new
    } else {
        Start-Sleep -Milliseconds 200
    }
}
