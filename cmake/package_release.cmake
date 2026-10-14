# Packages a built release preset as the zip a user downloads (DESIGN §2.2, "Release
# packages"). Run in script mode after the build, from scripts/release.sh or .ps1:
#
#   cmake -DBUILD_DIR=build/windows-release -DPLATFORM=windows-x64 \
#         [-DOUT_DIR=build/dist] [-DALLOW_DIRTY=ON] [-DPREVIEW=OFF] -P cmake/package_release.cmake
#
# PLATFORM names the zip and picks the layout: windows-x64 and linux-<arch> take
# flipsid(.exe) with roms/ and themes/ beside it, macos-universal takes flipSID.app (they
# are inside the bundle). The zip holds one folder, flipSID-<version>-<platform>/, with the
# app, README.txt (assets/dist/README.txt.in), COPYING.txt, licenses/ (the shipped libraries'
# and fonts' own license files, and an index of them) and source/ (git archive of the
# commit, so the GPL's source goes with every copy, and in source/libraries/ the pinned
# clones of the GPL and LGPL libraries the app is built from). A .sha256 file is written
# beside it, and <name>-symbols.zip: the same package with the app's debug symbols beside
# the app (flipSID.app.dSYM, flipsid.pdb or flipsid.debug, which the Release build writes),
# so it alone runs and debugs the release: not for users, but kept with the release so a
# crash report from it can be read.
#
# The source zip has to be the source of the binary, so a tree with uncommitted changes to
# tracked files is refused; ALLOW_DIRTY=ON packages it anyway, with the changes in the
# source zip (git stash create) and "-dirty" in the name. Untracked files are never in it.

cmake_minimum_required(VERSION 3.25)

get_filename_component(SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
foreach(var BUILD_DIR PLATFORM)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "package_release: -D${var}=... is needed")
    endif()
endforeach()
if(NOT DEFINED OUT_DIR OR OUT_DIR STREQUAL "")
    set(OUT_DIR "${SOURCE_DIR}/build/dist")
endif()
get_filename_component(BUILD_DIR "${BUILD_DIR}" ABSOLUTE BASE_DIR "${SOURCE_DIR}")
get_filename_component(OUT_DIR "${OUT_DIR}" ABSOLUTE BASE_DIR "${SOURCE_DIR}")

find_package(Git REQUIRED)

function(git_out out)
    execute_process(COMMAND "${GIT_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE text OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "package_release: git ${ARGN} failed")
    endif()
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

# --- What is packaged ------------------------------------------------------------------

file(READ "${SOURCE_DIR}/CMakeLists.txt" topList)
if(NOT topList MATCHES "project\\(flipsid[^)]*VERSION ([0-9]+\\.[0-9]+\\.[0-9]+)")
    message(FATAL_ERROR "package_release: no VERSION in project() of CMakeLists.txt")
endif()
set(version "${CMAKE_MATCH_1}")

git_out(commit rev-parse --short=10 HEAD)
git_out(changes status --porcelain --untracked-files=no)
set(tree HEAD)
set(suffix "")
if(NOT changes STREQUAL "")
    if(NOT ALLOW_DIRTY)
        message(FATAL_ERROR "package_release: tracked files have uncommitted changes, so the "
                            "source zip wouldn't be this build's source. Commit them, or "
                            "pass -DALLOW_DIRTY=ON for a test package.\n${changes}")
    endif()
    # A commit of the working tree that no branch points at: the archive's tree.
    git_out(tree stash create)
    set(suffix "-dirty")
    set(commit "${commit}, with uncommitted changes")
endif()
# A build of the version's tag is named by the version alone; any other commit adds its hash.
execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --exact-match HEAD
    WORKING_DIRECTORY "${SOURCE_DIR}" OUTPUT_VARIABLE tag ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE)
set(name "flipSID-${version}")
if(NOT tag STREQUAL "v${version}")
    git_out(short rev-parse --short=7 HEAD)
    string(APPEND name "-g${short}")
endif()
string(APPEND name "${suffix}-${PLATFORM}")
string(TIMESTAMP date "%Y-%m-%d")

set(stage "${OUT_DIR}/${name}")
set(zip "${OUT_DIR}/${name}.zip")
set(symbolsStage "${OUT_DIR}/${name}-symbols")
set(symbolsZip "${OUT_DIR}/${name}-symbols.zip")
file(REMOVE_RECURSE "${stage}" "${zip}" "${zip}.sha256" "${symbolsStage}" "${symbolsZip}"
     "${symbolsZip}.sha256")
file(MAKE_DIRECTORY "${stage}/licenses" "${stage}/source/libraries")
message(STATUS "package_release: ${name} from ${BUILD_DIR}")

# --- The app ---------------------------------------------------------------------------

