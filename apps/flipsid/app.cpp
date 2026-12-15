// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "app.h"
#include "app_menu.h"
#include "file_dialogs.h"
#include "reveal.h"
#include "window_sheet.h"

#include <flipsid/common/file_io.h>
#include <flipsid/engines/chip_presets.h>
#include <flipsid/engines/engine_settings.h>
#include <flipsid/engines/lankila_presets.h>
#include <flipsid/hardsid/windows_usb.h>
#include <flipsid/log/log.h>
#include <flipsid/player/file_name_subtune.h>
#include <flipsid/ui/context.h>
#include <flipsid/ui/floating_windows.h>
#include <flipsid/ui/fonts.h>
#include <flipsid/ui/engine_controls.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/tune_details.h>
#include <flipsid/ui/library_panels.h>
#include <flipsid/ui/search_format.h>
#include <flipsid/default_banner.h>
#include <flipsid/ui/theme.h>
#include <flipsid/version.h>

#ifdef FLIPSID_WINDOW_ICON
#include <flipsid/app_icon.h>
#endif

#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_internal.h> // FindWindowByName, FocusWindow (debug actions)
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#ifndef _WIN32
#include <pthread.h>
#include <signal.h>
#endif
#ifdef __linux__
#include <flipsid/platform/wayland_activation.h>
#endif

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace flipsid {
namespace {

// What Help > About shows, and the log's first line: the version, the build, the
// libraries it says, and the log beside the settings in `pref` (empty without them).
// Where this flipSID runs from (SDL's base path: the bundle's Resources on macOS, the
// executable's folder elsewhere), to tell one install from another (#163).
[[maybe_unused]] std::string executablePath() // used by release builds only (#163)
{
    const char* base = SDL_GetBasePath();
    return base != nullptr ? base : std::string();
}

ui::AboutView aboutViewFor(const std::string& pref)
{
    ui::AboutView view;
    view.version = versionString;
#ifdef NDEBUG
    view.build = "release";
#else
    view.build = "debug";
#endif
    const int sdl = SDL_GetVersion();
    view.libraries = "SDL " + std::to_string(SDL_VERSIONNUM_MAJOR(sdl)) + "." +
                     std::to_string(SDL_VERSIONNUM_MINOR(sdl)) + "." +
                     std::to_string(SDL_VERSIONNUM_MICRO(sdl)) + ", Dear ImGui " + ImGui::GetVersion();
    view.platform = SDL_GetPlatform();
    if (!pref.empty()) {
        view.settingsFolder = pref;
        view.logFile = pref + "logs/flipsid.log";
    }
    // The package's licenses/ (cmake/package_release.cmake), beside the app: next to the
    // executable on Windows and Linux, next to the .app on macOS (the base path is its
    // Contents/Resources/). Gone once the app is copied out of the download.
    // The base path ends in a separator, so it's "../" steps, not parent_path() (which
    // would first only drop the empty last element).
    if (const char* base = SDL_GetBasePath(); base != nullptr) {
        const std::filesystem::path folder = fileio::pathFromUtf8(base);
        for (const char* relative : {"", "../../../"}) {
            const std::filesystem::path beside = (folder / relative).lexically_normal();
            std::error_code ec;
            if (view.copyingFile.empty() && std::filesystem::is_regular_file(beside / "COPYING.txt", ec)) {
                view.copyingFile = fileio::utf8FromPath(beside / "COPYING.txt");
            }
            if (view.licensesFolder.empty() &&
                std::filesystem::is_regular_file(beside / "licenses" / "README.txt", ec)) {
                view.licensesFolder = fileio::utf8FromPath(beside / "licenses");
            }
        }
    }
    return view;
}

using Clock = ui::FrameScheduler::Clock;
using std::chrono::milliseconds;

// SDL_GetPrefPath(org, app) with an empty org: ~/Library/Application Support/flipSID,
// %APPDATA%\flipSID, ~/.local/share/flipSID (or $XDG_DATA_HOME/flipSID).
constexpr const char* prefApp = "flipSID";
constexpr const char* bundleId = "com.dahliazone.flipsid";

// Window sizes at 100 %; initVideo() scales them where window sizes are in pixels. The
// Browser and Tune Info panels need the width: at 1280 most of the Browser's names fit
// (HVSC's longest are cut, and shown whole in a tooltip), and the Engine panel still gets
// the 390 points its rows need.
constexpr int defaultWindowWidth = 1280;
constexpr int defaultWindowHeight = 800;
constexpr int minWindowWidth = 480;
constexpr int minWindowHeight = 320;

// Waits longer than this pause the display link (display_link.h); shorter ones are
// frames in quick succession, e.g. while a tooltip is pending.
constexpr auto displayLinkIdleThreshold = milliseconds(100);

// While a tune plays, the loop never waits for input without a deadline: a safety net in
// case a frame for the position display ever goes missing.
constexpr auto playingMaxWait = std::chrono::seconds(1);
constexpr auto underrunLogInterval = std::chrono::seconds(5);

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
    // The banner's texture (App::loadBanner()).
    void(APIENTRY* genTextures)(GLsizei, GLuint*) = nullptr;
    void(APIENTRY* deleteTextures)(GLsizei, const GLuint*) = nullptr;
    void(APIENTRY* bindTexture)(GLenum, GLuint) = nullptr;
    void(APIENTRY* texParameteri)(GLenum, GLenum, GLint) = nullptr;
    void(APIENTRY* pixelStorei)(GLenum, GLint) = nullptr;
    void(APIENTRY* texImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum,
                               const void*) = nullptr;

    bool load()
    {
        readPixels = reinterpret_cast<decltype(readPixels)>(SDL_GL_GetProcAddress("glReadPixels"));
        clearColor = reinterpret_cast<decltype(clearColor)>(SDL_GL_GetProcAddress("glClearColor"));
        clear = reinterpret_cast<decltype(clear)>(SDL_GL_GetProcAddress("glClear"));
        viewport = reinterpret_cast<decltype(viewport)>(SDL_GL_GetProcAddress("glViewport"));
        getString = reinterpret_cast<decltype(getString)>(SDL_GL_GetProcAddress("glGetString"));
        genTextures = reinterpret_cast<decltype(genTextures)>(SDL_GL_GetProcAddress("glGenTextures"));
        deleteTextures = reinterpret_cast<decltype(deleteTextures)>(SDL_GL_GetProcAddress("glDeleteTextures"));
        bindTexture = reinterpret_cast<decltype(bindTexture)>(SDL_GL_GetProcAddress("glBindTexture"));
        texParameteri = reinterpret_cast<decltype(texParameteri)>(SDL_GL_GetProcAddress("glTexParameteri"));
        pixelStorei = reinterpret_cast<decltype(pixelStorei)>(SDL_GL_GetProcAddress("glPixelStorei"));
        texImage2D = reinterpret_cast<decltype(texImage2D)>(SDL_GL_GetProcAddress("glTexImage2D"));
        return clearColor && clear && viewport && getString;
    }

    const char* string(GLenum name) const
    {
        const GLubyte* text = getString ? getString(name) : nullptr;
        return text ? reinterpret_cast<const char*>(text) : "?";
    }
};

GlFunctions gl;

// File dialog results arrive on whatever thread the platform's dialog uses (Windows and
// Linux: not the main one), and possibly after the App is gone, so the callback only
// touches these and the SDL event queue. The event's code says what the dialog was for:
// openDialogPurpose, importDialogPurpose, or pickerPurposes + a ui::SettingsPath. Its
// data1 is the files picked (a std::vector<std::string>, UTF-8), null without any.
std::atomic<std::uint32_t> fileDialogEvent = 0;
FileDialogGate fileDialogs;
constexpr std::uint8_t openDialogPurpose = 0;
constexpr std::uint8_t pickerPurposes = 1;
constexpr std::uint8_t importDialogPurpose = 255; // above every picker
constexpr std::uint8_t exportDialogPurpose = 254;
// The first start's and the HVSC window's folder pickers (app_hvsc.cpp): a field is
// filled, no setting is.
constexpr std::uint8_t hvscExistingPurpose = 252;
constexpr std::uint8_t hvscDownloadPurpose = 253;
constexpr std::uint8_t hvscSidPurpose = 251;

bool hvscPurpose(std::uint8_t purpose)
{
    return purpose == hvscExistingPurpose || purpose == hvscDownloadPurpose || purpose == hvscSidPurpose;
}
// For the status bar when macOS doesn't show a dialog.
constexpr const char* openDialogFailed =
    "The open dialog didn't appear. Try again, or drop a tune on the window.";
constexpr const char* pickerFailed =
    "The file dialog didn't appear. Try again, or type or paste the path.";

// A quit asked for by SIGINT/SIGTERM: nobody may be there to answer a question.
std::atomic<bool> quitBySignal = false;

#ifndef NDEBUG
// Debug builds: SIGUSR1 saves a screenshot, SIGUSR2 runs the next action from
// FLIPSID_DEBUG_ACTIONS (App::runDebugAction()). The signal thread pushes this event with
// one of the codes (there are no such signals on Windows).
std::atomic<std::uint32_t> debugSignalEvent = 0;
constexpr Sint32 debugScreenshot = 1;
constexpr Sint32 debugAction = 2;
#endif

} // namespace

std::string App::bundledRomDirectory()
{
#ifndef NDEBUG
    // Debug builds: FLIPSID_BUNDLED_ROMS=<dir> looks there instead, and an empty value
    // tests an installation they were left out of.
    if (const char* forced = SDL_getenv("FLIPSID_BUNDLED_ROMS"); forced != nullptr) {
        return findBundledRoms({forced});
    }
#endif
    // macOS: the bundle's Contents/Resources/. Windows and a build tree: the executable's
    // folder. A Linux installation: <prefix>/bin/../share/flipsid/.
    const char* base = SDL_GetBasePath();
    if (base == nullptr) {
        return {};
    }
    const std::string folder(base);
    return findBundledRoms({folder + "roms", folder + "../share/flipsid/roms"});
}

