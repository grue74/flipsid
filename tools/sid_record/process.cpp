// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "process.h"

#include <flipsid/common/file_io.h>

#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace flipsid::record {

std::string describeCommand(const std::vector<std::string>& argv)
{
    std::string out;
    for (const std::string& arg : argv) {
        if (!out.empty()) {
            out += ' ';
        }
        const bool quote = arg.empty() || arg.find_first_of(" \t\"") != std::string::npos;
        out += quote ? "\"" + arg + "\"" : arg;
    }
    return out;
}

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& text)
{
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// As the C runtime splits a command line again (CommandLineToArgvW's rules): backslashes
// are literal except before a quote, where they're doubled.
void appendQuoted(std::wstring& line, const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        line += arg;
        return;
    }
    line += L'"';
    for (auto it = arg.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            line.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            line.append(backslashes * 2 + 1, L'\\');
        } else {
            line.append(backslashes, L'\\');
        }
        line += *it;
    }
    line += L'"';
}

std::string lastError(const char* what)
{
    const DWORD code = GetLastError();
    char* text = nullptr;
    FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<char*>(&text), 0, nullptr);
    std::string message = std::string(what) + ": " + (text ? text : "error " + std::to_string(code));
    LocalFree(text);
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.pop_back();
    }
    return message;
}

bool spawn(const std::vector<std::string>& argv, DWORD flags, HANDLE output, PROCESS_INFORMATION& info,
           std::string& error)
{
    std::wstring line;
    for (const std::string& arg : argv) {
        if (!line.empty()) {
            line += L' ';
        }
        appendQuoted(line, widen(arg));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (output != nullptr) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = output;
        startup.hStdError = output;
    }
    const std::wstring program = widen(argv.front());
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, output != nullptr ? TRUE : FALSE,
                        flags | CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup, &info)) {
        error = lastError(("can't start " + argv.front()).c_str());
        return false;
    }
    CloseHandle(info.hThread);
    return true;
}

} // namespace

struct Process::Impl {
    HANDLE process = nullptr;
    DWORD pid = 0;
};

Process::Process() : impl_(std::make_unique<Impl>()) {}

Process::~Process()
{
    if (running()) {
        terminate();
    }
    if (impl_->process != nullptr) {
        CloseHandle(impl_->process);
    }
}

bool Process::start(const std::vector<std::string>& argv, const Options& options, std::string& error)
{
    if (argv.empty()) {
        error = "no program";
        return false;
    }
    HANDLE output = nullptr;
    if (!options.outputFile.empty()) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        output = CreateFileW(options.outputFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output == INVALID_HANDLE_VALUE) {
            error = lastError("can't create the player's log");
            return false;
        }
    }
    PROCESS_INFORMATION info{};
    const bool ok = spawn(argv, options.newConsole ? CREATE_NEW_CONSOLE : 0, output, info, error);
    if (output != nullptr) {
        CloseHandle(output);
    }
    if (!ok) {
        return false;
    }
    impl_->process = info.hProcess;
    impl_->pid = info.dwProcessId;
    return true;
}

std::optional<int> Process::wait(std::chrono::milliseconds timeout)
{
    if (impl_->process == nullptr) {
        return std::nullopt;
    }
    if (WaitForSingleObject(impl_->process, static_cast<DWORD>(timeout.count())) != WAIT_OBJECT_0) {
        return std::nullopt;
    }
    DWORD code = 0;
    GetExitCodeProcess(impl_->process, &code);
    return static_cast<int>(code);
}

bool Process::running()
{
    return impl_->process != nullptr && WaitForSingleObject(impl_->process, 0) == WAIT_TIMEOUT;
}

void Process::requestQuit()
{
    EnumWindows(
        [](HWND window, LPARAM pid) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == static_cast<DWORD>(pid)) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
            return TRUE;
        },
        static_cast<LPARAM>(impl_->pid));
}

void Process::terminate()
{
    if (impl_->process != nullptr) {
        TerminateProcess(impl_->process, 1);
        WaitForSingleObject(impl_->process, 5000);
    }
}

