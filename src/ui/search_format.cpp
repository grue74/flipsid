// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include <flipsid/ui/format.h>
#include <flipsid/ui/search_format.h>

#include <algorithm>
#include <cstdio>
#include <span>
#include <utility>

namespace flipsid::ui {
namespace {

using library::Category;
using library::SearchFilters;
using library::SidModel;
using library::SongSpeed;
using library::TuneFormat;
using library::VideoStandard;

constexpr std::string_view enDash = "\xE2\x80\x93";

std::string_view trim(std::string_view text)
{
    const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!text.empty() && isSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

template <typename Enum>
constexpr std::uint8_t bit(Enum value)
{
    return static_cast<std::uint8_t>(1u << static_cast<unsigned>(value));
}

std::optional<std::uint32_t> parseWhole(std::string_view text)
{
    if (text.empty() || text.size() > 9) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::uint32_t>(c - '0');
    }
    return value;
}

// A range's two sides as typed; an empty side is an open end.
struct RangeText {
    std::string_view low;
    std::string_view high;
};

// nullopt for text that isn't a range; empty sides for empty text (no filter).
std::optional<RangeText> splitRange(std::string_view text)
{
    text = trim(text);
    if (text.empty()) {
        return RangeText{};
    }
    if (text.back() == '+') {
        const std::string_view low = trim(text.substr(0, text.size() - 1));
        if (low.empty()) {
            return std::nullopt;
        }
        return RangeText{low, {}};
    }
    for (const std::string_view separator : {std::string_view(".."), enDash, std::string_view("-")}) {
        if (const auto at = text.find(separator); at != std::string_view::npos) {
            RangeText range{trim(text.substr(0, at)), trim(text.substr(at + separator.size()))};
            if (range.low.empty() && range.high.empty()) {
                return std::nullopt;
            }
            return range;
        }
    }
    return RangeText{text, text};
}

// Parses both sides with parse(side, isHigh); an open side is 0.
template <typename Parse>
std::optional<NumberRange> parseRange(std::string_view text, Parse parse)
{
    const auto sides = splitRange(text);
    if (!sides) {
        return std::nullopt;
    }
    NumberRange range;
    if (!sides->low.empty()) {
        const auto low = parse(sides->low, false);
        if (!low) {
            return std::nullopt;
        }
        range.min = *low;
    }
    if (!sides->high.empty()) {
        const auto high = parse(sides->high, true);
        if (!high) {
            return std::nullopt;
        }
        range.max = *high;
    }
    if (range.min != 0 && range.max != 0 && range.min > range.max) {
        return std::nullopt;
    }
    return range;
}

// "3:00", or "3:00.5" with the milliseconds when there are any.
std::string lengthBound(std::uint32_t ms)
{
    std::string text = formatTime(ms);
    if (const std::uint32_t fraction = ms % 1000; fraction != 0) {
        char digits[8];
        std::snprintf(digits, sizeof(digits), ".%03u", fraction);
        std::string_view f(digits);
        while (f.back() == '0') {
            f.remove_suffix(1);
        }
        text += f;
    }
    return text;
}

// An upper end in whole seconds (x.999) reads as the second itself.
std::string lengthHighBound(std::uint32_t ms)
{
    return ms % 1000 == 999 ? formatTime(ms) : lengthBound(ms);
}

// "2-10", "5+", "up to 3", "7"; with a noun after it ("subtunes"), singular for exactly 1.
std::string rangeLabel(std::uint32_t min, std::uint32_t max, const std::string& lowText,
                       const std::string& highText, std::string_view singular,
                       std::string_view plural)
{
    const bool one = max == 1;
    const std::string noun = singular.empty() ? std::string() : " " + std::string(one ? singular : plural);
    if (min != 0 && max != 0) {
        return (lowText == highText ? lowText : lowText + std::string(enDash) + highText) + noun;
    }
    if (min != 0) {
        return lowText + "+" + noun;
    }
    return "up to " + highText + noun;
}

struct SetName {
    std::uint8_t mask;
    std::string_view text;
};

constexpr SetName chipNames[] = {
    {bit(SidModel::Mos6581), "6581"},
    {bit(SidModel::Mos8580), "8580"},
    {bit(SidModel::Both), "either"},
    {bit(SidModel::Unknown), "unknown"},
};
constexpr SetName clockNames[] = {
    {bit(VideoStandard::Pal), "PAL"},
    {bit(VideoStandard::Ntsc), "NTSC"},
    {bit(VideoStandard::Both), "PAL/NTSC"},
    {bit(VideoStandard::Unknown), "unknown"},
};
// What a filter spec may say for a clock: "either" as for chips, too.
constexpr SetName clockSpecNames[] = {
    {bit(VideoStandard::Pal), "PAL"},
    {bit(VideoStandard::Ntsc), "NTSC"},
    {bit(VideoStandard::Both), "PAL/NTSC"},
    {bit(VideoStandard::Both), "either"},
    {bit(VideoStandard::Unknown), "unknown"},
};
constexpr SetName formatNames[] = {
    {bit(TuneFormat::Psid), "PSID"},
    {bit(TuneFormat::Rsid), "RSID"},
};
constexpr SetName speedNames[] = {
    {bit(SongSpeed::Vbi), "VBI"},
    {bit(SongSpeed::Cia), "CIA"},
};
constexpr SetName categoryNames[] = {
    {bit(Category::Musicians), "MUSICIANS"},
    {bit(Category::Games), "GAMES"},
    {bit(Category::Demos), "DEMOS"},
    {bit(Category::Other), "Other"},
};

std::string joinNames(std::uint8_t set, std::span<const SetName> names)
{
    std::string text;
    for (const SetName& name : names) {
        if ((set & name.mask) != 0) {
            text += text.empty() ? "" : " or ";
            text += name.text;
        }
    }
    return text;
}

bool sameIgnoringCase(std::string_view a, std::string_view b)
{
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [&](char x, char y) { return lower(x) == lower(y); });
}

// "8580+6581" against the names, ignoring case.
std::optional<std::uint8_t> parseSet(std::string_view text, std::span<const SetName> names)
{
    std::uint8_t set = 0;
    while (!text.empty()) {
        const auto plus = text.find('+');
        const std::string_view word = trim(text.substr(0, plus));
        text = plus == std::string_view::npos ? std::string_view() : text.substr(plus + 1);
        const auto found = std::find_if(names.begin(), names.end(), [&](const SetName& name) {
            return sameIgnoringCase(word, name.text);
        });
        if (found == names.end()) {
            return std::nullopt;
        }
        set |= found->mask;
    }
    return set != 0 ? std::optional<std::uint8_t>(set) : std::nullopt;
}

std::string capitalized(std::string text)
{
    if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') {
        text.front() = static_cast<char>(text.front() - 'a' + 'A');
    }
    return text;
}