namespace {

// A settings folder other than the system's: made if needed, whole, with a trailing
// separator. Whole because the folders derived from it (the HVSC download's default, the
// documents) must be: a relative "foo" gave "foo/C64Music", which the download field
// refuses, and would mean another folder for a launch from elsewhere.
std::string ownPrefDir(const std::string& dir)
{
    namespace fs = std::filesystem;
    fs::path path(std::u8string(dir.begin(), dir.end()));
    std::error_code error;
    if (const fs::path whole = fs::absolute(path, error); !error) {
        path = whole.lexically_normal();
    }
    fs::create_directories(path, error);
    const std::u8string text = path.u8string();
    std::string result(text.begin(), text.end());
    if (result.back() != '/' && result.back() != '\\') {
        result += static_cast<char>(fs::path::preferred_separator);
    }
    return result;
}

std::string prefDir(const std::string& settingsDir)
{
    // --settings-dir: a second instance with settings of its own (#475), or a portable
    // setup.
    if (!settingsDir.empty()) {
        return ownPrefDir(settingsDir);
    }
#ifndef NDEBUG
    // Debug builds: FLIPSID_PREF_DIR=<dir> keeps settings, layout and log there instead,
    // so test runs leave the real ones alone.
    if (const char* dir = SDL_getenv("FLIPSID_PREF_DIR"); dir != nullptr && *dir != '\0') {
        return ownPrefDir(dir);
    }
#endif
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

void SDLCALL onFileDialogResult(void* userdata, const char* const* files, int)
{
    if (!files) {
        logError("%s failed: %s",
                 dialogPurpose(userdata) == openDialogPurpose     ? "open dialog"
                 : dialogPurpose(userdata) == importDialogPurpose ? "import dialog"
                 : dialogPurpose(userdata) == exportDialogPurpose ? "export dialog"
                 : hvscPurpose(dialogPurpose(userdata))         ? "hvsc: folder dialog"
                                                                  : "settings: file dialog",
                 SDL_GetError());
    }
    // An event for every result, a cancel too: the UI thread raises the window again. On
    // macOS 26 closing the sheet left flipSID active without a key window, so keys did
    // nothing until a click (SDL's ReactivateAfterDialog() doesn't restore it).
    SDL_Event event{};
    event.type = fileDialogEvent.load();
    event.user.code = dialogPurpose(userdata);
    std::vector<std::string>* picked = nullptr;
    if (files && files[0]) {
        picked = new std::vector<std::string>;
        for (const char* const* file = files; *file; ++file) {
            picked->emplace_back(*file);
        }
    }
    event.user.data1 = picked;
    if (event.type == 0 || !SDL_PushEvent(&event)) {
        delete picked;
    }
    fileDialogs.release(dialogTicket(userdata));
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
#ifndef NDEBUG
    // Hooks for checking the real UI from scripts, where nobody can press keys or capture
    // the screen: kill -USR1 takes a screenshot, kill -USR2 presses the next button of a
    // list (e.g. switches engines).
    sigaddset(&signals, SIGUSR1);
    sigaddset(&signals, SIGUSR2);
#endif
    if (pthread_sigmask(SIG_BLOCK, &signals, nullptr) != 0) {
        return; // SDL's handlers stay in charge
    }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    std::thread([signals] {
        for (int received = 0;;) {
            int number = 0;
            // macOS's sigwait() reports an interrupted wait (a debugger attaching, two
            // signals back to back) as success with no signal: that is no quit request.
            if (sigwait(&signals, &number) != 0 || number == 0) {
                continue;
            }
#ifndef NDEBUG
            if (number == SIGUSR1 || number == SIGUSR2) {
                SDL_Event event{};
                event.type = debugSignalEvent.load();
                event.user.code = number == SIGUSR1 ? debugScreenshot : debugAction;
                if (event.type != 0) {
                    SDL_PushEvent(&event);
                }
                continue;
            }
#endif
            if (++received > 1) {
                std::_Exit(128 + number);
            }
            logInfo("quit requested by signal %d", number);
            quitBySignal = true;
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
// frames have settled, and <file>-<n>.bmp on each SIGUSR1. It checks the real rendering
// (fonts at the display's density, layout) where screen capture isn't permitted, e.g.
// over SSH or from automation.
std::string screenshotPath(int number)
{
    const char* path = SDL_getenv("FLIPSID_SCREENSHOT");
    if (!path || !*path) {
        return {};
    }
    if (number == 0) {
        return path;
    }
    std::string base(path);
    if (base.size() > 4 && base.compare(base.size() - 4, 4, ".bmp") == 0) {
        base.resize(base.size() - 4);
    }
    return base + "-" + std::to_string(number) + ".bmp";
}

void saveScreenshot(const std::string& path, int width, int height)
{
    if (path.empty() || !gl.readPixels || width <= 0 || height <= 0) {
        return;
    }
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
    SDL_IOStream* file = SDL_IOFromFile(path.c_str(), "wb");
    const bool ok = file && SDL_WriteIO(file, header, sizeof(header)) == sizeof(header) &&
                    SDL_WriteIO(file, pixels.data(), pixels.size()) == pixels.size();
    if (file) {
        SDL_CloseIO(file);
    }
    if (ok) {
        logInfo("screenshot: %s (%dx%d)", path.c_str(), width, height);
    } else {
        logError("screenshot: couldn't write %s: %s", path.c_str(), SDL_GetError());
    }
}
#endif

int ceilMilliseconds(Clock::duration duration)
{
    const auto ms = std::chrono::ceil<milliseconds>(duration).count();
    return static_cast<int>(std::clamp<decltype(ms)>(ms, 1, INT_MAX));
}

long long elapsedMs(Clock::time_point since, Clock::time_point now)
{
    return static_cast<long long>(std::chrono::duration_cast<milliseconds>(now - since).count());
}

// What the self-test's UI shows: no player, no settings.
const PlayerSnapshot noPlayer;

} // namespace

App::App() = default;

App::~App()
{
    // Their threads wake the loop through SDL's event queue, so they go before SDL does.
    ultimate_.reset();
    mixers_.reset();
    stopHvsc();
    library_.reset();
    browserFilter_.reset();
    // The hardware goes silent first; the stream the player writes outlives the player.
    stopSidOut();
    stopAudio();
    releaseSidOut();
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
    const std::string pref = prefDir(commandLine.settingsDir);
    if (!pref.empty()) {
        log::init(pathFromUtf8(pref) / "logs" / "flipsid.log");
        iniPath_ = pref + "imgui.ini";
    }
    SDL_SetLogOutputFunction(routeSdlLog, nullptr);

    logInfo("%s", ui::versionLine(aboutViewFor(pref)).c_str());
    if (pref.empty()) {
        logWarn("no settings directory (%s): the window layout won't be saved", SDL_GetError());
    } else {
        logInfo("settings directory: %s", pref.c_str());
    }
    logPriorityHint();
    // Before the window and the audio device, which they describe.
    loadSettings(pref);
    if (commandLine.scripted) {
        scripted_ = commandLine.scripted;
        // Its window keeps the default layout, and doesn't save one.
        iniPath_.clear();
        if (!applyScriptedRun()) {
            log::shutdown();
            return 2;
        }
    }

    // One flipSID per settings directory (#475): a later launch hands its file to the
    // running one and quits, so a double-click doesn't open a second audio device and
    // claim the SID hardware again. A scripted run is a test and stays apart from both;
    // --new-instance and the setting make a player of its own (a test, or by choice).
    if (!pref.empty() && !commandLine.scripted && !commandLine.newInstance &&
        !settings_.multipleInstances) {
        std::string message;
        if (!commandLine.file.empty()) {
            // Relative to this launch's working directory, which the other process
            // doesn't have.
            std::error_code ec;
            std::filesystem::path file = pathFromUtf8(commandLine.file);
            if (file.is_relative()) {
                if (auto absolute = std::filesystem::absolute(file, ec); !ec) {
                    file = std::move(absolute);
                }
            }
            message = "open\t" + utf8FromPath(file) + "\t" + std::to_string(commandLine.subtune);
        }
        // Wayland (#559): the token the file manager gave this launch is the only thing
        // that lets the running window come to the front, so it goes along. Empty is a
        // valid token too, hence the pointer check. A running flipSID from before took
        // "open" by its first two fields, and raised its window for anything.
        if (const char* token = std::getenv("XDG_ACTIVATION_TOKEN"); token != nullptr) {
            message = (message.empty() ? std::string("hello") : message) + "\t" + token;
        }
        instance_ = platform::SingleInstance::claim(pathFromUtf8(pref), message, [this] { wake(); });
        if (instance_->role() == platform::SingleInstance::Role::Forwarded) {
            logInfo("another flipSID runs with these settings: handed it %s and quitting",
                    commandLine.file.empty() ? "a hello" : "the file");
            log::shutdown();
            return 0;
        }
        if (instance_->role() == platform::SingleInstance::Role::Alone) {
            logWarn("single instance: couldn't make or reach %s; running as if alone",
                    platform::SingleInstance::endpointName(pathFromUtf8(pref)).c_str());
        }
    }

    SDL_SetAppMetadata("flipSID", versionString, bundleId);
    // SDL keeps the display awake by default (a game's choice); a music player shouldn't.
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fatal(std::string("Couldn't start the video system: ") + SDL_GetError());
        return 1;
    }

    const std::uint32_t events = SDL_RegisterEvents(3);
    if (events == 0) {
        fatal("Couldn't register SDL events.");
        SDL_Quit();
        return 1;
    }
    wakeEvent_ = events;
    fileDialogEvent = events + 1;
#ifndef NDEBUG
    debugSignalEvent = events + 2;
#endif
    prefDir_ = pref;

    if (!initVideo(true, iniPath_.empty() ? nullptr : iniPath_.c_str())) {
        shutdownVideo();
        SDL_Quit();
        return 1;
    }
    SDL_AddEventWatch(watchEvent, this);

    // flipSID offers itself as an opener of .sid files (#163; the user's decision,
    // 2026-11-16: an option in "Open with", the default stays the user's) the first time
    // this executable runs: at the first start, and again from a new place (an install
    // after a build, a new version elsewhere). Not for a scripted run, which is a test.
    // Release builds only: a debug build from a build tree would register beside the
    // installed one (the same bundle id: Finder then lists two flipSIDs, and Launch
    // Services may resolve the default to the debug one). Settings > System still works.
    // Making it the default is asked once (user rule 2026-12-09), after the first start's
    // HVSC question, unless the settings file couldn't be read (it may have the answer).
#ifdef NDEBUG
    if (!pref.empty() && !commandLine.scripted) {
        // Also when the registration is gone though the settings say it was done (settings
        // copied to another computer, the registration removed; user test 2026-12-13).
        if (settings_.sidFilesRegisteredBy != executablePath()) {
            registerSidFiles("the first start from here");
        } else if (!platform::sidFilesRegistered()) {
            registerSidFiles("it wasn't registered any more");
        }
        if (!settings_.sidFilesAsked && settingsLoaded_ &&
            (*settingsLoaded_ == SettingsStore::Status::Loaded || *settingsLoaded_ == SettingsStore::Status::Missing)) {
            // Earlier flipSIDs wrote a default value of their own (unasked at first, then
            // on a claim): removed first, or the check below could count it as the user's.
            if (platform::undoUnaskedSidDefault()) {
                logInfo("SID files: removed the default value an earlier flipSID version wrote");
            }
            // Where flipSID opens them already the question has no point, and it's
            // answered for good (user rule 2026-12-10): another program taking them later
            // was the user's doing, and Settings > System still claims them.
            const platform::SidFilesDefault current = platform::sidFilesDefault();
            if (current.flipsid) {
                logInfo("SID files: flipSID opens them already (%s); not asking", current.holder.c_str());
                settings_.sidFilesAsked = true;
                settingsChanged();
            } else {
                logInfo("SID files: opened by %s; asking once", current.holder.c_str());
                sidFilesQuestionDue_ = true;
            }
        }
    }
#endif

    // The audio device and the tune come after the first frame (runLoop()): opening the
    // device takes 80-200 ms on macOS, which the window shouldn't wait for.
    if (!commandLine.file.empty()) {
        pendingOpen_ = PendingOpen{commandLine.file, commandLine.subtune};
    }

    runLoop();

    SDL_RemoveEventWatch(watchEvent, this);
    // Dialog results nobody will read.
    SDL_Event event;
    const std::uint32_t dialogType = fileDialogEvent.load();
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, dialogType, dialogType) > 0) {
        delete static_cast<std::vector<std::string>*>(event.user.data1); // onFileDialogResult()'s
    }
    // Before SDL goes: their threads wake the loop through SDL's event queue.
    instance_.reset();
    stopUltimate();
    // SID hardware is silenced at once; its service goes after the player, whose render
    // thread writes the service's stream until then (DESIGN §7.3).
    stopSidOut();
    // An update that runs is cancelled and waited for (its download goes on from there
    // next time); before the settings are saved, which get what a job that ended in the
    // wait found. The wait hides the window, so its place is noted first.
    noteWindowPlacement();
    stopHvsc();
    library_.reset();
    browserFilter_.reset();
    notePanels();
    quitting_ = true;
    saveSettings();
    stopAudio();
    releaseSidOut();
    logInfo("quit after %llu frames", static_cast<unsigned long long>(framesRendered_));
    shutdownVideo();
    SDL_Quit();
    log::shutdown();
    return exitCode_;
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

void App::setWindowIcon()
{
#ifdef FLIPSID_WINDOW_ICON
    const auto load = [](std::span<const unsigned char> png) {
        return SDL_LoadPNG_IO(SDL_IOFromConstMem(png.data(), png.size()), true);
    };
    SDL_Surface* icon = load(embedded::appIcon64);
    if (icon == nullptr) {
        logWarn("video: no window icon: %s", SDL_GetError());
        return;
    }
    // The window manager picks the size that suits it.
    if (SDL_Surface* small = load(embedded::appIcon32)) {
        SDL_AddSurfaceAlternateImage(icon, small);
        SDL_DestroySurface(small);
    }
    if (!SDL_SetWindowIcon(window_, icon)) {
        logWarn("video: couldn't set the window icon: %s", SDL_GetError());
    }
    SDL_DestroySurface(icon);
#endif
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
    SDL_WindowFlags windowFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                  SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
#ifndef NDEBUG
    // FLIPSID_LOW_DENSITY=1: a 1× framebuffer on a Retina display (macOS scales it up), so
    // the fonts rasterize at 1× as on a 1080p screen at 100 %, where their hinting shows
    // (#139). FLIPSID_SCREENSHOT then captures those pixels.
    if (const char* low = SDL_getenv("FLIPSID_LOW_DENSITY"); low != nullptr && *low == '1') {
        windowFlags &= ~SDL_WINDOW_HIGH_PIXEL_DENSITY;
        logInfo("debug: a low-density framebuffer");
    }
#endif
    if (interactive_) {
        savedWindowSize(width, height, display);
        if (savedWindowMaximized()) {
            windowFlags |= SDL_WINDOW_MAXIMIZED;
        }
    }

    window_ = SDL_CreateWindow("flipSID", width, height, windowFlags);
    if (!window_) {
        fatal(std::string("Couldn't create the window: ") + SDL_GetError());
        return false;
    }
    if (freeCloseWindowKey()) {
        logInfo("macOS menu: Cmd+W taken off Window > Close (it closes a playlist tab)");
    }
    if (interactive_) {
        restoreWindowPosition();
    }
    setWindowIcon();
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
    ui::setTextRendering(settings_.textRendering);
    if (!ui::setupContext(iniPath, contentScale_)) {
        logWarn("an embedded font failed to load; using ImGui's own");
    }
    refreshThemes();
    switchTheme(settings_.theme, false);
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
    loadBanner();

    logInfo("video: %s, OpenGL %s on %s, content scale %.2f, pixel density %.2f",
            SDL_GetCurrentVideoDriver(), gl.string(GL_VERSION), gl.string(GL_RENDERER),
            static_cast<double>(contentScale_),
            static_cast<double>(SDL_GetWindowPixelDensity(window_)));

    if (visible) {
        SDL_ShowWindow(window_);
        // Since macOS 14 SDL leaves activation to whoever launched the app (SDL issue
        // 10340). Finder and `open` do it; started as the bundle's executable (from a
        // terminal, scripts/run.sh), flipSID came up behind the terminal and last in
        // Cmd+Tab. Raising a visible window activates the app (SDL's
        // SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, on by default).
        SDL_RaiseWindow(window_);
    }
    updateVisibility();
    scheduler_.noteInput();
    return true;
}

void App::loadBanner()
{
    if (bannerTexture_ != 0 && gl.deleteTextures) {
        gl.deleteTextures(1, &bannerTexture_);
        bannerTexture_ = 0;
    }
    mainWindow_.setBanner(ImTextureID_Invalid, 0, 0);
    mainWindow_.setBannerWarning({}, {});
    bannerStatus_ = {};
    const bool themes = settings_.bannerPath.empty() && useThemeBanner_ && !themeBannerPath_.empty();
    const std::string& path = themes ? themeBannerPath_ : settings_.bannerPath;
    if (!imguiBackends_) {
        return;
    }
    if (!settings_.showBanner) {
        logInfo("banner: off");
        return;
    }
    if (!gl.genTextures || !gl.bindTexture || !gl.texParameteri || !gl.texImage2D || !gl.pixelStorei) {
        bannerStatus_ = {"OpenGL can't show images here", true};
        logWarn("banner: OpenGL has no texture functions here");
        return;
    }
    // What SDL reads itself: PNG and BMP, no image library needed. Without a path of the
    // user's, the one compiled in.
    SDL_Surface* loaded = nullptr;
    if (path.empty()) {
        const auto& png = embedded::defaultBanner;
        loaded = SDL_LoadPNG_IO(SDL_IOFromConstMem(png.data(), png.size()), true);
    } else {
        loaded = SDL_LoadPNG(path.c_str());
        if (loaded == nullptr) {
            loaded = SDL_LoadBMP(path.c_str());
        }
    }
    if (loaded == nullptr) {
        bool there = true;
        if (!path.empty()) {
            try {
                std::error_code error;
                there = std::filesystem::exists(fileio::pathFromUtf8(path), error);
            } catch (const std::exception&) {
                there = false; // a name that isn't UTF-8 (Windows) is no file either
            }
        }
        bannerStatus_ = {there ? "Can't read it: not a PNG or BMP image" : "Not there: no such file", true};
        logWarn("banner: can't read %s: %s", path.empty() ? "the built-in one" : path.c_str(),
                SDL_GetError());
        if (!themes && !path.empty()) {
            // The user's own (settings from another computer, a moved file): seen in the
            // status bar, not only in the log (#417). A theme's banner is the theme's matter.
            mainWindow_.setBannerWarning(there ? "Banner unreadable" : "Banner missing",
                                         "The banner image " + path +
                                             (there ? " isn't a PNG or BMP image." : " isn't there.") +
                                             " Click to choose another, or none, in Settings.");
        }
        return;
    }
    SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (rgba == nullptr) {
        bannerStatus_ = {"Can't convert it to RGBA", true};
        return;
    }
    GLuint texture = 0;
    gl.genTextures(1, &texture);
    gl.bindTexture(GL_TEXTURE_2D, texture);
    // Nearest: pixel graphics stay sharp-edged when scaled to the bar's height.
    gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.pixelStorei(GL_UNPACK_ROW_LENGTH, rgba->pitch / 4);
    gl.texImage2D(GL_TEXTURE_2D, 0, GL_RGBA, rgba->w, rgba->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba->pixels);
    gl.pixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    char text[64];
    std::snprintf(text, sizeof(text), "%s%d \xC3\x97 %d pixels",
                  path.empty() ? "flipSID's own, " : themes ? "the theme's, " : "", rgba->w, rgba->h);
    bannerStatus_ = {text, false};
    mainWindow_.setBanner(static_cast<ImTextureID>(texture), rgba->w, rgba->h,
                          themes ? themeBannerEdgeToEdge_ : settings_.bannerEdgeToEdge && !path.empty());
    logInfo("banner: %s, %d x %d", path.empty() ? "the built-in one" : path.c_str(), rgba->w, rgba->h);
    SDL_DestroySurface(rgba);
    bannerTexture_ = texture;
    scheduler_.requestFrame();
}

void App::shutdownVideo()
{
    if (bannerTexture_ != 0 && gl.deleteTextures && gl_) {
        gl.deleteTextures(1, &bannerTexture_);
        bannerTexture_ = 0;
    }
    if (ImGui::GetCurrentContext()) {
        if (imguiBackends_) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
            imguiBackends_ = false;
        }
        // Saves the window layout to the ini file.
        ui::destroyContext();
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

void App::startAudio()
{
    const auto start = Clock::now();
    output_ = std::make_unique<AudioOutput>();
    // Device changes are reported on miniaudio's threads; the UI polls them on its own.
    output_->setWakeCallback([this] { wake(); });
    player_ = std::make_unique<Player>(*output_);
    player_->setWakeCallback([this] { wake(); });
    applyPlayerSettings();
    // The system default, stereo, at the device's own rate if the engines can render at
    // it (48 kHz otherwise); the player renders at whatever rate the output ends up with.
    outputParams_ = AudioOutput::OpenParams{};
    outputParams_.sampleRate = 0;
    outputParams_.minNativeRate = minSampleRate;
    outputParams_.maxNativeRate = maxSampleRate;
    // The saved device; if it isn't there, the system default plays and the setting stays
    // for when it's back (DeviceNotFound).
    openOutput(settings_.outputDevice);
    logInfo("audio started in %lld ms", elapsedMs(start, Clock::now()));
}

void App::stopAudio()
{
    if (!player_) {
        return;
    }
    const AudioOutput::Stats stats = output_->stats();
    logInfo("audio: %llu frames played, %u underruns (%llu frames of silence)",
            static_cast<unsigned long long>(stats.framesPlayed), stats.underrunEvents,
            static_cast<unsigned long long>(stats.underrunFrames));
    finishDeviceStart();
    // The player first: it fades out and stops its threads, which use the output.
    player_.reset();
    output_.reset();
}

bool App::openOutput(std::string deviceId, bool nullFallback)
{
    if (deviceStartThread_.joinable()) {
        // Not through finishDeviceStart(): a failed start would open the output again
        // from inside this open.
        deviceStartThread_.join();
    }
    outputParams_.deviceId = std::move(deviceId);
    AudioOutput::OpenParams params = outputParams_;
    params.sampleRate = RatePolicy::openRate(output_->sampleRate(), rateChangeFree_);
    if (debugFailOpens_ != 0) {
        const bool once = debugFailOpens_ > 0;
        debugFailOpens_ -= once ? 1 : 0;
        if (nullFallback && openNullOutput("No audio device opens (a nulldevice debug action).")) {
            // Once: as if the machine had no device, so the next look finds them all new.
            // Always: no look, a real device is never tried.
            nullDevice_.closed();
            if (once) {
                nullDevice_.opened(Clock::now(), {});
            }
        }
        return false;
    }
    // Player::openOutput() logs the device it got, its rate, or why it failed. It starts
    // the device, which updateDeviceIdle() stops again if nothing plays.
    const bool ok = player_->openOutput(params);
    deviceIdle_.deviceOpened();
    refreshOutputInfo();
    nullDevice_.closed();
    if (ok) {
        checkDeviceRate(false);
    } else if (nullFallback && nullOutputWanted()) {
        openNullOutput(outputError_);
    }
    return ok;
}

bool App::nullOutputWanted() const
{
    return NullDevicePolicy::wanted(sidOutActive(), debugSidHardware_);
}

namespace {

// One string a device for NullDevicePolicy: its id, marked when it's the default.
std::vector<std::string> deviceKeys(const std::vector<AudioDeviceInfo>& devices)
{
    std::vector<std::string> keys;
    keys.reserve(devices.size());
    for (const AudioDeviceInfo& device : devices) {
        keys.push_back(device.id + (device.isDefault ? " (default)" : ""));
    }
    return keys;
}

} // namespace

bool App::openNullOutput(std::string reason, bool chosen)
{
    if (deviceStartThread_.joinable()) {
        deviceStartThread_.join(); // as in openOutput()
    }
    AudioOutput::OpenParams params = outputParams_;
    params.nullDevice = true;
    // The rate the stream has: the null device runs at any, and another one would make
    // the player recreate what plays. Before the first stream, AudioOutput's fallback.
    params.sampleRate = output_->sampleRate();
    const bool ok = player_->openOutput(params);
    deviceIdle_.deviceOpened();
    refreshOutputInfo();
    if (!ok) {
        nullDevice_.closed();
        return false;
    }
    silentReason_ = std::move(reason);
    if (chosen) {
        logInfo("audio output: the null device keeps the player's time (%s)", silentReason_.c_str());
    } else {
        logWarn("audio output: no audio device, so this computer is silent and the tune plays on "
                "the SID hardware only; the null device keeps the player's time (%s)",
                silentReason_.c_str());
    }
    checkDeviceRate(false); // nothing converts now: a rate change that was put off is void
    nullDevice_.opened(Clock::now(), deviceKeys(output_->enumerateDevices()));
    scheduler_.requestFrame();
    return true;
}

void App::updateNullOutput()
{
    const bool wanted = nullOutputWanted();
    if (wanted != nullWanted_) {
        nullWanted_ = wanted;
        if (wanted && !outputOpen_) {
            logInfo("audio output: SID hardware is an output and no audio device is open; "
                    "trying it again");
            openOutput(outputParams_.deviceId);
        } else if (!wanted && outputSilent_) {
            // Nothing would be heard anywhere: back to the device, or to its error.
            logInfo("audio output: no SID hardware is an output any more; closing the null device");
            openOutput(outputParams_.deviceId);
        }
    }
    // Local output off while SID hardware plays (#421): nothing needs the sound card, and
    // one that keeps dropping out would starve the hardware, which follows its clock.
    const bool byChoice = !settings_.localOutput && sidOutActive();
    if (byChoice != nullByChoice_) {
        nullByChoice_ = byChoice;
        nullDevice_.setChosen(byChoice);
        if (byChoice && outputOpen_ && !outputSilent_) {
            openNullOutput("local output is off, so no sound card is used while the SID hardware plays", true);
        } else if (!byChoice && outputSilent_) {
            logInfo("audio output: back to the sound card");
            openOutput(outputParams_.deviceId);
        }
    }
    const auto now = Clock::now();
    const bool running = output_->stats().state == AudioOutput::DeviceState::Running;
    if (const auto due = nullDevice_.probeDue(running); due && now >= *due) {
        if (nullDevice_.probed(now, deviceKeys(output_->enumerateDevices()))) {
            logInfo("audio output: the system's audio devices changed; trying %s again",
                    outputParams_.deviceId.empty() ? "the system default"
                                                   : outputParams_.deviceId.c_str());
            openOutput(outputParams_.deviceId);
        }
    }
}

void App::checkDeviceRate(bool mayReopen)
{
    const std::uint32_t stream = output_->sampleRate();
    const std::uint32_t device = activeDevice_.deviceSampleRate;
    const std::uint32_t own = AudioOutput::streamRateFor(outputParams_, device);
    switch (ratePolicy_.deviceChanged(stream, own, rateChangeFree_)) {
    case RatePolicy::Action::None:
        break;
    case RatePolicy::Action::ReopenNow:
        // An open just done was at the device's own rate already; only a reroute gets here.
        if (mayReopen) {
            logInfo("audio output: %s runs at %u Hz; reopening at that rate",
                    activeDevice_.name.c_str(), device);
            openOutput(outputParams_.deviceId);
        }
        break;
    case RatePolicy::Action::AtNextTransition:
        logInfo("audio output: %s runs at %u Hz; staying at %u Hz (miniaudio converts) until "
                "the next seek, or the next tune or subtune has started, or a stop is through, so the tune plays on",
                activeDevice_.name.c_str(), device, stream);
        break;
    }
}

void App::reopenForTransition()
{
    if (ratePolicy_.reopenBeforeTransition()) {
        logInfo("audio output: moving to the device's own rate with this transition");
        rateChangeFree_ = true; // what plays is about to be replaced anyway
        openOutput(outputParams_.deviceId);
    }
}

void App::refreshOutputInfo()
{
    // Stopped counts as open: that's the device resting while nothing plays.
    const AudioOutput::DeviceState state =
        output_ ? output_->stats().state : AudioOutput::DeviceState::Closed;
    outputOpen_ = output_ && output_->isOpen() &&
                  (state == AudioOutput::DeviceState::Running ||
                   state == AudioOutput::DeviceState::Stopped);
    activeDevice_ = outputOpen_ ? output_->activeDevice() : AudioOutput::ActiveDevice{};
    outputSilent_ = outputOpen_ && activeDevice_.null;
    if (outputOpen_) {
        outputError_.clear();
    } else if (output_ && !output_->lastError().empty()) {
        outputError_ = output_->lastError();
    } else {
        outputError_ = "The audio device stopped.";
    }
    // Asked of the system's device tree once a failure, not every frame: a HardSID that
    // started first keeps the bandwidth, opened by flipSID or not (Windows, 2026-10-27).
    const bool failed = !outputOpen_ || (outputSilent_ && !nullByChoice_);
    if (failed && !bandwidthChecked_) {
        const std::vector<std::string> rivals = hardsid::usbAudioBesideHardSid();
        bandwidthRival_ = rivals.empty() ? std::string() : rivals.front();
        if (!bandwidthRival_.empty()) {
            logWarn("audio output: %s shares its USB controller with a HardSID that runs",
                    bandwidthRival_.c_str());
        }
    } else if (!failed) {
        bandwidthRival_.clear();
    }
    bandwidthChecked_ = failed;
}

void App::updateDropoutWarning()
{
    const auto now = Clock::now();
    if (const auto at = dropouts_.changesAt(); at && *at > now) {
        scheduler_.requestFrameAt(*at);
    }
    switch (dropouts_.warning(now)) {
    case DropoutWatch::Warning::None:
        mainWindow_.setDropoutWarning({}, {});
        break;
    case DropoutWatch::Warning::AudioDropouts: {
        const std::size_t times = dropouts_.recentReroutes(now);
        std::string tooltip = "The audio device dropped out and came back " + std::to_string(times) +
                              " times in the last minute, so the sound stutters.";
        if (sidOutActive_) {
            tooltip += " A USB sound card on the HardSID's USB controller may not get enough bandwidth: "
                       "the HardSID then runs dry and slows down too.";
        }
        mainWindow_.setDropoutWarning("Audio keeps dropping out", tooltip + " Click for how to fix it.");
        break;
    }
    case DropoutWatch::Warning::SidStarved:
        mainWindow_.setDropoutWarning("HardSID keeps running dry",
                                      "The HardSID ran out of writes several times in a short while, so the "
                                      "tune stalls. Another USB device that streams on the HardSID's USB "
                                      "controller, such as a sound card or webcam, can do this. Click for how "
                                      "to fix it.");
        break;
    }
}

void App::logPriorityHint()
{
    const platform::PriorityLimits limits = platform::priorityLimits();
    if (limits.enough()) {
        return;
    }
    if (limits.realtimeRefused) {
        logWarn("priority: the limits allow real time, but the kernel refuses SCHED_FIFO (a cgroup "
                "without real-time runtime?), so flipSID's audio threads run at nice %d and a busy "
                "computer can make playback skip",
                limits.nice);
        return;
    }
    logWarn("priority: this system doesn't allow flipSID's audio threads real time, and gives them "
            "only nice %d (-11 or lower wanted), so a busy computer can make playback skip. One-time "
            "setup: add your user to a group allowed real time, e.g. on Arch 'sudo pacman -S --needed "
            "realtime-privileges' and 'sudo usermod -aG %s \"$USER\"', then restart. Other "
            "distributions: Help > Playback Priority Help...",
            limits.nice, ui::priorityGroup);
}

void App::pollOutputEvents()
{
    if (!output_) {
        return;
    }
    for (const AudioOutput::Event event : output_->pollEvents()) {
        switch (event) {
        case AudioOutput::Event::DeviceNotFound:
            logWarn("audio output: the chosen device isn't there; playing on the system default");
            // Following the default now, and the Output panel should say so.
            outputParams_.deviceId.clear();
            refreshOutputInfo();
            break;
        case AudioOutput::Event::Rerouted: {
            const auto now = Clock::now();
            dropouts_.rerouted(now);
            refreshOutputInfo();
            // miniaudio keeps the stream's rate and converts to the new device's (on
            // PulseAudio the server does, and the device's rate reads as before). While
            // they keep coming (a sound card that drops out), once a minute (#421).
            const bool flapping = dropouts_.warning(now) == DropoutWatch::Warning::AudioDropouts;
            if (!flapping || !rerouteLoggedAt_ || now - *rerouteLoggedAt_ >= std::chrono::minutes(1)) {
                const std::string more = reroutesUnlogged_ == 0 ? std::string()
                                                                : ", " + std::to_string(reroutesUnlogged_) +
                                                                      " more since the last such line";
                logInfo("audio output: rerouted to %s, which runs at %u Hz%s", activeDevice_.name.c_str(),
                        activeDevice_.deviceSampleRate, more.c_str());
                rerouteLoggedAt_ = now;
                reroutesUnlogged_ = 0;
            } else {
                ++reroutesUnlogged_;
            }
            checkDeviceRate(true);
            break;
        }
        case AudioOutput::Event::CallbackThread:
            logInfo("audio output: callback thread at %s", output_->callbackThreadPriority().c_str());
            break;
        case AudioOutput::Event::DeviceLost: {
            logWarn("audio output: %s stopped", activeDevice_.name.c_str());
            if (reopen_.deviceLost(Clock::now()) == ReopenPolicy::Action::LeaveToUser) {
                // Lost again right away: leave it to the user (Output > Try again). SID
                // hardware plays on meanwhile, through the null device.
                refreshOutputInfo();
                if (nullOutputWanted()) {
                    openNullOutput("The audio device stopped twice in a row.");
                }
                break;
            }
            const bool chosen = !outputParams_.deviceId.empty();
            if (!openOutput(outputParams_.deviceId, !chosen) && chosen) {
                logWarn("audio output: trying the system default instead");
                openOutput(std::string());
            }
            break;
        }
        }
        scheduler_.requestFrame();
    }
}

void App::runLoop()
{
    running_ = true;
    while (running_) {
        const auto now = Clock::now();
        auto wait = scheduler_.timeUntilNextFrame(now);
        // Not a frame: stopping an idle audio device is due then, visible window or not.
        if (const auto stopAt = deviceIdle_.stopDue()) {
            const Clock::duration untilIdle = std::max(*stopAt - now, Clock::duration::zero());
            wait = wait ? std::min(*wait, untilIdle) : untilIdle;
        }
        // Nor is the look for a real audio device while the null device stands in.
        if (const auto probeAt = nullDevice_.probeDue(
                output_ && output_->stats().state == AudioOutput::DeviceState::Running)) {
            const Clock::duration untilProbe = std::max(*probeAt - now, Clock::duration::zero());
            wait = wait ? std::min(*wait, untilProbe) : untilProbe;
        }
        // Nor are the Ultimate devices' waits: the emulation is held for them.
        if (ultimateWakeAt_) {
            const Clock::duration untilUltimate = std::max(*ultimateWakeAt_ - now, Clock::duration::zero());
            wait = wait ? std::min(*wait, untilUltimate) : untilUltimate;
        }
        // Nor is a scripted run's end.
        if (scriptedWakeAt_) {
            const Clock::duration untilScripted = std::max(*scriptedWakeAt_ - now, Clock::duration::zero());
            wait = wait ? std::min(*wait, untilScripted) : untilScripted;
        }
        // Nor is saving the settings.
        if (const auto untilSave = untilSettingsSave(now)) {
            wait = wait ? std::min(*wait, *untilSave) : *untilSave;
        }
        if (!wait && playing_ && scheduler_.visible()) {
            wait = playingMaxWait;
        }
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
        // Also while the window is hidden, so the log still hears about loads and errors.
        if (player_) {
            updatePlayer();
        }
        updateLibrary();
        updateHvsc();
        if (running_ && scheduler_.frameDue(Clock::now())) {
            renderFrame();
        }
        saveSettingsIfDue(Clock::now());
        if (running_ && !player_) {
            // After the first frame, like the audio device: its threads load the index
            // cache and the documents while the device opens, and started before the
            // window they held the first frame up by 50-80 ms (Debug).
            startLibrary(prefDir_);
            startAudio();
            startUltimate();
            applyMixers();
            startHvsc();
            // Before the first tune, so its session has the write tee from the start.
            applySidOutDevices();
            if (pendingOpen_) {
                openFile(pendingOpen_->path, "command line", pendingOpen_->subtune);
                pendingOpen_.reset();
            }
        }
    }
}

void App::handleEvent(const SDL_Event& event)
{
    // The mouse moves again once a drag from the file manager is over, dropped or not.
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        mainWindow_.playlistPanel().setExternalDrag(std::nullopt);
    }
    switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        requestQuit(quitBySignal);
        return;

    case SDL_EVENT_DROP_FILE:
        // Gathered until the drop is complete, so several files go in as one addition.
        if (event.drop.data) {
            droppedFiles_.emplace_back(event.drop.data);
        }
        return;
    case SDL_EVENT_DROP_POSITION: // many per second while dragging over the window
        // The playlist shows where they'd go.
        dropHovered_ = true;
        mainWindow_.playlistPanel().setExternalDrag(std::pair{event.drop.x, event.drop.y});
        scheduler_.requestFrame();
        return;
    case SDL_EVENT_DROP_COMPLETE:
        // On the playlist they're added where they were dropped; elsewhere on the window
        // they play (DESIGN §4.4).
        mainWindow_.playlistPanel().setExternalDrag(std::nullopt);
        // A drop is input: settle frames, for the popup that may open (#351).
        scheduler_.noteInput();
        if (!droppedFiles_.empty()) {
            const std::vector<std::string> files = std::exchange(droppedFiles_, {});
            if (!dropHovered_ && files.size() == 1) {
                // Handed over by the system, not dragged: Finder's double-click, `open`,
                // or a second launch on macOS (#475). As a launch with the file.
                raiseWindow();
                openFile(files.front(), "open", 0);
            } else {
                // Several handed over by the system (no position) count as dropped elsewhere.
                dropFiles(files, dropHovered_ && mainWindow_.playlistPanel().onPanel(event.drop.x, event.drop.y),
                          mainWindow_.playlistPanel().dropPlace(event.drop.x, event.drop.y),
                          std::pair{event.drop.x, event.drop.y});
            }
        }
        dropHovered_ = false;
        return;
    case SDL_EVENT_DROP_BEGIN:
        dropHovered_ = false;
        return;
    case SDL_EVENT_DROP_TEXT:
        return;

    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
    case SDL_EVENT_WINDOW_OCCLUDED:
    case SDL_EVENT_WINDOW_EXPOSED:
        updateVisibility();
        if (event.type == SDL_EVENT_WINDOW_RESTORED || event.type == SDL_EVENT_WINDOW_MAXIMIZED) {
            noteWindowPlacement();
        }
        break;

    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
        noteWindowPlacement();
        break;

    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        updateContentScale();
        break;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        // Back from the file manager, where room was made for an update: the HVSC window's
        // free space is read again, so its button comes back without a close and reopen.
        if (hvscWindow_.isOpen()) {
            probeHvsc();
        }
        // Or from Windows' Default apps, where flipSID may have been made the default.
        if (settingsWindow_.isOpen()) {
            checkSettingsPaths();
        }
        // Or from an editor, a sync tool or a friend's file copied in (#367).
        checkPlaylistFiles(true);
        break;

    default:
        if (event.type == wakeEvent_) {
            wakePending_ = false;
            if (deviceStartDone_.load(std::memory_order_acquire)) {
                finishDeviceStart();
            }
            handleInstanceMessages();
            pollOutputEvents();
            scheduler_.requestFrame();
            return;
        }
        if (event.type == fileDialogEvent.load()) {
            const std::unique_ptr<std::vector<std::string>> files(
                static_cast<std::vector<std::string>*>(event.user.data1));
            if (event.user.code == importDialogPurpose || event.user.code == exportDialogPurpose) {
                // The window and its keys back, as onFileDialogClosed() does.
                if (window_) {
                    SDL_RaiseWindow(window_);
                }
                scheduler_.noteInput();
                const auto exporting = std::exchange(exporting_, std::nullopt);
                auto exportingTune = std::exchange(exportingTune_, std::nullopt);
                if (!files) {
                    logInfo("%s dialog: closed without a file",
                            event.user.code == importDialogPurpose ? "import" : "export");
                } else if (event.user.code == importDialogPurpose) {
                    rememberFolderOf(files->front());
                    importPlaylists(*files);
                } else if (exportingTune) {
                    rememberFolderOf(files->front());
                    startTuneExport(std::move(*exportingTune), files->front());
                } else if (exporting) {
                    rememberFolderOf(files->front());
                    writePlaylistFile(exporting->playlist, exporting->fullPaths, files->front(), exporting->json);
                }
                return;
            }
            if (hvscPurpose(static_cast<std::uint8_t>(event.user.code))) {
                if (window_) {
                    SDL_RaiseWindow(window_);
                }
                scheduler_.noteInput();
                if (files) {
                    onHvscFolderPicked(event.user.code == hvscExistingPurpose   ? ui::HvscFolder::Existing
                                       : event.user.code == hvscDownloadPurpose ? ui::HvscFolder::Download
                                                                                : ui::HvscFolder::Sid,
                                       files->front());
                } else {
                    logInfo("hvsc: folder dialog closed without a folder");
                }
                return;
            }
            std::optional<ui::SettingsPath> picker;
            if (event.user.code >= pickerPurposes) {
                picker = static_cast<ui::SettingsPath>(event.user.code - pickerPurposes);
            }
            onFileDialogClosed(picker, files ? &files->front() : nullptr);
            return;
        }
#ifndef NDEBUG
        if (event.type == debugSignalEvent.load()) {
            if (event.user.code == debugScreenshot) {
                ++screenshotsRequested_;
                scheduler_.requestFrame();
            } else if (event.user.code == debugAction) {
                runDebugAction();
            }
            return;
        }
#endif
        break;
    }

    // A typed letter comes as a key and then its text; a key alone, while a text box has
    // the focus, means SDL's text input is off (the user's report, 2026-10-08).
    if (event.type == SDL_EVENT_KEY_DOWN && ImGui::GetIO().WantTextInput &&
        (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI | SDL_KMOD_ALT)) == 0 &&
        event.key.key >= SDLK_SPACE && event.key.key <= SDLK_Z) {
        keyWithoutText_ = true;
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
        keyWithoutText_ = false;
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    scheduler_.noteInput();
}

void App::checkTextInput()
{
    if (keyWithoutText_) {
        keyWithoutText_ = false;
        if (!loggedKeyWithoutText_) {
            loggedKeyWithoutText_ = true;
            logWarn("text input: a key came without its text while a text box had the focus "
                    "(SDL text input %s, keyboard focus %s)",
                    SDL_TextInputActive(window_) ? "on" : "off",
                    SDL_GetKeyboardFocus() == window_ ? "here" : "elsewhere");
        }
    }
    // The backend starts it when a text box gets the focus, but doesn't look again while
    // the same one keeps it: if anything turned it off meanwhile, typing did nothing.
    if (ImGui::GetIO().WantTextInput && SDL_GetKeyboardFocus() == window_ &&
        !SDL_TextInputActive(window_)) {
        SDL_StartTextInput(window_);
        if (!loggedTextInputOff_) {
            loggedTextInputOff_ = true;
            logWarn("text input: SDL's was off while a text box had the focus; turned it on");
        }
    }
}

#ifndef NDEBUG
void App::runDebugAction()
{
    if (!player_) {
        return;
    }
    const char* list = SDL_getenv("FLIPSID_DEBUG_ACTIONS");
    std::vector<std::string> actions;
    for (std::string_view rest = list && *list ? list : "ab"; !rest.empty();) {
        const auto comma = rest.find(',');
        actions.emplace_back(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
    }
    const std::string action = actions[static_cast<std::size_t>(debugActions_++) % actions.size()];
    logInfo("debug action (SIGUSR2): %s", action.c_str());

    // The same commands the UI would give.
    ui::Commands commands;
    if (action == "ab") {
        // Compare with the last compared profile (or the next one), then back.
        if (compareProfile_) {
            commands.endCompare = true;
        } else {
            commands.compareProfile =
                ui::compareCandidate(*profiles_, playingProfile_.profile.id, lastCompared_);
        }
    } else if (action == "draft" || action == "engine") {
        // A hand edit of the playing profile, as the Engine panel makes one: the filter
        // curve, bias or first Lankila value nudged; or the engine segment's next engine.
        if (const Profile* playing = profiles_->playable(playingProfile_.profile.id)) {
            Profile draft = *playing;
            if (action == "engine") {
                const auto next = (static_cast<std::size_t>(draft.sound.engine()) + 1) %
                                  ui::allEngines.size();
                switchEngine(draft.sound, ui::allEngines[next]);
            } else if (auto* fp = std::get_if<ReSidFpSettings>(&draft.sound.values)) {
                ReSidFpChip chip = chipValues(*fp, draft.model);
                chip.filterCurve = chip.filterCurve >= 0.9 ? 0.1 : chip.filterCurve + 0.1;
                editChip(*fp, draft.model, chip);
            } else if (auto* r = std::get_if<ReSidSettings>(&draft.sound.values)) {
                ReSidChip chip = chipValues(*r, draft.model);
                chip.bias = chip.bias >= 1000.0 ? -1000.0 : chip.bias + 250.0;
                editChip(*r, draft.model, chip);
            } else if (auto* l = std::get_if<LankilaSettings>(&draft.sound.values)) {
                if (draft.model == ChipModel::Mos8580) {
                    Lankila8580 values = l->mos8580;
                    values.k = values.k >= 15.0 ? 2.0 : values.k + 1.0;
                    editLankila8580(*l, values);
                } else {
                    Lankila6581 values = l->mos6581;
                    values.attenuation = values.attenuation >= 0.9 ? 0.2 : values.attenuation + 0.1;
                    editLankila6581(*l, values);
                }
            }
            normalize(draft);
            commands.profileDraft = std::move(draft);
        }
    } else if (action == "save") {
        commands.saveProfile = playingProfile_.profile.id;
    } else if (action == "saveas") {
        commands.saveProfileAs = ui::Commands::SaveAs{playingProfile_.profile.id,
                                                      playingProfile_.profile.name + " copy", true};
    } else if (action == "revert") {
        commands.revertProfile = playingProfile_.profile.id;
    } else if (action == "restore") {
        commands.restoreProfiles = false; // "Keep mine" for any clash
    } else if (action == "askrestore") {
        mainWindow_.askRestoreProfiles();
        scheduler_.requestFrame();
    } else if (action == "asksaveas") {
        mainWindow_.askSaveProfileAs();
        scheduler_.requestFrame();
    } else if (action == "askdelete") {
        mainWindow_.askDeleteProfile();
        scheduler_.requestFrame();
    } else if (action == "advanced") {
        mainWindow_.openAdvanced();
        scheduler_.requestFrame();
    } else if (action == "picker") {
        mainWindow_.openProfilePicker();
        scheduler_.requestFrame();
    } else if (action == "ultimate:on" || action == "ultimate:off") {
        std::vector<UltimateDeviceSettings> devices = settings_.ultimateDevices;
        for (UltimateDeviceSettings& device : devices) {
            device.active = action == "ultimate:on";
        }
        commands.ultimateDevices = std::move(devices);
    } else if (action == "usbsid:on" || action == "usbsid:off") {
        std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
        for (UsbSidDeviceSettings& device : devices) {
            device.active = action == "usbsid:on";
        }
        commands.usbSidDevices = std::move(devices);
    } else if (action == "usbsid:new" || action == "usbsid:new:uplay" || action == "usbsid:new:uno") {
        // The editor of a new entry of that model (#304).
        mainWindow_.showOutputPanel();
        mainWindow_.addUsbSidDevice(action == "usbsid:new:uplay" ? UsbSidKind::HardSidUPlay
                                    : action == "usbsid:new:uno" ? UsbSidKind::HardSidUno
                                                                 : UsbSidKind::HardSid4U);
    } else if (action.starts_with("usbsid:pitch:") || action.starts_with("usbsid:ppm:") ||
               action == "usbsid:use") {
        // The first entry's pitch option and clock offset, as the editor's Save sets them;
        // usbsid:use takes the last measurement's offer, as "Use ... ppm" and Save do.
        std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
        const std::optional<std::int32_t> offer =
            devices.empty() ? std::nullopt : describeCalibration(sidOutStatus_.test).offer;
        if (devices.empty()) {
            logWarn("debug action: no USB SID entry");
        } else if (action == "usbsid:pitch:raw" || action == "usbsid:pitch:corrected") {
            devices.front().pitch = action.ends_with("raw") ? UsbSidPitch::Raw : UsbSidPitch::Corrected;
            commands.usbSidDevices = std::move(devices);
        } else if (action.starts_with("usbsid:ppm:")) {
            devices.front().clockPpm = std::atoi(action.c_str() + 11);
            commands.usbSidDevices = std::move(devices);
        } else if (action == "usbsid:use" && offer &&
                   sidOutStatus_.test.id == devices.front().id) {
            devices.front().clockPpm = *offer;
            commands.usbSidDevices = std::move(devices);
        } else if (action == "usbsid:use") {
            logWarn("debug action: no measurement of the first entry offers a clock offset");
        } else {
            logWarn("debug action: usbsid:pitch:raw or usbsid:pitch:corrected");
        }
    } else if (action.starts_with("usbsid:playon:") || action == "usbsid:menu") {
        // The first entry's "Play on", as the status bar's menu sets it, and that menu.
        const int playOn = action == "usbsid:menu" ? 0 : std::atoi(action.c_str() + 14);
        if (settings_.usbSidDevices.empty()) {
            logWarn("debug action: no USB SID entry");
        } else if (action == "usbsid:menu") {
            mainWindow_.openUsbSidPlayOnMenu(settings_.usbSidDevices.front().id);
            scheduler_.requestFrame();
        } else if (playOn < 0 || playOn > static_cast<int>(usbSidSockets) ||
                   action.size() != 15) {
            logWarn("debug action: usbsid:playon:<n> takes 0 (automatic) or a socket from 1 "
                    "to %zu", usbSidSockets);
        } else {
            commands.usbSidPlayOn = ui::Commands::UsbSidPlayOn{
                settings_.usbSidDevices.front().id, static_cast<std::uint8_t>(playOn)};
        }
    } else if (action.starts_with("usbsid:default:")) {
        // usbsid:default:<kind>:<sockets>: the first entry's default for a kind of tune
        // ("6581", "2sid8580", ... as in settings.json), as the editor's Save sets it:
        // "4", "1+2", or "auto" for none (a comma parts the actions).
        const std::string_view rest = std::string_view(action).substr(15);
        const std::size_t colon = rest.find(':');
        const std::string_view key = rest.substr(0, colon);
        const std::string_view sockets = colon == std::string_view::npos ? "" : rest.substr(colon + 1);
        std::optional<UsbSidDefaultCase> kind;
        for (std::size_t which = 0; which < usbSidDefaultCases; ++which) {
            if (usbSidDefaultKey(static_cast<UsbSidDefaultCase>(which)) == key) {
                kind = static_cast<UsbSidDefaultCase>(which);
            }
        }
        UsbSidDefault chosen;
        std::size_t count = 0;
        bool good = kind && !sockets.empty();
        if (good && sockets != "auto") {
            for (std::size_t at = 0; at < sockets.size() && good; at += 2) {
                good = count < usbSidDefaultSids && sockets[at] >= '1'
                       && sockets[at] < static_cast<char>('1' + usbSidSockets)
                       && (at + 1 == sockets.size() || sockets[at + 1] == '+');
                if (good) {
                    chosen[count++] = std::string("#") + sockets[at];
                }
            }
            good = good && count == usbSidDefaultCount(*kind);
        }
        if (settings_.usbSidDevices.empty()) {
            logWarn("debug action: no USB SID entry");
        } else if (!good) {
            logWarn("debug action: usbsid:default:<kind>:<sockets> takes 6581, 2sid6581, "
                    "3sid6581, 8580, 2sid8580 or 3sid8580, and that many sockets (\"1+2\") "
                    "or \"auto\"");
        } else {
            std::vector<UsbSidDeviceSettings> devices = settings_.usbSidDevices;
            devices.front().defaults[static_cast<std::size_t>(*kind)] = chosen;
            commands.usbSidDevices = std::move(devices);
        }
    } else if (action == "usbsid:sleep" || action == "usbsid:wake") {
        // What the system's notices do, without putting the computer to sleep.
        logInfo("debug action: %s", action.c_str());
        if (action == "usbsid:sleep") {
            sidOutSystemSleep();
        } else {
            sidOutSystemWake();
        }
    } else if (action == "usbsid:awake") {
        debugSidOutAwake_ = !debugSidOutAwake_;
        logInfo("debug action: usbsid:awake %s", debugSidOutAwake_ ? "on" : "off");
        if (!sidOut_ && sidOutAwake_.set(debugSidOutAwake_, "Playing on SID hardware")) {
            // (With a service, updateSidOut() takes it.)
            logInfo("sid out: the hold against App Nap and idle sleep is %s",
                    debugSidOutAwake_ ? "on" : "off");
        }
    } else if (action == "usbsid:cancel") {
        commands.cancelUsbSidCalibration = true;
    } else if (action == "usbsid:measure" || action.starts_with("usbsid:measure:")) {
        // The editor's Measure for the first entry; usbsid:measure:<seconds> for another
        // length than the default.
        if (settings_.usbSidDevices.empty()) {
            logWarn("debug action: no USB SID entry");
        } else {
            sidOutCalibrateSeconds_ = action.size() > 15 ? std::atof(action.c_str() + 15) : 0.0;
            commands.calibrateUsbSid = settings_.usbSidDevices.front().id;
        }
    } else if (action == "usbsid:check" || action == "usbsid:edit" || action == "usbsid:debug" ||
               action.starts_with("usbsid:test:")) {
        // The first entry's row: its Test, its editor, its Debug window, or a socket's Test
        // in the editor.
        if (settings_.usbSidDevices.empty()) {
            logWarn("debug action: no USB SID entry");
        } else if (action == "usbsid:check") {
            commands.checkUsbSid = settings_.usbSidDevices.front().id;
        } else if (action == "usbsid:edit") {
            mainWindow_.showOutputPanel();
            mainWindow_.editUsbSidDevice(settings_.usbSidDevices.front());
        } else if (action == "usbsid:debug") {
            mainWindow_.openUsbSidDebug(settings_.usbSidDevices.front().id);
        } else if (const int socket = std::atoi(action.c_str() + 12);
                   socket >= 1 && socket <= static_cast<int>(usbSidSockets)) {
            commands.testUsbSidSocket = ui::Commands::SocketTest{
                settings_.usbSidDevices.front().id, static_cast<std::uint8_t>(socket - 1)};
        } else {
            logWarn("debug action: usbsid:test:<n> takes a socket from 1 to %zu", usbSidSockets);
        }
    } else if (action.starts_with("answer:")) {
        std::string answer = action.substr(7);
        if (answer.ends_with(":remember")) {
            answer.resize(answer.size() - 9);
            commands.ultimateRemember = true;
        }
        commands.ultimateAnswer = answer == "stop"   ? ui::UltimateAnswer::Stop
                                  : answer == "keep" ? ui::UltimateAnswer::KeepPlaying
                                                     : ui::UltimateAnswer::Cancel;
    } else if (action == "quit") {
        commands.quit = true;
    } else if (action == "textoff") {
        SDL_StopTextInput(window_); // what broke typing for the user, whatever did it
        scheduler_.requestFrame();
    } else if (action == "playlistfocus") {
        // The keys to the playlist's list, as Tab does, at the row it had.
        mainWindow_.playlistPanel().focusList();
        scheduler_.requestFrame();
    } else if (action == "playlistfilter") {
        mainWindow_.playlistPanel().focusFilter();
        scheduler_.requestFrame();
    } else if (action.starts_with("type:")) {
        // As the keyboard would: SDL's text events, in our own queue.
        logInfo("debug action: text input %s, keyboard focus %s, ImGui wants text %s",
                SDL_TextInputActive(window_) ? "on" : "off",
                SDL_GetKeyboardFocus() == window_ ? "ours" : "elsewhere",
                ImGui::GetIO().WantTextInput ? "yes" : "no");
        SDL_Event event{};
        event.type = SDL_EVENT_TEXT_INPUT;
        event.text.windowID = SDL_GetWindowID(window_);
        typed_ = action.substr(5);
        event.text.text = typed_.c_str();
        SDL_PushEvent(&event);
    } else if (action == "nulldevice:on" || action == "nulldevice:off" ||
               action == "nulldevice:once") {
        // As if no audio device opened (or one does again): the null device stands in
        // without a HardSID entry, so the path runs with no unit at hand.
        debugSidHardware_ = !action.ends_with(":off");
        debugFailOpens_ = action.ends_with(":on") ? -1 : action.ends_with(":once") ? 1 : 0;
        openOutput(outputParams_.deviceId);
    } else if (action == "status") {
        const PlayerSnapshot& s = player_->snapshot();
        const AudioOutput::Stats stats = output_->stats();
        logInfo("debug status: %s at %llu ms, clock %lld ms; %s%s, %u Hz, latency %u frames, "
                "%llu frames played, %u underruns",
                s.state == PlayState::Playing ? "playing" : "not playing",
                static_cast<unsigned long long>(s.positionMs),
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           Clock::now().time_since_epoch()).count()),
                outputOpen_ ? activeDevice_.name.c_str() : "no device",
                outputSilent_ ? " (the null device)" : "", output_->sampleRate(),
                activeDevice_.latencyFrames,
                static_cast<unsigned long long>(stats.framesPlayed), stats.underrunEvents);
    } else if (action == "output") {
        mainWindow_.showOutputPanel();
        scheduler_.requestFrame();
    } else if (action == "sidchips") {
        // The SID chips window (#315), as View > SID Chips opens it.
        mainWindow_.openSidChips();
        scheduler_.requestFrame();
    } else if (action == "filtercurves") {
        mainWindow_.openFilterCurves();
        scheduler_.requestFrame();
    } else if (action.starts_with("showtab:") || action.starts_with("showgroup:")) {
        // View > <group> > <tab> or All (#471), by the tab's label: "showtab:Playlists:off",
        // "showgroup:Browser:on" (the group that tab is in).
        const bool group = action.starts_with("showgroup:");
        const std::string rest = action.substr(group ? 10 : 8);
        const std::size_t colon = rest.rfind(':');
        const std::string label = rest.substr(0, colon);
        const bool show = colon == std::string::npos || rest.substr(colon + 1) != "off";
        for (const ui::MainWindow::TabGroup& item : mainWindow_.tabGroups()) {
            const auto found = std::ranges::find(item.labels, label);
            if (found == item.labels.end()) {
                continue;
            }
            if (group) {
                mainWindow_.showGroup(item.node, show);
            } else {
                mainWindow_.showTab(item.tabs[static_cast<std::size_t>(found - item.labels.begin())], show);
            }
        }
        scheduler_.requestFrame();
    } else if (action == "viewmenu" || action.starts_with("viewmenu:")) {
        // The View menu open, and a group's submenu in it, by a tab of it ("viewmenu:Browser").
        // By the window name: "Tune Info", "Playlists###Playlist".
        mainWindow_.openViewMenu(action.size() > 9 ? action.substr(9) : std::string());
        scheduler_.requestFrame();
    } else if (action == "stereo") {
        commands.stereo = !settings_.stereo;
    } else if (action == "clock") {
        commands.forcedClock = static_cast<ClockMode>((static_cast<int>(settings_.clock) + 1) % 3);
    } else if (action == "play" || action == "pause") {
        if ((player_->snapshot().state == PlayState::Playing) == (action == "pause")) {
            commands.playPause = true;
        }
    } else if (action == "stop") {
        commands.stop = true;
    } else if (action == "like") {
        commands.like = ui::toggledLike(player_->snapshot(), liked_.get());
    } else if (action.starts_with("seek:")) {
        // To a time in milliseconds, as the seek bar gives one.
        commands.seekMs = std::strtoull(action.c_str() + 5, nullptr, 10);
    } else if (action.starts_with("subtune:")) {
        commands.subtune = static_cast<std::uint32_t>(std::strtoul(action.c_str() + 8, nullptr, 10));
    } else if (action == "next") {
        commands.nextSubtune = true;
    } else if (action == "previous") {
        commands.previousSubtune = true;
    } else if (action == "resume") {
        // As Play or Space with nothing loaded: on from where listening stopped (#371).
        const std::string& front = mainWindow_.playlistPanel().activePlaylist();
        const PlaylistSlot* slot = slotOf(front);
        const auto playlist = playlistOf(front);
        if (const auto row = playlist ? stoppedAt(slot != nullptr ? fileIdOf(*slot) : front, *playlist)
                                      : std::nullopt) {
            commands.playEntry = ui::Commands::EntryRef{front, *row};
        } else {
            logWarn("debug action: no place to go on from in %s", front.c_str());
        }
    } else if (action == "nextentry") {
        commands.nextEntry = true; // the transport's Next while a playlist plays
    } else if (action == "previousentry") {
        commands.previousEntry = true;
    } else if (action == "open") {
        commands.openFile = true;
    } else if (action == "import") {
        commands.importPlaylist = true;
    } else if (action.starts_with("export:") || action.starts_with("exportfull:")) {
        const bool full = action.starts_with("exportfull:");
        writePlaylistFile(mainWindow_.playlistPanel().activePlaylist(), full,
                          action.substr(full ? 11 : 7));
    } else if (action.starts_with("exportjson:")) {
        writePlaylistFile(mainWindow_.playlistPanel().activePlaylist(), false, action.substr(11), true);
    } else if (action.starts_with("importfile:")) {
        importPlaylists({action.substr(11)});
    } else if (action.starts_with("playentry:")) {
        commands.playEntry = ui::Commands::EntryRef{mainWindow_.playlistPanel().activePlaylist(),
                                                    static_cast<std::size_t>(std::atoi(action.c_str() + 10))};
    } else if (action.starts_with("entrylength:")) {
        // entrylength:<row>:<ms>, 0 ms: back to the tune's own.
        const std::size_t colon = action.find(':', 12);
        const int ms = colon != std::string::npos ? std::atoi(action.c_str() + colon + 1) : 0;
        commands.setEntryLength = ui::Commands::EntryLength{
            mainWindow_.playlistPanel().activePlaylist(),
            {static_cast<std::size_t>(std::atoi(action.c_str() + 12))},
            ms > 0 ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(ms)) : std::nullopt};
    } else if (action.starts_with("entrychip:") || action.starts_with("tunechip:")) {
        // <row>:<6581, 8580 or 0>: the row's entry in the playlist in front, or its tune
        // everywhere.
        const bool entry = action.starts_with("entrychip:");
        const std::size_t at = entry ? 10 : 9;
        const std::size_t colon = action.find(':', at);
        const auto row = static_cast<std::size_t>(std::atoi(action.c_str() + at));
        const auto chip = static_cast<std::uint16_t>(
            colon != std::string::npos ? std::atoi(action.c_str() + colon + 1) : 0);
        const std::string& id = mainWindow_.playlistPanel().activePlaylist();
        const auto playlist = playlistOf(id);
        if (entry) {
            commands.setEntrySound = ui::Commands::EntrySound{id, {row}, chip, std::string()};
        } else if (playlist && row < playlist->entries.size()) {
            commands.tunes.sounds.push_back(ui::TuneSound{playlist->entries[row].md5,
                                                           playlist->entries[row].hvscPath, chip,
                                                           std::string()});
        }
    } else if (action.starts_with("tunelength:")) {
        // tunelength:<row>:<ms>: that row's song everywhere, 0 ms to take it back.
        const std::size_t colon = action.find(':', 11);
        const auto row = static_cast<std::size_t>(std::atoi(action.c_str() + 11));
        const int ms = colon != std::string::npos ? std::atoi(action.c_str() + colon + 1) : 0;
        const auto playlist = playlistOf(mainWindow_.playlistPanel().activePlaylist());
        if (playlist && row < playlist->entries.size() && playlist->entries[row].subtune != 0) {
            const PlaylistEntry& entry = playlist->entries[row];
            commands.tunes.lengths.push_back(ui::TuneLength{
                entry.md5, entry.hvscPath, entry.subtune,
                ms > 0 ? std::optional<std::uint32_t>(static_cast<std::uint32_t>(ms)) : std::nullopt});
        }
    } else if (action.starts_with("drop:")) {
        // As dropped on the playlist.
        addFilesToPlaylist({action.substr(5)}, false, std::nullopt, std::nullopt);
    } else if (action.starts_with("playlistselect:")) {
        // A row of the open playlist, as a click selects it (0-based).
        mainWindow_.playlistPanel().selectEntry(std::strtoull(action.c_str() + 15, nullptr, 10),
                                                mainWindow_.selection());
    } else if (action.starts_with("playlistmenuall:")) {
        // Cmd/Ctrl+A, then that row's right-click menu (0-based).
        mainWindow_.playlistPanel().selectAllEntries();
        mainWindow_.playlistPanel().openEntryMenu(std::strtoull(action.c_str() + 16, nullptr, 10));
    } else if (action.starts_with("playlistmenu:")) {
        // That row's right-click menu, selecting it first as a right click does (0-based).
        const std::size_t row = std::strtoull(action.c_str() + 13, nullptr, 10);
        mainWindow_.playlistPanel().selectEntry(row, mainWindow_.selection());
        mainWindow_.playlistPanel().openEntryMenu(row);
    } else if (action == "settings") {
        commands.openSettings = true;
    } else if (action.starts_with("settings:")) {
        // The Settings window on this page ("settings:System").
        checkSettingsPaths();
        settingsWindow_.openPage(action.substr(9));
    } else if (action == "about") {
        commands.openAbout = true;
    } else if (action == "hvsc") {
        openHvscWindow(); // File > HVSC…
        scheduler_.requestFrame();
    } else if (action == "hvscfolder") {
        commands.openHvscFolder = true; // Help > Open HVSC Folder
    } else if (action == "mixertest") {
        // The first mixer's Test button (#432).
        if (!settings_.mixers.empty()) {
            commands.testMixer = settings_.mixers.front().id;
        }
    } else if (action == "mixerfade") {
        // The first mixer's Fade out / Fade in button (#441), whichever it shows.
        if (!settings_.mixers.empty() && mixers_) {
            const std::string& id = settings_.mixers.front().id;
            const auto states = mixers_->states();
            const bool fadedOut = std::ranges::any_of(states, [&](const auto& s) { return s.id == id && s.userFadedOut; });
            commands.mixerUserFade = ui::Commands::MixerUserFade{id, !fadedOut};
        }
    } else if (action.starts_with("asktrash:") || action.starts_with("trash:")) {
        // Move to Trash on a file (UTF-8), as a menu gives it: asked first, or Shift-clicked.
        const std::string file = action.substr(action.find(':') + 1);
        if (action.starts_with("asktrash:")) {
            mainWindow_.askTrash({ui::TrashFile{file, file.substr(file.find_last_of("/\\") + 1)}});
        } else {
            commands.trashFiles.push_back(file);
        }
    } else if (runHvscDebugAction(action, commands)) {
        // The HVSC window's and the first start's (app_hvsc.cpp).
    } else if (action.starts_with("theme:")) {
        // View > Theme's item for the theme in this folder ("theme:" for the built-in one).
        commands.listThemes = true;
        commands.theme = action.substr(6);
    } else if (action == "edittheme") {
        commands.editTheme = true;
    } else if (action.starts_with("themesection:")) {
        // The editor's tab in front: easy, advanced, fonts, banner or metrics.
        constexpr std::string_view sections[] = {"easy", "advanced", "fonts", "banner", "metrics"};
        for (int i = 0; i < 5; ++i) {
            if (action.substr(13) == sections[i]) {
                themeEditor_.showSection(static_cast<ui::ThemeEditor::Section>(i));
            }
        }
    } else if (action.starts_with("themeaccent:")) {
        // The editor's Easy accent, as a pick would set it ("themeaccent:#rrggbb").
        if (const auto color = ui::parseHexColor(action.substr(12)); color && themeEditor_.isOpen()) {
            themeEditor_.setBase(ui::BaseColor::Accent, *color);
        }
    } else if (action.starts_with("themebanner:")) {
        // The theme banner question's answer: use, keep, and either with ":remember".
        commands.useThemeBanner = action.starts_with("themebanner:use");
        commands.themeBannerRemember = action.ends_with(":remember");
    } else if (action == "forever") {
        commands.playForever = !settings_.playForever;
    } else if (action.starts_with("browserfilter:")) {
        // The Browser's filter box, as if typed.
        mainWindow_.setBrowserFilter(action.substr(14));
        commands.browserFilter = action.substr(14);
    } else if (action.starts_with("addtoplaylist:")) {
        // A tune by HVSC path, "#<n>" after it for one subtune, "@<row>" for where it's
        // dropped (in front of that row of the tab in front; without: as a drop beside the rows).
        std::string path = action.substr(14);
        std::optional<std::size_t> before;
        if (const auto at = path.rfind('@'); at != std::string::npos) {
            before = static_cast<std::size_t>(std::atoi(path.c_str() + at + 1));
            path.resize(at);
        }
        std::uint32_t subtune = 0;
        if (const auto hash = path.rfind('#'); hash != std::string::npos) {
            subtune = static_cast<std::uint32_t>(std::atoi(path.c_str() + hash + 1));
            path.resize(hash);
        }
        const auto index = library_ ? library_->index() : nullptr;
        if (const auto tune = index ? index->findPath(path) : std::nullopt) {
            commands.addToPlaylist = ui::PlaylistAdd{{ui::playlistEntry(*index, *tune, subtune)}, before};
        } else {
            logWarn("debug action: the library has no %s", path.c_str());
        }
    } else if (action.starts_with("openplaylist:")) {
        // A playlist in a tab, by id ("liked" for Liked Songs) or name.
        const std::string wanted = action.substr(13);
        std::string id = wanted;
        for (const PlaylistSlot& slot : playlists_) {
            if (slot.playlist->name == wanted) {
                id = slot.id;
            }
        }
        mainWindow_.playlistPanel().openPlaylist(id);
        scheduler_.requestFrame();
    } else if (action == "asknewplaylist") {
        // What New Playlist in a menu does: the name first.
        mainWindow_.playlistPanel().askNewPlaylist({});
        scheduler_.requestFrame();
    } else if (action.starts_with("newplaylist:")) {
        commands.newPlaylist = ui::Commands::NewPlaylist{action.substr(12), {}};
    } else if (action.starts_with("browsermenu:")) {
        // browsermenu:<HVSC path>|<submenu>: a tune's menu in the Browser, and a submenu.
        const std::string rest = action.substr(12);
        const auto bar = rest.find('|');
        const auto index = library_ ? library_->index() : nullptr;
        if (const auto tune = index ? index->findPath(rest.substr(0, bar)) : std::nullopt) {
            mainWindow_.showInBrowser(*tune);
            mainWindow_.browserPanel().openTuneMenu(*tune, bar == std::string::npos ? std::string() : rest.substr(bar + 1));
            scheduler_.noteInput();
        }
    } else if (action == "subtunelist") {
        // The display's subtune list (#376).
        mainWindow_.openSubtuneList();
        scheduler_.noteInput();
    } else if (action.starts_with("tuneinfomenu:")) {
        // Tune Info's value menu (#378): tuneinfomenu:author, :released or :stil.
        mainWindow_.tuneInfoPanel().openValueMenu(action.substr(13));
        scheduler_.noteInput(); // a popup is hidden on its first frame, to measure it
    } else if (action.starts_with("tunemarker:")) {
        // tunemarker:<HVSC path>:<colour> (no colour: none), as the Browser's Marker menu.
        std::string path = action.substr(11);
        std::string colour;
        if (const auto colon = path.rfind(':'); colon != std::string::npos) {
            colour = path.substr(colon + 1);
            path.resize(colon);
        }
        const auto index = library_ ? library_->index() : nullptr;
        if (const auto tune = index ? index->findPath(path) : std::nullopt) {
            commands.setTuneMarker =
                ui::TuneMarkerRequest{{ui::TuneMarkerRequest::Tune{index->tune(*tune).md5, 0, path}}, colour};
        } else {
            logWarn("debug action: the library has no %s", path.c_str());
        }
    } else if (action.starts_with("marker:")) {
        // marker:<row>:<colour> (empty: none), on the tab in front's row (from 0).
        const std::size_t colon = action.find(':', 7);
        commands.setMarker = ui::Commands::SetMarker{
            mainWindow_.playlistPanel().activePlaylist(), {std::strtoull(action.c_str() + 7, nullptr, 10)},
            colon == std::string::npos ? std::string() : action.substr(colon + 1)};
    } else if (action.starts_with("removeentry:")) {
        // A row of the tab in front (from 0), as Remove would.
        commands.removeFromPlaylist = ui::Commands::PlaylistRows{
            mainWindow_.playlistPanel().activePlaylist(), {std::strtoull(action.c_str() + 12, nullptr, 10)}};
    } else if (action == "reloadplaylists") {
        commands.reloadPlaylists = true;
    } else if (action == "restoreplaylists") {
        restoreBundledPlaylistsByHand();
    } else if (action == "checkplaylists") {
        checkPlaylistFiles(true); // as the window getting focus does
    } else if (action.starts_with("outside:")) {
        // The tab in front's bar: outside:save, outside:file or outside:merge.
        using Choice = ui::Commands::OutsideChange::Choice;
        const std::string which = action.substr(8);
        commands.outsideChange = ui::Commands::OutsideChange{
            mainWindow_.playlistPanel().activePlaylist(),
            which == "file" ? Choice::UseFile : which == "merge" ? Choice::Merge : Choice::SaveAnyway};
    } else if (action.starts_with("renameplaylist:")) {
        // The tab in front, as its Rename… would.
        commands.renamePlaylist =
            ui::Commands::RenamePlaylist{mainWindow_.playlistPanel().activePlaylist(), action.substr(15)};
    } else if (action.starts_with("playentry:")) {
        // In the tab in front.
        commands.playEntry = ui::Commands::EntryRef{
            mainWindow_.playlistPanel().activePlaylist(),
            static_cast<std::size_t>(std::max(std::atoi(action.c_str() + 10) - 1, 0))};
    } else if (action.starts_with("reveal:") || action.starts_with("play:")) {
        // A tune by HVSC path: shown in the Browser, or played.
        const bool play = action.starts_with("play:");
        const std::string path = action.substr(play ? 5 : 7);
        const auto index = library_ ? library_->index() : nullptr;
        const auto tune = index ? index->findPath(path) : std::nullopt;
        if (!tune) {
            logWarn("debug action: the library has no %s", path.c_str());
        } else if (play) {
            commands.playFile = ui::PlayRequest{
                utf8FromPath(index->filePath(index->tune(*tune))), 0};
        } else {
            mainWindow_.showInBrowser(*tune);
            scheduler_.requestFrame();
        }
    } else if (action.starts_with("searchsubtunes:")) {
        // Search's n-th result (from 0) opened or closed to show its subtunes (#374).
        mainWindow_.searchPanel().toggleSubtunesOf(std::strtoull(action.c_str() + 15, nullptr, 10));
        scheduler_.requestFrame();
    } else if (action.starts_with("browsersubtunes:")) {
        // A tune's subtunes under it in the Browser (#374), by HVSC path.
        const auto index = library_ ? library_->index() : nullptr;
        if (const auto tune = index ? index->findPath(action.substr(16)) : std::nullopt) {
            mainWindow_.showInBrowser(*tune);
            mainWindow_.browserPanel().openTuneHere(*tune);
            scheduler_.requestFrame();
        }
    } else if (action.starts_with("browserplaylist:")) {
        // As the arrow of the Browser's n-th playlist row would.
        mainWindow_.browserPanel().openPlaylistHere(static_cast<std::uint32_t>(std::atoi(action.c_str() + 16)));
        scheduler_.requestFrame();
    } else if (action.starts_with("search:")) {
        // As Cmd/Ctrl+F and typing would: Search shares the Browser's tabs.
        mainWindow_.searchPanel().focus();
        mainWindow_.searchPanel().setText(action.substr(7));
    } else if (action.starts_with("filter:")) {
        library::SearchFilters filters = mainWindow_.searchPanel().query().filters;
        if (ui::applyFilterSpec(filters, action.substr(7))) {
            mainWindow_.searchPanel().setFilters(std::move(filters));
        } else {
            logWarn("debug action: not a filter: %s", action.c_str() + 7);
        }
    } else if (action.starts_with("sort:")) {
        // sort:<column>[:desc], the column as the table names it; "relevance" for none.
        static constexpr std::pair<std::string_view, library::SortKey> keys[] = {
            {"relevance", library::SortKey::Relevance}, {"title", library::SortKey::Title},
            {"author", library::SortKey::Author},       {"released", library::SortKey::Released},
            {"path", library::SortKey::Path},           {"subtunes", library::SortKey::Subtunes},
            {"length", library::SortKey::Length},       {"chip", library::SortKey::Chip},
            {"sids", library::SortKey::Sids},           {"format", library::SortKey::Format}, {"year", library::SortKey::Year},
            {"size", library::SortKey::Size},
        };
        std::string_view spec = std::string_view(action).substr(5);
        library::SearchSort sort;
        if (spec.ends_with(":desc")) {
            sort.descending = true;
            spec.remove_suffix(5);
        }
        const auto key = std::find_if(std::begin(keys), std::end(keys),
                                      [&](const auto& k) { return k.first == spec; });
        if (key != std::end(keys)) {
            sort.key = key->second;
            mainWindow_.searchPanel().setSort(sort);
        } else {
            logWarn("debug action: no column %.*s", static_cast<int>(spec.size()), spec.data());
        }
    } else if (action == "togglebrowser") {
        // What Cmd/Ctrl+B does (#407).
        const ui::LibraryView view = libraryView();
        mainWindow_.toggleBrowserSearch(view);
        scheduler_.requestFrame();
    } else if (action.starts_with("header:")) {
        // A collapsing header or tree node opened or closed: "header:Engine:Profiles:on".
        const std::string rest = action.substr(7);
        const std::size_t first = rest.find(':');
        const std::size_t last = rest.rfind(':');
        if (first == std::string::npos || last == first) {
            logWarn("debug action: header needs window:header:on|off");
        } else if (ImGuiWindow* window = ImGui::FindWindowByName(rest.substr(0, first).c_str())) {
            window->StateStorage.SetInt(window->GetID(rest.substr(first + 1, last - first - 1).c_str()),
                                        rest.substr(last + 1) == "on" ? 1 : 0);
            scheduler_.requestFrame();
        } else {
            logWarn("debug action: no window named '%s'", rest.substr(0, first).c_str());
        }
    } else if (action.starts_with("front:")) {
        // Any window by its name to the front, as a click on its tab or title would.
        if (ImGuiWindow* window = ImGui::FindWindowByName(action.c_str() + 6)) {
            ImGui::FocusWindow(window);
            scheduler_.requestFrame();
        } else {
            logWarn("debug action: no window named '%s'", action.c_str() + 6);
        }
    } else if (action == "browserfront") {
        // The Browser's tab to the front as a click on it would, to see what it followed.
        mainWindow_.browserPanel().toFront();
        scheduler_.requestFrame();
    } else if (action.starts_with("select:")) {
        mainWindow_.searchPanel().selectRow(std::strtoull(action.c_str() + 7, nullptr, 10));
    } else if (action == "playselected") {
        mainWindow_.searchPanel().playSelected();
    } else if (action == "filters") {
        mainWindow_.searchPanel().openFilters();
    } else if (action.starts_with("seek:")) {
        commands.seekMs = std::strtoull(action.c_str() + 5, nullptr, 10);
    } else if (action.starts_with("device:")) {
        // "device:default", or the first device whose name contains the rest.
        const std::string name = action.substr(7);
        if (name == "default") {
            commands.device = std::string();
        } else {
            for (const AudioDeviceInfo& device : output_->enumerateDevices()) {
                if (device.name.find(name) != std::string::npos) {
                    commands.device = device.id;
                    break;
                }
            }
            if (!commands.device) {
                logWarn("debug action: no audio device named like '%s'", name.c_str());
            }
        }
    } else {
        logWarn("unknown debug action: %s", action.c_str());
    }
    applyCommands(commands, player_->snapshot());
    scheduler_.requestFrame();
}
#endif

