// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include "session.h"

#include "capture_cli.h"
#include "players.h"
#include "stop.h"

#include <flipsid/common/file_io.h>
#include <flipsid/library/md5.h>
#include <flipsid/recording/capture.h>

#include <yyjson.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace flipsid::record {
namespace {

constexpr int exitOk = 0;
constexpr int exitFail = 1;
constexpr int exitUsage = 2;
constexpr std::uint32_t sessionSchema = 1;
constexpr std::uint32_t manifestSchema = 1;
// flipsid takes a few seconds to start (window, audio, library) before its time runs.
constexpr std::chrono::seconds selfTimedSlack{60};

struct TuneConfig {
    std::string path;    // as written in the session file
    std::filesystem::path file;
    std::uint32_t subtune = 0;
    double seconds = 0;
    std::uint32_t takes = 0;
    std::string purpose;
    std::vector<std::string> sides; // empty: every side
};

struct Session {
    std::filesystem::path file;
    std::filesystem::path output;
    std::filesystem::path hvsc;
    recording::CaptureParams capture;
    double leadIn = 2.0;
    double tail = 2.0;
    double pause = 2.0;
    std::uint32_t takes = 2;
    double seconds = 150.0;
    std::vector<SideConfig> sides;
    std::vector<TuneConfig> tunes;
};

using Doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

std::string text(yyjson_val* object, const char* key, std::string fallback = {})
{
    yyjson_val* value = yyjson_obj_get(object, key);
    return yyjson_is_str(value) ? std::string(yyjson_get_str(value), yyjson_get_len(value)) : fallback;
}

double number(yyjson_val* object, const char* key, double fallback)
{
    yyjson_val* value = yyjson_obj_get(object, key);
    return yyjson_is_num(value) ? yyjson_get_num(value) : fallback;
}

bool flag(yyjson_val* object, const char* key, bool fallback)
{
    yyjson_val* value = yyjson_obj_get(object, key);
    return yyjson_is_bool(value) ? yyjson_get_bool(value) : fallback;
}

std::vector<std::string> texts(yyjson_val* object, const char* key)
{
    std::vector<std::string> out;
    yyjson_val* array = yyjson_obj_get(object, key);
    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(array, index, count, item)
    {
        if (yyjson_is_str(item)) {
            out.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
        }
    }
    return out;
}

// Relative paths in the session file are relative to the file itself; tunes may also be
// relative to the HVSC folder.
std::filesystem::path resolve(const std::filesystem::path& base, const std::string& path)
{
    const std::filesystem::path p = fileio::pathFromUtf8(path);
    return p.is_absolute() ? p : base / p;
}

bool loadSession(const std::filesystem::path& file, Session& session, std::string& error)
{
    std::string data;
    if (!fileio::readWholeFile(file, data, error)) {
        return false;
    }
    yyjson_read_err readError{};
    Doc doc(yyjson_read_opts(data.data(), data.size(), YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS,
                             nullptr, &readError),
            &yyjson_doc_free);
    if (!doc) {
        error = "not JSON: " + std::string(readError.msg) + " at byte " + std::to_string(readError.pos);
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_obj(root)) {
        error = "the session file is not a JSON object";
        return false;
    }
    if (number(root, "schema", 0) != sessionSchema) {
        error = "\"schema\" must be " + std::to_string(sessionSchema);
        return false;
    }
    session.file = file;
    const std::filesystem::path base = file.parent_path();
    const std::string output = text(root, "output");
    if (output.empty()) {
        error = "\"output\" (the folder for the recordings) is missing";
        return false;
    }
    session.output = resolve(base, output).lexically_normal().make_preferred();
    const std::string hvsc = text(root, "hvsc");
    session.hvsc = hvsc.empty() ? std::filesystem::path() : resolve(base, hvsc);
    session.leadIn = number(root, "leadInSeconds", session.leadIn);
    session.tail = number(root, "tailSeconds", session.tail);
    session.pause = number(root, "pauseSeconds", session.pause);
    session.takes = static_cast<std::uint32_t>(number(root, "takes", session.takes));
    session.seconds = number(root, "seconds", session.seconds);

    yyjson_val* capture = yyjson_obj_get(root, "capture");
    recording::CaptureParams& params = session.capture;
    params.deviceId = text(capture, "device");
    params.loopback = flag(capture, "loopback", false);
    params.exclusive = flag(capture, "exclusive", false);
    params.sampleRate = static_cast<std::uint32_t>(number(capture, "rate", 48000));
    params.channels = static_cast<std::uint32_t>(number(capture, "channels", 2));
    const std::string format = text(capture, "format");
    if (format.empty()) {
        defaultFormat(params, false);
    } else if (const auto parsed = recording::parseFormat(format)) {
        params.format = *parsed;
    } else {
        error = "capture.format is s16, s24, s32 or f32";
        return false;
    }

    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(yyjson_obj_get(root, "sides"), index, count, item)
    {
        SideConfig side;
        side.name = text(item, "name");
        side.player = text(item, "player");
        side.exe = text(item, "exe");
        if (!side.exe.empty()) {
            side.exe = fileio::utf8FromPath(resolve(base, side.exe).lexically_normal().make_preferred());
        }
        side.args = texts(item, "args");
        side.output = text(item, "output");
        side.socket = static_cast<std::uint8_t>(number(item, "socket", 0));
        side.pitch = text(item, "pitch");
        side.host = text(item, "host");
        side.password = text(item, "password");
        side.device = text(item, "device");
        if (side.name.empty() || side.player.empty()) {
            error = "every side needs a \"name\" and a \"player\"";
            return false;
        }
        session.sides.push_back(std::move(side));
    }
    if (session.sides.empty()) {
        error = "\"sides\" is empty";
        return false;
    }
    yyjson_arr_foreach(yyjson_obj_get(root, "tunes"), index, count, item)
    {
        TuneConfig tune;
        tune.path = text(item, "path");
        if (tune.path.empty()) {
            error = "every tune needs a \"path\"";
            return false;
        }
        tune.file = resolve(base, tune.path);
        std::error_code code;
        if (!std::filesystem::exists(tune.file, code) && !session.hvsc.empty()) {
            tune.file = resolve(session.hvsc, tune.path);
        }
        tune.file = tune.file.lexically_normal().make_preferred();
        tune.subtune = static_cast<std::uint32_t>(number(item, "subtune", 0));
        tune.seconds = number(item, "seconds", session.seconds);
        tune.takes = static_cast<std::uint32_t>(number(item, "takes", session.takes));
        tune.purpose = text(item, "purpose");
        tune.sides = texts(item, "sides");
        for (const std::string& name : tune.sides) {
            if (std::none_of(session.sides.begin(), session.sides.end(),
                             [&](const SideConfig& s) { return s.name == name; })) {
                error = tune.path + ": no side named '" + name + "'";
                return false;
            }
        }
        session.tunes.push_back(std::move(tune));
    }
    if (session.tunes.empty()) {
        error = "\"tunes\" is empty";
        return false;
    }
    return true;
}

std::string isoNow()
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char out[40];
    std::strftime(out, sizeof(out), "%Y-%m-%dT%H:%M:%S%z", &local);
    return out;
}

