// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/theme_file.h>

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <system_error>

namespace flipsid::ui {
namespace {

constexpr std::uintmax_t maxThemeBytes = 1024 * 1024;
constexpr double minFontSize = 6.0;
constexpr double maxFontSize = 96.0;
constexpr double maxMetric = 64.0;

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string memberKey(yyjson_val* key)
{
    return std::string(yyjson_get_str(key), yyjson_get_len(key));
}

// A path inside the theme's folder: relative, without "..", so the folder stays
// self-contained.
bool insideFolder(std::string_view file)
{
    // Drive letters and backslashes too, which only Windows would read as a root: the
    // theme must mean the same everywhere.
    if (file.empty() || file.find(':') != std::string_view::npos ||
        file.find('\\') != std::string_view::npos) {
        return false;
    }
    std::filesystem::path path;
    try {
        path = fileio::pathFromUtf8(file);
    } catch (const std::system_error&) {
        return false; // not UTF-8 (Windows can't make a path of it)
    }
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) {
        return false;
    }
    return std::none_of(path.begin(), path.end(), [](const std::filesystem::path& part) {
        return part == "..";
    });
}

std::optional<ImVec4> readColor(const json::Reader& object, std::string_view key)
{
    const std::optional<std::string> text = object.string(key);
    if (!text) {
        return std::nullopt;
    }
    const std::optional<ImVec4> color = parseHexColor(*text);
    if (!color) {
        object.note(key, "expected a colour as \"#rrggbb\" or \"#rrggbbaa\"");
    }
    return color;
}

void readFonts(const json::Reader& fonts, Theme& theme)
{
    if (!fonts.valid()) {
        return;
    }
    yyjson_val* key = nullptr;
    yyjson_obj_iter iter = yyjson_obj_iter_with(fonts.value());
    while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
        const std::string name = memberKey(key);
        const std::optional<FontRole> role = findFontRole(name);
        if (!role) {
            fonts.note(name, "not a font role (text, heading, mono, display, effect)");
            continue;
        }
        const json::Reader font = fonts.object(name);
        if (!font.valid()) {
            continue;
        }
        FontSpec& spec = theme.fonts[static_cast<int>(*role)];
        if (const auto builtin = font.string("builtin")) {
            if (const auto found = findBuiltinFont(*builtin)) {
                spec.builtin = *found;
                spec.file.clear();
            } else {
                font.note("builtin", "not a built-in font (Inter Regular, Inter SemiBold, "
                                     "JetBrains Mono)");
            }
        }
        if (const auto file = font.string("file")) {
            if (insideFolder(*file)) {
                spec.file = *file;
            } else {
                font.note("file", "must be a file in the theme's folder");
            }
        }
        if (const auto size = font.number("size", minFontSize, maxFontSize)) {
            spec.size = static_cast<float>(*size);
        }
        if (const auto pixel = font.boolean("pixel")) {
            spec.pixel = *pixel;
        }
    }
}

void readMetrics(const json::Reader& metrics, Theme& theme)
{
    if (!metrics.valid()) {
        return;
    }
    yyjson_val* key = nullptr;
    yyjson_obj_iter iter = yyjson_obj_iter_with(metrics.value());
    while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
        const std::string name = memberKey(key);
        const std::optional<int> index = findMetric(name);
        if (!index) {
            metrics.note(name, "not a style metric");
            continue;
        }
        if (!metricInfos()[*index].pair) {
            if (const auto value = metrics.number(name, 0.0, maxMetric)) {
                theme.metrics[*index] = ImVec2(static_cast<float>(*value), 0.0f);
            }
            continue;
        }
        yyjson_val* value = metrics.get(name);
        const auto inRange = [](yyjson_val* v) {
            return yyjson_is_num(v) && yyjson_get_num(v) >= 0.0 && yyjson_get_num(v) <= maxMetric;
        };
        if (yyjson_is_arr(value) && yyjson_arr_size(value) == 2 &&
            inRange(yyjson_arr_get(value, 0)) && inRange(yyjson_arr_get(value, 1))) {
            theme.metrics[*index] = ImVec2(static_cast<float>(yyjson_get_num(yyjson_arr_get(value, 0))),
                                           static_cast<float>(yyjson_get_num(yyjson_arr_get(value, 1))));
        } else {
            metrics.note(name, "expected [x, y], each 0 to 64");
        }
    }
}

} // namespace

