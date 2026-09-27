// SPDX-License-Identifier: GPL-2.0-or-later

#include "app.h"

#include <flipsid/log/log.h>
#include <flipsid/ui/context.h>
#include <flipsid/ui/theme.h>
#include <flipsid/version.h>

#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#ifndef _WIN32
#include <pthread.h>
#include <signal.h>
#endif

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace flipsid {
namespace {

using Clock = ui::FrameScheduler::Clock;

// SDL_GetPrefPath(org, app) with an empty org: ~/Library/Application Support/flipSID,
// %APPDATA%\flipSID, ~/.local/share/flipSID (or $XDG_DATA_HOME/flipSID).
constexpr const char* prefApp = "flipSID";
constexpr const char* bundleId = "com.dahliazone.flipsid";

// Window sizes at 100 %; initVideo() scales them where window sizes are in pixels.
constexpr int defaultWindowWidth = 1100;
constexpr int defaultWindowHeight = 720;
constexpr int minWindowWidth = 480;
constexpr int minWindowHeight = 320;

// Waits longer than this pause the display link (display_link.h); shorter ones are
// frames in quick succession, e.g. while a tooltip is pending.
constexpr auto displayLinkIdleThreshold = std::chrono::milliseconds(100);

// GLSL 1.50 is part of every OpenGL 3.2+ core context, including macOS's.
constexpr const char* glslVersion = "#version 150";

// The few GL calls the app makes itself. ImGui's backend loads its own; nothing links
// against the GL library.
struct GlFunctions {
    void(APIENTRY* clearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = nullptr;
    void(APIENTRY* clear)(GLbitfield) = nullptr;
    void(APIENTRY* viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
    const GLubyte*(APIENTRY* getString)(GLenum) = nullptr;
    void(APIENTRY* readPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*) = nullptr;

    bool load()
    {
        readPixels = reinterpret_cast<decltype(readPixels)>(SDL_GL_GetProcAddress("glReadPixels"));
        clearColor = reinterpret_cast<decltype(clearColor)>(SDL_GL_GetProcAddress("glClearColor"));
        clear = reinterpret_cast<decltype(clear)>(SDL_GL_GetProcAddress("glClear"));
        viewport = reinterpret_cast<decltype(viewport)>(SDL_GL_GetProcAddress("glViewport"));
        getString = reinterpret_cast<decltype(getString)>(SDL_GL_GetProcAddress("glGetString"));
        return clearColor && clear && viewport && getString;
    }

    const char* string(GLenum name) const
    {
        const GLubyte* text = getString ? getString(name) : nullptr;
        return text ? reinterpret_cast<const char*>(text) : "?";
    }
};

GlFunctions gl;

// Open-dialog results arrive on whatever thread the platform's dialog uses (Windows and
// Linux: not the main one), and possibly after the App is gone, so the callback only
// touches these and the SDL event queue.
std::atomic<std::uint32_t> openFileEvent = 0;
std::atomic<bool> dialogOpen = false;

std::string prefDir()
{
    char* path = SDL_GetPrefPath(nullptr, prefApp);
    if (!path) {
        return {};
    }
    std::string result(path);
    SDL_free(path);
    return result;
}

std::filesystem::path pathFromUtf8(std::string_view text)
{
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string utf8FromPath(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

void SDLCALL routeSdlLog(void*, int, SDL_LogPriority priority, const char* message)
{
    switch (priority) {
    case SDL_LOG_PRIORITY_WARN:
        logWarn("SDL: %s", message);
        break;
    case SDL_LOG_PRIORITY_ERROR:
    case SDL_LOG_PRIORITY_CRITICAL:
        logError("SDL: %s", message);
        break;
    default:
        logInfo("SDL: %s", message);
        break;
    }
}

void SDLCALL onOpenDialogResult(void*, const char* const* files, int)
{
    if (!files) {
        logError("open dialog failed: %s", SDL_GetError());
    } else if (files[0]) {
        SDL_Event event{};
        event.type = openFileEvent.load();
        event.user.data1 = new std::string(files[0]);
        if (!SDL_PushEvent(&event)) {
            delete static_cast<std::string*>(event.user.data1);
        }
    }
    dialogOpen = false;
}

// SIGINT/SIGTERM (Ctrl+C, kill, the run scripts) become SDL_EVENT_QUIT right away, so the
// layout is saved and the log says goodbye. SDL's own handlers only set a flag for the
// next event pump, and on macOS nothing wakes the Cocoa event wait, so an idle flipSID
// ignored a kill until the mouse moved. A second signal exits at once, for a hung app.
// Must run before any other thread starts, so that every thread inherits the blocked
// signals and only the watcher receives them.
void handleQuitSignals()
{
#ifndef _WIN32
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0) {
        return; // SDL's handlers stay in charge
    }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    std::thread([signals] {
        for (int received = 0;;) {
            int number = 0;
            if (sigwait(&signals, &number) != 0) {
                continue;
            }
            if (++received > 1) {
                std::_Exit(128 + number);
            }
            logInfo("quit requested by signal %d", number);
            SDL_Event event{};
            event.type = SDL_EVENT_QUIT;
            // Fails before SDL_Init() and after SDL_Quit(): nothing left to save then.
            if (!SDL_PushEvent(&event)) {
                std::_Exit(128 + number);
            }
        }
    }).detach();
#endif
}

#ifndef NDEBUG
// Debug builds: FLIPSID_SCREENSHOT=<file.bmp> saves the window's pixels once the first
// frames have settled. It checks the real rendering (fonts at the display's density,
// layout) where screen capture isn't permitted, e.g. over SSH or from automation.
void saveScreenshot(int width, int height)
{
    static bool done = false;
    const char* path = SDL_getenv("FLIPSID_SCREENSHOT");
    if (done || !path || !*path || !gl.readPixels || width <= 0 || height <= 0) {
        return;
    }
    done = true;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    gl.readPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        std::swap(pixels[i], pixels[i + 2]); // RGBA -> BMP's BGRA
    }
    // A 32-bit BMP stores rows bottom-up, as OpenGL returns them.
    const auto imageSize = static_cast<std::uint32_t>(pixels.size());
    std::uint8_t header[54] = {'B', 'M'};
    const auto put32 = [&header](int offset, std::uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            header[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
        }
    };
    put32(2, 54 + imageSize);
    put32(10, 54);
    put32(14, 40);
    put32(18, static_cast<std::uint32_t>(width));
    put32(22, static_cast<std::uint32_t>(height));
    header[26] = 1;  // planes
    header[28] = 32; // bits per pixel
    put32(34, imageSize);
    SDL_IOStream* file = SDL_IOFromFile(path, "wb");
    const bool ok = file && SDL_WriteIO(file, header, sizeof(header)) == sizeof(header) &&
                    SDL_WriteIO(file, pixels.data(), pixels.size()) == pixels.size();
    if (file) {
        SDL_CloseIO(file);
    }
    if (ok) {
        logInfo("screenshot: %s (%dx%d)", path, width, height);
    } else {
        logError("screenshot: couldn't write %s: %s", path, SDL_GetError());
    }
}
#endif

int ceilMilliseconds(Clock::duration duration)
{
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(duration).count();
    return static_cast<int>(std::clamp<decltype(ms)>(ms, 1, INT_MAX));
}

} // namespace

App::~App()
{
    shutdownVideo();
}

void App::fatal(const std::string& message)
{
    logError("%s", message.c_str());
    // On Windows the log file is the only other output, and nobody reads it for a window
    // that never appeared. Not in the self-test, which must not wait for a click.
    if (interactive_) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "flipSID", message.c_str(), nullptr);
    }
}

int App::run(const CommandLine& commandLine)
{
    started_ = Clock::now();
    interactive_ = true;
    handleQuitSignals();
    const std::string pref = prefDir();
    if (!pref.empty()) {
        log::init(pathFromUtf8(pref) / "logs" / "flipsid.log");
        iniPath_ = pref + "imgui.ini";
    }
    SDL_SetLogOutputFunction(routeSdlLog, nullptr);

    const int sdl = SDL_GetVersion();
    logInfo("flipSID %s (%s build), SDL %d.%d.%d, Dear ImGui %s, %s", versionString,
#ifdef NDEBUG
            "release",
#else
            "debug",
#endif
            SDL_VERSIONNUM_MAJOR(sdl), SDL_VERSIONNUM_MINOR(sdl), SDL_VERSIONNUM_MICRO(sdl),
            ImGui::GetVersion(), SDL_GetPlatform());
    if (pref.empty()) {
        logWarn("no settings directory (%s): the window layout won't be saved", SDL_GetError());
    } else {
        logInfo("settings directory: %s", pref.c_str());
    }

    SDL_SetAppMetadata("flipSID", versionString, bundleId);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fatal(std::string("Couldn't start the video system: ") + SDL_GetError());
        return 1;
    }

    const std::uint32_t events = SDL_RegisterEvents(2);
    if (events == 0) {
        fatal("Couldn't register SDL events.");
        SDL_Quit();
        return 1;
    }
    wakeEvent_ = events;
    openFileEvent = events + 1;

    if (!initVideo(true, iniPath_.empty() ? nullptr : iniPath_.c_str())) {
        shutdownVideo();
        SDL_Quit();
        return 1;
    }
    SDL_AddEventWatch(watchEvent, this);

    if (!commandLine.file.empty()) {
        openFile(commandLine.file, "command line", commandLine.subtune);
    }

    runLoop();

    SDL_RemoveEventWatch(watchEvent, this);
    // Dialog results nobody will read.
    SDL_Event event;
    const std::uint32_t openType = openFileEvent.load();
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, openType, openType) > 0) {
        delete static_cast<std::string*>(event.user.data1);
    }
    logInfo("quit after %llu frames", static_cast<unsigned long long>(framesRendered_));
    shutdownVideo();
    SDL_Quit();
    log::shutdown();
    return 0;
}

