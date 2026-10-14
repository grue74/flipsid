// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/log/log.h>
#include <flipsid/version.h>

#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace flipsid {
namespace log {
namespace {

struct State {
    std::mutex mutex;
    std::FILE* file = nullptr;
    std::filesystem::path path;
    bool echo = true;
};

// Never destroyed: static destructors (or other threads during exit) may still log, and
// every line is flushed as it's written, so there's nothing to lose.
State& state()
{
    static State* instance = new State;
    return *instance;
}

thread_local bool realtimeThread = false;

void defaultRealtimeViolation(Level, std::string_view message)
{
    std::fprintf(stderr,
                 "flipsid: logging from a real-time thread (audio callback or render thread) "
                 "is not allowed: %.*s\n",
                 static_cast<int>(message.size()), message.data());
    std::abort();
}

RealtimeViolationHandler realtimeViolation = defaultRealtimeViolation;

const char* levelName(Level level)
{
    switch (level) {
    case Level::Info:
        return "INFO ";
    case Level::Warn:
        return "WARN ";
    case Level::Error:
        return "ERROR";
    }
    return "?    ";
}

std::tm localTime(std::time_t time)
{
    std::tm result{};
#ifdef _WIN32
    localtime_s(&result, &time);
#else
    localtime_r(&time, &result);
#endif
    return result;
}

// A broken-down time's fields read as UTC, in seconds since 1970 (Howard Hinnant's
// days_from_civil), so local time minus this gives the UTC offset without timegm(), which
// Windows lacks.
std::int64_t secondsAsUtc(const std::tm& t)
{
    std::int64_t year = std::int64_t{t.tm_year} + 1900;
    const int month = t.tm_mon + 1;
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yearOfEra = year - era * 400;
    const std::int64_t dayOfYear = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + t.tm_mday - 1;
    const std::int64_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    const std::int64_t days = era * 146097 + dayOfEra - 719468;
    return days * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
}

// For text headed to the log, which is UTF-8. path.string() is the ANSI code page on MSVC.
std::string utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::FILE* openForAppend(const std::filesystem::path& path)
{
#ifdef _WIN32
    // The narrow fopen() would read the path in the ANSI code page.
    return _wfopen(path.c_str(), L"ab");
#else
    return std::fopen(path.c_str(), "ab");
#endif
}

long processId()
{
#ifdef _WIN32
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(getpid());
#endif
}

// Returns why rotating failed, or an empty string.
std::string rotateIfLarge(const std::filesystem::path& path, std::uintmax_t maxBytes)
{
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error || size <= maxBytes) {
        return {};
    }
    std::filesystem::path old = path;
    old += ".1";
    // Windows' rename doesn't replace an existing file.
    std::filesystem::remove(old, error);
    std::filesystem::rename(path, old, error);
    if (error) {
        // E.g. another running copy holds the file open on Windows. Appending to the big
        // file is better than losing this session's log.
        return error.message();
    }
    return {};
}

void writeLocked(State& s, std::string_view line)
{
    if (s.file) {
        std::fwrite(line.data(), 1, line.size(), s.file);
        std::fflush(s.file);
    }
    if (s.echo) {
        std::fwrite(line.data(), 1, line.size(), stderr);
    }
}

bool blockedOnRealtimeThread([[maybe_unused]] Level level,
                              [[maybe_unused]] std::string_view message)
{
#ifndef NDEBUG
    if (realtimeThread) {
        realtimeViolation(level, message);
        return true;
    }
#endif
    return false;
}

void vwrite(Level level, const char* format, std::va_list args) FLIPSID_PRINTF_FORMAT(2, 0);

void vwrite(Level level, const char* format, std::va_list args)
{
    if (blockedOnRealtimeThread(level, format)) {
        return;
    }
    std::array<char, 512> buffer;
    std::va_list copy;
    va_copy(copy, args);
    const int length = std::vsnprintf(buffer.data(), buffer.size(), format, copy);
    va_end(copy);
    if (length < 0) {
        log::write(level, format);
        return;
    }
    if (static_cast<std::size_t>(length) < buffer.size()) {
        log::write(level, std::string_view(buffer.data(), static_cast<std::size_t>(length)));
        return;
    }
    std::string text(static_cast<std::size_t>(length), '\0');
    std::vsnprintf(text.data(), text.size() + 1, format, args);
    log::write(level, text);
}

} // namespace