std::optional<std::optional<bool>> parseYesNo(std::string_view text)
{
    if (text == "yes") {
        return std::optional<bool>(true);
    }
    if (text == "no") {
        return std::optional<bool>(false);
    }
    if (text == "any") {
        return std::optional<bool>();
    }
    return std::nullopt;
}

} // namespace

std::string tuneTitle(const library::LibraryTune& tune)
{
    if (tune.hasHeader) {
        return std::string(tune.title);
    }
    const std::string_view name = tune.fileName();
    const auto dot = name.rfind('.');
    std::string title(dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot));
    // HVSC's file names have '_' for the spaces in the title.
    std::replace(title.begin(), title.end(), '_', ' ');
    return title;
}

bool isUnknownText(std::string_view text)
{
    return text == "<?>";
}

std::string yearText(std::string_view released)
{
    if (const std::uint16_t year = library::releaseYear(released); year != 0) {
        return std::to_string(year);
    }
    // "198?", "19??": a century's digits, then digits or question marks, then not a digit.
    if (released.size() < 4 || released[0] < '1' || released[0] > '2' || released[1] < '0' || released[1] > '9') {
        return {};
    }
    for (std::size_t i = 2; i < 4; ++i) {
        if ((released[i] < '0' || released[i] > '9') && released[i] != '?') {
            return {};
        }
    }
    if (released.size() > 4 && ((released[4] >= '0' && released[4] <= '9') || released[4] == '?')) {
        return {};
    }
    return std::string(released.substr(0, 4));
}

