@echo off
REM Fetch or verify flipSID's external dependencies under lib/.
REM   fetch_externals.cmd            clone missing repos and move existing ones to their pinned ref
REM   fetch_externals.cmd --check    quick check that every expected dir exists (no network)
REM   fetch_externals.cmd -h         show this help
REM
REM Keep the :fetch clone list and the :check list in sync with fetch_externals.sh.
setlocal enabledelayedexpansion
cd /d "%~dp0"

IF "%~1"=="-h"      goto :help
IF "%~1"=="--help"  goto :help
IF "%~1"=="--check" goto :check
IF NOT "%~1"=="" (
	echo fetch_externals.cmd: unknown option "%~1" ^(try --check or --help^) 1>&2
	exit /b 2
)

echo flipSID: fetching externals...
set failed=0
REM TODO: repoint the GitHub rows to dahliazone/pc/extlib mirrors (see fetch_externals.sh).
call :clone SDL3          https://github.com/libsdl-org/SDL.git                  release-3.4.16
call :clone ocornut-imgui https://github.com/ocornut/imgui.git                   v1.92.9b-docking
call :clone miniaudio     https://github.com/mackron/miniaudio.git               0.11.25
call :clone yyjson        https://github.com/ibireme/yyjson.git                  0.13.0
call :clone libebur128    https://github.com/jiixyj/libebur128.git               v1.2.6
call :clone libsidplayfp  https://github.com/libsidplayfp/libsidplayfp.git       v3.1.1
call :clone libresidfp    https://github.com/libsidplayfp/libresidfp.git         v1.2.2
call :clone resid         https://github.com/libsidplayfp/resid.git              3bf8eff22bc81743d2d5fa089eaf2414bf3ed6e4
call :clone doctest       git@gitlab.com:dahliazone/pc/extlib/doctest.git        v2.5.2
call :clone trompeloeil   git@gitlab.com:dahliazone/pc/extlib/trompeloeil.git    v49

IF !failed! GTR 0 (
	echo flipSID: !failed! fetch^(es^) FAILED 1>&2
	exit /b 1
)
echo flipSID: all done
exit /b 0

:clone
REM %1 = dir, %2 = url, %3 = pinned ref (tag or commit)
IF EXIST "%~1" (
	echo --- updating %~1 -^> %~3 ---
	git -C "%~1" remote set-url origin "%~2"
	git -C "%~1" fetch --quiet --tags origin || set /a failed+=1
) ELSE (
	echo --- cloning %~1 @ %~3 ---
	git clone --quiet "%~2" "%~1" || ( set /a failed+=1 & exit /b 0 )
)
git -C "%~1" -c advice.detachedHead=false checkout --quiet "%~3" || set /a failed+=1
exit /b 0

:check
set missing=0
for %%D in (SDL3 ocornut-imgui miniaudio yyjson libebur128 libsidplayfp libresidfp resid doctest trompeloeil) do (
	IF NOT EXIST "%%D" (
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
echo   fetch_externals.cmd --check    quick check that every expected dir exists (no network)
echo   fetch_externals.cmd -h         show this help
exit /b 0
