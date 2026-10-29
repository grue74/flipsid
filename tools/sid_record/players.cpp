// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "players.h"

#include "process.h"
#include "stop.h"

#include <flipsid/common/file_io.h>
#include <flipsid/ultimate/device_api.h>
#include <flipsid/ultimate/device_info.h>
#include <flipsid/ultimate/sid_image.h>

#include <cstdio>
#include <iostream>
#include <thread>

namespace flipsid::record {
namespace {

// A player process that won't quit is given this long before it's terminated.
constexpr std::chrono::seconds quitWait{5};

bool programExists(const std::string& exe, std::string& error)
{
    std::error_code code;
    if (exe.empty() || !std::filesystem::is_regular_file(fileio::pathFromUtf8(exe), code)) {
        error = "no program at '" + exe + "'";
        return false;
    }
    return true;
}

// Stops a player process the gentle way first, so it can silence its SIDs.
bool stopProcess(Process& process, const char* name, std::optional<int>& exitCode, std::string& error)
{
    if (!process.running()) {
        exitCode = process.wait(std::chrono::milliseconds(0));
        return true;
    }
    process.requestQuit();
    if (const auto code = process.wait(quitWait)) {
        exitCode = code;
        return true;
    }
    process.terminate();
    exitCode = process.wait(std::chrono::milliseconds(0));
    error = std::string(name) + " didn't quit and was terminated: its SID may still sound";
    return false;
}

class FlipsidPlayer final : public Player {
public:
    explicit FlipsidPlayer(SideConfig config) : config_(std::move(config)) {}

    bool check(std::string& error) override
    {
        if (!programExists(config_.exe, error)) {
            return false;
        }
        std::printf("  flipsid: %s, output %s%s\n", config_.exe.c_str(),
                    config_.output.empty() ? "as in its settings" : config_.output.c_str(),
                    config_.socket ? (", socket " + std::to_string(config_.socket)).c_str() : "");
        return true;
    }

    bool start(const Take& take, std::string& error) override
    {
        char seconds[32];
        std::snprintf(seconds, sizeof(seconds), "%.3f", take.seconds);
        std::vector<std::string> argv = {config_.exe, "--play-seconds", seconds};
        if (!config_.output.empty()) {
            argv.insert(argv.end(), {"--output", config_.output});
        }
        if (config_.socket != 0) {
            argv.insert(argv.end(), {"--socket", std::to_string(config_.socket)});
        }
        if (!config_.pitch.empty()) {
            argv.insert(argv.end(), {"--pitch", config_.pitch});
        }
        if (take.subtune != 0) {
            argv.insert(argv.end(), {"--subtune", std::to_string(take.subtune)});
        }
        argv.insert(argv.end(), config_.args.begin(), config_.args.end());
        argv.push_back("--");
        argv.push_back(fileio::utf8FromPath(take.tune));
        command_ = describeCommand(argv);
        exitCode_.reset();
        process_ = std::make_unique<Process>();
        return process_->start(argv, {take.playerLog, false}, error);
    }

    bool endsItself() const override { return true; }

    bool waitForEnd(std::chrono::milliseconds timeout, std::string& error) override
    {
        const auto end = std::chrono::steady_clock::now() + timeout;
        while (!stopRequested()) {
            if (const auto code = process_->wait(std::chrono::milliseconds(50))) {
                exitCode_ = code;
                if (*code != 0) {
                    error = "flipsid ended with exit code " + std::to_string(*code) +
                            (*code == 1 ? " (the tune didn't play its time; see its log)"
                                        : *code == 2 ? " (a bad command line or an unknown --output)" : "");
                    return false;
                }
                return true;
            }
            if (std::chrono::steady_clock::now() >= end) {
                error = "flipsid didn't end in time";
                return false;
            }
        }
        error = "stopped";
        return false;
    }

    bool stop(std::string& error) override
    {
        return !process_ || stopProcess(*process_, "flipsid", exitCode_, error);
    }

private:
    SideConfig config_;
    std::unique_ptr<Process> process_;
};

class UltimatePlayer final : public Player {
public:
    explicit UltimatePlayer(SideConfig config) : config_(std::move(config))
    {
        ultimate::Endpoint endpoint;
        endpoint.host = config_.host;
        endpoint.password = config_.password;
        if (const auto colon = endpoint.host.rfind(':');
            colon != std::string::npos && endpoint.host.find(':') == colon) {
            endpoint.port = static_cast<std::uint16_t>(std::stoi(endpoint.host.substr(colon + 1)));
            endpoint.host.resize(colon);
        }
        api_ = ultimate::makeRestApi(endpoint, {}, nullptr);
    }

    bool check(std::string& error) override
    {
        const ultimate::ApiResult result = api_->info();
        if (!result.ok()) {
            error = "the Ultimate at " + config_.host + ": " + result.error;
            return false;
        }
        std::string parseError;
        if (const auto info = ultimate::parseInfo(result.body, parseError)) {
            info_ = *info;
            std::printf("  ultimate: %s, firmware %s at %s (%s)\n", info->product.c_str(),
                        info->firmware.c_str(), config_.host.c_str(),
                        info->deviceClass == ultimate::DeviceClass::Machine
                            ? "an Ultimate 64: its own SIDs play, not a C64's"
                            : "a cartridge: the C64's own SID plays");
        }
        return true;
    }