void App::updatePlayer()
{
    const PlayerSnapshot& snapshot = player_->snapshot();
    playing_ = snapshot.state == PlayState::Playing;
    // Free: nothing loaded; stopped, once the stop is through (a stop reports Stopped at
    // once while its fade-out still plays, changeFade, and the worker finishes it, busy;
    // reopening then cut the fade and left the session half made, 2026-11-15); or a
    // subtune heard within its first second, where the recreate replays next to nothing
    // (how a load or subtune change that fades moves the rate, see applyCommands()).
    const bool settled = !snapshot.changeFade && !snapshot.busy;
    const bool nearStart = snapshot.tuneHeard && snapshot.state == PlayState::Playing &&
                           snapshot.positionMs < 1000;
    rateChangeFree_ = !snapshot.tune ||
                      (settled && (snapshot.state == PlayState::Stopped || nearStart));
    if (ratePolicy_.reopenOnceFree(rateChangeFree_)) {
        // Stopped by an emulation failure, which sends no transition to move the rate with
        // (and Play restarts the subtune without one either); a stop that's through; or a
        // tune just started.
        logInfo("audio output: moving to the device's own rate %s",
                snapshot.state == PlayState::Stopped || !snapshot.tune ? "while stopped" : "at the tune's start");
        openOutput(outputParams_.deviceId);
    }
    pollOutputEvents();
    updateNullOutput();
    logPlayerChanges(snapshot);
    updatePlaylist(snapshot);
    updateUltimate(snapshot);
    updateMixers(snapshot);
    updateSidOut(snapshot);
    updateScriptedRun(snapshot);
    pollTuneExport();
    mainWindow_.setTuneExport(tuneExportable(snapshot), tuneExporter_.running());
    playerFrames_.setPlayingInterval(std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / std::max(settings_.playingFps, minPlayingFps))));
    playerFrames_.schedule(scheduler_, Clock::now(), snapshot, outputOpen_);
    updateDeviceIdle(snapshot);
}