std::optional<ImVec4> parseHexColor(std::string_view text)
{
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#') {
        return std::nullopt;
    }
    float channels[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    for (std::size_t i = 1, c = 0; i < text.size(); i += 2, ++c) {
        const int high = hexDigit(text[i]);
        const int low = hexDigit(text[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        channels[c] = static_cast<float>(high * 16 + low) / 255.0f;
    }
    return ImVec4(channels[0], channels[1], channels[2], channels[3]);
}

std::string formatHexColor(ImVec4 color)
{
    const auto byte = [](float v) {
        return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    char text[10];
    if (byte(color.w) == 255) {
        std::snprintf(text, sizeof(text), "#%02x%02x%02x", byte(color.x), byte(color.y), byte(color.z));
    } else {
        std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", byte(color.x), byte(color.y),
                      byte(color.z), byte(color.w));
    }
    return text;
}

std::optional<Theme> parseTheme(std::string_view text, std::vector<std::string>& notes)
{
    std::string error;
    const json::Doc doc = json::parse(text, error);
    if (!doc) {
        notes.push_back("not JSON: " + error);
        return std::nullopt;
    }
    const json::Reader root(yyjson_doc_get_root(doc.get()), "", &notes);
    if (!yyjson_is_obj(root.value())) {
        notes.push_back("not a theme: expected an object");
        return std::nullopt;
    }
    if (const auto schema = root.integer("schema", 1, 1'000'000); schema && *schema > themeSchema) {
        notes.push_back("from a newer flipSID (schema " + std::to_string(*schema) + ")");
        return std::nullopt;
    }

    Theme theme = themeTemplate();
    // Its colours come from its own base: the template's overrides would hide them.
    theme.overrides = {};
    theme.folder.clear();
    theme.banner.clear();
    theme.bannerEdgeToEdge = false;
    theme.name = root.string("name").value_or("");
    theme.author = root.string("author").value_or("");

    if (const json::Reader base = root.object("base"); base.valid()) {
        yyjson_val* key = nullptr;
        yyjson_obj_iter iter = yyjson_obj_iter_with(base.value());
        while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
            const std::string name = memberKey(key);
            const std::optional<BaseColor> which = findBaseColor(name);
            if (!which) {
                base.note(name, "not a base colour");
            } else if (const auto color = readColor(base, name)) {
                theme.base[static_cast<int>(*which)] = *color;
            }
        }
    }
    if (const json::Reader colors = root.object("colors"); colors.valid()) {
        yyjson_val* key = nullptr;
        yyjson_obj_iter iter = yyjson_obj_iter_with(colors.value());
        while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
            const std::string name = memberKey(key);
            const std::optional<int> token = findColorToken(name);
            if (!token) {
                colors.note(name, "not a colour token");
            } else if (const auto color = readColor(colors, name)) {
                theme.overrides[*token] = *color;
            }
        }
    }
    readFonts(root.object("fonts"), theme);
    if (const auto banner = root.string("banner"); banner && !banner->empty()) {
        if (insideFolder(*banner)) {
            theme.banner = *banner;
        } else {
            root.note("banner", "must be a file in the theme's folder");
        }
    }
    theme.bannerEdgeToEdge = root.boolean("bannerEdgeToEdge").value_or(false);
    readMetrics(root.object("metrics"), theme);
    return theme;
}