std::string sizeText(std::uint32_t bytes)
{
    if (bytes == 0) {
        return {};
    }
    char text[32];
    // At least 0.1, so a tiny file doesn't read as empty.
    const double kb = std::max(0.1, static_cast<double>(bytes) / 1024.0);
    std::snprintf(text, sizeof(text), "%.1f KB", kb);
    return text;
}

std::string tuneChipText(const library::LibraryTune& tune)
{
    if (!tune.hasHeader) {
        return {};
    }
    // The count first, as the Browser has it: two 8580s don't read as one.
    std::string text = tune.sidCount > 1 ? std::to_string(tune.sidCount) + "\xC3\x97 " : "";
    const std::size_t head = text.size();
    for (const auto& [model, name] : {std::pair{SidModel::Mos6581, "6581"},
                                      std::pair{SidModel::Mos8580, "8580"},
                                      std::pair{SidModel::Both, "either"},
                                      std::pair{SidModel::Unknown, "unknown"}}) {
        if ((tune.sidModels & bit(model)) != 0) {
            text += text.size() == head ? "" : " + ";
            text += name;
        }
    }
    return text;
}

std::string chipColumnText(std::string_view chip)
{
    constexpr std::string_view word = "unknown";
    std::string text;
    for (std::size_t at = 0; at < chip.size();) {
        if (chip.substr(at, word.size()) == word) {
            text += '?';
            at += word.size();
        } else {
            text += chip[at++];
        }
    }
    return text;
}

std::string tuneFormatText(const library::LibraryTune& tune)
{
    if (!tune.hasHeader) {
        return {};
    }
    char text[16];
    std::snprintf(text, sizeof(text), "%s v%u", tune.format == TuneFormat::Rsid ? "RSID" : "PSID",
                  static_cast<unsigned>(tune.version));
    return text;
}

std::string tuneLengthText(const library::LibraryIndex& index, const library::LibraryTune& tune)
{
    const auto length = library::startSongLengthMs(index, tune);
    return length ? formatTime(*length) : std::string();
}

std::string tuneLengthsText(const library::LibraryIndex& index, const library::LibraryTune& tune)
{
    // A tune can have 256 subtunes; a tooltip with that many would fill the screen.
    constexpr std::size_t shown = 64;
    const auto lengths = index.lengthsMs(tune);
    const std::size_t count = std::max<std::size_t>(tune.songs, lengths.size());
    if (count <= 1) {
        return {};
    }
    std::string text;
    for (std::size_t i = 0; i < std::min(count, shown); ++i) {
        const bool known = i < lengths.size() && lengths[i] != library::SongLengths::unknownLength;
        text += i > 0 ? ", " : "";
        text += std::to_string(i + 1) + ": " + (known ? formatTime(lengths[i]) : "?");
    }
    if (count > shown) {
        text += ", \xE2\x80\xA6"; // ellipsis
    }
    return text;
}

std::string countText(std::uint64_t count)
{
    std::string digits = std::to_string(count);
    for (auto at = static_cast<std::ptrdiff_t>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<std::size_t>(at), 1, ',');
    }
    return digits;
}

std::string durationText(double seconds)
{
    char text[32];
    const double ms = seconds * 1000.0;
    if (ms < 0.1) {
        return "<0.1 ms";
    }
    if (ms < 10.0) {
        std::snprintf(text, sizeof(text), "%.1f ms", ms);
    } else if (ms < 1000.0) {
        std::snprintf(text, sizeof(text), "%.0f ms", ms);
    } else {
        std::snprintf(text, sizeof(text), "%.1f s", seconds);
    }
    return text;
}

std::string resultCountText(std::size_t tunes, double seconds)
{
    return countText(tunes) + (tunes == 1 ? " tune in " : " tunes in ") + durationText(seconds);
}

std::optional<NumberRange> parseCountRange(std::string_view text, std::uint32_t limit)
{
    return parseRange(text, [limit](std::string_view side, bool) -> std::optional<std::uint32_t> {
        const auto value = parseWhole(side);
        if (!value || *value == 0 || *value > limit) {
            return std::nullopt;
        }
        return value;
    });
}