void App::updateDeviceIdle(const PlayerSnapshot& s)
{
    // A start under way counts as running: the policy mustn't ask again, nor stop it.
    const bool running = deviceStartThread_.joinable() ||
                         output_->stats().state == AudioOutput::DeviceState::Running;
    switch (deviceIdle_.update(Clock::now(), running, s.state == PlayState::Playing, s.busy,
                               onBattery())) {
    case DeviceIdlePolicy::Action::Stop:
        finishDeviceStart();
        output_->stop();
        logInfo("audio output: stopped while nothing plays");
        break;
    case DeviceIdlePolicy::Action::Start:
        logInfo("audio output: starting it for the player's transition");
        startDevice();
        break;
    case DeviceIdlePolicy::Action::None:
        break;
    }
}

bool App::onBattery()
{
    const auto now = Clock::now();
    if (!powerChecked_ || now - *powerChecked_ > std::chrono::seconds(60)) {
        powerChecked_ = now;
        const SDL_PowerState state = SDL_GetPowerInfo(nullptr, nullptr);
        onBattery_ = state == SDL_POWERSTATE_ON_BATTERY;
    }
    return onBattery_;
}

void App::wakeDevice()
{
    if (output_ && deviceIdle_.startBeforeCommand()) {
        startDevice();
    }
}