set(appDir "${BUILD_DIR}/apps/flipsid")
if(PLATFORM MATCHES "^macos")
    set(symbols "${appDir}/flipSID.app.dSYM")
elseif(PLATFORM MATCHES "^windows")
    set(symbols "${appDir}/flipsid.pdb")
else()
    set(symbols "${appDir}/flipsid.debug")
endif()
if(NOT EXISTS "${symbols}")
    message(FATAL_ERROR "package_release: no ${symbols}: a Release build writes it beside the "
                        "app (cmake/flipsid_options.cmake); build the preset again")
endif()

# A line of README.txt's list of contents, the description in the column the others have.
function(contents_line out file text)
    set(line "  ${file}")
    string(LENGTH "${line}" length)
    math(EXPR pad "20 - ${length}")
    string(REPEAT " " ${pad} spaces)
    set(${out} "${line}${spaces}${text}\n" PARENT_SCOPE)
endfunction()
get_filename_component(symbolsName "${symbols}" NAME)
# Only in the -symbols package's README.txt, after the app's line.
contents_line(symbolsLine "${symbolsName}" "the app's debug symbols, for reading crash reports")

if(PLATFORM MATCHES "^macos")
    if(NOT IS_DIRECTORY "${appDir}/flipSID.app")
        message(FATAL_ERROR "package_release: no ${appDir}/flipSID.app: build the preset first")
    endif()
    file(COPY "${appDir}/flipSID.app" DESTINATION "${stage}")
    set(appName "flipSID.app")
    set(appLine "  flipSID.app       the app, with the C64 ROMs and the themes inside it\n")
    set(contents "")
    set(newline LF)
else()
    if(PLATFORM MATCHES "^windows")
        set(exeSuffix ".exe")
        set(newline CRLF) # Notepad before Windows 10 1809 shows LF files as one line
    else()
        set(exeSuffix "")
        set(newline LF)
    endif()
    set(exe "${appDir}/flipsid${exeSuffix}")
    if(NOT EXISTS "${exe}")
        message(FATAL_ERROR "package_release: no ${exe}: build the preset first")
    endif()
    foreach(dir roms themes)
        if(NOT IS_DIRECTORY "${appDir}/${dir}")
            message(FATAL_ERROR "package_release: no ${appDir}/${dir}: the build copies it beside the app")
        endif()
    endforeach()
    file(COPY "${exe}" "${appDir}/roms" "${appDir}/themes" DESTINATION "${stage}")
    set(appName "flipsid${exeSuffix}")
    contents_line(appLine "${appName}" "the app")
    string(JOIN "" contents
        "  roms/C64/         the C64 KERNAL, BASIC and CHARGEN ROMs\n"
        "  themes/           the built-in themes, with their fonts and licenses\n")
endif()
string(APPEND contents
    "  licenses/         the licenses of the libraries and fonts flipSID uses\n"
    "  source/           flipSID's source code, and the GPL and LGPL libraries'\n"
    "                    (source/libraries/), as zips\n"
    "  COPYING.txt       the GNU General Public License, version 2\n"
    "  README.txt        this file")
set(symbolsContents "${appLine}${symbolsLine}${contents}")
set(contents "${appLine}${contents}")
if(PLATFORM MATCHES "^windows")
    string(REPLACE "/" "\\" contents "${contents}")
    string(REPLACE "/" "\\" symbolsContents "${symbolsContents}")
endif()

# A text file with the platform's line ends, the same from any host (file(WRITE) turns
# "\n" into CRLF on a Windows host and not elsewhere). Its text is kept as is: every "@"
# goes in as @AT@, so a license's "@...@" isn't taken for a variable.
function(write_text path text)
    string(REPLACE "\r\n" "\n" text "${text}")
    string(REPLACE "@" "@AT@" text "${text}")
    set(AT "@")
    file(CONFIGURE OUTPUT "${path}" CONTENT "${text}" @ONLY NEWLINE_STYLE ${newline})
endfunction()

# COPYING.txt: Windows has no program for a file without an extension, and asks.
file(READ "${SOURCE_DIR}/COPYING" text)
write_text("${stage}/COPYING.txt" "${text}")

# --- Licenses --------------------------------------------------------------------------

