@echo off
REM SPDX-License-Identifier: GPL-2.0-or-later
REM SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
REM
REM Fetch or verify flipSID's external dependencies under lib/.
REM   fetch_externals.cmd            clone missing repos and move existing ones to their pinned ref
REM   fetch_externals.cmd --ssh      the same over SSH (git@gitlab.com:...) instead of HTTPS. HTTPS
REM                                  is the default so anyone can fetch without a gitlab account or
REM                                  key; --ssh is for maintainers. It also converts the checkouts
REM                                  that already exist. Can be set as EXT_SSH=1 too.
REM   fetch_externals.cmd --https    the reverse: puts every existing gitlab checkout back on HTTPS.
REM                                  A bare run leaves the remotes of existing checkouts alone.
REM   fetch_externals.cmd --check    quick check that every expected clone exists (no network)
REM   fetch_externals.cmd -h         show this help
REM
REM Keep the :fetch clone list and the :check list in sync with fetch_externals.sh.
setlocal enabledelayedexpansion
cd /d "%~dp0"
REM lib\ sits inside the flipSID repo. Without a ceiling, "git -C DIR" on a directory
REM that isn't a clone would find and change flipSID's own repo instead.
set "GIT_CEILING_DIRECTORIES=%CD%"

REM Our gitlab repos' base: HTTPS by default so a fresh clone works for anyone; --ssh swaps
REM in the SSH form maintainers push with.
set "GLURL=https://gitlab.com/"
IF "%EXT_SSH%"=="1" set "GLURL=git@gitlab.com:"

:dispatch
IF "%~1"=="--ssh"   goto :parse_ssh
IF "%~1"=="--https" goto :parse_https
IF "%~1"=="-h"      goto :help
IF "%~1"=="--help"  goto :help
IF "%~1"=="--check" goto :check
IF NOT "%~1"=="" (
	echo fetch_externals.cmd: unknown option "%~1" ^(try --check or --help^) 1>&2
	exit /b 2
)

echo flipSID: fetching externals...
call :normalize_remotes
set failed=0
call :clone SDL3          !GLURL!dahliazone/pc/extlib/SDL3.git                 release-3.4.16
call :clone ocornut-imgui !GLURL!dahliazone/pc/extlib/ocornut-imgui-mirror.git v1.92.9b-docking
REM ImPlot's v1.0 predates its fix for ImGui 1.92.7, so pin the commit (master, 2026-09-18).
call :clone implot        !GLURL!dahliazone/pc/extlib/epezent-implot.git       09e2ba71766e25d88053a2173936c9d1043bae42
call :clone miniaudio     !GLURL!dahliazone/pc/extlib/mackron-miniaudio.git    0.11.25
call :clone yyjson        !GLURL!dahliazone/pc/extlib/ibireme-yyjson.git       0.13.0
call :clone libebur128    !GLURL!dahliazone/pc/extlib/jiixyj-libebur128.git    v1.2.6
call :clone libsidplayfp  !GLURL!dahliazone/pc/extlib/libsidplayfp.git         v3.1.1
call :clone libresidfp    !GLURL!dahliazone/pc/extlib/libresidfp.git           v1.2.2
call :clone resid         !GLURL!dahliazone/pc/extlib/vice-redit.git           3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4
REM Lankila's original resid-fp: a second clone of the libsidplayfp mirror, at an old tag.
call :clone residfp-2011  !GLURL!dahliazone/pc/extlib/libsidplayfp.git         0.1.1
REM reSIDfp-grue: VICE's libresidfp with Grue's chip work, split out of the VICE fork.
call :clone residfp-grue  !GLURL!dahliazone/pc/extlib/residfp-grue.git         884d694d935def9f75b52d3132798c11716b73d3
REM USB access for the HardSID 4U (DESIGN 7.3).
call :clone libusb        !GLURL!dahliazone/pc/extlib/libusb.git               v1.0.30
call :clone doctest       !GLURL!dahliazone/pc/extlib/doctest.git              v2.5.2
call :clone trompeloeil   !GLURL!dahliazone/pc/extlib/trompeloeil.git          v49
REM Unpacking HVSC's 7z releases (DESIGN 8.1).
call :clone libarchive    !GLURL!dahliazone/pc/extlib/libarchive.git           v3.8.9
call :clone xz            !GLURL!dahliazone/pc/extlib/tukaani-project-xz.git   v5.8.4
REM Font rasterizing with hinting, through ImGui's misc/freetype loader (DESIGN 5.5).
call :clone freetype      !GLURL!dahliazone/pc/extlib/freetype.git             VER-2-15-0