void App::startDevice()
{
    if (deviceStartThread_.joinable()) {
        if (!deviceStartDone_.load(std::memory_order_acquire)) {
            return; // on its way
        }
        finishDeviceStart();
        if (output_->stats().state == AudioOutput::DeviceState::Running) {
            return;
        }
    }
    deviceStartBegan_ = Clock::now();
    deviceStartDone_.store(false, std::memory_order_relaxed);
    deviceStartThread_ = std::thread([this] {
        deviceStartOk_ = output_->start();
        deviceStartDone_.store(true, std::memory_order_release);
        wake(); // the main loop finishes the start, and shows whatever changed
    });
}

void App::finishDeviceStart()
{
    if (!deviceStartThread_.joinable()) {
        return;
    }
    deviceStartThread_.join();
    if (deviceStartOk_) {
        logInfo("audio output: started again in %lld ms", elapsedMs(deviceStartBegan_, Clock::now()));
    } else {
        // Most likely gone while stopped: open it afresh, as after a lost device.
        logWarn("audio output: %s; opening it again", output_->lastError().c_str());
        openOutput(outputParams_.deviceId);
    }
}

void App::logPlayerChanges(const PlayerSnapshot& s)
{
    const auto now = Clock::now();
    Logged& logged = logged_;

    if (s.tune != logged.tune) {
        if (s.tune) {
            const TuneInfo& t = *s.tune;
            logInfo("loaded \"%s\" by %s (%s): %s, %u subtune%s (start %u), %s, %s, md5 %s",
                    t.title.c_str(), t.author.c_str(), t.released.c_str(),
                    ui::shortFormatName(t).c_str(), t.subtunes, t.subtunes == 1 ? "" : "s",
                    t.startSubtune, ui::headerChips(t).c_str(), ui::clockName(t.clock).data(),
                    t.md5.c_str());
        }
        logged.tune = s.tune;
    }

    if (s.tune && (s.state != logged.state || s.subtune != logged.subtune)) {
        const AudioOutput::Stats stats = output_->stats();
        // Nothing audible yet (or no output): what the tune asks for.
        const std::string chips =
            s.sidCount > 0 ? ui::playingChips(s) : ui::headerChips(*s.tune);
        logInfo("%s subtune %u/%u at %s of %s%s (%s, %s; frames played %llu, underruns %u)",
                ui::stateName(s.state).data(), s.subtune, s.tune->subtunes,
                ui::formatTime(s.positionMs).c_str(), ui::formatTime(s.lengthMs).c_str(),
                s.lengthSource == LengthSource::Songlengths ? "" : " (default length)",
                chips.c_str(), ui::clockName(s.clock).data(),
                static_cast<unsigned long long>(stats.framesPlayed), stats.underrunEvents);
        logged.state = s.state;
        logged.subtune = s.subtune;
    }

    // The engine as heard: when a switch has taken over, not when it was asked for.
    if (s.tune && s.sidCount > 0 && !s.switchingEngine &&
        (!logged.engine || !sameSound(*logged.engine, s.engine))) {
        if (logged.engine && logged.engineRequested) {
            logInfo("engine: %s, heard %lld ms after the switch was asked for",
                    ui::engineSummary(s.engine).c_str(), elapsedMs(*logged.engineRequested, now));
        } else {
            logInfo("engine: %s", ui::engineSummary(s.engine).c_str());
        }
        logged.engine = s.engine;
        logged.engineRequested.reset();
    }

    // What's emulated and why, when that changes: a new tune, a forced chip, another rate.
    if (s.tune) {
        std::string emulated = ui::emulatedAs(s, profilesView(s).playing);
        if (!emulated.empty() && emulated != logged.emulatedAs) {
            logInfo("emulated as: %s", emulated.c_str());
            logged.emulatedAs = std::move(emulated);
        }
    }

    if (logged.seekRequested && !s.busy) {
        logInfo("seek: at %s after %lld ms", ui::formatTime(s.positionMs).c_str(),
                elapsedMs(*logged.seekRequested, now));
        logged.seekRequested.reset();
    }

    if (s.underrunEvents > logged.underrunEvents &&
        (!logged.lastUnderrunLog || now - *logged.lastUnderrunLog >= underrunLogInterval)) {
        logWarn("audio underruns: %u new, %u in all (%llu frames of silence)",
                s.underrunEvents - logged.underrunEvents, s.underrunEvents,
                static_cast<unsigned long long>(s.underrunFrames));
        logged.underrunEvents = s.underrunEvents;
        logged.lastUnderrunLog = now;
    }
}