# What the app links or embeds, as "name|lib/ clone, or empty|license|file, relative to
# the clone or to the source tree|the name it gets in licenses/". The test-only libraries
# (doctest, trompeloeil) aren't shipped. The themes' fonts have their licenses in themes/.
set(components
    "SDL 3|SDL3|Zlib|LICENSE.txt|SDL3.txt"
    "Dear ImGui|ocornut-imgui|MIT|LICENSE.txt|imgui.txt"
    "ImPlot|implot|MIT|LICENSE|implot.txt"
    "miniaudio|miniaudio|MIT-0 or Unlicense|LICENSE|miniaudio.txt"
    "yyjson|yyjson|MIT|LICENSE|yyjson.txt"
    "libebur128|libebur128|MIT|COPYING|libebur128.txt"
    "libsidplayfp|libsidplayfp|GPL-2.0-or-later|COPYING|libsidplayfp.txt"
    "libresidfp (reSIDfp)|libresidfp|GPL-2.0-or-later|COPYING|libresidfp.txt"
    "resid-fp (Antti Lankila, libsidplayfp 0.1.1)|residfp-2011|GPL-2.0-or-later|COPYING|residfp-2011.txt"
    "reSID 1.0 (VICE)|resid|GPL-2.0-or-later||"
    "libarchive|libarchive|BSD-2-Clause|COPYING|libarchive.txt"
    "liblzma (XZ Utils)|xz|0BSD|COPYING.0BSD|xz-liblzma.txt"
    "Inter (font)||OFL-1.1|assets/fonts/Inter-LICENSE.txt|Inter.txt"
    "JetBrains Mono (font)||OFL-1.1|assets/fonts/JetBrainsMono-LICENSE.txt|JetBrainsMono.txt")
if(NOT PLATFORM MATCHES "^macos")
    # macOS drives the HardSID through IOKit and doesn't link libusb (DESIGN §7.3).
    list(APPEND components "libusb|libusb|LGPL-2.1-or-later|COPYING|libusb.txt")
endif()

# A library added to lib/ without an entry above would ship without its notice: stop.
set(testOnly doctest trompeloeil cmake)
file(GLOB clones LIST_DIRECTORIES true RELATIVE "${SOURCE_DIR}/lib" "${SOURCE_DIR}/lib/*")
foreach(clone IN LISTS clones)
    if(NOT IS_DIRECTORY "${SOURCE_DIR}/lib/${clone}" OR clone IN_LIST testOnly)
        continue()
    endif()
    if(clone STREQUAL "libusb" OR ";${components};" MATCHES "\\|${clone}\\|")
        continue()
    endif()
    message(FATAL_ERROR "package_release: lib/${clone} has no license entry in this script's "
                        "list of components (or add it to testOnly if it isn't shipped)")
endforeach()

set(index "Third-party components in flipSID ${version}\n\n")
string(APPEND index "flipSID itself is Copyright (C) 2026 Max A. Vilkki a.k.a. codise,\n"
                    "GPL-2.0-or-later (COPYING.txt, one folder up). It is built\n"
                    "with these, each from a pinned git clone (lib/fetch_externals.sh in the\n"
                    "source). Their license texts are in this folder; the GPL and LGPL ones'\n"
                    "source is in source/libraries/, as built.\n\n")
foreach(entry IN LISTS components)
    string(REPLACE "|" ";" fields "${entry}")
    list(GET fields 0 label)
    list(GET fields 1 clone)
    list(GET fields 2 spdx)
    list(GET fields 3 file)
    list(GET fields 4 target)
    set(at "")
    set(sourceNote "")
    if(NOT clone STREQUAL "")
        set(cloneDir "${SOURCE_DIR}/lib/${clone}")
        if(NOT IS_DIRECTORY "${cloneDir}")
            message(FATAL_ERROR "package_release: lib/${clone} is missing (lib/fetch_externals.sh)")
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cloneDir}" describe --tags --always HEAD
            OUTPUT_VARIABLE at OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        set(from "${cloneDir}/${file}")
        # The GPL and LGPL ones go with the binary as source too, the pinned commit as it
        # is built (the clones are never edited; the build glue is in flipSID's own zip).
        # The permissive ones are named by their pins in lib/fetch_externals.*.
        if(spdx MATCHES "GPL")
            string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" pin "${at}")
            set(libZip "${stage}/source/libraries/${clone}-${pin}.zip")
            execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${cloneDir}" archive --format=zip
                    "--prefix=${clone}/" -o "${libZip}" HEAD
                RESULT_VARIABLE result)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "package_release: git archive of lib/${clone} failed")
            endif()
            get_filename_component(libZipName "${libZip}" NAME)
            set(sourceNote ", source in source/libraries/${libZipName}")
        else()
            set(sourceNote "")
        endif()
    else()
        set(from "${SOURCE_DIR}/${file}")
    endif()
    if(target STREQUAL "")
        set(where "COPYING.txt (the same license as flipSID's)")
    else()
        if(NOT EXISTS "${from}")
            message(FATAL_ERROR "package_release: ${label}'s license isn't at ${from}")
        endif()
        file(READ "${from}" text)
        write_text("${stage}/licenses/${target}" "${text}")
        set(where "${target}")
    endif()
    string(APPEND index "  ${label}")
    if(NOT at STREQUAL "")
        string(APPEND index " ${at}")
    endif()
    string(APPEND index "\n      ${spdx}: ${where}${sourceNote}\n")