// A file-name part from a tune's name: letters, digits, '-' and '_'.
std::string safeName(std::string name)
{
    for (char& c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '-' || c == '_';
        if (!ok) {
            c = '_';
        }
    }
    return name;
}

std::string tuneFolder(std::size_t index, const TuneConfig& tune)
{
    char prefix[8];
    std::snprintf(prefix, sizeof(prefix), "%02zu-", index + 1);
    std::string name = prefix + safeName(fileio::utf8FromPath(tune.file.stem()));
    if (tune.subtune != 0) {
        name += "-s" + std::to_string(tune.subtune);
    }
    return name;
}

bool manifestComplete(const std::filesystem::path& path)
{
    std::string data;
    std::string error;
    std::error_code code;
    if (!std::filesystem::exists(path, code) || !fileio::readWholeFile(path, data, error)) {
        return false;
    }
    Doc doc(yyjson_read(data.data(), data.size(), 0), &yyjson_doc_free);
    return doc && flag(yyjson_doc_get_root(doc.get()), "complete", false);
}

struct TakeResult {
    bool complete = false;
    std::vector<std::string> problems;
    std::string started;
    double playerStart = 0;  // seconds after the capture started
    double playerStop = 0;
    double captureEnd = 0;
    recording::CaptureStats stats;
    std::string command;
    std::optional<int> exitCode;
};

