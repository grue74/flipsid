// flipSID entry point, a placeholder until the real window lands (#131).
//
// It calls into every third-party library, so a broken wrapper fails at link time rather
// than in a later task. --self-test also runs the parts that need a display and an audio
// system: a hidden OpenGL 3.3 window with one ImGui frame, and audio device enumeration.

#include <flipsid/version.h>

#include <SDL3/SDL.h>
// SDL_main.h belongs in the file that defines main(): on platforms that need a different
// entry point (WinMain for a Windows GUI app) it supplies one that calls ours.
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>
#include <ebur128.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <miniaudio.h>
#include <sidplayfp/SidInfo.h>
#include <sidplayfp/sidplayfp.h>
#include <yyjson.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace flipsid {
namespace {

void printUsage()
{
    std::puts("Usage: flipsid [--version | --self-test | --help]");
}

void printLibraryVersions()
{
    const int sdl = SDL_GetVersion();
    std::printf("  SDL          %d.%d.%d\n", SDL_VERSIONNUM_MAJOR(sdl), SDL_VERSIONNUM_MINOR(sdl),
                SDL_VERSIONNUM_MICRO(sdl));
    std::printf("  Dear ImGui   %s\n", ImGui::GetVersion());
    std::printf("  miniaudio    %s\n", ma_version_string());
    const std::uint32_t json = yyjson_version();
    std::printf("  yyjson       %u.%u.%u\n", (json >> 16) & 0xffu, (json >> 8) & 0xffu, json & 0xffu);
    int major = 0;
    int minor = 0;
    int patch = 0;
    ebur128_get_version(&major, &minor, &patch);
    std::printf("  libebur128   %d.%d.%d\n", major, minor, patch);
    const sidplayfp engine;
    std::printf("  %-12s %s\n", engine.info().name(), engine.info().version());
}

bool checkAudio()
{
    ma_context context;
    if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) {
        std::fputs("audio: no usable backend\n", stderr);
        return false;
    }
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playbackCount = 0;
    ma_uint32 captureCount = 0;
    const bool ok = ma_context_get_devices(&context, &playback, &playbackCount, &capture,
                                           &captureCount) == MA_SUCCESS;
    if (ok) {
        std::printf("audio: %s, %u playback and %u capture devices\n",
                    ma_get_backend_name(context.backend), playbackCount, captureCount);
    }
    ma_context_uninit(&context);
    return ok;
}

// Renders one ImGui frame into a hidden window, which covers the SDL3 and OpenGL 3
// backends and the GL loader.
bool renderOneFrame(SDL_Window* window, SDL_GLContext gl)
{
    using GetStringFn = const GLubyte*(APIENTRY*)(GLenum);
    const auto getString = reinterpret_cast<GetStringFn>(SDL_GL_GetProcAddress("glGetString"));
    if (getString) {
        std::printf("video: %s, OpenGL %s\n", SDL_GetCurrentVideoDriver(),
                    reinterpret_cast<const char*>(getString(GL_VERSION)));
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    bool ok = ImGui_ImplSDL3_InitForOpenGL(window, gl);
    if (ok) {
        ok = ImGui_ImplOpenGL3_Init(nullptr);
        if (ok) {
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            ImGui::TextUnformatted("flipSID " FLIPSID_VERSION);
            ImGui::Render();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            ImGui_ImplOpenGL3_Shutdown();
        }
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext();
    return ok;
}

bool checkVideo()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "video: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
    // macOS only hands out a 3.2+ core context when it's forward compatible.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif

    bool ok = false;
    SDL_Window* window =
        SDL_CreateWindow("flipSID self-test", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (window) {
        if (SDL_GLContext gl = SDL_GL_CreateContext(window)) {
            ok = renderOneFrame(window, gl);
            SDL_GL_DestroyContext(gl);
        }
        SDL_DestroyWindow(window);
    }
    if (!ok) {
        std::fprintf(stderr, "video: %s\n", SDL_GetError());
    }
    SDL_Quit();
    return ok;
}

int selfTest()
{
    const bool video = checkVideo();
    const bool audio = checkAudio();
    std::puts(video && audio ? "self-test passed" : "self-test FAILED");
    return video && audio ? 0 : 1;
}

} // namespace
} // namespace flipsid

int main(int argc, char* argv[])
{
    using namespace flipsid;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("flipSID %s\n", versionString);
            return 0;
        }
        if (std::strcmp(argv[i], "--self-test") == 0) {
            return selfTest();
        }
        if (std::strcmp(argv[i], "--help") == 0) {
            printUsage();
            return 0;
        }
        std::fprintf(stderr, "flipsid: unknown option '%s'\n", argv[i]);
        printUsage();
        return 2;
    }

    std::printf("flipSID %s (placeholder: the player window arrives with #131)\n", versionString);
    printLibraryVersions();
    return 0;
}