IF !failed! GTR 0 (
	echo flipSID: !failed! fetch^(es^) FAILED 1>&2
	exit /b 1
)
echo flipSID: all done
exit /b 0

:parse_ssh
set "EXT_SSH=1"
set "EXT_SCHEME=ssh"
set "GLURL=git@gitlab.com:"
echo flipSID: using SSH remotes ^(git@gitlab.com:^) for externals
shift
goto :dispatch

:parse_https
set "EXT_SSH=0"
set "EXT_SCHEME=https"
set "GLURL=https://gitlab.com/"
shift
goto :dispatch

:normalize_remotes
REM Keep every checkout's origin on the scheme this run asked for, as the .sh does. Only an
REM explicit --ssh/--https converts: a bare run mustn't take a maintainer's SSH remotes away.
REM Only gitlab.com remotes are rewritten.
IF NOT DEFINED EXT_SCHEME exit /b 0
for /d %%P in (*) do (
	IF EXIST "%%P\.git" (
		set "rurl="
		for /f "delims=" %%u in ('git -C "%%P" remote get-url origin 2^>NUL') do set "rurl=%%u"
		IF DEFINED rurl (
			IF "%EXT_SCHEME%"=="ssh" (
				set "rwant=!rurl:https://gitlab.com/=git@gitlab.com:!"
			) ELSE (
				set "rwant=!rurl:git@gitlab.com:=https://gitlab.com/!"
			)
			IF NOT "!rwant!"=="!rurl!" (
				git -C "%%P" remote set-url origin "!rwant!"
				echo   %%P: origin -^> !rwant!
			)
		)
	)
)
exit /b 0

:clone
REM %1 = dir, %2 = url, %3 = pinned ref (tag or commit)
IF EXIST "%~1\.git" goto :clone_update
REM A directory without .git: rmdir only removes it when empty (left by an interrupted
REM clone). Anything else in it isn't ours to delete.
IF EXIST "%~1\" (
	rmdir "%~1" 2>nul || (
		echo lib/%~1 exists but isn't a git clone; move it away and run again 1>&2
		set /a failed+=1
		exit /b 0
	)
)
echo --- cloning %~1 @ %~3 ---
REM LF whatever the user's git config: lib\cmake's patches and hashes match LF text.
git clone --quiet -c core.autocrlf=false "%~2" "%~1" || ( set /a failed+=1 & exit /b 0 )
goto :clone_checkout

:clone_update
echo --- updating %~1 -^> %~3 ---
REM Follow a repointed URL, whatever its scheme; the same repository over the other scheme is
REM :normalize_remotes' to change.
set "curl="
for /f "delims=" %%u in ('git -C "%~1" remote get-url origin 2^>NUL') do set "curl=%%u"
set "curlh=!curl:git@gitlab.com:=https://gitlab.com/!"
set "wanth=%~2"
set "wanth=!wanth:git@gitlab.com:=https://gitlab.com/!"
IF NOT "!curlh!"=="!wanth!" git -C "%~1" remote set-url origin "%~2"
git -C "%~1" fetch --quiet --tags origin || set /a failed+=1

:clone_checkout
git -C "%~1" -c advice.detachedHead=false checkout --quiet "%~3" || set /a failed+=1
exit /b 0

:check
set missing=0
for %%D in (SDL3 ocornut-imgui implot miniaudio yyjson libebur128 libsidplayfp libresidfp resid residfp-2011 residfp-grue libusb doctest trompeloeil libarchive xz freetype) do (
	IF NOT EXIST "%%D\.git" (
		echo missing: lib/%%D 1>&2
		set /a missing+=1
	)
)
IF !missing! GTR 0 (
	echo !missing! external^(s^) missing; run lib\fetch_externals.cmd 1>&2
	exit /b 1
)
echo All externals present.
exit /b 0

:help
echo Fetch or verify flipSID's external dependencies under lib/.
echo   fetch_externals.cmd            clone missing repos and move existing ones to their pinned ref
echo   fetch_externals.cmd --ssh      the same over SSH (git@gitlab.com:...) instead of HTTPS; also
echo                                  converts the existing checkouts. EXT_SSH=1 does the same.
echo   fetch_externals.cmd --https    put every existing gitlab checkout back on HTTPS
echo   fetch_externals.cmd --check    quick check that every expected clone exists (no network)
echo   fetch_externals.cmd -h         show this help
exit /b 0
