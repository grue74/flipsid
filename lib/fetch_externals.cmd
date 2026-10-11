@echo off
REM Fetch or verify flipSID's external dependencies under lib/.
REM   fetch_externals.cmd            clone missing repos and move existing ones to their pinned ref
REM   fetch_externals.cmd --check    quick check that every expected clone exists (no network)
REM   fetch_externals.cmd -h         show this help
REM
REM Keep the :fetch clone list and the :check list in sync with fetch_externals.sh.
setlocal enabledelayedexpansion
cd /d "%~dp0"
REM lib\ sits inside the flipSID repo. Without a ceiling, "git -C DIR" on a directory
REM that isn't a clone would find and change flipSID's own repo instead.
set "GIT_CEILING_DIRECTORIES=%CD%"

IF "%~1"=="-h"      goto :help
IF "%~1"=="--help"  goto :help
IF "%~1"=="--check" goto :check
IF NOT "%~1"=="" (
	echo fetch_externals.cmd: unknown option "%~1" ^(try --check or --help^) 1>&2
	exit /b 2
)

echo flipSID: fetching externals...
set failed=0
call :clone SDL3          git@gitlab.com:dahliazone/pc/extlib/SDL3.git                 release-3.4.16
call :clone ocornut-imgui git@gitlab.com:dahliazone/pc/extlib/ocornut-imgui-mirror.git v1.92.9b-docking
REM ImPlot's v1.0 predates its fix for ImGui 1.92.7, so pin the commit (master, 2026-09-18).
call :clone implot        git@gitlab.com:dahliazone/pc/extlib/epezent-implot.git       09e2ba71766e25d88053a2173936c9d1043bae42
call :clone miniaudio     git@gitlab.com:dahliazone/pc/extlib/mackron-miniaudio.git    0.11.25
call :clone yyjson        git@gitlab.com:dahliazone/pc/extlib/ibireme-yyjson.git       0.13.0
call :clone libebur128    git@gitlab.com:dahliazone/pc/extlib/jiixyj-libebur128.git    v1.2.6
call :clone libsidplayfp  git@gitlab.com:dahliazone/pc/extlib/libsidplayfp.git         v3.1.1
call :clone libresidfp    git@gitlab.com:dahliazone/pc/extlib/libresidfp.git           v1.2.2
call :clone resid         git@gitlab.com:dahliazone/pc/extlib/vice-redit.git           3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4
REM Lankila's original resid-fp: a second clone of the libsidplayfp mirror, at an old tag.
call :clone residfp-2011  git@gitlab.com:dahliazone/pc/extlib/libsidplayfp.git         0.1.1
REM USB access for the HardSID 4U (DESIGN 7.3).
call :clone libusb        git@gitlab.com:dahliazone/pc/extlib/libusb.git               v1.0.30
call :clone doctest       git@gitlab.com:dahliazone/pc/extlib/doctest.git              v2.5.2
call :clone trompeloeil   git@gitlab.com:dahliazone/pc/extlib/trompeloeil.git          v49
REM Unpacking HVSC's 7z releases (DESIGN 8.1). Upstream until they are mirrored in extlib.
call :clone libarchive    https://github.com/libarchive/libarchive.git                 v3.8.9
call :clone xz            https://github.com/tukaani-project/xz.git                    v5.8.4

IF !failed! GTR 0 (
	echo flipSID: !failed! fetch^(es^) FAILED 1>&2
	exit /b 1
)
echo flipSID: all done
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
git -C "%~1" remote set-url origin "%~2"
git -C "%~1" fetch --quiet --tags origin || set /a failed+=1

:clone_checkout
git -C "%~1" -c advice.detachedHead=false checkout --quiet "%~3" || set /a failed+=1
exit /b 0

:check
set missing=0
for %%D in (SDL3 ocornut-imgui implot miniaudio yyjson libebur128 libsidplayfp libresidfp resid residfp-2011 libusb doctest trompeloeil libarchive xz) do (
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
echo   fetch_externals.cmd --check    quick check that every expected clone exists (no network)
echo   fetch_externals.cmd -h         show this help
exit /b 0