    bool start(const Take& take, std::string& error) override
    {
        std::string data;
        if (!fileio::readWholeFile(take.tune, data, error)) {
            return false;
        }
        const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(data.data()),
                                                  data.size());
        std::string parseError;
        if (const auto image = ultimate::parseSidImage(bytes, parseError)) {
            const ultimate::TuneFit fit = ultimate::checkFit(*image, ultimate::hasLastPageFix(info_.firmware));
            if (fit != ultimate::TuneFit::Ok) {
                error = std::string("the Ultimate's SID player can't play it: ") + ultimate::describe(fit);
                return false;
            }
        }
        const std::string name = fileio::utf8FromPath(take.tune.filename());
        command_ = "POST http://" + config_.host + "/v1/runners:sidplay?songnr=" +
                   std::to_string(take.subtune) + " (" + name + ")";
        const ultimate::ApiResult result = api_->sidplay(bytes, name, take.subtune);
        if (!result.ok()) {
            error = "runners:sidplay: " + result.error;
            return false;
        }
        playing_ = true;
        return true;
    }

    bool stop(std::string& error) override
    {
        if (!playing_) {
            return true;
        }
        playing_ = false;
        const ultimate::ApiResult result = api_->reset();
        if (!result.ok()) {
            error = "machine:reset: " + result.error + " (the C64 may still play)";
            return false;
        }
        return true;
    }

private:
    SideConfig config_;
    std::unique_ptr<ultimate::DeviceApi> api_;
    ultimate::DeviceInfo info_;
    bool playing_ = false;
};

class Acid64Player final : public Player {
public:
    explicit Acid64Player(SideConfig config) : config_(std::move(config)) {}

    bool check(std::string& error) override
    {
#ifndef _WIN32
        error = "acid64c runs on Windows only";
        return false;
#else
        if (!programExists(config_.exe, error)) {
            return false;
        }
        std::printf("  acid64c: %s, device %s\n", config_.exe.c_str(),
                    config_.device.empty() ? "1 (its default)" : config_.device.c_str());
        return true;
#endif
    }

    bool start(const Take& take, std::string& error) override
    {
        std::vector<std::string> argv = {config_.exe};
        if (take.subtune != 0) {
            argv.push_back("-s" + std::to_string(take.subtune));
        }
        if (!config_.device.empty()) {
            argv.push_back("-d" + config_.device);
        }
        argv.insert(argv.end(), config_.args.begin(), config_.args.end());
        argv.push_back(fileio::utf8FromPath(take.tune));
        command_ = describeCommand(argv);
        exitCode_.reset();
        process_ = std::make_unique<Process>();
        // A console of its own, for the Escape that stops it.
        if (!process_->start(argv, {{}, true}, error)) {
            return false;
        }
        // acid64c quits at once on a bad file or device: tell that from a start.
        if (const auto code = process_->wait(std::chrono::milliseconds(500))) {
            exitCode_ = code;
            error = "acid64c quit at once (exit code " + std::to_string(*code) + ")";
            return false;
        }
        return true;
    }

    bool stop(std::string& error) override
    {
        if (!process_ || !process_->running()) {
            if (process_) {
                exitCode_ = process_->wait(std::chrono::milliseconds(0));
            }
            if (exitCode_) {
                error = "acid64c had already quit (exit code " + std::to_string(*exitCode_) + ")";
                return false;
            }
            return true;
        }
        std::string escapeError;
        if (process_->sendEscape(escapeError)) {
            if (const auto code = process_->wait(quitWait)) {
                exitCode_ = code;
                return true;
            }
        }
        process_->terminate();
        exitCode_ = process_->wait(std::chrono::milliseconds(0));
        error = "acid64c didn't quit on Escape" + (escapeError.empty() ? "" : " (" + escapeError + ")") +
                " and was terminated: its SID may still sound";
        return false;
    }

private:
    SideConfig config_;
    std::unique_ptr<Process> process_;
};

class ManualPlayer final : public Player {
public:
    explicit ManualPlayer(SideConfig config) : config_(std::move(config)) {}

    bool check(std::string&) override
    {
        std::printf("  manual: you start and stop each tune on '%s' when asked\n", config_.name.c_str());
        return true;
    }

    bool start(const Take& take, std::string& error) override
    {
        command_ = "by hand";
        std::printf("\n>>> Start %s, subtune %s, on '%s', then press Enter: ", take.tuneLabel.c_str(),
                    take.subtune ? std::to_string(take.subtune).c_str() : "(start song)",
                    config_.name.c_str());
        std::fflush(stdout);
        return waitForEnter(error);
    }

    bool stop(std::string& error) override
    {
        std::printf("\n>>> Stop the tune on '%s' now, then press Enter: ", config_.name.c_str());
        std::fflush(stdout);
        return waitForEnter(error);
    }

private:
    static bool waitForEnter(std::string& error)
    {
        std::string line;
        if (!std::getline(std::cin, line)) {
            error = "no answer on the terminal";
            return false;
        }
        return true;
    }

    SideConfig config_;
};

} // namespace

std::unique_ptr<Player> makePlayer(const SideConfig& config, std::string& error)
{
    if (config.player == "flipsid") {
        if (config.exe.empty()) {
            error = "side '" + config.name + "': flipsid needs \"exe\"";
            return nullptr;
        }
        return std::make_unique<FlipsidPlayer>(config);
    }
    if (config.player == "ultimate") {
        if (config.host.empty()) {
            error = "side '" + config.name + "': ultimate needs \"host\"";
            return nullptr;
        }
        return std::make_unique<UltimatePlayer>(config);
    }
    if (config.player == "acid64c") {
        if (config.exe.empty()) {
            error = "side '" + config.name + "': acid64c needs \"exe\"";
            return nullptr;
        }
        return std::make_unique<Acid64Player>(config);
    }
    if (config.player == "manual") {
        return std::make_unique<ManualPlayer>(config);
    }
    error = "side '" + config.name + "': unknown player '" + config.player +
            "' (flipsid, ultimate, acid64c or manual)";
    return nullptr;
}

} // namespace flipsid::record
