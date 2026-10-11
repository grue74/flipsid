// SPDX-License-Identifier: GPL-2.0-or-later

#include <flipsid/hvsc/install.h>

#include <flipsid/common/file_io.h>
#include <flipsid/hvsc/download.h>

#include <algorithm>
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

} // namespace

InstallPlan planInstall(const fs::path& release, const fs::path& collection)
{
    InstallPlan plan;
    const std::vector<TopEntry> fresh = topEntries(release);
    const std::vector<TopEntry> present = topEntries(collection);
    const auto has = [](const std::vector<TopEntry>& entries, const fs::path& name) {
        return std::any_of(entries.begin(), entries.end(), [&](const TopEntry& e) { return e.name == name; });
    };
    for (const TopEntry& entry : fresh) {
        (has(present, entry.name) ? plan.replaced : plan.added).push_back(shown(entry));
    }
    for (const TopEntry& entry : present) {
        if (!has(fresh, entry.name)) {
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