bool App::renderSelfTest()
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        logError("video: %s", SDL_GetError());
        return false;
    }
    bool ok = initVideo(false, nullptr);
    if (ok) {
        // The first frame creates the font atlas texture; the second draws with it.
        renderFrame();
        renderFrame();
    }
    shutdownVideo();
    SDL_Quit();
    return ok;
}

void App::wake()
{
    if (wakeEvent_ == 0 || wakePending_.exchange(true)) {
        return;
    }
    SDL_Event event{};
    event.type = wakeEvent_;
    if (!SDL_PushEvent(&event)) {
        wakePending_ = false;
    }
}

bool App::initVideo(bool visible, const char* iniPath)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
    // macOS only hands out a 3.2+ core context when it's forward compatible.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // ImGui draws 2D only.
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);

    // Windows and X11 size windows in pixels, so a 150 % display needs 1.5x the size;
    // macOS and Wayland report 1.0 here and scale by themselves.
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    float scale = SDL_GetDisplayContentScale(display);
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    int width = static_cast<int>(defaultWindowWidth * scale);
    int height = static_cast<int>(defaultWindowHeight * scale);
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(display, &usable)) {
        width = std::min(width, usable.w * 9 / 10);
        height = std::min(height, usable.h * 9 / 10);
    }

    window_ = SDL_CreateWindow("flipSID", width, height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                   SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!window_) {
        fatal(std::string("Couldn't create the window: ") + SDL_GetError());
        return false;
    }
    SDL_SetWindowMinimumSize(window_, static_cast<int>(minWindowWidth * scale),
                             static_cast<int>(minWindowHeight * scale));

    gl_ = SDL_GL_CreateContext(window_);
    if (!gl_) {
        fatal(std::string("flipSID needs OpenGL 3.3, which isn't available here: ") +
              SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window_, gl_);
    displayLink_ = std::make_unique<DisplayLinkControl>(gl_);
#ifdef __APPLE__
    if (!displayLink_->found()) {
        logWarn("SDL's display link wasn't found; an idle window keeps waking at the "
                "display's refresh rate");
    }
#endif
    if (!gl.load()) {
        fatal("Couldn't load the OpenGL functions.");
        return false;
    }

    if (!SDL_GL_SetSwapInterval(1)) {
        // Without vsync, continuous rendering (e.g. while dragging) would spin as fast as
        // the GPU allows, so cap it at the display's rate.
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(display);
        const float hz = (mode && mode->refresh_rate > 0.0f) ? mode->refresh_rate : 60.0f;
        scheduler_.setMinFrameInterval(std::chrono::duration_cast<Clock::duration>(
            std::chrono::duration<float>(1.0f / hz)));
        logWarn("vsync isn't available (%s); capping the frame rate at %.0f Hz", SDL_GetError(),
                static_cast<double>(hz));
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().LogFilename = nullptr; // ImGui's text logging would write to the cwd
    contentScale_ = SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(window_));
    if (contentScale_ <= 0.0f) {
        contentScale_ = scale;
    }
    if (!ui::setupContext(iniPath, contentScale_)) {
        logWarn("an embedded font failed to load; using ImGui's own");
    }
    if (!ImGui_ImplSDL3_InitForOpenGL(window_, gl_)) {
        fatal("Couldn't set up Dear ImGui's SDL3 backend.");
        return false;
    }
    if (!ImGui_ImplOpenGL3_Init(glslVersion)) {
        ImGui_ImplSDL3_Shutdown();
        fatal("Couldn't set up Dear ImGui's OpenGL backend.");
        return false;
    }
    imguiBackends_ = true;

    logInfo("video: %s, OpenGL %s on %s, content scale %.2f, pixel density %.2f",
            SDL_GetCurrentVideoDriver(), gl.string(GL_VERSION), gl.string(GL_RENDERER),
            static_cast<double>(contentScale_),
            static_cast<double>(SDL_GetWindowPixelDensity(window_)));

    if (visible) {
        SDL_ShowWindow(window_);
    }
    updateVisibility();
    scheduler_.noteInput();
    return true;
}