ui::OutputView App::outputView() const
{
    ui::OutputView view;
    view.devices = devices_;
    view.selectedDevice = outputParams_.deviceId;
    view.open = outputOpen_;
    view.deviceName = activeDevice_.name;
    view.backend = activeDevice_.backend;
    view.sampleRate = output_ ? output_->sampleRate() : 0;
    view.deviceSampleRate = activeDevice_.deviceSampleRate;
    view.rateChangePending = ratePolicy_.pending();
    view.channels = output_ ? output_->channels() : 0;
    view.deviceChannels = activeDevice_.deviceChannels;
    view.latencyMs = view.sampleRate != 0 ? activeDevice_.latencyFrames * 1000 / view.sampleRate : 0;
    view.bufferMs = outputParams_.bufferMs;
    view.silent = outputSilent_;
    view.silentByChoice = outputSilent_ && nullByChoice_;
    view.error = outputSilent_ ? silentReason_ : outputError_;
    view.bandwidthRival = bandwidthRival_;
    view.stereo = settings_.stereo;
    view.dualSid = settings_.dualSid;
    view.dualSidSeparation = settings_.dualSidSeparation;
    if (profiles_) {
        view.profiles = profiles_.get();
        view.dualSidProfile = settings_.dualSidProfile;
        const Profile* compared = compareProfile_ ? profiles_->playable(*compareProfile_) : nullptr;
        const Profile& left = compared != nullptr ? *compared : playingProfile_.profile;
        view.playingProfileId = left.id;
        view.playingProfileName = left.name;
        const ChipModel other = left.model == ChipModel::Mos8580
                                    ? ChipModel::Mos6581
                                    : ChipModel::Mos8580;
        view.dualSidAutoName = profiles_->defaultFor(other).name;
    }
    view.fadeOut = settings_.fadeOut;
    view.fadeHeard = fadeHeard();
    view.fadeOutMs = settings_.fadeOutMs;
    view.changeFadeMs = settings_.changeFadeMs;
    fillUltimateView(view);
    fillSidOutView(view);
    fillMixerView(view);
    return view;
}

