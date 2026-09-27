// SPDX-License-Identifier: GPL-2.0-or-later
//
// flipSID entry point: command line, then the app (app.h).

#include "app.h"
#include "command_line.h"

#include <flipsid/log/log.h>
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
#include <miniaudio.h>

#include <cstdio>
#include <string_view>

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

// Device enumeration through miniaudio, the way core/output will open devices. Uses
// miniaudio's null backend when there's no audio system, so it only fails when miniaudio
// itself is broken.
bool checkAudio()
{
    ma_context context;
    if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) {
        logError("audio: no usable backend");
        return false;
    }
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playbackCount = 0;
    ma_uint32 captureCount = 0;
    const bool ok = ma_context_get_devices(&context, &playback, &playbackCount, &capture,
                                           &captureCount) == MA_SUCCESS;
    if (ok) {
        logInfo("audio: %s, %u playback and %u capture devices",
                ma_get_backend_name(context.backend), playbackCount, captureCount);
    } else {
        logError("audio: couldn't list the devices");
    }
    ma_context_uninit(&context);
    return ok;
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