bool init(const std::filesystem::path& path, std::uintmax_t maxBytesBeforeRotate,
          std::string_view appName)
{
    State& s = state();
    std::string rotateError;
    {
        std::lock_guard lock(s.mutex);
        if (s.file) {
            std::fclose(s.file);
            s.file = nullptr;
            s.path.clear();
        }
        std::error_code error;
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), error);
        }
        rotateError = rotateIfLarge(path, maxBytesBeforeRotate);
        s.file = openForAppend(path);
        if (s.file) {
            s.path = path;
        }
        const std::string marker = "==== " + std::string(appName) + " launched " +
                                   formatIsoTime(std::time(nullptr)) + " " + versionString +
                                   " pid " + std::to_string(processId()) + "\n";
        writeLocked(s, marker);
    }
    if (!rotateError.empty()) {
        logWarn("log: couldn't rotate %s: %s", utf8(path).c_str(), rotateError.c_str());
    }
    if (!s.file) {
        logError("log: couldn't open %s; logging to stderr only", utf8(path).c_str());
        return false;
    }
    return true;
}

void shutdown()
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    if (s.file) {
        std::fclose(s.file);
        s.file = nullptr;
    }
    s.path.clear();
}

std::filesystem::path currentPath()
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    return s.path;
}

void setStderrEcho(bool enabled)
{
    State& s = state();
    std::lock_guard lock(s.mutex);
    s.echo = enabled;
}

void write(Level level, std::string_view message)
{
    if (blockedOnRealtimeThread(level, message)) {
        return;
    }
    // A trailing newline (common in SDL's and libraries' messages) would leave blank lines.
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
        message.remove_suffix(1);
    }

    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  now.time_since_epoch()).count() % 1000;
    std::string line = formatLine(localTime(seconds), static_cast<int>(milliseconds), level,
                                  message);
    line += '\n';

    State& s = state();
    std::lock_guard lock(s.mutex);
    writeLocked(s, line);
}

std::string formatLine(const std::tm& time, int milliseconds, Level level,
                       std::string_view message)
{
    std::array<char, 32> prefix;
    const int length = std::snprintf(prefix.data(), prefix.size(), "%02d:%02d:%02d.%03d %s ",
                                     time.tm_hour, time.tm_min, time.tm_sec, milliseconds,
                                     levelName(level));
    std::string line(prefix.data(), static_cast<std::size_t>(length > 0 ? length : 0));
    line.append(message);
    return line;
}

std::string formatIsoTime(std::time_t time)
{
    const std::tm local = localTime(time);
    std::array<char, 40> text;
    const std::size_t length = std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%S", &local);
    std::string result(text.data(), length);
    // The offset is worked out rather than taken from strftime's %z: msvcrt.dll (MinGW's
    // default C runtime) writes the time zone's name there, not "+0300".
    const std::int64_t offset = secondsAsUtc(local) - static_cast<std::int64_t>(time);
    const std::int64_t minutes = (offset < 0 ? -offset : offset) / 60;
    std::array<char, 16> zone;
    std::snprintf(zone.data(), zone.size(), "%c%02d:%02d", offset < 0 ? '-' : '+',
                  static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
    result += zone.data();
    return result;
}

RealtimeThreadScope::RealtimeThreadScope()
    : previous_(realtimeThread)
{
    realtimeThread = true;
}

RealtimeThreadScope::~RealtimeThreadScope()
{
    realtimeThread = previous_;
}

bool isRealtimeThread()
{
    return realtimeThread;
}

void setRealtimeViolationHandler(RealtimeViolationHandler handler)
{
    realtimeViolation = handler ? handler : defaultRealtimeViolation;
}

} // namespace log

void logInfo(std::string_view message)
{
    log::write(log::Level::Info, message);
}

void logWarn(std::string_view message)
{
    log::write(log::Level::Warn, message);
}

void logError(std::string_view message)
{
    log::write(log::Level::Error, message);
}

void logInfo(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    log::vwrite(log::Level::Info, format, args);
    va_end(args);
}

void logWarn(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    log::vwrite(log::Level::Warn, format, args);
    va_end(args);
}

void logError(const char* format, ...)
{
    std::va_list args;
    va_start(args, format);
    log::vwrite(log::Level::Error, format, args);
    va_end(args);
}

} // namespace flipsid