endforeach()
string(APPEND index
    "\nData\n\n"
    "  The measured 6581 filter curves (assets/fc-curves in the source) and the\n"
    "  resid-fp filter presets (sidplay2.ini's [Filter...] sections) come from\n"
    "  Antti Lankila's GPL-2.0 sidplay-residfp project. The curves were measured by\n"
    "  Antti Lankila, Grue, KruLLo, Lord Nightmare, Nata, Trurl and ZrX on their own\n"
    "  chips; the chip presets carry their names.\n"
    "\n"
    "  The C64 ROMs (KERNAL, BASIC, CHARGEN) are copyrighted and shipped as separate\n"
    "  files, as VICE does; they can be left out.\n")
write_text("${stage}/licenses/README.txt" "${index}")

# --- README.txt and the source ---------------------------------------------------------

set(FLIPSID_VERSION "${version}")
set(FLIPSID_COMMIT "${commit}")
set(FLIPSID_DATE "${date}")
set(FLIPSID_PLATFORM "${PLATFORM}")
set(FLIPSID_APP "${appName}")
set(FLIPSID_CONTENTS "${contents}")
# Until the first public release every package is a private preview (the user,
# 2026-10-15): README.txt opens with a notice. PREVIEW=OFF leaves it out.
if(NOT DEFINED PREVIEW)
    set(PREVIEW ON)
endif()
if(PREVIEW)
    string(JOIN "\n" FLIPSID_PREVIEW_NOTE
        "**********************************************************************"
        "*                                                                    *"
        "*   PRIVATE PREVIEW BUILD - PLEASE DON'T SHARE IT                    *"
        "*                                                                    *"
        "*   This is a test build of flipSID for the people it was sent to.   *"
        "*   The GPL would let you pass it on, but please don't share it      *"
        "*   further yet: it isn't ready for general use. Thank you!          *"
        "*                                                                    *"
        "**********************************************************************"
        ""
        "")
else()
    set(FLIPSID_PREVIEW_NOTE "")
endif()

configure_file("${SOURCE_DIR}/assets/dist/README.txt.in" "${stage}/README.txt" @ONLY NEWLINE_STYLE ${newline})

set(sourceZip "${stage}/source/flipSID-${version}-src.zip")
execute_process(COMMAND "${GIT_EXECUTABLE}" archive --format=zip "--prefix=flipSID-${version}/"
        -o "${sourceZip}" "${tree}"
    WORKING_DIRECTORY "${SOURCE_DIR}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "package_release: git archive failed")
endif()

# --- The zip ---------------------------------------------------------------------------

execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${zip}" --format=zip "${name}"
    WORKING_DIRECTORY "${OUT_DIR}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "package_release: making ${zip} failed")
endif()
# The -symbols package beside it: everything the package has, with the symbols beside the
# app, where the debuggers look for them (the .pdb's name is in the exe, the .debug file
# is found by its .gnu_debuglink, the .dSYM by its UUID next to the .app).
file(COPY "${stage}/" DESTINATION "${symbolsStage}")
file(COPY "${symbols}" DESTINATION "${symbolsStage}")
set(FLIPSID_CONTENTS "${symbolsContents}")
configure_file("${SOURCE_DIR}/assets/dist/README.txt.in" "${symbolsStage}/README.txt" @ONLY NEWLINE_STYLE ${newline})
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${symbolsZip}" --format=zip "${name}-symbols"
    WORKING_DIRECTORY "${OUT_DIR}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "package_release: making ${symbolsZip} failed")
endif()
file(REMOVE_RECURSE "${symbolsStage}")

foreach(out IN ITEMS "${zip}" "${symbolsZip}")
    file(SHA256 "${out}" outSha)
    get_filename_component(outName "${out}" NAME)
    file(WRITE "${out}.sha256" "${outSha}  ${outName}\n")
endforeach()
file(SHA256 "${zip}" sha)
file(SIZE "${zip}" zipBytes)
file(SIZE "${sourceZip}" sourceBytes)
file(GLOB libZips "${stage}/source/libraries/*.zip")
set(libBytes 0)
foreach(libZip IN LISTS libZips)
    file(SIZE "${libZip}" bytes)
    math(EXPR libBytes "${libBytes} + ${bytes}")
endforeach()
message(STATUS "package_release: ${zip}")
file(SIZE "${symbolsZip}" symbolsBytes)
message(STATUS "package_release:   ${zipBytes} bytes (in it flipSID's source zip ${sourceBytes}, "
               "the libraries' ${libBytes}), sha256 ${sha}")
message(STATUS "package_release: ${symbolsZip}, ${symbolsBytes} bytes: the package with the "
               "symbols (keep it; not for users)")