std::optional<NumberRange> parseYearRange(std::string_view text)
{
    return parseRange(text, [](std::string_view side, bool) -> std::optional<std::uint32_t> {
        const auto value = parseWhole(side);
        if (!value || *value < 1900 || *value > 2099) {
            return std::nullopt;
        }
        return value;
    });
}

std::optional<NumberRange> parseLengthRange(std::string_view text)
{
    return parseRange(text, [](std::string_view side, bool high) -> std::optional<std::uint32_t> {
        const auto ms = parseTime(side);
        // Songlengths.md5 has nothing near a day long; the cap keeps the + 999 in range.
        if (!ms || *ms > 24ull * 60 * 60 * 1000) {
            return std::nullopt;
        }
        const bool wholeSeconds = side.find_first_of(".,") == std::string_view::npos;
        return static_cast<std::uint32_t>(*ms + (high && wholeSeconds ? 999 : 0));
    });
}

std::string countRangeText(std::uint32_t min, std::uint32_t max)
{
    if (min == 0 && max == 0) {
        return {};
    }
    if (min == max) {
        return std::to_string(min);
    }
    if (max == 0) {
        return std::to_string(min) + "+";
    }
    return (min == 0 ? std::string() : std::to_string(min)) + "-" + std::to_string(max);
}

std::string lengthRangeText(std::uint32_t minMs, std::uint32_t maxMs)
{
    if (minMs == 0 && maxMs == 0) {
        return {};
    }
    if (maxMs == 0) {
        return lengthBound(minMs) + "+";
    }
    // "3:00" alone is 3:00.000-3:00.999.
    if (maxMs % 1000 == 999 && minMs == maxMs - 999) {
        return lengthBound(minMs);
    }
    return (minMs == 0 ? std::string() : lengthBound(minMs)) + "-" + lengthHighBound(maxMs);
}

std::vector<FilterTag> filterTags(const SearchFilters& f)
{
    std::vector<FilterTag> tags;
    if (f.chips != 0) {
        tags.push_back({FilterKind::Chips, "Chip " + joinNames(f.chips, chipNames)});
    }
    if (f.clocks != 0) {
        tags.push_back({FilterKind::Clocks, "Clock " + joinNames(f.clocks, clockNames)});
    }
    if (f.minSids != 0 || f.maxSids != 0) {
        tags.push_back({FilterKind::Sids,
                        capitalized(rangeLabel(f.minSids, f.maxSids, std::to_string(f.minSids),
                                               std::to_string(f.maxSids), "SID", "SIDs"))});
    }
    if (f.formats != 0) {
        tags.push_back({FilterKind::Formats, joinNames(f.formats, formatNames)});
    }
    if (f.speeds != 0) {
        tags.push_back({FilterKind::Speeds, "Speed " + joinNames(f.speeds, speedNames)});
    }
    if (f.minSubtunes != 0 || f.maxSubtunes != 0) {
        tags.push_back({FilterKind::Subtunes,
                        capitalized(rangeLabel(f.minSubtunes, f.maxSubtunes,
                                               std::to_string(f.minSubtunes),
                                               std::to_string(f.maxSubtunes), "subtune",
                                               "subtunes"))});
    }
    if (f.minLengthMs != 0 || f.maxLengthMs != 0) {
        const bool single = f.maxLengthMs % 1000 == 999 && f.minLengthMs == f.maxLengthMs - 999;
        const std::string low = lengthBound(f.minLengthMs);
        tags.push_back({FilterKind::Length,
                        "Length " + (single ? low
                                            : rangeLabel(f.minLengthMs, f.maxLengthMs, low,
                                                         lengthHighBound(f.maxLengthMs), {}, {}))});
    }
    if (f.minYear != 0 || f.maxYear != 0) {
        tags.push_back({FilterKind::Year, "Year " + rangeLabel(f.minYear, f.maxYear,
                                                               std::to_string(f.minYear),
                                                               std::to_string(f.maxYear), {}, {})});
    }
    if (f.categories != 0) {
        tags.push_back({FilterKind::Categories, joinNames(f.categories, categoryNames)});
    }
    if (f.hasStil) {
        tags.push_back({FilterKind::Stil, *f.hasStil ? "Has STIL entry" : "No STIL entry"});
    }
    if (f.hasBug) {
        tags.push_back({FilterKind::Bug, *f.hasBug ? "In BUGlist" : "Not in BUGlist"});
    }
    if (!f.folder.empty()) {
        tags.push_back({FilterKind::Folder, "In " + f.folder});
    }
    if (!f.author.empty()) {
        tags.push_back({FilterKind::Author, "By " + f.author});
    }
    if (!f.released.empty()) {
        tags.push_back({FilterKind::Released, "Released " + f.released});
    }
    return tags;
}

