// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/player/tune_files.h>

#include <sidplayfp/SidTune.h>

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

namespace flipsid {
namespace {

// Far above any SID, MUS or PRG (a C64 has 64 KB), low enough that dropping a video file
// on the window fails at once instead of reading gigabytes.
constexpr std::uintmax_t maxTuneFileSize = 4 * 1024 * 1024;

std::filesystem::path pathFromUtf8(std::string_view utf8)
{
    // Through char8_t: on Windows, a narrow std::string would be read in the ANSI code page.
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

bool readFile(std::string_view path, std::vector<std::uint8_t>& data, std::string& error)
{
    std::filesystem::path file;
    try {
        file = pathFromUtf8(path);
    } catch (const std::exception&) {
        // Windows converts to UTF-16 here and throws on bytes that aren't UTF-8 (e.g. a
        // tool's argv in the ANSI code page).
        error = "the file name isn't valid UTF-8";
        return false;
    }
    std::error_code ec;
    if (std::filesystem::is_directory(file, ec)) {
        error = "it's a folder, not a file";
        return false;
    }
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec) {
        error = ec.message();
        return false;
    }
    if (size == 0) {
        error = "the file is empty";
        return false;
    }
    if (size > maxTuneFileSize) {
        error = "the file is too large for a SID tune";
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "can't open the file";
        return false;
    }
    data.resize(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size)) {
        error = "can't read the file";
        return false;
    }
    return true;
}

// A PSID/RSID whose data offset points at or past the file's end (#474): libsidplayfp
// 3.1.1 takes the header's offset unchecked (PSID.cpp: m_fileOffset = pHeader.data), so
// buf.size() - m_fileOffset wraps and resolveAddrs() reads past the buffer. It needs at
// least the two bytes it reads at the offset there. With a header load address of 0 those
// two bytes are the load address, the offset moves past them, and the same read lands
// after them (SidTuneBase.cpp, m_fixLoad), so at least one byte of data has to follow.
// MUS and PRG files have other magic and aren't looked at; everything else about the
// header is libsidplayfp's to judge.
bool dataOffsetPastEnd(const std::vector<std::uint8_t>& data)
{
    constexpr std::size_t magicSize = 4;
    constexpr std::size_t dataOffsetField = 6;
    constexpr std::size_t loadAddressField = 8;
    if (data.size() < loadAddressField + 2) {
        return false;
    }
    const std::string_view magic(reinterpret_cast<const char*>(data.data()), magicSize);
    if (magic != "PSID" && magic != "RSID") {
        return false;
    }
    const std::size_t offset = (static_cast<std::size_t>(data[dataOffsetField]) << 8) |
                               data[dataOffsetField + 1];
    const bool loadAddressInData = data[loadAddressField] == 0 && data[loadAddressField + 1] == 0;
    return offset + (loadAddressInData ? 3 : 2) > data.size();
}

// SidTune's loader callback is a plain function pointer, so the files it should serve are
// passed through a thread-local: only the thread parsing sees them.
struct LoaderContext {
    const TuneFiles* files = nullptr;
    TuneFiles* record = nullptr; // set while companions may be read from disk
};
thread_local const LoaderContext* loaderContext = nullptr;

void loadFromContext(const char* fileName, std::vector<std::uint8_t>& buffer)
{
    buffer.clear();
    const LoaderContext* context = loaderContext;
    if (context == nullptr || fileName == nullptr) {
        return;
    }
    const std::string_view name(fileName);
    const TuneFiles& files = *context->files;
    if (name == files.name) {
        buffer = files.data;
        return;
    }
    const auto known = std::find_if(files.companions.begin(), files.companions.end(),
                                    [name](const auto& entry) { return entry.first == name; });
    if (known != files.companions.end()) {
        buffer = known->second;
    } else if (context->record != nullptr) {
        std::string ignored;
        if (!readFile(name, buffer, ignored)) {
            buffer.clear();
        }
        context->record->companions.emplace_back(std::string(name), buffer);
    }
    // libsidplayfp's own loader throws its private loadError for a missing file, which it
    // then ignores for companions. We can't throw that type, and an empty buffer isn't safe
    // (MUS detection indexes it), so a missing file becomes one byte: too short to be any
    // format, which libsidplayfp treats as "not this one".
    if (buffer.empty()) {
        buffer.push_back(0);
    }
}

std::unique_ptr<SidTune> parse(const LoaderContext& context, std::string& error)
{
    if (dataOffsetPastEnd(context.files->data)) {
        error = "not a valid SID file: its data offset is past the end of the file";
        return nullptr;
    }
    const LoaderContext* previous = loaderContext;
    loaderContext = &context;
    std::unique_ptr<SidTune> tune;
    try {
        // separatorIsSlash: otherwise libsidplayfp treats ':' as the path separator on macOS.
        tune = std::make_unique<SidTune>(&loadFromContext, context.files->name.c_str(), nullptr,
                                         /*separatorIsSlash=*/true);
    } catch (const std::exception& e) {
        // libsidplayfp catches only its own load errors. Its MUS loader, for one, looks
        // for the companion .str by erasing from the name's last '.', which throws
        // std::out_of_range for a name without one (3.1.1).
        loaderContext = previous;
        error = std::string("the tune couldn't be read (") + e.what() + ")";
        return nullptr;
    }
    loaderContext = previous;
    if (!tune->getStatus()) {
        error = tune->statusString();
        return nullptr;
    }
    return tune;
}

} // namespace

bool readTuneFile(std::string_view path, TuneFiles& files, std::string& error)
{
    files.name = std::string(path);
    files.companions.clear();
    files.readCompanionsFromDisk = true;
    return readFile(path, files.data, error);
}

std::unique_ptr<SidTune> parseTune(TuneFiles& files, std::string& error)
{
    LoaderContext context;
    context.files = &files;
    context.record = files.readCompanionsFromDisk ? &files : nullptr;
    auto tune = parse(context, error);
    files.readCompanionsFromDisk = false;
    return tune;
}

std::unique_ptr<SidTune> parseTune(const TuneFiles& files, std::string& error)
{
    LoaderContext context;
    context.files = &files;
    return parse(context, error);
}

} // namespace flipsid