void App::renderFrame()
{
    // The live-resize event watch can call in while the loop is inside SDL.
    if (rendering_ || !imguiBackends_) {
        return;
    }
    rendering_ = true;
    // What the frame shows is read from here on; see FrameScheduler::frameRendered().
    const auto frameStart = Clock::now();
    if (displayLink_) {
        displayLink_->resume(); // before the swap, which waits for it
    }

    // Before the player starts, what the settings will give it (and a tune from the command
    // line shows as loading); the self-test has neither.
    const PlayerSnapshot& snapshot = player_         ? player_->snapshot()
                                     : interactive_ ? snapshotBeforePlayer()
                                                    : noPlayer;
    if (!subtuneNote_.empty()) {
        if (frameStart >= subtuneNoteUntil_) {
            subtuneNote_.clear();
        } else {
            scheduler_.requestFrameAt(subtuneNoteUntil_);
        }
    }
    mainWindow_.setSubtuneNote(subtuneNote_, subtuneNoteSubtune_);
    mainWindow_.setNoticeWarning(ultimateConnecting_.empty() && notice_.empty() && timedNoticeWarning_);
    if (!timedNotice_.empty()) {
        if (frameStart >= timedNoticeUntil_) {
            timedNotice_.clear();
        } else {
            scheduler_.requestFrameAt(timedNoticeUntil_);
        }
    }
    checkTextInput(); // what the last frame wanted, before the backend's own look
    updateDropoutWarning();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
#ifndef NDEBUG
    // FLIPSID_NO_HOVER=1: ImGui sees no mouse, so screenshots (scripts/promo-shots.sh)
    // don't depend on where the pointer rests: no hover, no tooltip. Nothing moves the
    // real cursor.
    static const bool noHover = [] {
        const char* v = SDL_getenv("FLIPSID_NO_HOVER");
        return v != nullptr && *v == '1';
    }();
    if (noHover) {
        ImGui::GetIO().MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
    }
#endif
    ImGui::NewFrame();
    // The self-test has no settings and asks nothing.
    const ui::HvscView hvsc = interactive_ ? hvscView() : ui::HvscView();
    if (sidFilesQuestionDue_ && !hvscAskFirstStart_) {
        sidFilesQuestionDue_ = false;
        mainWindow_.askSidFiles();
        logInfo("SID files: asking once whether flipSID opens them");
    }
    const ui::Commands commands =
        mainWindow_.draw(snapshot, outputView(),
                         !ultimateConnecting_.empty() ? ultimateConnecting_
                         : notice_.empty()            ? timedNotice_
                                                      : notice_,
                         libraryView(), profilesView(snapshot), hvsc);
    const ui::SettingsEdits settingsEdits =
        settingsWindow_.draw(settings_, settingsStatus(snapshot));
    const ui::ThemeEditorCommands themeEdits = themeEditor_.draw();
    const ui::AboutCommands aboutCommands = aboutWindow_.draw(aboutView());
    hardsidSetupWindow_.draw();
    if (priorityHelpWindow_.isOpen()) {
        const platform::PriorityLimits limits = platform::priorityLimits();
        priorityHelpWindow_.draw({limits.realtime, limits.nice, limits.realtimeRefused, priorityDistro_});
    }
    // After the others: the first start's question waits for their popups.
    const ui::HvscCommands hvscCommands = hvscWindow_.draw(hvsc);
    ui::drawFloatingWindowFrames();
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
        saveScreenshot(screenshotPath(0), width, height);
    }
    // After a few settle frames, like the first one: hover and layout changes from the
    // last input have landed by then.
    if (screenshotsRequested_ > screenshotsTaken_) {
        saveScreenshot(screenshotPath(++screenshotsTaken_), width, height);
    }
#endif
    SDL_GL_SwapWindow(window_);

    const auto now = Clock::now();
    scheduler_.frameRendered(frameStart);
    ui::scheduleImGuiFrames(scheduler_, now);
    // The next second from what this frame showed, before the loop decides how long to
    // wait; the swap alone can take a vsync or two.
    if (player_) {
        playerFrames_.schedule(scheduler_, now, snapshot, outputOpen_);
    }
    scheduleProgressFrames(now);
    if (++framesRendered_ == 1 && started_) {
        logInfo("first frame %lld ms after start", elapsedMs(*started_, now));
    }
    rendering_ = false;

    applyCommands(commands, snapshot);
    meterMixers(commands.mixerMetersShown);
    applySettingsEdits(settingsEdits, snapshot);
    applyThemeEdits(themeEdits);
    applyAboutCommands(aboutCommands);
    applyHvscCommands(hvscCommands);
    notePanels();
}

ui::AboutView App::aboutView() const
{
    return aboutViewFor(prefDir_);
}

void App::applyAboutCommands(const ui::AboutCommands& c)
{
    std::string error;
    if (c.openFolder && !openInFileManager(pathFromUtf8(*c.openFolder), error)) {
        logError("couldn't open %s in the file manager: %s", c.openFolder->c_str(), error.c_str());
    }
    if (c.reveal && !revealInFileManager(pathFromUtf8(*c.reveal), error)) {
        logError("couldn't show %s in the file manager: %s", c.reveal->c_str(), error.c_str());
    }
}

void App::noteStepLimit(int step, const PlayerSnapshot& s)
{
    const StepLimit limit = player_->stepLimit(step);
    if (limit == StepLimit::None || !s.tune) {
        return;
    }
    std::string text;
    if (limit == StepLimit::JustSongs) {
        const std::string shorter = ui::formatSongLength(settings_.skipShorterSeconds * 1000);
        text = step > 0 ? "No more songs: the subtunes after this one are shorter than " + shorter + " (Just songs)."
                        : "No songs before this one: the subtunes before it are shorter than " + shorter +
                              " (Just songs).";
    } else if (s.tune->subtunes <= 1) {
        text = "This tune has only one subtune.";
    } else {
        text = step > 0 ? "This is the tune's last subtune." : "This is the tune's first subtune.";
    }
    showTimedNotice(std::move(text), shortNoticeTime, true);
    // And a word by the subtune number, where the eye is after pressing (user request).
    const bool songs = limit == StepLimit::JustSongs;
    subtuneNote_ = s.tune->subtunes <= 1 ? "only one"
                   : step > 0            ? (songs ? "last song" : "last subtune")
                                         : (songs ? "first song" : "first subtune");
    subtuneNoteSubtune_ = s.subtune;
    subtuneNoteUntil_ = Clock::now() + shortNoticeTime;
}