void clearFilter(SearchFilters& f, FilterKind kind)
{
    switch (kind) {
    case FilterKind::Chips:
        f.chips = 0;
        break;
    case FilterKind::Clocks:
        f.clocks = 0;
        break;
    case FilterKind::Sids:
        f.minSids = f.maxSids = 0;
        break;
    case FilterKind::Formats:
        f.formats = 0;
        break;
    case FilterKind::Speeds:
        f.speeds = 0;
        break;
    case FilterKind::Subtunes:
        f.minSubtunes = f.maxSubtunes = 0;
        break;
    case FilterKind::Length:
        f.minLengthMs = f.maxLengthMs = 0;
        break;
    case FilterKind::Year:
        f.minYear = f.maxYear = 0;
        break;
    case FilterKind::Categories:
        f.categories = 0;
        break;
    case FilterKind::Stil:
        f.hasStil.reset();
        break;
    case FilterKind::Bug:
        f.hasBug.reset();
        break;
    case FilterKind::Folder:
        f.folder.clear();
        break;
    case FilterKind::Author:
        f.author.clear();
        break;
    case FilterKind::Released:
        f.released.clear();
        break;
    }
}

bool applyFilterSpec(SearchFilters& filters, std::string_view spec)
{
    spec = trim(spec);
    if (spec == "clear") {
        filters = {};
        return true;
    }
    const auto equals = spec.find('=');
    if (equals == std::string_view::npos) {
        return false;
    }
    const std::string_view name = trim(spec.substr(0, equals));
    const std::string_view value = trim(spec.substr(equals + 1));
    SearchFilters f = filters;
    const auto set = [&](std::uint8_t& target, std::span<const SetName> names) {
        const auto parsed = parseSet(value, names);
        if (parsed) {
            target = *parsed;
        }
        return parsed.has_value();
    };
    bool ok = false;
    if (name == "chip") {
        ok = set(f.chips, chipNames);
    } else if (name == "clock") {
        ok = set(f.clocks, clockSpecNames);
    } else if (name == "format") {
        ok = set(f.formats, formatNames);
    } else if (name == "speed") {
        ok = set(f.speeds, speedNames);
    } else if (name == "category") {
        ok = set(f.categories, categoryNames);
    } else if (name == "sids" || name == "subtunes" || name == "year" || name == "length") {
        const auto range = name == "sids"       ? parseCountRange(value, 3)
                           : name == "subtunes" ? parseCountRange(value, library::maxSongs)
                           : name == "year"     ? parseYearRange(value)
                                                : parseLengthRange(value);
        if (range) {
            ok = true;
            if (name == "sids") {
                f.minSids = static_cast<std::uint8_t>(range->min);
                f.maxSids = static_cast<std::uint8_t>(range->max);
            } else if (name == "subtunes") {
                f.minSubtunes = static_cast<std::uint16_t>(range->min);
                f.maxSubtunes = static_cast<std::uint16_t>(range->max);
            } else if (name == "year") {
                f.minYear = static_cast<std::uint16_t>(range->min);
                f.maxYear = static_cast<std::uint16_t>(range->max);
            } else {
                f.minLengthMs = range->min;
                f.maxLengthMs = range->max;
            }
        }
    } else if (name == "stil" || name == "bug") {
        if (const auto yesNo = parseYesNo(value)) {
            (name == "stil" ? f.hasStil : f.hasBug) = *yesNo;
            ok = true;
        }
    } else if (name == "folder") {
        f.folder = std::string(value);
        ok = true;
    } else if (name == "author") {
        f.author = std::string(value);
        ok = true;
    } else if (name == "released") {
        f.released = std::string(value);
        ok = true;
    }
    if (ok) {
        filters = std::move(f);
    }
    return ok;
}

} // namespace flipsid::ui