void App::shutdownVideo()
{
    if (ImGui::GetCurrentContext()) {
        if (imguiBackends_) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
            imguiBackends_ = false;
        }
        // Saves the window layout to the ini file.
        ImGui::DestroyContext();
    }
    displayLink_.reset();
    if (gl_) {
        SDL_GL_DestroyContext(gl_);
        gl_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
}

void App::runLoop()
{
    running_ = true;
    while (running_) {
        const auto wait = scheduler_.timeUntilNextFrame(Clock::now());
        if (displayLink_ && (!wait || *wait > displayLinkIdleThreshold)) {
            displayLink_->pause();
        }
        SDL_Event event;
        bool gotEvent = false;
        if (!wait) {
            gotEvent = SDL_WaitEvent(&event);
            if (!gotEvent) {
                // Shouldn't happen; don't let a broken event system spin the CPU.
                logError("SDL_WaitEvent failed: %s", SDL_GetError());
                SDL_Delay(100);
            }
        } else if (*wait <= Clock::duration::zero()) {
            gotEvent = SDL_PollEvent(&event);
        } else {
            gotEvent = SDL_WaitEventTimeout(&event, ceilMilliseconds(*wait));
        }
        if (gotEvent) {
            handleEvent(event);
            while (running_ && SDL_PollEvent(&event)) {
                handleEvent(event);
            }
        }
        if (running_ && scheduler_.frameDue(Clock::now())) {
            renderFrame();
        }
    }
}