bool Process::sendEscape(std::string& error)
{
    PROCESS_INFORMATION info{};
    const std::vector<std::string> argv = {fileio::utf8FromPath(ownExecutable()), "send-escape",
                                           std::to_string(impl_->pid)};
    if (!spawn(argv, DETACHED_PROCESS, nullptr, info, error)) {
        return false;
    }
    const bool ended = WaitForSingleObject(info.hProcess, 5000) == WAIT_OBJECT_0;
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    if (!ended || code != 0) {
        error = "couldn't type Escape into the player's console";
        return false;
    }
    return true;
}

long Process::pid() const
{
    return static_cast<long>(impl_->pid);
}

int sendEscapeToConsoleOf(long pid)
{
    FreeConsole();
    if (!AttachConsole(static_cast<DWORD>(pid))) {
        return 1;
    }
    HANDLE input = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        return 1;
    }
    INPUT_RECORD records[2]{};
    for (int i = 0; i < 2; ++i) {
        records[i].EventType = KEY_EVENT;
        KEY_EVENT_RECORD& key = records[i].Event.KeyEvent;
        key.bKeyDown = i == 0 ? TRUE : FALSE;
        key.wRepeatCount = 1;
        key.wVirtualKeyCode = VK_ESCAPE;
        key.wVirtualScanCode = static_cast<WORD>(MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC));
        key.uChar.UnicodeChar = 0x1B;
    }
    DWORD written = 0;
    const BOOL ok = WriteConsoleInputW(input, records, 2, &written);
    CloseHandle(input);
    FreeConsole();
    return ok && written == 2 ? 0 : 1;
}

std::filesystem::path ownExecutable()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

#else

struct Process::Impl {
    pid_t pid = -1;
    std::optional<int> exitCode;
};

Process::Process() : impl_(std::make_unique<Impl>()) {}

Process::~Process()
{
    if (running()) {
        terminate();
    }
}

bool Process::start(const std::vector<std::string>& argv, const Options& options, std::string& error)
{
    if (argv.empty()) {
        error = "no program";
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    std::string output;
    if (!options.outputFile.empty()) {
        output = options.outputFile.string();
        posix_spawn_file_actions_addopen(&actions, 1, output.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&actions, 1, 2);
    }
    std::vector<char*> args;
    for (const std::string& arg : argv) {
        args.push_back(const_cast<char*>(arg.c_str()));
    }
    args.push_back(nullptr);
    pid_t pid = -1;
    const int result = posix_spawn(&pid, argv.front().c_str(), &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (result != 0) {
        error = "can't start " + argv.front() + ": error " + std::to_string(result);
        return false;
    }
    impl_->pid = pid;
    impl_->exitCode.reset();
    return true;
}

std::optional<int> Process::wait(std::chrono::milliseconds timeout)
{
    if (impl_->exitCode || impl_->pid < 0) {
        return impl_->exitCode;
    }
    const auto end = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        int status = 0;
        if (waitpid(impl_->pid, &status, WNOHANG) == impl_->pid) {
            impl_->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            return impl_->exitCode;
        }
        if (std::chrono::steady_clock::now() >= end) {
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

bool Process::running()
{
    return impl_->pid >= 0 && !wait(std::chrono::milliseconds(0));
}

void Process::requestQuit()
{
    if (running()) {
        kill(impl_->pid, SIGTERM);
    }
}

void Process::terminate()
{
    if (running()) {
        kill(impl_->pid, SIGKILL);
        wait(std::chrono::milliseconds(5000));
    }
}

bool Process::sendEscape(std::string& error)
{
    error = "sending Escape to a player is Windows only (as acid64c is)";
    return false;
}

long Process::pid() const
{
    return static_cast<long>(impl_->pid);
}

int sendEscapeToConsoleOf(long)
{
    return 1;
}

std::filesystem::path ownExecutable()
{
#ifdef __APPLE__
    char path[4096];
    std::uint32_t size = sizeof(path);
    return _NSGetExecutablePath(path, &size) == 0 ? std::filesystem::path(path) : std::filesystem::path();
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error);
#endif
}

#endif

} // namespace flipsid::record