void App::applyCommands(const ui::Commands& c, const PlayerSnapshot& s)
{
    if (c.quit) {
        requestQuit(false);
    }
    if (c.openFile) {
        showOpenDialog();
    }
    if (c.importPlaylist) {
        showImportDialog();
    }
    if (c.exportTune) {
        askExportTune();
    }
    if (c.cancelTuneExport) {
        tuneExporter_.cancel();
    }
    if (c.exportPlaylist) {
        askExportPlaylist(c.exportPlaylist->playlist, c.exportPlaylist->fullPaths, c.exportPlaylist->json);
    }
    if (c.openSettings) {
        checkSettingsPaths();
        settingsWindow_.open();
        scheduler_.requestFrame();
    }
    if (c.openFadeSettings) {
        checkSettingsPaths();
        settingsWindow_.openPage("Playback");
        scheduler_.requestFrame();
    }
    if (c.openSettingsAt) {
        checkSettingsPaths();
        settingsWindow_.open(*c.openSettingsAt);
        scheduler_.requestFrame();
    }
    if (c.openHvsc) {
        openHvscWindow();
    }
    if (c.openAbout) {
        aboutWindow_.open();
        scheduler_.requestFrame();
    }
    if (c.openHardsidHelp) {
        hardsidSetupWindow_.open(*c.openHardsidHelp);
        scheduler_.requestFrame();
    }
    if (c.openPriorityHelp) {
        // A few hundred bytes, once per opening: which distribution's tab to show first.
        std::string osRelease;
        std::string error;
        fileio::readWholeFile("/etc/os-release", osRelease, error, 64 * 1024);
        priorityDistro_ = ui::distroFromOsRelease(osRelease);
        priorityHelpWindow_.open();
        scheduler_.requestFrame();
    }
    if (c.openUserFolder && !prefDir_.empty()) {
        ui::AboutCommands open;
        open.openFolder = prefDir_;
        applyAboutCommands(open);
    }
    if (c.openPlaylistsFolder && !playlistsFolder_.empty()) {
        std::error_code error;
        std::filesystem::create_directories(playlistsFolder_, error);
        ui::AboutCommands open;
        open.openFolder = utf8FromPath(playlistsFolder_);
        applyAboutCommands(open);
    }
    if (c.openHvscFolder && !settings_.hvscPath.empty()) {
        ui::HvscCommands open;
        open.openFolder = settings_.hvscPath;
        applyHvscCommands(open);
    }
    if (c.openLogFolder) {
        const ui::AboutView about = aboutView();
        if (!about.logFile.empty()) {
            ui::AboutCommands open;
            open.openFolder = utf8FromPath(pathFromUtf8(about.logFile).parent_path());
            applyAboutCommands(open);
        }
    }
    if (c.openFirstStart) {
        if (hvscUpdater_ && hvscUpdater_->snapshot().job == hvsc::Updater::Job::Update) {
            // HVSC is being downloaded, and the Browser is empty until it is in place: the
            // question's answers would be dropped (one job at a time) or overtaken. The
            // window has the progress and Cancel.
            openHvscWindow();
        } else {
            // The empty Browser's button: the question again, whatever was answered before.
            hvscAskFirstStart_ = true;
            scheduler_.requestFrame();
        }
    }
    applyLibraryCommands(c);
    applyProfileCommands(c);
    applyLengthCommands(c);
    applyUltimateCommands(c);
    applyMixerCommands(c);
    applySidOutCommands(c);
    applyThemeCommands(c);
    if (c.openSidFiles) {
        answerSidFiles(*c.openSidFiles);
    }
    // What the panels change is kept for the next launch.
    if (c.volume || c.muted || c.device) {
        settings_.volume = c.volume.value_or(settings_.volume);
        settings_.muted = c.muted.value_or(settings_.muted);
        settings_.outputDevice = c.device.value_or(settings_.outputDevice);
        beforePlayer_.volume = settings_.volume;
        beforePlayer_.muted = settings_.muted;
        settingsChanged();
    }
    if (c.dualSidSeparation && *c.dualSidSeparation != settings_.dualSidSeparation) {
        settings_.dualSidSeparation = *c.dualSidSeparation;
        if (player_) {
            player_->setDualSidSeparation(settings_.dualSidSeparation);
        }
        settingsChanged();
    }
    if (c.browserFollowsSearch && *c.browserFollowsSearch != settings_.browserFollowsSearch) {
        logInfo("browser: %s Search", *c.browserFollowsSearch ? "follows" : "doesn't follow");
        settings_.browserFollowsSearch = *c.browserFollowsSearch;
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.browserFollowsPlayback && *c.browserFollowsPlayback != settings_.browserFollowsPlayback) {
        logInfo("browser: %s playback", *c.browserFollowsPlayback ? "follows" : "doesn't follow");
        settings_.browserFollowsPlayback = *c.browserFollowsPlayback;
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.markCovers && *c.markCovers != settings_.markCovers) {
        logInfo("covers: %s in the lists", *c.markCovers ? "marked" : "not marked");
        settings_.markCovers = *c.markCovers;
        settingsChanged();
        scheduler_.requestFrame();
    }
    if (c.playForever && *c.playForever != settings_.playForever) {
        logInfo("play forever: %s", *c.playForever ? "on" : "off");
        settings_.playForever = *c.playForever;
        settingsChanged();
        applySongEnd();
        scheduler_.requestFrame();
    }
    const bool playerCommand = c.playPause || c.stop || c.previousSubtune || c.nextSubtune ||
                               c.subtune || c.seekMs || c.listDevices || c.device ||
                               c.reopenOutput || c.volume || c.muted;
    if (!player_ || !playerCommand) {
        return;
    }
    // They all change what the next frame shows (the device list, the requested engine,
    // the busy state).
    scheduler_.requestFrame();
    // Whatever plays needs the device, and so does every transition, paused or not: the
    // device callback applies its flush, and until then the player stays busy.
    const bool needsDevice = (c.playPause && s.state != PlayState::Playing) || c.stop ||
                             c.previousSubtune || c.nextSubtune || c.subtune || c.seekMs;
    if (needsDevice) {
        wakeDevice();
    }
    if (c.stop || c.previousSubtune || c.nextSubtune || c.subtune) {
        logged_.seekRequested.reset(); // what the log would time is gone
    }
    // Next and previous at the last or first subtune do nothing, and say so (#399). The
    // player knows which subtune it's moving to; s.subtune is the one still heard.
    if (c.nextSubtune || c.previousSubtune) {
        noteStepLimit(c.nextSubtune ? 1 : -1, s);
    }
    const bool stepsSubtune = (c.nextSubtune && player_->canStepSubtune(1)) ||
                              (c.previousSubtune && player_->canStepSubtune(-1));
    // Only before a seek. A stop, a subtune change or a load fades the tune out first,
    // and a reopen before it recreates the session, so the change that follows finds
    // nothing heard to fade (and a stop landed on a session half made; 2026-11-15). They
    // go at the old rate, and updatePlayer() moves it once the change is through: a stop
    // once it's stopped, the others as soon as the new subtune is heard near its start,
    // where replaying it from the start costs a few tens of milliseconds. A seek has no
    // fade, and a reopen after it would replay up to the seek point.
    if (c.seekMs) {
        reopenForTransition();
    }
    // Ultimate devices can neither pause nor seek (DESIGN §7.1); the UI doesn't offer it,
    // and nothing else gets through either.
    // SID hardware does both (#310, DESIGN §7.3): the scheduler follows the player's
    // clock, so nothing here asks about it.
    const bool external = ultimateActive();
    if (c.playPause || c.stop) {
        // A playlist's pending skip past an entry that didn't play: the user decides now,
        // and Play on the tune before it mustn't jump on 5 s later (#562).
        skipAt_.reset();
    }
    if (c.playPause) {
        if (s.state == PlayState::Playing) {
            if (external) {
                logInfo("pause: off while an Ultimate device plays");
            } else {
                player_->pause();
            }
        } else {
            player_->play();
        }
    }
    if (c.stop) {
        player_->stop();
    }
    if (c.previousSubtune) {
        player_->previousSubtune();
    }
    if (c.nextSubtune) {
        player_->nextSubtune();
    }
    if (c.subtune) {
        player_->selectSubtune(*c.subtune);
    }
    // A new start on the devices: the emulation waits for them (updateUltimate()).
    if ((c.playPause && s.state != PlayState::Playing) || stepsSubtune || c.subtune) {
        holdForUltimate();
    }
    if (c.seekMs && external) {
        logInfo("seek: off while an Ultimate device plays");
    } else if (c.seekMs) {
        logInfo("seek: to %s", ui::formatTime(*c.seekMs).c_str());
        logged_.seekRequested = Clock::now();
        player_->seek(*c.seekMs);
    }
    if (c.listDevices) {
        devices_ = output_->enumerateDevices();
        if (devices_.empty() && !output_->lastError().empty()) {
            logWarn("audio devices: %s", output_->lastError().c_str());
        }
    }
    if (c.device) {
        logInfo("audio output: switching to %s",
                c.device->empty() ? "the system default" : c.device->c_str());
        openOutput(*c.device);
    }
    if (c.reopenOutput) {
        openOutput(outputParams_.deviceId);
    }
    if (c.volume) {
        player_->setVolume(*c.volume);
    }
    if (c.muted) {
        player_->setMuted(*c.muted);
    }
}

void App::updateVisibility()
{
    const SDL_WindowFlags flags = SDL_GetWindowFlags(window_);
    SDL_WindowFlags unseen = SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED;
#ifndef NDEBUG
    // Scripted screenshots: another app's window over this one mustn't stop the frames.
    if (!screenshotPath(0).empty()) {
        unseen &= ~SDL_WINDOW_OCCLUDED;
    }
#endif
    scheduler_.setVisible((flags & unseen) == 0);
    if (!scheduler_.visible()) {
        meterMixers(false); // no frame says so while it's unseen
    }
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

void App::handleInstanceMessages()
{
    if (!instance_) {
        return;
    }
    for (const std::string& message : instance_->takeMessages()) {
        // "open\t<path>\t<subtune>[\t<token>]", "hello\t<token>", or nothing: a launch
        // without a file. The token is the launch's XDG_ACTIVATION_TOKEN (#559).
        std::vector<std::string_view> fields;
        for (std::size_t start = 0;;) {
            const std::size_t tab = message.find('\t', start);
            fields.emplace_back(std::string_view(message).substr(start, tab - start));
            if (tab == std::string::npos) {
                break;
            }
            start = tab + 1;
        }
        if (fields[0] == "open" && fields.size() >= 2) {
            raiseWindow(fields.size() >= 4 ? std::string(fields[3]) : std::string());
            const std::string path(fields[1]);
            int subtune = 0;
            if (fields.size() >= 3) {
                subtune = std::clamp(std::atoi(std::string(fields[2]).c_str()), 0, maxSubtune);
            }
            logInfo("another launch handed over %s (subtune %d)", path.c_str(), subtune);
            if (!path.empty()) {
                openFile(path, "another launch", subtune);
            }
        } else if (message.empty() || (fields[0] == "hello" && fields.size() == 2)) {
            logInfo("another launch without a file: the window to the front");
            raiseWindow(fields.size() == 2 ? std::string(fields[1]) : std::string());
        } else {
            raiseWindow();
            logWarn("another launch sent something unexpected (%zu bytes); ignored", message.size());
        }
    }
}

void App::raiseWindow(const std::string& activationToken)
{
    if (window_ == nullptr) {
        return;
    }
    if ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0) {
        SDL_RestoreWindow(window_);
    }
    scheduler_.noteInput();
#ifdef __linux__
    // Wayland raises a window only with a token from what the user acted on: SDL's own
    // request is refused while another app has the focus (#559), so a launch's token
    // goes first.
    if (!activationToken.empty() && SDL_strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
        const SDL_PropertiesID props = SDL_GetWindowProperties(window_);
        void* display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        void* surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
        if (platform::activateWaylandSurface(display, surface, activationToken)) {
            logInfo("window: activated with the launch's token");
            return;
        }
        logWarn("window: couldn't hand the launch's token to the compositor; raising as before");
    }
#else
    (void)activationToken;
#endif
    SDL_RaiseWindow(window_);
}

void App::openFile(const std::string& path, std::string_view source, int subtune,
                   bool rememberFolder)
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
    scheduler_.requestFrame();
    // Opened, dropped or from the command line: the library's, unless a list says otherwise.
    playingList_ = ui::PlayList::Library;
    refreshSidOutChoices();
    // Before the load, so the tune gets it at once; none unless a playlist entry has one.
    setEntryOverrides(std::exchange(nextEntryOverrides_, std::nullopt));
    // A whole tune, as the playlist plays them: all its subtunes, or only its start one.
    if (advanceSubtunes_ != settings_.playModes.allSubtunes) {
        advanceSubtunes_ = settings_.playModes.allSubtunes;
        applySongEnd();
    }
    if (std::filesystem::is_directory(fsPath, error)) {
        logInfo("open (%.*s): %s is a folder; folders get added with playlists",
                static_cast<int>(source.size()), source.data(), fullPath.c_str());
        notice_ = "Folders can't be opened yet: they come with playlists.";
        return;
    }
    // "Commando.3.sid" asks for subtune 3 (#208), unless one was asked for as such. The
    // worker checks it against the tune.
    std::uint32_t request = static_cast<std::uint32_t>(std::max(subtune, 0));
    SubtuneSource requestSource = SubtuneSource::Caller;
    if (request == 0) {
        if (const std::optional<std::uint32_t> named = subtuneFromFileName(fullPath)) {
            request = *named;
            requestSource = SubtuneSource::FileName;
        }
    }
    std::string requestText;
    if (requestSource == SubtuneSource::FileName) {
        requestText = ", subtune " + std::to_string(request) + " from the file name";
    } else if (request > 0) {
        requestText = ", subtune " + std::to_string(request);
    }
    logInfo("open (%.*s): %s%s", static_cast<int>(source.size()), source.data(), fullPath.c_str(),
            requestText.c_str());
    notice_.clear();
    logged_.seekRequested.reset();
    if (rememberFolder) {
        rememberFolderOf(fullPath);
    }
    // A missing or bad file shows up as the player's error, and what plays keeps playing.
    if (!player_) {
        // Before the first frame (the player comes after it): a file Finder or `open`
        // handed over at launch arrives this early (#163). Played once the player is up,
        // as the command line's file is.
        pendingOpen_ = PendingOpen{fullPath, subtune};
        return;
    }
    wakeDevice();
    // No reopenForTransition(): a load fades first; see applyCommands().
    player_->load(fullPath, request, requestSource);
    holdForUltimate();
}

void App::rememberFolderOf(const std::string& file)
{
    lastDirectory_ = utf8FromPath(pathFromUtf8(file).parent_path());
    if (lastDirectory_ != settings_.lastDirectory) {
        settings_.lastDirectory = lastDirectory_;
        settingsChanged();
    }
}

void App::showOpenDialog()
{
    // .mus/.str: Compute!'s Sidplayer tunes, which libsidplayfp plays too.
    static const SDL_DialogFileFilter filters[] = {
        {"SID tunes", "sid;psid;rsid;mus;str"},
        {"All files", "*"},
    };
    showFileDialog(std::nullopt, false, filters, static_cast<int>(std::size(filters)),
                   dialogFolder(lastDirectory_));
}

void App::showImportDialog()
{
    static const SDL_DialogFileFilter filters[] = {
        {"Playlists", "m3u;m3u8;json"},
        {"All files", "*"},
    };
    showFileDialog(std::nullopt, false, filters, static_cast<int>(std::size(filters)),
                   dialogFolder(lastDirectory_), DialogUse::ImportPlaylists);
}

void App::showFileDialog(std::optional<ui::SettingsPath> picker, bool folder,
                         const SDL_DialogFileFilter* filters, int filterCount,
                         const std::string& start, DialogUse use)
{
    const bool hvscFolder = use == DialogUse::HvscExisting || use == DialogUse::HvscDownload ||
                            use == DialogUse::HvscSid;
    const char* what = picker                             ? "settings: file dialog"
                       : hvscFolder                        ? "hvsc: folder dialog"
                       : use == DialogUse::ImportPlaylists ? "import dialog"
                       : use == DialogUse::ExportPlaylist || use == DialogUse::ExportTune
                           ? "export dialog"
                           : "open dialog";
    if (notice_ == openDialogFailed || notice_ == pickerFailed) {
        notice_.clear(); // this try replaces the last one's
    }
    FileDialogGate::Ticket ticket = fileDialogs.open();
    if (ticket == FileDialogGate::none) {
        // macOS can tell whether the dialog holding the gate is really showing.
        if (windowHasSheet(window_) != false) {
            logInfo("%s: another file dialog is still open", what);
            return;
        }
        logWarn("%s: the last file dialog never reported back and isn't showing; "
                "opening this one", what);
        fileDialogs.release(fileDialogs.holder());
        ticket = fileDialogs.open();
        if (ticket == FileDialogGate::none) {
            return;
        }
    }
    const std::uint8_t purpose =
        picker ? static_cast<std::uint8_t>(pickerPurposes + static_cast<std::uint8_t>(*picker))
        : use == DialogUse::ImportPlaylists ? importDialogPurpose
        : use == DialogUse::ExportPlaylist  ? exportDialogPurpose
        : use == DialogUse::ExportTune      ? exportDialogPurpose
        : use == DialogUse::HvscExisting    ? hvscExistingPurpose
        : use == DialogUse::HvscDownload    ? hvscDownloadPurpose
        : use == DialogUse::HvscSid         ? hvscSidPurpose
                                            : openDialogPurpose;
    void* userdata = packDialogUserdata(ticket, purpose);
    const char* location = start.empty() ? nullptr : start.c_str();
    if (folder) {
        SDL_ShowOpenFolderDialog(onFileDialogResult, userdata, window_, location, false);
    } else if (use == DialogUse::ExportPlaylist || use == DialogUse::ExportTune) {
        SDL_ShowSaveFileDialog(onFileDialogResult, userdata, window_, filters, filterCount, location);
    } else {
        SDL_ShowOpenFileDialog(onFileDialogResult, userdata, window_, filters, filterCount,
                               location, use == DialogUse::ImportPlaylists);
    }
    // SDL reports its own failures by calling back at once, which has released the gate.
    // macOS attaches the sheet before the call returns; with none attached, AppKit couldn't
    // show the panel ("Unable to display open panel" in the system log) and no result will
    // ever come.
    if (fileDialogs.holds(ticket) && windowHasSheet(window_) == false) {
        fileDialogs.release(ticket);
        logError("%s: macOS didn't show the file dialog (see \"Unable to display\" in the "
                 "system log)", what);
        notice_ = picker || hvscFolder ? pickerFailed : openDialogFailed; // both have a field to type in
        scheduler_.requestFrame();
    }
}

void App::onFileDialogClosed(std::optional<ui::SettingsPath> picker, const std::string* path)
{
    if (window_) {
        SDL_RaiseWindow(window_);
    }
    scheduler_.noteInput();
    if (picker) {
        if (path) {
            onSettingsPicked(*picker, *path);
        }
    } else if (path) {
        openFile(*path, "open dialog");
    } else {
        logInfo("open dialog: closed without a file");
    }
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