std::string serializeTheme(const Theme& theme)
{
    const Theme& builtin = themeTemplate();
    json::MutDoc doc(yyjson_mut_doc_new(nullptr));
    yyjson_mut_val* rootValue = yyjson_mut_obj(doc.get());
    yyjson_mut_doc_set_root(doc.get(), rootValue);
    json::Writer root(doc.get(), rootValue);
    root.integer("schema", themeSchema);
    root.string("name", theme.name);
    if (!theme.author.empty()) {
        root.string("author", theme.author);
    }
    json::Writer base = root.object("base");
    for (int i = 0; i < baseColorCount; ++i) {
        base.string(baseColorName(static_cast<BaseColor>(i)), formatHexColor(theme.base[i]));
    }
    // Only what's set: a derived colour follows the base when it changes.
    bool anyOverride = false;
    for (const auto& color : theme.overrides) {
        anyOverride = anyOverride || color.has_value();
    }
    if (anyOverride) {
        json::Writer colors = root.object("colors");
        for (int i = 0; i < colorCount; ++i) {
            if (theme.overrides[i]) {
                colors.string(colorTokens()[i].name, formatHexColor(*theme.overrides[i]));
            }
        }
    }
    json::Writer fonts = root.object("fonts");
    for (int i = 0; i < fontRoleCount; ++i) {
        const FontSpec& spec = theme.fonts[i];
        json::Writer font = fonts.object(fontRoleName(static_cast<FontRole>(i)));
        if (spec.file.empty()) {
            font.string("builtin", builtinFontName(spec.builtin));
        } else {
            font.string("file", spec.file);
            // What stands in when the file's gone.
            font.string("builtin", builtinFontName(spec.builtin));
        }
        font.floatNumber("size", spec.size);
        if (spec.pixel) {
            font.boolean("pixel", true);
        }
    }
    if (!theme.banner.empty()) {
        root.string("banner", theme.banner);
        if (theme.bannerEdgeToEdge) {
            root.boolean("bannerEdgeToEdge", true);
        }
    }
    json::Writer metrics = root.object("metrics");
    for (int i = 0; i < metricCount; ++i) {
        const ImVec2 value = theme.metrics[i];
        const ImVec2 was = builtin.metrics[i];
        if (value.x == was.x && value.y == was.y) {
            continue;
        }
        if (metricInfos()[i].pair) {
            yyjson_mut_val* pair = yyjson_mut_arr(doc.get());
            yyjson_mut_arr_add_real(doc.get(), pair, value.x);
            yyjson_mut_arr_add_real(doc.get(), pair, value.y);
            yyjson_mut_obj_add_val(doc.get(), metrics.value(), metricInfos()[i].name.data(), pair);
        } else {
            metrics.floatNumber(metricInfos()[i].name, value.x);
        }
    }
    return json::write(doc.get());
}

std::optional<Theme> loadThemeFolder(const std::filesystem::path& folder,
                                     std::vector<std::string>& notes)
{
    const std::filesystem::path file = folder / "theme.json";
    const std::string where = fileio::utf8FromPath(file) + ": ";
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(file, text, error, maxThemeBytes)) {
        notes.push_back(where + error);
        return std::nullopt;
    }
    std::vector<std::string> own;
    std::optional<Theme> theme = parseTheme(text, own);
    for (std::string& note : own) {
        notes.push_back(where + note);
    }
    if (theme) {
        theme->folder = folder;
        if (theme->name.empty()) {
            theme->name = fileio::utf8FromPath(folder.filename());
        }
    }
    return theme;
}

bool saveThemeFolder(const Theme& theme, const std::filesystem::path& folder, std::string& error)
{
    return fileio::writeFileAtomically(folder / "theme.json", serializeTheme(theme), error);
}

