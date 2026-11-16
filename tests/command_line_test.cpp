// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// flipsid's command line: flipsid [--subtune N] [file.sid] | --version | --help | --self-test

#include "command_line.h"

#include <doctest/doctest.h>

#include <initializer_list>
#include <vector>

namespace flipsid {
namespace {

CommandLine parse(std::initializer_list<const char*> args)
{
    std::vector<const char*> argv{"flipsid"};
    argv.insert(argv.end(), args.begin(), args.end());
    return parseCommandLine(static_cast<int>(argv.size()), argv.data());
}

TEST_CASE("command line: no arguments runs the app with nothing opened")
{
    const CommandLine result = parse({});
    CHECK(result.action == CommandLine::Action::Run);
    CHECK(result.file.empty());
    CHECK(result.subtune == 0);
    CHECK(result.error.empty());
}

TEST_CASE("command line: --new-instance runs a player of its own (#475)")
{
    CHECK_FALSE(parse({"tune.sid"}).newInstance);
    const CommandLine result = parse({"--new-instance", "tune.sid"});
    CHECK(result.newInstance);
    CHECK(result.action == CommandLine::Action::Run);
    CHECK(result.file == "tune.sid");
    CHECK(result.error.empty());
    CHECK(parse({"tune.sid", "--new-instance"}).newInstance);
    CHECK(parse({"--new-instance"}).error.empty());
}

TEST_CASE("command line: --settings-dir keeps the settings elsewhere (#475)")
{
    CHECK(parse({"tune.sid"}).settingsDir.empty());
    CHECK(parse({"--settings-dir", "/tmp/one", "tune.sid"}).settingsDir == "/tmp/one");
    CHECK(parse({"--settings-dir=/tmp/two"}).settingsDir == "/tmp/two");
    CHECK_FALSE(parse({"--settings-dir"}).error.empty());
    CHECK_FALSE(parse({"--settings-dir="}).error.empty());
}

TEST_CASE("command line: a file and a subtune, in any order")
{
    CommandLine result = parse({"Commando.sid"});
    CHECK(result.file == "Commando.sid");
    CHECK(result.subtune == 0);

    result = parse({"--subtune", "3", "Commando.sid"});
    CHECK(result.error.empty());
    CHECK(result.file == "Commando.sid");
    CHECK(result.subtune == 3);

    result = parse({"Commando.sid", "--subtune=256"});
    CHECK(result.error.empty());
    CHECK(result.subtune == 256);
}

TEST_CASE("command line: bad subtunes are errors")
{
    for (const char* value : {"0", "257", "-1", "3x", "", "three"}) {
        CAPTURE(value);
        CHECK_FALSE(parse({"--subtune", value, "a.sid"}).error.empty());
    }
    CHECK_FALSE(parse({"--subtune=0"}).error.empty());
    CHECK(parse({"a.sid", "--subtune"}).error == "--subtune needs a number");
}

TEST_CASE("command line: the info actions end parsing")
{
    CHECK(parse({"--version"}).action == CommandLine::Action::Version);
    CHECK(parse({"--help"}).action == CommandLine::Action::Help);
    CHECK(parse({"-h"}).action == CommandLine::Action::Help);
    CHECK(parse({"--self-test"}).action == CommandLine::Action::SelfTest);
    // Whatever follows isn't looked at.
    CHECK(parse({"--version", "--bogus"}).error.empty());
}

TEST_CASE("command line: unknown options and extra files are errors")
{
    CHECK(parse({"--bogus"}).error == "unknown option '--bogus'");
    CHECK(parse({"-x", "a.sid"}).error == "unknown option '-x'");
    // Errors before an info action still count.
    CHECK_FALSE(parse({"--bogus", "--version"}).error.empty());
    CHECK(parse({"a.sid", "b.sid"}).error == "only one file can be given, got 'a.sid' and 'b.sid'");
}

TEST_CASE("command line: -- ends the options")
{
    const CommandLine result = parse({"--", "--weird-name.sid"});
    CHECK(result.error.empty());
    CHECK(result.file == "--weird-name.sid");

    // A lone "-" is a file name too, not an option.
    CHECK(parse({"-"}).file == "-");
}

TEST_CASE("command line: macOS process serial numbers are ignored")
{
    const CommandLine result = parse({"-psn_0_1234567", "a.sid"});
    CHECK(result.error.empty());
    CHECK(result.file == "a.sid");
}

TEST_CASE("command line: UTF-8 paths pass through unchanged")
{
    const char* path = "/Users/me/Musik/Gr\xc3\xb6nholm \xe2\x80\x93 Tune.sid";
    CHECK(parse({path}).file == path);
}

TEST_CASE("command line: a scripted run plays a file on one output for a time")
{
    CommandLine result = parse({"--play-seconds", "150.5", "--output", "HardSID 4U", "--socket=3",
                                "--pitch", "raw", "--subtune", "2", "Tune.sid"});
    REQUIRE(result.error.empty());
    REQUIRE(result.scripted.has_value());
    CHECK(result.scripted->seconds == 150.5);
    CHECK(result.scripted->output == "HardSID 4U");
    CHECK(result.scripted->socket == 3);
    CHECK(result.scripted->rawPitch == true);
    CHECK(result.subtune == 2);
    CHECK(result.file == "Tune.sid");

    result = parse({"--play-seconds=10", "--output=emulation", "Tune.sid"});
    REQUIRE(result.error.empty());
    CHECK(result.scripted->output == "emulation");
    CHECK(result.scripted->socket == 0);
    CHECK_FALSE(result.scripted->rawPitch.has_value());

    CHECK_FALSE(parse({"Tune.sid"}).scripted.has_value());
}

TEST_CASE("command line: a scripted run's mistakes are errors")
{
    // Its options mean nothing without the time, and the time nothing without a file.
    CHECK_FALSE(parse({"--output", "HardSID 4U", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "10"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "0", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "ten", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "10", "--socket", "5", "--output", "x", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "10", "--socket", "3", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "10", "--pitch", "exact", "Tune.sid"}).error.empty());
    CHECK_FALSE(parse({"--play-seconds", "10", "--output"}).error.empty());
}

} // namespace
} // namespace flipsid
