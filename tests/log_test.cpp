// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/log: line format, launch marker, rotation, thread safety and the real-time guard.

#include <flipsid/log/log.h>
#include <flipsid/version.h>

#include <doctest/doctest.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <thread>
#include <vector>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

// A fresh directory for one test case. Also closes the log afterwards and keeps log lines
// out of the test output.
class LogFixture {
public:
    LogFixture()
    {
        static int counter = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ = fs::temp_directory_path() /
               ("flipsid-log-test-" + std::to_string(stamp) + "-" + std::to_string(++counter));
        fs::create_directories(dir_);
        log::setStderrEcho(false);
    }

    ~LogFixture()
    {
        log::shutdown();
        log::setStderrEcho(true);
        std::error_code error;
        fs::remove_all(dir_, error);
    }

    LogFixture(const LogFixture&) = delete;
    LogFixture& operator=(const LogFixture&) = delete;

    const fs::path& dir() const { return dir_; }

private:
    fs::path dir_;
};

std::vector<std::string> readLines(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

std::size_t countMarkers(const std::vector<std::string>& lines)
{
    std::size_t count = 0;
    for (const std::string& line : lines) {
        count += line.starts_with("==== flipsid launched ") ? 1 : 0;
    }
    return count;
}

// "hh:mm:ss.mmm LEVEL message"
bool isLogLine(const std::string& line, const char* level, const std::string& message)
{
    const std::regex pattern(R"(^\d\d:\d\d:\d\d\.\d\d\d )");
    std::string levelField = level;
    levelField.resize(5, ' ');
    return std::regex_search(line, pattern) && line.substr(13) == levelField + " " + message;
}

TEST_CASE("log: formatLine pads the level and keeps the message as is")
{
    std::tm time{};
    time.tm_hour = 14;
    time.tm_min = 3;
    time.tm_sec = 7;
    CHECK(log::formatLine(time, 5, log::Level::Warn, "hello") == "14:03:07.005 WARN  hello");
    CHECK(log::formatLine(time, 999, log::Level::Info, "") == "14:03:07.999 INFO  ");
    CHECK(log::formatLine(time, 0, log::Level::Error, "100% done") ==
          "14:03:07.000 ERROR 100% done");
}

TEST_CASE("log: formatIsoTime is ISO 8601 with a UTC offset")
{
    const std::time_t now = std::time(nullptr);
    const std::string text = log::formatIsoTime(now);
    CHECK_MESSAGE(std::regex_match(text, std::regex(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d[+-]\d\d:\d\d)")),
                  text);
    // The offset is local time minus UTC; zones are within -12:00 .. +14:00, in whole
    // quarter hours.
    const int sign = text[19] == '-' ? -1 : 1;
    const int minutes = sign * (std::stoi(text.substr(20, 2)) * 60 + std::stoi(text.substr(23, 2)));
    CHECK(minutes >= -12 * 60);
    CHECK(minutes <= 14 * 60);
    CHECK(minutes % 15 == 0);
}

TEST_CASE("log: init writes the launch marker and appends lines")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "logs" / "flipsid.log"; // logs/ doesn't exist yet
    REQUIRE(log::init(path));
    CHECK(log::currentPath() == path);

    logInfo("hello %d", 42);
    logWarn(std::string("from a string"));
    logError(std::string_view("from a view"));
    log::shutdown();
    CHECK(log::currentPath().empty());
    logInfo("after shutdown: not in the file");

    const std::vector<std::string> lines = readLines(path);
    REQUIRE(lines.size() == 4);
    const std::regex marker("^==== flipsid launched \\S+ " + std::string(versionString) +
                            " pid \\d+$");
    CHECK(std::regex_match(lines[0], marker));
    CHECK(isLogLine(lines[1], "INFO", "hello 42"));
    CHECK(isLogLine(lines[2], "WARN", "from a string"));
    CHECK(isLogLine(lines[3], "ERROR", "from a view"));
}

TEST_CASE("log: the marker names the app")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "live.log";
    REQUIRE(log::init(path, log::defaultMaxBytes, "flipsid-other"));
    log::shutdown();
    const std::vector<std::string> lines = readLines(path);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with("==== flipsid-other launched "));
}