void App::handleEvent(const SDL_Event& event)
{
    switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        running_ = false;
        return;

    case SDL_EVENT_DROP_FILE:
        if (event.drop.data) {
            openFile(event.drop.data, "drop");
        }
        return;
    case SDL_EVENT_DROP_BEGIN:
    case SDL_EVENT_DROP_POSITION: // many per second while dragging over the window
    case SDL_EVENT_DROP_TEXT:
    case SDL_EVENT_DROP_COMPLETE:
        return;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_EXPOSED:
        updateVisibility();
        break;

    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        updateContentScale();
        break;

    default:
        if (event.type == wakeEvent_) {
            wakePending_ = false;
            scheduler_.requestFrame();
            return;
        }
        if (event.type == openFileEvent.load()) {
            const std::unique_ptr<std::string> path(static_cast<std::string*>(event.user.data1));
            openFile(*path, "open dialog");
            return;
        }
        break;
    }

    ImGui_ImplSDL3_ProcessEvent(&event);
    scheduler_.noteInput();
}

void App::renderFrame()
{
    // The live-resize event watch can call in while the loop is inside SDL.
    if (rendering_ || !imguiBackends_) {
        return;
    }
    rendering_ = true;
    if (displayLink_) {
        displayLink_->resume(); // before the swap, which waits for it
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    const ui::Commands commands = mainWindow_.draw(nowPlaying_);
    ImGui::Render();

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    const ImVec4 background = ui::backgroundColor();
    gl.viewport(0, 0, width, height);
    gl.clearColor(background.x, background.y, background.z, background.w);
    gl.clear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
#ifndef NDEBUG
    if (framesRendered_ == 2) {
        saveScreenshot(width, height);
    }
#endif
    SDL_GL_SwapWindow(window_);

    const auto now = Clock::now();
    scheduler_.frameRendered(now);
    ui::scheduleImGuiFrames(scheduler_, now);
    if (++framesRendered_ == 1 && started_) {
        const auto startup = std::chrono::duration_cast<std::chrono::milliseconds>(now - *started_);
        logInfo("first frame %lld ms after start", static_cast<long long>(startup.count()));
    }
    rendering_ = false;

    if (commands.quit) {
        running_ = false;
    }
    if (commands.openFile) {
        showOpenDialog();
    }
}

void App::updateVisibility()
{
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window_);
    scheduler_.setVisible(
        (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED)) == 0);
}