bool writeManifest(const std::filesystem::path& path, const Session& session, const SideConfig& side,
                   const TuneConfig& tune, std::uint32_t take, const std::string& md5,
                   const recording::CaptureDevice& device, const TakeResult& result, std::string& error)
{
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_uint(doc, root, "schema", manifestSchema);
    yyjson_mut_obj_add_bool(doc, root, "complete", result.complete);
    yyjson_mut_obj_add_strcpy(doc, root, "started", result.started.c_str());
    yyjson_mut_obj_add_strcpy(doc, root, "side", side.name.c_str());
    yyjson_mut_obj_add_strcpy(doc, root, "player", side.player.c_str());
    yyjson_mut_obj_add_uint(doc, root, "take", take);

    yyjson_mut_val* t = yyjson_mut_obj_add_obj(doc, root, "tune");
    yyjson_mut_obj_add_strcpy(doc, t, "path", tune.path.c_str());
    yyjson_mut_obj_add_strcpy(doc, t, "file", fileio::utf8FromPath(tune.file).c_str());
    yyjson_mut_obj_add_strcpy(doc, t, "md5", md5.c_str());
    yyjson_mut_obj_add_uint(doc, t, "subtune", tune.subtune);
    yyjson_mut_obj_add_real(doc, t, "seconds", tune.seconds);
    yyjson_mut_obj_add_strcpy(doc, t, "purpose", tune.purpose.c_str());

    yyjson_mut_val* c = yyjson_mut_obj_add_obj(doc, root, "capture");
    yyjson_mut_obj_add_strcpy(doc, c, "device", device.name.c_str());
    yyjson_mut_obj_add_strcpy(doc, c, "deviceId", session.capture.deviceId.c_str());
    yyjson_mut_obj_add_strcpy(doc, c, "backend", device.backend.c_str());
    yyjson_mut_obj_add_uint(doc, c, "rate", device.sampleRate);
    yyjson_mut_obj_add_uint(doc, c, "channels", device.channels);
    yyjson_mut_obj_add_strcpy(doc, c, "deviceFormat", device.format.c_str());
    yyjson_mut_obj_add_strcpy(doc, c, "fileFormat",
                              std::string(recording::formatName(session.capture.format)).c_str());
    yyjson_mut_obj_add_bool(doc, c, "exclusive", device.exclusive);
    yyjson_mut_obj_add_bool(doc, c, "loopback", device.loopback);
    yyjson_mut_obj_add_uint(doc, c, "framesCaptured", result.stats.framesCaptured);
    yyjson_mut_obj_add_uint(doc, c, "framesWritten", result.stats.framesWritten);
    yyjson_mut_obj_add_uint(doc, c, "overflowFrames", result.stats.overflowFrames);
    yyjson_mut_obj_add_real(doc, c, "measuredRate", result.stats.measuredRate());
    yyjson_mut_obj_add_real(doc, c, "ppm", result.stats.ppmAgainst(device.sampleRate));
    yyjson_mut_val* peaks = yyjson_mut_obj_add_arr(doc, c, "peakDbfs");
    yyjson_mut_val* clipped = yyjson_mut_obj_add_arr(doc, c, "clipped");
    for (std::size_t i = 0; i < result.stats.peak.size(); ++i) {
        yyjson_mut_arr_add_real(doc, peaks, std::round(dbfs(result.stats.peak[i]) * 100.0) / 100.0);
        yyjson_mut_arr_add_uint(doc, clipped, result.stats.clipped[i]);
    }

    // Seconds from the start of the capture, as this machine's clock saw them: where to
    // look for the tune's start and end in the file.
    yyjson_mut_val* timeline = yyjson_mut_obj_add_obj(doc, root, "timeline");
    yyjson_mut_obj_add_real(doc, timeline, "playerStart", result.playerStart);
    yyjson_mut_obj_add_real(doc, timeline, "playerStop", result.playerStop);
    yyjson_mut_obj_add_real(doc, timeline, "captureEnd", result.captureEnd);

    yyjson_mut_val* p = yyjson_mut_obj_add_obj(doc, root, "playerRun");
    yyjson_mut_obj_add_strcpy(doc, p, "command", result.command.c_str());
    if (result.exitCode) {
        yyjson_mut_obj_add_int(doc, p, "exitCode", *result.exitCode);
    }
    yyjson_mut_val* problems = yyjson_mut_obj_add_arr(doc, root, "problems");
    for (const std::string& problem : result.problems) {
        yyjson_mut_arr_add_strcpy(doc, problems, problem.c_str());
    }

    std::size_t length = 0;
    char* json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &length);
    yyjson_mut_doc_free(doc);
    if (json == nullptr) {
        error = "can't write the manifest";
        return false;
    }
    const bool ok = fileio::writeFileAtomically(path, std::string_view(json, length), error);
    std::free(json);
    return ok;
}

