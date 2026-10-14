// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID entry point: command line, then the app (app.h).

#include "app.h"
#include "command_line.h"

#include <flipsid/log/log.h>
#include <flipsid/output/audio_output.h>
#include <flipsid/version.h>

// Before SDL_main.h, which otherwise declares a few Windows types itself.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <SDL3/SDL.h>
// SDL_main.h belongs in the file that defines main(): on platforms that need a different
// entry point (WinMain for a Windows GUI app) it supplies one that calls ours, with argv
// in UTF-8.
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <string_view>
#include <vector>

namespace flipsid {
namespace {

void printUsage(std::FILE* stream)
{
    const std::string_view usage = usageText();
    std::fwrite(usage.data(), 1, usage.size(), stream);
}

// A GUI-subsystem exe starts without a console, so --help, --version and --self-test would
// print into nothing. Borrow the console of the shell that started us, unless the output
// is already redirected to a file or pipe.
void attachParentConsole()
{
#ifdef _WIN32
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN) {
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::FILE* ignored = nullptr;
        freopen_s(&ignored, "CONOUT$", "w", stdout);
        freopen_s(&ignored, "CONOUT$", "w", stderr);
    }
#endif
}

// The audio output as the app uses it: the system's devices, or, on a machine without an
// audio system (e.g. a build container), miniaudio's null device, so this only fails when
// miniaudio itself is broken.
bool checkAudio()
{
    AudioOutput output;
    const std::vector<AudioDeviceInfo> devices = output.enumerateDevices();
    if (!devices.empty()) {
        logInfo("audio: %zu playback devices", devices.size());
        return true;
    }
    logWarn("audio: no playback devices (%s); trying the null device",
            output.lastError().empty() ? "none found" : output.lastError().c_str());
    AudioOutput null(AudioOutput::Backend::Null);
    if (!null.open({}) || !null.start()) {
        logError("audio: %s", null.lastError().c_str());
        return false;
    }
    null.close();
    return true;
}

int selfTest()
{
    App app;
    const bool video = app.renderSelfTest();
    const bool audio = checkAudio();
    std::puts(video && audio ? "self-test passed" : "self-test FAILED");
    return video && audio ? 0 : 1;
}

} // namespace
} // namespace flipsid

int main(int argc, char* argv[])
{
    using namespace flipsid;

    const CommandLine commandLine = parseCommandLine(argc, argv);
    if (!commandLine.error.empty() || commandLine.action != CommandLine::Action::Run) {
        attachParentConsole();
    }
    if (!commandLine.error.empty()) {
        std::fprintf(stderr, "flipsid: %s\n\n", commandLine.error.c_str());
        printUsage(stderr);
        return 2;
    }

    switch (commandLine.action) {
    case CommandLine::Action::Version:
        std::printf("flipSID %s\n", versionString);
        return 0;
    case CommandLine::Action::Help:
        printUsage(stdout);
        return 0;
    case CommandLine::Action::SelfTest:
        return selfTest();
    case CommandLine::Action::Run:
        break;
    }

    App app;
    return app.run(commandLine);
}