void App::updateContentScale()
{
    const float scale = SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(window_));
    if (scale > 0.0f && scale != contentScale_) {
        logInfo("display content scale %.2f -> %.2f", static_cast<double>(contentScale_),
                static_cast<double>(scale));
        contentScale_ = scale;
        ui::applyTheme(contentScale_);
    }
}

void App::openFile(const std::string& path, std::string_view source, int subtune)
{
    std::error_code error;
    std::filesystem::path fsPath = pathFromUtf8(path);
    // A relative path from the command line means relative to where flipSID started;
    // later file dialogs and folder scans shouldn't depend on the working directory.
    if (fsPath.is_relative()) {
        if (std::filesystem::path absolute = std::filesystem::absolute(fsPath, error); !error) {
            fsPath = std::move(absolute);
        }
    }
    const std::string fullPath = utf8FromPath(fsPath);
    const auto status = std::filesystem::status(fsPath, error);
    if (error || !std::filesystem::exists(status)) {
        logWarn("open (%.*s): %s doesn't exist", static_cast<int>(source.size()), source.data(),
                fullPath.c_str());
    } else if (std::filesystem::is_directory(status)) {
        logInfo("open (%.*s): %s is a folder; folders get added with playlists",
                static_cast<int>(source.size()), source.data(), fullPath.c_str());
    } else {
        logInfo("open (%.*s): %s", static_cast<int>(source.size()), source.data(),
                fullPath.c_str());
    }
    if (subtune > 0) {
        logInfo("subtune %d requested", subtune);
    }

    nowPlaying_.path = fullPath;
    nowPlaying_.subtune = subtune;
    lastDirectory_ = utf8FromPath(fsPath.parent_path());
    scheduler_.requestFrame();
}

void App::showOpenDialog()
{
    if (dialogOpen.exchange(true)) {
        return;
    }
    // .mus/.str: Compute!'s Sidplayer tunes, which libsidplayfp plays too.
    static const SDL_DialogFileFilter filters[] = {
        {"SID tunes", "sid;psid;rsid;mus;str"},
        {"All files", "*"},
    };
    SDL_ShowOpenFileDialog(onOpenDialogResult, nullptr, window_, filters,
                           static_cast<int>(std::size(filters)),
                           lastDirectory_.empty() ? nullptr : lastDirectory_.c_str(), false);
}

bool SDLCALL App::watchEvent(void* userdata, SDL_Event* event)
{
    // During a live resize the OS runs its own loop and SDL sends these (on the main
    // thread) instead of returning to ours; drawing here keeps the content following the
    // window edge instead of stretching.
    if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.data1 == 1) {
        App* app = static_cast<App*>(userdata);
        app->scheduler_.noteInput();
        app->renderFrame();
    }
    return true;
}

} // namespace flipsid
