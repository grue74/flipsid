// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/player/c64_roms.h>

#include <sidplayfp/SidInfo.h>
#include <sidplayfp/sidplayfp.h>

#include <array>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <system_error>

namespace flipsid {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path)
{
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string lowercase(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c + ('a' - 'A'));
        }
    }
    return text;
}

// Most likely first: the C64's last revision of each, then the earlier ones (VICE ships
// all three KERNALs), then the names other emulators and ROM dumps use. Other machines'
// images (SX-64, the Japanese C64) aren't looked for: they'd only be picked up by mistake.
constexpr std::array<std::string_view, 9> kernalNames{
    "kernal-901227-03.bin", "kernal-901227-02.bin", "kernal-901227-01.bin",
    "kernal", "kernal.bin", "kernal.rom",
    "901227-03.bin", "901227-02.bin", "901227-01.bin"};
constexpr std::array<std::string_view, 5> basicNames{
    "basic-901226-01.bin", "basic", "basic.bin", "basic.rom", "901226-01.bin"};
constexpr std::array<std::string_view, 5> chargenNames{
    "chargen-901225-01.bin", "chargen", "chargen.bin", "chargen.rom", "901225-01.bin"};

// The regular files of a folder by lowercase name, so names match on case-sensitive file
// systems too.
std::map<std::string, fs::path> filesIn(const fs::path& dir)
{
    std::map<std::string, fs::path> files;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        if (it->is_regular_file(typeError)) {
            files.emplace(lowercase(utf8(it->path().filename())), it->path());
        }
    }
    return files;
}

bool readExactly(const fs::path& path, std::size_t size, std::vector<std::uint8_t>& data,
                 std::string& problem)
{
    std::error_code ec;
    const std::uintmax_t actual = fs::file_size(path, ec);
    if (ec) {
        problem = ec.message();
        return false;
    }
    if (actual != size) {
        problem = std::to_string(actual) + " bytes, not " + std::to_string(size);
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    data.resize(size);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
    if (!in || in.gcount() != static_cast<std::streamsize>(size)) {
        data.clear();
        problem = "can't read it";
        return false;
    }
    return true;
}

template <std::size_t N>
void find(const std::vector<std::map<std::string, fs::path>>& folders,
          const std::array<std::string_view, N>& names, std::size_t size, const char* what,
          C64Rom& rom, std::vector<std::string>& problems)
{
    for (const std::string_view name : names) {
        for (const auto& files : folders) {
            const auto found = files.find(std::string(name));
            if (found == files.end()) {
                continue;
            }
            std::string problem;
            if (readExactly(found->second, size, rom.data, problem)) {
                rom.file = utf8(found->second);
                return;
            }
            problems.push_back(std::string(what) + ": skipped " + utf8(found->second) + " (" +
                               problem + ")");
        }
    }
    problems.push_back(std::string(what) + ": not found");
}

} // namespace

C64Roms loadC64Roms(std::string_view directory)
{
    C64Roms roms;
    roms.directory = std::string(directory);
    if (directory.empty()) {
        return roms;
    }
    fs::path dir;
    try {
        dir = fs::path(std::u8string(directory.begin(), directory.end()));
    } catch (const std::exception&) {
        roms.problems.push_back("the folder name isn't valid UTF-8");
        return roms;
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        roms.problems.push_back(roms.directory + " isn't a folder");
        return roms;
    }
    // VICE's data folder has one subfolder per machine; the C64's is "C64".
    std::vector<std::map<std::string, fs::path>> folders;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        if (it->is_directory(typeError) && lowercase(utf8(it->path().filename())) == "c64") {
            folders.push_back(filesIn(it->path()));
            break;
        }
    }
    folders.push_back(filesIn(dir));

    find(folders, kernalNames, kernalRomSize, "KERNAL", roms.kernal, roms.problems);
    find(folders, basicNames, basicRomSize, "BASIC", roms.basic, roms.problems);
    find(folders, chargenNames, chargenRomSize, "CHARGEN", roms.chargen, roms.problems);

    if (roms.any()) {
        // libsidplayfp names the images it knows by their MD5; an engine is the only way to
        // ask. It copies them, so this one can go right away.
        sidplayfp probe;
        probe.setRoms(roms.kernal.present() ? roms.kernal.data.data() : nullptr,
                      roms.basic.present() ? roms.basic.data.data() : nullptr,
                      roms.chargen.present() ? roms.chargen.data.data() : nullptr);
        const SidInfo& info = probe.info();
        const auto describe = [](C64Rom& rom, const char* description) {
            if (rom.present() && description != nullptr) {
                rom.description = description;
            }
        };
        describe(roms.kernal, info.kernalDesc());
        describe(roms.basic, info.basicDesc());
        describe(roms.chargen, info.chargenDesc());
    }
    return roms;
}

std::string findBundledRoms(const std::vector<std::string>& candidates)
{
    for (const std::string& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        std::error_code error;
        try {
            const std::filesystem::path folder(std::u8string(candidate.begin(), candidate.end()));
            if (std::filesystem::is_directory(folder / "C64", error)) {
                return candidate;
            }
        } catch (const std::exception&) {
            // Not a path this platform can have: not this one.
        }
    }
    return {};
}

std::string romsText(const RomsInUse& roms)
{
    std::vector<const char*> names;
    if (roms.kernal) {
        names.push_back("KERNAL");
    }
    if (roms.basic) {
        names.push_back("BASIC");
    }
    if (roms.chargen) {
        names.push_back("CHARGEN");
    }
    if (names.empty()) {
        return "none";
    }
    std::string text = names[0];
    for (std::size_t i = 1; i < names.size(); ++i) {
        text += i + 1 == names.size() ? " and " : ", ";
        text += names[i];
    }
    return text;
}

} // namespace flipsid
