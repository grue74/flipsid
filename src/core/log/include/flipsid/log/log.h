// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipSID's log: one plain-text file per user, <pref dir>/logs/flipsid.log, with every line
// echoed to stderr. On Windows the app has no console, so the file is the only output;
// scripts/watch-logs.* follow it.
//
//   log::init(prefDir / "logs" / "flipsid.log");
//   logInfo("opened %s", path.c_str());
//   logWarn(std::string("from a ") + "string");
//
// Lines look like "14:03:27.512 INFO  message". Each launch starts with a marker line,
// "==== flipsid launched 2026-09-27T14:03:27+03:00 0.1.0 pid 4242", which the watch scripts
// use to find the latest session.
//
// Thread-safe (one mutex) for the UI and worker threads. NEVER log from the audio device
// callback or the player's render thread: a log call takes a lock, may allocate and does
// file I/O, any of which can stall audio. Those threads hold a RealtimeThreadScope, and in
// debug builds logging there aborts with a message.

#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>

// On MinGW, format(printf) means msvcrt's printf, which lacks %zu and %lld. log.cpp's
// vsnprintf is the C99 one there (libstdc++ turns on __USE_MINGW_ANSI_STDIO), so check
// against that.
#if defined(__MINGW32__)
#define FLIPSID_PRINTF_FORMAT(formatIndex, firstArg) \
    __attribute__((format(__MINGW_PRINTF_FORMAT, formatIndex, firstArg)))
#elif defined(__GNUC__) || defined(__clang__)
#define FLIPSID_PRINTF_FORMAT(formatIndex, firstArg) \
    __attribute__((format(printf, formatIndex, firstArg)))
#else
#define FLIPSID_PRINTF_FORMAT(formatIndex, firstArg)
#endif

namespace flipsid {
namespace log {

enum class Level { Info, Warn, Error };

inline constexpr std::uintmax_t defaultMaxBytes = 1024 * 1024;

// Opens the log file for appending and writes the launch marker. A file already larger
// than maxBytesBeforeRotate is first moved to "<path>.1", replacing an older one, so the
// log never holds more than two sessions' worth of old output. Creates missing
// directories. Returns false when the file can't be opened: logging then goes to stderr
// only. Calling it again closes the previous file first. appName goes into the marker.
bool init(const std::filesystem::path& path,
          std::uintmax_t maxBytesBeforeRotate = defaultMaxBytes,
          std::string_view appName = "flipsid");

// Closes the log file; later messages go to stderr only.
void shutdown();

// The open log file, or an empty path.
std::filesystem::path currentPath();

// Whether lines are also written to stderr (default: yes). Tests turn it off.
void setStderrEcho(bool enabled);

void write(Level level, std::string_view message);

// "14:03:27.512 WARN  message" (no newline). Exposed for tests.
std::string formatLine(const std::tm& localTime, int milliseconds, Level level,
                       std::string_view message);

// "2026-09-27T14:03:27+03:00": local time with its UTC offset.
std::string formatIsoTime(std::time_t time);

// Marks the current thread as real-time for the scope's lifetime (the player's render
// thread, the audio callback). Nests.
class RealtimeThreadScope {
public:
    RealtimeThreadScope();
    ~RealtimeThreadScope();
    RealtimeThreadScope(const RealtimeThreadScope&) = delete;
    RealtimeThreadScope& operator=(const RealtimeThreadScope&) = delete;

private:
    bool previous_;
};

bool isRealtimeThread();

// Called in debug builds when a real-time thread logs; the message is then dropped. The
// default prints the message and aborts. Tests install their own; nullptr restores the
// default.
using RealtimeViolationHandler = void (*)(Level level, std::string_view message);
void setRealtimeViolationHandler(RealtimeViolationHandler handler);

} // namespace log

// The logging calls themselves live in namespace flipsid so code there can write
// logInfo(...) without a qualifier. A string literal picks the printf-style overload; pass
// runtime text as std::string/std::string_view (or through "%s").
void logInfo(std::string_view message);
void logWarn(std::string_view message);
void logError(std::string_view message);
void logInfo(const char* format, ...) FLIPSID_PRINTF_FORMAT(1, 2);
void logWarn(const char* format, ...) FLIPSID_PRINTF_FORMAT(1, 2);
void logError(const char* format, ...) FLIPSID_PRINTF_FORMAT(1, 2);

} // namespace flipsid