std::string themeIdFor(std::string_view name, std::span<const std::string> taken)
{
    std::string base;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) && u < 0x80) {
            base += static_cast<char>(std::tolower(u));
        } else if (!base.empty() && base.back() != '-') {
            base += '-';
        }
    }
    while (!base.empty() && base.back() == '-') {
        base.pop_back();
    }
    if (base.empty()) {
        base = "theme";
    }
    const auto free = [&](const std::string& id) {
        return std::find(taken.begin(), taken.end(), id) == taken.end();
    };
    std::string id = base;
    for (int n = 2; !free(id); ++n) {
        id = base + "-" + std::to_string(n);
    }
    return id;
}

std::optional<Theme> copyThemeFolder(const Theme& theme, const std::filesystem::path& to,
                                     std::vector<std::string>& notes, std::string& error)
{
    std::error_code ec;
    std::filesystem::create_directories(to, ec);
    if (ec) {
        error = ec.message();
        return std::nullopt;
    }
    Theme copy = theme;
    copy.folder = to;
    std::vector<std::string> files;
    for (const FontSpec& font : theme.fonts) {
        if (!font.file.empty()) {
            files.push_back(font.file);
        }
    }
    if (!theme.banner.empty()) {
        files.push_back(theme.banner);
    }
    for (const std::string& file : files) {
        if (theme.folder.empty() || theme.folder == to) {
            break;
        }
        const std::filesystem::path from = theme.folder / fileio::pathFromUtf8(file);
        const std::filesystem::path dest = to / fileio::pathFromUtf8(file);
        std::filesystem::create_directories(dest.parent_path(), ec);
        std::filesystem::copy_file(from, dest, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            notes.push_back(fileio::utf8FromPath(from) + ": " + ec.message());
        }
    }
    if (!saveThemeFolder(copy, to, error)) {
        return std::nullopt;
    }
    return copy;
}

std::vector<ThemeEntry> findThemes(std::span<const std::filesystem::path> roots,
                                   std::size_t userRoot, std::vector<std::string>& notes)
{
    std::map<std::string, ThemeEntry> byId;
    for (std::size_t r = 0; r < roots.size(); ++r) {
        std::error_code ec;
        std::filesystem::directory_iterator it(roots[r], ec);
        if (ec) {
            continue; // no themes there: not a problem
        }
        for (; it != std::filesystem::directory_iterator(); it.increment(ec)) {
            if (ec) {
                break;
            }
            if (!it->is_directory(ec) || !std::filesystem::exists(it->path() / "theme.json", ec)) {
                continue;
            }
            std::optional<Theme> theme = loadThemeFolder(it->path(), notes);
            if (!theme) {
                continue;
            }
            ThemeEntry entry;
            entry.id = fileio::utf8FromPath(it->path().filename());
            entry.name = theme->name;
            entry.author = theme->author;
            entry.folder = it->path();
            entry.userTheme = r >= userRoot;
            byId[entry.id] = std::move(entry);
        }
    }
    std::vector<ThemeEntry> entries;
    entries.push_back(ThemeEntry{"", builtinTheme().name, builtinTheme().author, {}, false});
    std::vector<ThemeEntry> found;
    for (auto& [id, entry] : byId) {
        found.push_back(std::move(entry));
    }
    std::stable_sort(found.begin(), found.end(), [](const ThemeEntry& a, const ThemeEntry& b) {
        return a.name < b.name;
    });
    entries.insert(entries.end(), found.begin(), found.end());
    return entries;
}

Theme loadTheme(std::span<const ThemeEntry> entries, std::string_view id,
                std::vector<std::string>& notes)
{
    if (!id.empty()) {
        for (const ThemeEntry& entry : entries) {
            if (entry.id == id && !entry.folder.empty()) {
                if (std::optional<Theme> theme = loadThemeFolder(entry.folder, notes)) {
                    return *std::move(theme);
                }
            }
        }
        notes.push_back("theme \"" + std::string(id) + "\" isn't there: the built-in one instead");
    }
    return builtinTheme();
}

} // namespace flipsid::ui