TEST_CASE("log: small logs keep growing, big ones rotate to .1 at launch")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "flipsid.log";
    fs::path old = path;
    old += ".1";

    REQUIRE(log::init(path));
    logInfo("first session");
    REQUIRE(log::init(path)); // closes the previous file; still under 1 MB: append
    logInfo("second session");
    log::shutdown();
    CHECK(countMarkers(readLines(path)) == 2);
    CHECK_FALSE(fs::exists(old));

    // Over the limit: the whole file moves to .1 and the new one starts empty.
    REQUIRE(log::init(path, 10));
    logInfo("third session");
    log::shutdown();
    const std::vector<std::string> rotated = readLines(old);
    CHECK(countMarkers(rotated) == 2);
    CHECK(isLogLine(rotated.back(), "INFO", "second session"));
    std::vector<std::string> lines = readLines(path);
    REQUIRE(lines.size() == 2);
    CHECK(countMarkers(lines) == 1);
    CHECK(isLogLine(lines[1], "INFO", "third session"));

    // Rotating again replaces the older .1.
    REQUIRE(log::init(path, 10));
    log::shutdown();
    CHECK(countMarkers(readLines(old)) == 1);
    CHECK(isLogLine(readLines(old).back(), "INFO", "third session"));
    CHECK(countMarkers(readLines(path)) == 1);
}

TEST_CASE("log: long messages aren't truncated and trailing newlines are dropped")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "flipsid.log";
    REQUIRE(log::init(path));
    const std::string longText(3000, 'x');
    logInfo("%s!", longText.c_str());
    logInfo(longText);
    logWarn(std::string("ends with newlines\r\n\n"));
    log::shutdown();

    const std::vector<std::string> lines = readLines(path);
    REQUIRE(lines.size() == 4);
    CHECK(isLogLine(lines[1], "INFO", longText + "!"));
    CHECK(isLogLine(lines[2], "INFO", longText));
    CHECK(isLogLine(lines[3], "WARN", "ends with newlines"));
}

TEST_CASE("log: concurrent writers don't interleave within lines")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "flipsid.log";
    REQUIRE(log::init(path));

    constexpr int threadCount = 8;
    constexpr int linesPerThread = 250;
    std::vector<std::thread> threads;
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < linesPerThread; ++i) {
                logInfo("thread %d line %d end", t, i);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    log::shutdown();

    const std::vector<std::string> lines = readLines(path);
    REQUIRE(lines.size() == 1 + threadCount * linesPerThread);
    const std::regex pattern(R"(^\d\d:\d\d:\d\d\.\d\d\d INFO  thread \d line \d+ end$)");
    int malformed = 0;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        malformed += std::regex_match(lines[i], pattern) ? 0 : 1;
    }
    CHECK(malformed == 0);
}

TEST_CASE("log: init reports a file it can't open and logging goes on")
{
    LogFixture fixture;
    const fs::path blocker = fixture.dir() / "not-a-directory";
    std::ofstream(blocker) << "a file where the log directory should be";
    CHECK_FALSE(log::init(blocker / "flipsid.log"));
    CHECK(log::currentPath().empty());
    logInfo("stderr only"); // must not crash
}

int violations = 0;

void countViolation(log::Level, std::string_view)
{
    ++violations;
}

TEST_CASE("log: real-time threads may not log")
{
    LogFixture fixture;
    const fs::path path = fixture.dir() / "flipsid.log";
    REQUIRE(log::init(path));
    log::setRealtimeViolationHandler(countViolation);
    violations = 0;

    CHECK_FALSE(log::isRealtimeThread());
    std::thread renderThread([] {
        const log::RealtimeThreadScope realtime;
        {
            const log::RealtimeThreadScope nested;
        }
        // Still real-time after the nested scope ends.
        if (log::isRealtimeThread()) {
            logInfo("from the render thread");
            logWarn(std::string("from the render thread"));
        }
    });
    renderThread.join();
    CHECK_FALSE(log::isRealtimeThread()); // the flag is per thread
    logInfo("from a normal thread");
    log::setRealtimeViolationHandler(nullptr);
    log::shutdown();

    const std::vector<std::string> lines = readLines(path);
#ifdef NDEBUG
    // Release builds don't check.
    CHECK(violations == 0);
    CHECK(lines.size() == 4);
#else
    CHECK(violations == 2);
    REQUIRE(lines.size() == 2);
    CHECK(isLogLine(lines[1], "INFO", "from a normal thread"));
#endif
}

} // namespace
} // namespace flipsid