class SessionLog {
public:
    explicit SessionLog(const std::filesystem::path& path) : file_(path, std::ios::app) {}
    void line(const std::string& text)
    {
        std::printf("%s\n", text.c_str());
        if (file_) {
            file_ << isoNow() << "  " << text << '\n';
            file_.flush();
        }
    }

private:
    std::ofstream file_;
};

std::string md5OfFile(const std::filesystem::path& file)
{
    std::string data;
    std::string error;
    if (!fileio::readWholeFile(file, data, error)) {
        return {};
    }
    return library::hvscMd5({reinterpret_cast<const std::uint8_t*>(data.data()), data.size()}).hex();
}

double since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::chrono::milliseconds ms(double seconds)
{
    return std::chrono::milliseconds(static_cast<long long>(seconds * 1000.0));
}

// One take: the capture runs from before the player starts until after it stopped.
TakeResult recordTake(recording::Capture& capture, const Session& session, Player& player,
                      const Take& take, const std::filesystem::path& wav)
{
    TakeResult result;
    result.started = isoNow();
    if (!capture.start(wav)) {
        result.problems.push_back("capture: " + capture.lastError());
        return result;
    }
    const auto start = std::chrono::steady_clock::now();
    bool ok = sleepUnlessStopped(ms(session.leadIn));
    std::string error;
    bool started = false;
    if (ok) {
        result.playerStart = since(start);
        started = player.start(take, error);
        if (!started) {
            result.problems.push_back("start: " + error);
            ok = false;
        }
    }
    if (ok) {
        if (player.endsItself()) {
            if (!player.waitForEnd(ms(take.seconds) + selfTimedSlack, error)) {
                result.problems.push_back(error);
                ok = false;
            }
        } else {
            // Printing the capture's progress while the tune plays.
            const auto end = std::chrono::steady_clock::now() + ms(take.seconds);
            while (std::chrono::steady_clock::now() < end && !stopRequested()) {
                sleepUnlessStopped(std::chrono::milliseconds(500));
                printProgress(capture.stats(), session.capture, since(start));
            }
            std::printf("\n");
            ok = !stopRequested();
        }
    }
    result.playerStop = since(start);
    if (started || player.endsItself()) {
        error.clear();
        if (!player.stop(error)) {
            result.problems.push_back("stop: " + error);
            ok = false;
        }
    }
    // The tail: what's left ringing, hanging notes, the click of the reset.
    if (!stopRequested()) {
        sleepUnlessStopped(ms(session.tail));
    } else {
        result.problems.push_back("stopped by the user");
        ok = false;
    }
    result.stats = capture.stop();
    result.captureEnd = since(start);
    result.command = player.command();
    result.exitCode = player.exitCode();
    CaptureVerdict verdict = reportCapture(result.stats, session.capture);
    // A device that stalls delivers less than the time it ran. WASAPI loopback delivers
    // nothing while nothing plays, so there it's only a note.
    const double delivered = static_cast<double>(result.stats.framesCaptured) / session.capture.sampleRate;
    if (delivered < 0.98 * result.captureEnd - 0.1) {
        char line[160];
        std::snprintf(line, sizeof(line), "the device delivered %.2f s of audio in %.2f s%s", delivered,
                      result.captureEnd,
                      session.capture.loopback ? " (loopback is silent while nothing plays)" : "");
        verdict.problems.emplace_back(line);
        verdict.ok = verdict.ok && session.capture.loopback;
    }
    result.problems.insert(result.problems.end(), verdict.problems.begin(), verdict.problems.end());
    result.complete = ok && verdict.ok;
    return result;
}

