// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/platform/xdg_mime.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace flipsid::platform {

namespace {

namespace fs = std::filesystem;

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::vector<std::string> split(std::string_view s, char separator)
{
    std::vector<std::string> parts;
    while (!s.empty()) {
        const std::size_t at = s.find(separator);
        const std::string_view part = trim(s.substr(0, at));
        if (!part.empty()) {
            parts.emplace_back(part);
        }
        if (at == std::string_view::npos) {
            break;
        }
        s.remove_prefix(at + 1);
    }
    return parts;
}

// An ini-style file (a desktop entry or a mimeapps.list): group -> key -> value, the
// first of a key in a group kept. Missing or unreadable: empty.
using IniFile = std::map<std::string, std::map<std::string, std::string>, std::less<>>;

IniFile readIni(const fs::path& path)
{
    IniFile ini;
    std::ifstream in(path);
    std::string line;
    std::string group;
    while (std::getline(in, line)) {
        const std::string_view text = trim(line);
        if (text.empty() || text.front() == '#') {
            continue;
        }
        if (text.front() == '[' && text.back() == ']') {
            group = std::string(text.substr(1, text.size() - 2));
            continue;
        }
        const std::size_t equals = text.find('=');
        if (equals == std::string_view::npos || group.empty()) {
            continue;
        }
        ini[group].emplace(std::string(trim(text.substr(0, equals))), std::string(trim(text.substr(equals + 1))));
    }
    return ini;
}

std::vector<std::string> listValue(const IniFile& ini, std::string_view group, std::string_view key)
{
    const auto g = ini.find(group);
    if (g == ini.end()) {
        return {};
    }
    const auto k = g->second.find(std::string(key));
    return k == g->second.end() ? std::vector<std::string>{} : split(k->second, ';');
}

struct DesktopEntry {
    bool hidden = false;
    std::vector<std::string> mimeTypes;
};

// Installed desktop entries by id, in the data folders' order: the first of an id wins
// (~/.local/share hides /usr/share), as the specification says. An entry in a subfolder
// has the folder in its id ("kde4/foo.desktop" is "kde4-foo.desktop").
struct Installed {
    std::map<std::string, DesktopEntry, std::less<>> byId;
    std::vector<std::string> order;
};

Installed installedEntries(const std::vector<fs::path>& applicationDirs)
{
    Installed installed;
    for (const fs::path& dir : applicationDirs) {
        std::error_code ec;
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (it->path().extension() == ".desktop" && it->is_regular_file(ec)) {
                files.push_back(it->path());
            }
        }
        // Directory order isn't defined: sorted, so the result doesn't change between runs.
        std::sort(files.begin(), files.end());
        for (const fs::path& file : files) {
            std::string id = file.lexically_relative(dir).generic_string();
            std::replace(id.begin(), id.end(), '/', '-');
            if (installed.byId.contains(id)) {
                continue;
            }
            const IniFile ini = readIni(file);
            DesktopEntry entry;
            if (const auto g = ini.find("Desktop Entry"); g != ini.end()) {
                const auto hidden = g->second.find("Hidden");
                entry.hidden = hidden != g->second.end() && hidden->second == "true";
            }
            entry.mimeTypes = listValue(ini, "Desktop Entry", "MimeType");
            installed.byId.emplace(id, std::move(entry));
            installed.order.push_back(id);
        }
    }
    return installed;
}

bool usable(const Installed& installed, std::string_view id)
{
    const auto it = installed.byId.find(id);
    return it != installed.byId.end() && !it->second.hidden;
}

std::vector<std::string> pathList(const char* value, std::vector<std::string> fallback)
{
    if (value == nullptr || *value == '\0') {
        return fallback;
    }
    return split(value, ':');
}

} // namespace

XdgDirs xdgDirsFromEnvironment()
{
    XdgDirs dirs;
    const char* home = std::getenv("HOME");
    const std::string homeDir = home != nullptr ? home : "";
    const char* configHome = std::getenv("XDG_CONFIG_HOME");
    dirs.configHome = configHome != nullptr && *configHome != '\0' ? configHome : homeDir + "/.config";
    dirs.configDirs = pathList(std::getenv("XDG_CONFIG_DIRS"), {"/etc/xdg"});
    const char* dataHome = std::getenv("XDG_DATA_HOME");
    dirs.dataHome = dataHome != nullptr && *dataHome != '\0' ? dataHome : homeDir + "/.local/share";
    dirs.dataDirs = pathList(std::getenv("XDG_DATA_DIRS"), {"/usr/local/share", "/usr/share"});
    for (std::string desktop : pathList(std::getenv("XDG_CURRENT_DESKTOP"), {})) {
        std::transform(desktop.begin(), desktop.end(), desktop.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        dirs.desktops.push_back(std::move(desktop));
    }
    return dirs;
}

XdgMimeApps xdgMimeApps(const XdgDirs& dirs, std::string_view mimeType)
{
    // The lists by precedence: for each folder, the desktops' own lists, then the plain one.
    std::vector<fs::path> listFolders;
    listFolders.emplace_back(dirs.configHome);
    for (const std::string& dir : dirs.configDirs) {
        listFolders.emplace_back(dir);
    }
    std::vector<fs::path> applicationDirs;
    applicationDirs.push_back(fs::path(dirs.dataHome) / "applications");
    for (const std::string& dir : dirs.dataDirs) {
        applicationDirs.push_back(fs::path(dir) / "applications");
    }
    listFolders.insert(listFolders.end(), applicationDirs.begin(), applicationDirs.end());
    std::vector<IniFile> lists;
    for (const fs::path& folder : listFolders) {
        if (folder.empty()) {
            continue;
        }
        for (const std::string& desktop : dirs.desktops) {
            lists.push_back(readIni(folder / (desktop + "-mimeapps.list")));
        }
        lists.push_back(readIni(folder / "mimeapps.list"));
    }

    const Installed installed = installedEntries(applicationDirs);
    XdgMimeApps result;
    for (const IniFile& list : lists) {
        for (const std::string& id : listValue(list, "Default Applications", mimeType)) {
            if (usable(installed, id)) {
                result.defaultApp = id;
                return result;
            }
        }
    }

    // No default: what opens it. A list's removals apply to the lists below it and to the
    // entries' own MimeType lines, not to its own additions.
    std::set<std::string, std::less<>> removed;
    const auto add = [&](const std::string& id) {
        if (usable(installed, id) && !removed.contains(id) &&
            std::find(result.associated.begin(), result.associated.end(), id) == result.associated.end()) {
            result.associated.push_back(id);
        }
    };
    for (const IniFile& list : lists) {
        for (const std::string& id : listValue(list, "Added Associations", mimeType)) {
            add(id);
        }
        for (std::string& id : listValue(list, "Removed Associations", mimeType)) {
            removed.insert(std::move(id));
        }
    }
    for (const std::string& id : installed.order) {
        const DesktopEntry& entry = installed.byId.find(id)->second;
        if (std::find(entry.mimeTypes.begin(), entry.mimeTypes.end(), mimeType) != entry.mimeTypes.end()) {
            add(id);
        }
    }
    return result;
}

bool xdgOpensWith(const XdgMimeApps& apps, std::string_view desktopId)
{
    if (!apps.defaultApp.empty()) {
        return apps.defaultApp == desktopId;
    }
    return apps.associated.size() == 1 && apps.associated.front() == desktopId;
}

} // namespace flipsid::platform
