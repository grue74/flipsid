// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// doctest's main(), kept in its own file so the test files compile faster. It tells CTest
// about skipped tests by exit code (fixtures/skip.h).

#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "fixtures/skip.h"

#include <atomic>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mmsystem.h>
#endif

namespace {

std::atomic<int> testsStarted{0};
std::atomic<int> testsSkipped{0};

// Counts the test cases that run (not their subcase re-entries).
struct CountingListener : doctest::IReporter {
    explicit CountingListener(const doctest::ContextOptions&) {}
    void report_query(const doctest::QueryData&) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats&) override {}
    void test_case_start(const doctest::TestCaseData&) override { ++testsStarted; }
    void test_case_reenter(const doctest::TestCaseData&) override {}
    void test_case_end(const doctest::CurrentTestCaseStats&) override {}
    void test_case_exception(const doctest::TestCaseException&) override {}
    void subcase_start(const doctest::SubcaseSignature&) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData&) override {}
    void log_message(const doctest::MessageData&) override {}
    void test_case_skipped(const doctest::TestCaseData&) override {}
};

} // namespace

DOCTEST_REGISTER_LISTENER("flipsid-count", 1, CountingListener);

void flipsid::test::markSkipped()
{
    ++testsSkipped;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // The timer resolution the app runs with: SDL asks for 1 ms when it starts (DESIGN,
    // "Windows: SDL raises the timer resolution"), and most tests never start SDL. At
    // Windows' default a sleep of 1 ms takes about 15.6 ms, which is longer than the windows
    // some player tests have to act in (a sink at 4x speed, a clock sampled every 1 ms).
    timeBeginPeriod(1);
#endif
    doctest::Context context(argc, argv);
    const int result = context.run();
    if (context.shouldExit() || result != 0) {
        return result;
    }
    // Everything that ran skipped itself: skipped, not passed. Any test that ran for real
    // makes it a pass (e.g. a partial HVSC copy that has some of the tunes).
    const int started = testsStarted.load();
    if (started > 0 && testsSkipped.load() == started) {
        return flipsid::test::skipExitCode;
    }
    return 0;
}