void printUsage()
{
    std::printf("Usage: sid_record run SESSION.json [--dry-run] [--only TEXT] [--side NAME] [--redo]\n"
                "  --dry-run    check the session and the sides, print the plan, record nothing\n"
                "  --only TEXT  only the tunes whose path contains TEXT\n"
                "  --side NAME  only that side\n"
                "  --redo       record the takes again that are already complete\n");
}

} // namespace

int runSession(const std::vector<std::string>& args)
{
    std::string path;
    std::string only;
    std::string onlySide;
    bool dryRun = false;
    bool redo = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--dry-run") {
            dryRun = true;
        } else if (args[i] == "--redo") {
            redo = true;
        } else if (args[i] == "--only" && i + 1 < args.size()) {
            only = args[++i];
        } else if (args[i] == "--side" && i + 1 < args.size()) {
            onlySide = args[++i];
        } else if (path.empty() && !args[i].starts_with("--")) {
            path = args[i];
        } else {
            printUsage();
            return exitUsage;
        }
    }
    if (path.empty()) {
        printUsage();
        return exitUsage;
    }

    Session session;
    std::string error;
    if (!loadSession(std::filesystem::absolute(fileio::pathFromUtf8(path)), session, error)) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), error.c_str());
        return exitUsage;
    }

    // The takes to record, in order: for each tune, each take, each side, so the sides
    // alternate and a slow change (the room warming up, the chips) touches them alike.
    struct Planned {
        std::size_t tune;
        std::uint32_t take;
        std::size_t side;
    };
    std::vector<Planned> plan;
    std::vector<bool> sideUsed(session.sides.size(), false);
    double plannedSeconds = 0;
    for (std::size_t t = 0; t < session.tunes.size(); ++t) {
        const TuneConfig& tune = session.tunes[t];
        if (!only.empty() && tune.path.find(only) == std::string::npos) {
            continue;
        }
        for (std::uint32_t k = 1; k <= tune.takes; ++k) {
            for (std::size_t s = 0; s < session.sides.size(); ++s) {
                const SideConfig& side = session.sides[s];
                if (!onlySide.empty() && side.name != onlySide) {
                    continue;
                }
                if (!tune.sides.empty() && std::find(tune.sides.begin(), tune.sides.end(), side.name) == tune.sides.end()) {
                    continue;
                }
                plan.push_back({t, k, s});
                sideUsed[s] = true;
                plannedSeconds += session.leadIn + tune.seconds + session.tail + session.pause;
            }
        }
    }
    if (plan.empty()) {
        std::fprintf(stderr, "nothing to record (check --only and --side)\n");
        return exitUsage;
    }

    std::printf("Session %s: %zu takes, about %.0f min, into %s\n", fileio::utf8FromPath(session.file).c_str(),
                plan.size(), plannedSeconds / 60.0, fileio::utf8FromPath(session.output).c_str());
    bool missing = false;
    for (const TuneConfig& tune : session.tunes) {
        std::error_code code;
        if (!std::filesystem::is_regular_file(tune.file, code)) {
            std::fprintf(stderr, "  missing tune: %s (%s)\n", tune.path.c_str(), fileio::utf8FromPath(tune.file).c_str());
            missing = true;
        }
    }
    if (missing) {
        return exitFail;
    }

    std::vector<std::unique_ptr<Player>> players(session.sides.size());
    std::printf("Sides:\n");
    for (std::size_t s = 0; s < session.sides.size(); ++s) {
        if (!sideUsed[s]) {
            continue;
        }
        players[s] = makePlayer(session.sides[s], error);
        if (!players[s] || !players[s]->check(error)) {
            std::fprintf(stderr, "side '%s': %s\n", session.sides[s].name.c_str(), error.c_str());
            return exitFail;
        }
    }

    recording::Capture capture;
    if (!capture.open(session.capture)) {
        std::fprintf(stderr, "Capture refused: %s\n", capture.lastError().c_str());
        return exitFail;
    }
    printDevice(capture);

    if (dryRun) {
        std::printf("Plan:\n");
        for (const Planned& p : plan) {
            const TuneConfig& tune = session.tunes[p.tune];
            const std::filesystem::path folder = session.output / tuneFolder(p.tune, tune);
            const std::string base = session.sides[p.side].name + "-" + std::to_string(p.take);
            const bool done = !redo && manifestComplete(folder / (base + ".json"));
            std::printf("  %s %-40s take %u  %-10s %6.0f s  %s\n", done ? "done" : "    ",
                        tuneFolder(p.tune, tune).c_str(), p.take, session.sides[p.side].name.c_str(),
                        tune.seconds, tune.purpose.c_str());
        }
        return exitOk;
    }

    std::error_code code;
    std::filesystem::create_directories(session.output, code);
    if (code) {
        std::fprintf(stderr, "can't create %s: %s\n", fileio::utf8FromPath(session.output).c_str(),
                     code.message().c_str());
        return exitFail;
    }
    // What was asked for, kept with what it gave.
    std::filesystem::copy_file(session.file, session.output / "session.json",
                               std::filesystem::copy_options::overwrite_existing, code);
    SessionLog log(session.output / "session.log");
    log.line("session started: " + std::to_string(plan.size()) + " takes, capture " + capture.device().name + " at " +
             std::to_string(capture.device().sampleRate) + " Hz " + capture.device().format);

    std::size_t recorded = 0;
    std::size_t skipped = 0;
    std::size_t failed = 0;
    for (std::size_t i = 0; i < plan.size() && !stopRequested(); ++i) {
        const Planned& p = plan[i];
        const TuneConfig& tune = session.tunes[p.tune];
        const SideConfig& side = session.sides[p.side];
        const std::filesystem::path folder = session.output / tuneFolder(p.tune, tune);
        const std::string base = side.name + "-" + std::to_string(p.take);
        const std::filesystem::path manifest = folder / (base + ".json");
        if (!redo && manifestComplete(manifest)) {
            ++skipped;
            continue;
        }
        std::filesystem::create_directories(folder, code);

        Take take;
        take.tune = tune.file;
        take.tuneLabel = tune.path;
        take.subtune = tune.subtune;
        take.seconds = tune.seconds;
        take.playerLog = folder / (base + ".player.log");

        char heading[512];
        std::snprintf(heading, sizeof(heading), "[%zu/%zu] %s take %u on %s: %.0f s%s%s", i + 1, plan.size(),
                      tuneFolder(p.tune, tune).c_str(), p.take, side.name.c_str(), tune.seconds,
                      tune.purpose.empty() ? "" : " - ", tune.purpose.c_str());
        log.line(heading);
        TakeResult result = recordTake(capture, session, *players[p.side], take, folder / (base + ".wav"));
        if (!writeManifest(manifest, session, side, tune, p.take, md5OfFile(tune.file), capture.device(), result,
                           error)) {
            result.problems.push_back("manifest: " + error);
            result.complete = false;
        }
        for (const std::string& problem : result.problems) {
            log.line("  " + problem);
        }
        log.line(result.complete ? "  done" : "  FAILED");
        ++(result.complete ? recorded : failed);
        if (i + 1 < plan.size() && !stopRequested()) {
            sleepUnlessStopped(ms(session.pause));
        }
    }
    capture.close();
    log.line("session ended" + std::string(stopRequested() ? " (stopped)" : "") + ": " + std::to_string(recorded) +
             " recorded, " + std::to_string(failed) + " failed, " + std::to_string(skipped) +
             " already done");
    return failed == 0 && !stopRequested() ? exitOk : exitFail;
}

} // namespace flipsid::record
