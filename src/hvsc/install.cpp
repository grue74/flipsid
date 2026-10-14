// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/hvsc/install.h>

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <system_error>

namespace flipsid::hvsc {

namespace {

namespace fs = std::filesystem;

struct TopEntry {
    fs::path name;
    bool folder = false;
};

// A folder's own entries, sorted by name; empty for a folder that isn't there.
std::vector<TopEntry> topEntries(const fs::path& folder)
{
    std::vector<TopEntry> entries;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        entries.push_back({it->path().filename(), it->is_directory(typeError)});
    }
    std::sort(entries.begin(), entries.end(),
              [](const TopEntry& a, const TopEntry& b) { return a.name < b.name; });
    return entries;
}

std::string shown(const TopEntry& entry)
{
    return fileio::utf8FromPath(entry.name) + (entry.folder ? "/" : "");
}

// Where the collection's old entries wait until the new ones are in: a folder beside it
// that isn't there yet.
fs::path asideFolderFor(const fs::path& collection)
{
    for (int n = 0;; ++n) {
        fs::path aside = collection;
        aside += n == 0 ? ".old" : ".old" + std::to_string(n);
        std::error_code ec;
        if (!fs::exists(aside, ec)) {
            return aside;
        }
    }
}

std::string lowered(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

bool listed(const std::vector<TopEntry>& entries, const fs::path& name)
{
    return std::any_of(entries.begin(), entries.end(), [&](const TopEntry& e) { return e.name == name; });
}

// Is `entry` what the file system finds in `folder` (whose entries are `entries`) under
// `name`? installRelease() asks the file system, and on the volumes macOS and Windows make
// by default "DEMOS" finds a folder spelled "Demos": that one is replaced. Where both
// spellings are listed the volume tells them apart, and only the exact one is.
bool answersTo(const fs::path& folder, const std::vector<TopEntry>& entries, const TopEntry& entry,
               const fs::path& name)
{
    if (entry.name == name) {
        return true;
    }
    if (lowered(fileio::utf8FromPath(entry.name)) != lowered(fileio::utf8FromPath(name)) ||
        listed(entries, name)) {
        return false;
    }
    std::error_code ec;
    return fs::exists(fs::symlink_status(folder / name, ec));
}

// What HVSC has at its top (install.h says which of this is a guess). A folder or a file:
// installRelease() replaces by the name alone.
bool isHvscTopName(const fs::path& folder, const std::vector<TopEntry>& entries, const TopEntry& entry)
{
    constexpr std::string_view certain[] = {"DEMOS", "DOCUMENTS", "GAMES", "MUSICIANS", "update", "readme.1st"};
    for (const std::string_view name : certain) {
        if (answersTo(folder, entries, entry, fs::path(name))) {
            return true;
        }
    }
    // "10_Years_HVSC_1.d64", "20_Years_HVSC.d64": a number, then the words. The guessed
    // names can't be asked for one by one, so any spelling of them counts as HVSC's: that
    // way round a wrong guess only leaves a kept file off the list. They are files.
    if (entry.folder) {
        return false;
    }
    const std::string name = lowered(fileio::utf8FromPath(entry.name));
    const std::size_t digits = name.find_first_not_of("0123456789");
    if (digits != 0 && digits != std::string::npos &&
        std::string_view(name).substr(digits).starts_with("_years_hvsc")) {
        return true;
    }
    return name.starts_with("hvsc_intro_");
}

} // namespace

std::vector<std::string> ownTopEntries(const fs::path& collection)
{
    std::vector<std::string> own;
    const std::vector<TopEntry> entries = topEntries(collection);
    for (const TopEntry& entry : entries) {
        if (!isHvscTopName(collection, entries, entry)) {
            own.push_back(shown(entry));
        }
    }
    return own;
}

std::vector<std::string> hvscTopEntries(const fs::path& collection)
{
    std::vector<std::string> theirs;
    const std::vector<TopEntry> entries = topEntries(collection);
    for (const TopEntry& entry : entries) {
        if (isHvscTopName(collection, entries, entry)) {
            theirs.push_back(shown(entry));
        }
    }
    return theirs;
}

InstallPlan planInstall(const fs::path& release, const fs::path& collection)
{
    InstallPlan plan;
    const std::vector<TopEntry> fresh = topEntries(release);
    const std::vector<TopEntry> present = topEntries(collection);
    // As installRelease() decides it: by what the file system finds under the release's
    // name, which on a volume that ignores case is also a folder spelled another way.
    for (const TopEntry& entry : fresh) {
        std::error_code ec;
        const bool there = fs::exists(fs::symlink_status(collection / entry.name, ec));
        (there ? plan.replaced : plan.added).push_back(shown(entry));
    }
    for (const TopEntry& entry : present) {
        const bool goes = std::any_of(fresh.begin(), fresh.end(), [&](const TopEntry& f) {
            return answersTo(collection, present, entry, f.name);
        });
        if (!goes) {
            plan.kept.push_back(shown(entry));
        }
    }
    return plan;
}

InstallResult installRelease(const fs::path& release, const fs::path& collection)
{
    InstallResult result;
    const std::vector<TopEntry> fresh = topEntries(release);
    if (fresh.empty()) {
        result.message = fileio::utf8FromPath(release) + ": no unpacked release there";
        return result;
    }
    result.plan = planInstall(release, collection);

    std::error_code ec;
    fs::create_directories(collection, ec);
    if (ec) {
        result.message = fileio::utf8FromPath(collection) + ": " + ec.message();
        return result;
    }
    const fs::path aside = asideFolderFor(collection);
    fs::create_directory(aside, ec);
    if (ec) {
        result.message = fileio::utf8FromPath(aside) + ": " + ec.message();
        return result;
    }

    // Each entry in two renames: the old one aside, the new one in. `done` is how many
    // are through, for the way back.
    std::size_t done = 0;
    bool movedAside = false; // of entry `done`, when its second rename failed
    std::string failure;
    for (; done < fresh.size(); ++done) {
        const fs::path& name = fresh[done].name;
        movedAside = false;
        if (fs::exists(fs::symlink_status(collection / name, ec))) {
            fs::rename(collection / name, aside / name, ec);
            if (ec) {
                failure = fileio::utf8FromPath(collection / name) + " can't be moved away: " + ec.message();
                break;
            }
            movedAside = true;
        }
        fs::rename(release / name, collection / name, ec);
        if (ec) {
            failure = fileio::utf8FromPath(name) + " can't be moved into the collection: " + ec.message();
            break;
        }
    }

    if (!failure.empty()) {
        // Back to how it was: the new ones out again, the old ones in.
        bool undone = true;
        if (movedAside) {
            fs::rename(aside / fresh[done].name, collection / fresh[done].name, ec);
            undone = undone && !ec;
        }
        for (std::size_t i = done; i-- > 0;) {
            const fs::path& name = fresh[i].name;
            fs::rename(collection / name, release / name, ec);
            undone = undone && !ec;
            if (fs::exists(fs::symlink_status(aside / name, ec))) {
                fs::rename(aside / name, collection / name, ec);
                undone = undone && !ec;
            }
        }
        if (undone) {
            fs::remove(aside, ec);
        } else {
            failure += ". Putting the old collection back failed too: what is missing is in " +
                       fileio::utf8FromPath(aside);
        }
        result.message = std::move(failure);
        return result;
    }

    // The new collection is in place. What is left is tidying: a failure here isn't one
    // of the update.
    fs::remove_all(aside, ec);
    fs::remove(release, ec);
    result.ok = true;
    return result;
}

std::optional<int> installedRelease(const fs::path& collection)
{
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(collection / "DOCUMENTS" / "hv_sids.txt", text, error, 64 * 1024)) {
        return std::nullopt;
    }
    return parseHvscRelease(text);
}

std::uint64_t requiredFreeBytes(std::uint64_t archiveBytes)
{
    return archiveBytes * 6 + 32ull * 1024 * 1024;
}

std::optional<std::uint64_t> freeBytesAt(const fs::path& path)
{
    std::error_code ec;
    fs::path at = fs::absolute(path, ec);
    if (ec) {
        return std::nullopt;
    }
    while (!fs::exists(at, ec) && at.has_parent_path() && at.parent_path() != at) {
        at = at.parent_path();
    }
    const fs::space_info space = fs::space(at, ec);
    if (ec || space.available == static_cast<std::uintmax_t>(-1)) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(space.available);
}

} // namespace flipsid::hvsc
