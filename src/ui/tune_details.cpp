// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/ui/tune_details.h>

#include <flipsid/common/file_io.h>
#include <flipsid/library/buglist.h>
#include <flipsid/library/md5.h>
#include <flipsid/library/song_lengths.h>
#include <flipsid/library/stil.h>
#include <flipsid/ui/format.h>
#include <flipsid/ui/search_format.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace flipsid::ui {
namespace {

using library::BugList;
using library::LibraryIndex;
using library::LibraryTune;
using library::SidModel;
using library::SongLengths;
using library::SongSpeed;
using library::StilEntry;
using library::StilFieldKind;
using library::VideoStandard;

constexpr const char* middleDot = " \xC2\xB7 ";
constexpr const char* enDash = "\xE2\x80\x93";

std::string_view modelName(SidModel model)
{
    switch (model) {
    case SidModel::Mos6581:
        return "6581";
    case SidModel::Mos8580:
        return "8580";
    case SidModel::Both:
        return "either";
    case SidModel::Unknown:
        break;
    }
    return "unknown";
}

std::string_view clockText(VideoStandard clock)
{
    switch (clock) {
    case VideoStandard::Pal:
        return "PAL";
    case VideoStandard::Ntsc:
        return "NTSC";
    case VideoStandard::Both:
        return "PAL/NTSC";
    case VideoStandard::Unknown:
        break;
    }
    return "unknown";
}

std::string_view fieldName(StilFieldKind kind)
{
    switch (kind) {
    case StilFieldKind::Name:
        return "Name";
    case StilFieldKind::Author:
        return "Author";
    case StilFieldKind::Title:
        return "Title";
    case StilFieldKind::Artist:
        return "Artist";
    case StilFieldKind::Comment:
        return "Comment";
    case StilFieldKind::Bug:
        return "Bug";
    case StilFieldKind::Credit:
        return "Credit";
    }
    return "?";
}

// "6,719": sizes read more easily with the thousands marked.
std::string groupedNumber(std::uint64_t value)
{
    std::string digits = std::to_string(value);
    for (std::size_t i = digits.size(); i > 3; i -= 3) {
        digits.insert(i - 3, ",");
    }
    return digits;
}

std::string bytesText(std::uint64_t bytes)
{
    return groupedNumber(bytes) + (bytes == 1 ? " byte" : " bytes");
}

// Where the C64 data goes: "$1000–$2A3F".
std::string loadRange(std::uint16_t load, std::uint32_t dataSize)
{
    if (dataSize == 0) {
        return hexAddress(load);
    }
    const std::uint32_t end = std::min<std::uint32_t>(load + dataSize - 1, 0xFFFF);
    return hexAddress(load) + enDash + hexAddress(static_cast<std::uint16_t>(end));
}

std::string subtunesText(std::uint32_t songs, std::uint32_t start)
{
    std::string text = std::to_string(songs);
    if (songs > 1) {
        text += ", starting with " + std::to_string(start);
    }
    return text;
}

void addRow(std::vector<DetailRow>& rows, std::string label, std::string value, bool mono = false,
            bool copyable = false, bool dim = false)
{
    rows.push_back({std::move(label), std::move(value), mono, copyable, dim});
}

// The File row: a file on disk, written with the system's separators. The library joins its
// paths with '/', which on Windows gave "C:\...\C64Music/MUSICIANS/..." (and so did Copy Path).
void addFileRow(std::vector<DetailRow>& rows, std::string path)
{
#ifdef _WIN32
    std::ranges::replace(path, '/', '\\');
#endif
    addRow(rows, "File", std::move(path), false, true, true);
    rows.back().file = true;
}

std::vector<StilSection> stilSections(const StilEntry& entry)
{
    std::vector<StilSection> sections;
    for (const library::StilBlock block : entry) {
        StilSection section;
        if (block.subtune() != 0) {
            section.heading = "Subtune " + std::to_string(block.subtune());
        }
        for (const library::StilField field : block) {
            section.lines.push_back({std::string(fieldName(field.kind)),
                                     library::reflowStilText(field.text)});
            section.cover = section.cover || field.kind == library::StilFieldKind::Title;
        }
        if (!section.lines.empty()) {
            sections.push_back(std::move(section));
        }
    }
    return sections;
}

std::vector<std::string> bugLines(const std::vector<BugList::Report>& reports)
{
    std::vector<std::string> lines;
    for (const BugList::Report& report : reports) {
        std::string line;
        if (report.subtune != 0) {
            line = "Subtune " + std::to_string(report.subtune) + ": ";
        }
        line += library::reflowStilText(report.text);
        if (!report.credit.empty()) {
            line += " (reported by " + std::string(report.credit) + ")";
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

// The song lengths of subtunes 1..songs: Songlengths.md5's, else the default.
void addLengths(TuneDetails& details, std::span<const std::uint32_t> lengths, std::uint32_t songs,
                std::uint32_t start, bool haveDatabase, std::uint32_t defaultLengthMs,
                const library::TuneInfo* header)
{
    songs = std::max<std::uint32_t>(songs, static_cast<std::uint32_t>(lengths.size()));
    std::uint32_t known = 0;
    for (std::uint32_t s = 1; s <= songs; ++s) {
        SubtuneLengthRow length;
        length.subtune = s;
        length.start = s == start;
        length.known = s <= lengths.size() && lengths[s - 1] != SongLengths::unknownLength;
        length.ms = length.known ? lengths[s - 1] : 0;
        length.length = formatSongLength(length.known ? lengths[s - 1] : defaultLengthMs);
        if (header != nullptr) {
            length.speed = header->isRsid() ? std::string()
                           : header->songSpeed(s) == SongSpeed::Vbi ? std::string("VBI")
                                                                    : std::string("CIA");
        }
        known += length.known ? 1 : 0;
        details.lengths.push_back(std::move(length));
    }
    const std::string fallback = formatSongLength(defaultLengthMs);
    if (!haveDatabase) {
        details.lengthsNote = "No Songlengths.md5 is loaded, so every subtune gets the default "
                              "length, " + fallback + ".";
    } else if (known == songs) {
        details.lengthsNote = "From HVSC's Songlengths.md5.";
    } else if (lengths.empty()) {
        details.lengthsNote = "Songlengths.md5 doesn't have this tune, so every subtune gets the "
                              "default length, " + fallback + ".";
    } else {
        details.lengthsNote = "From HVSC's Songlengths.md5; the ones it doesn't know get the "
                              "default length, " + fallback + ".";
    }
}

void addHeaderRows(TuneDetails& details, const library::TuneInfo& info)
{
    std::string format = info.isRsid() ? "RSID" : "PSID";
    format += " v" + std::to_string(info.version);
    if (info.basic()) {
        format += ", BASIC";
    } else if (info.psidSpecific()) {
        format += ", PlaySID specific";
    }
    if (info.musData()) {
        format += ", Compute!'s Sidplayer data";
    }
    auto& rows = details.header;
    addRow(rows, "Format", format);
    addRow(rows, "Load", loadRange(info.loadAddress, info.dataSize), true);
    if (info.basic()) {
        addRow(rows, "Init", "none: a BASIC program, which is RUN", false, false, true);
    } else {
        addRow(rows, "Init", hexAddress(info.initAddress), true);
    }
    if (info.playAddress == 0 || info.playAddress == 0xFFFF) {
        addRow(rows, "Play", "none: the tune sets up its own interrupt", false, false, true);
    } else {
        addRow(rows, "Play", hexAddress(info.playAddress), true);
    }
    addRow(rows, "Data", bytesText(info.dataSize));
    addRow(rows, "Subtunes", subtunesText(info.songs, info.startSong));
    addRow(rows, "Speed", info.isRsid() ? std::string("set by the tune (RSID)") : speedRuns(info));
    addRow(rows, "Clock", std::string(clockText(info.videoStandard())));

    const std::uint32_t sids = info.sidCount();
    std::string chips;
    std::string addresses;
    for (std::uint32_t i = 0; i < sids; ++i) {
        SidModel model = info.sidModel(i);
        if (i > 0 && model == SidModel::Unknown) {
            model = info.sidModel(0); // the format's rule: unknown is SID 1's
        }
        chips += (i > 0 ? " + " : "") + std::string(modelName(model));
        addresses += (i > 0 ? ", " : "") + hexAddress(info.sidAddress(i));
    }
    addRow(rows, sids > 1 ? "Chips" : "Chip", chips);
    if (sids > 1) {
        addRow(rows, "SIDs at", addresses, true);
    }
    if (info.basic()) {
        addRow(rows, "BASIC", "yes: it needs the C64's BASIC and KERNAL ROMs");
    }
    // Where a player that has to live in C64 memory beside the tune (a real C64's, the
    // Ultimate's) may go: version 2 headers on say.
    if (info.version >= 2) {
        std::string free;
        if (info.relocStartPage == 0) {
            free = "anywhere outside the tune's own range (it uses no other memory)";
        } else if (info.relocStartPage == 0xFF) {
            free = "none: the tune uses all of it";
        } else if (info.relocPages != 0) {
            char text[64];
            const unsigned first = info.relocStartPage;
            const unsigned last = first + info.relocPages - 1u;
            std::snprintf(text, sizeof(text), "$%02X00-$%02XFF (%u pages)", first, std::min(last, 0xFFu),
                          static_cast<unsigned>(info.relocPages));
            free = text;
        }
        if (!free.empty()) {
            addRow(rows, "Free memory", free, info.relocStartPage != 0 && info.relocStartPage != 0xFF);
        }
    }
}

// The header rows from what the player read of the file.
void addPlayerHeaderRows(TuneDetails& details, const TuneInfo& tune)
{
    auto& rows = details.header;
    std::string format = shortFormatName(tune);
    if (tune.basic) {
        format += ", BASIC";
    }
    addRow(rows, "Format", format);
    if (tune.formatVersion > 0) {
        addRow(rows, "Load", loadRange(tune.loadAddress, tune.dataSize), true);
        if (tune.basic) {
            addRow(rows, "Init", "none: a BASIC program, which is RUN", false, false, true);
        } else {
            addRow(rows, "Init", hexAddress(tune.initAddress), true);
        }
        if (tune.playAddress == 0 || tune.playAddress == 0xFFFF) {
            addRow(rows, "Play", "none: the tune sets up its own interrupt", false, false, true);
        } else {
            addRow(rows, "Play", hexAddress(tune.playAddress), true);
        }
        addRow(rows, "Data", bytesText(tune.dataSize));
    }
    addRow(rows, "Subtunes", subtunesText(tune.subtunes, tune.startSubtune));
    addRow(rows, "Clock", std::string(clockName(tune.clock)));
    addRow(rows, tune.sidCount > 1 ? "Chips" : "Chip", headerChips(tune));
    if (tune.sidCount > 1) {
        std::string addresses;
        for (std::uint32_t i = 0; i < std::min<std::uint32_t>(tune.sidCount, 3); ++i) {
            addresses += (i > 0 ? ", " : "") + hexAddress(tune.sidAddresses[i]);
        }
        addRow(rows, "SIDs at", addresses, true);
    }
    if (tune.basic) {
        addRow(rows, "BASIC", "yes: it needs the C64's BASIC and KERNAL ROMs");
    }
}

} // namespace

std::string formatSongLength(std::uint32_t ms)
{
    const std::uint32_t seconds = ms / 1000;
    const std::uint32_t fraction = ms % 1000;
    char text[32];
    if (fraction == 0) {
        std::snprintf(text, sizeof(text), "%u:%02u", seconds / 60, seconds % 60);
        return text;
    }
    std::snprintf(text, sizeof(text), "%u:%02u.%03u", seconds / 60, seconds % 60, fraction);
    std::string result(text);
    while (result.back() == '0') {
        result.pop_back();
    }
    return result;
}

std::string lengthOverrideNote(std::optional<std::uint32_t> entryMs, std::optional<std::uint32_t> everywhereMs,
                               std::optional<std::uint32_t> hvscMs, std::uint32_t defaultLengthMs)
{
    std::string note;
    if (entryMs) {
        note += "This playlist: " + formatSongLength(*entryMs) + "\n";
    }
    if (everywhereMs) {
        note += "Everywhere: " + formatSongLength(*everywhereMs) + "\n";
    }
    if (hvscMs) {
        note += "Songlengths: " + formatSongLength(*hvscMs);
    } else {
        note += "Songlengths: unknown (the default is " + formatSongLength(defaultLengthMs) + ")";
    }
    return note;
}

std::optional<SoundOverrideText> soundOverrideText(const PlaylistEntry* entry, const TuneOverride* tune,
                                                   const ProfileSet* profiles, std::string_view tuneChip)
{
    struct Choice {
        std::uint16_t chip;
        std::string_view profile;
        std::string_view where;
    };
    const Choice choices[] = {
        {entry != nullptr ? entry->chip : std::uint16_t{0},
         entry != nullptr ? std::string_view(entry->profile) : std::string_view(), "This playlist: "},
        {tune != nullptr ? tune->chip : std::uint16_t{0},
         tune != nullptr ? std::string_view(tune->profile) : std::string_view(), "Everywhere: "},
    };
    const std::string says = "The tune: " + (tuneChip.empty() ? std::string("doesn't say") : std::string(tuneChip));
    // A choice as the column and the note say it; chip is empty when nothing plays from it.
    struct Said {
        std::string chip;
        std::string text;
    };
    const auto say = [&](const Choice& choice) {
        const Profile* profile =
            profiles != nullptr && !choice.profile.empty() ? profiles->playable(choice.profile) : nullptr;
        if (profile != nullptr) {
            const std::string chip(chipName(profile->model));
            return Said{chip, std::string(choice.where) + "\"" + profile->name + "\" (" + chip + ")"};
        }
        if (choice.chip != 0) {
            const std::string chip(chipOverrideName(choice.chip));
            return Said{chip, std::string(choice.where) + chip};
        }
        return Said{};
    };
    const Said own = say(choices[0]);
    const Said everywhere = say(choices[1]);
    if (!own.chip.empty()) {
        // What the entry's choice is in front of: the tune's everywhere, when it has one.
        return SoundOverrideText{own.chip, own.text + "\n" +
                                               (everywhere.chip.empty() ? "" : everywhere.text + "\n") + says};
    }
    if (!everywhere.chip.empty()) {
        return SoundOverrideText{everywhere.chip, everywhere.text + "\n" + says};
    }
    return std::nullopt;
}

OverrideRows overrideRows(const TuneOverride* everywhere, const PlaylistEntry* entry, const ProfileSet* profiles,
                                    std::string_view tuneChip,
                                    const library::UserSongLengths::Tune* userLengths,
                                    std::span<const std::uint32_t> hvscLengths,
                                    std::uint32_t defaultLengthMs)
{
    OverrideRows sections;
    const std::string says = tuneChip.empty() ? std::string("the tune doesn't say")
                                              : "the tune says " + std::string(tuneChip);
    const auto add = [&](std::vector<DetailRow>& rows, std::uint16_t chip, std::string_view profile,
                         const std::string& where) {
        if (chip != 0) {
            rows.push_back({"Chip", std::string(chipOverrideName(chip)) + " " + where + "; " + says});
        }
        if (!profile.empty()) {
            const Profile* found = profiles != nullptr ? profiles->playable(profile) : nullptr;
            rows.push_back({"Profile", found != nullptr
                                           ? "\"" + found->name + "\" " + where
                                           : "one that's gone (" + std::string(profile) + ") " + where +
                                                 ": not used"});
        }
    };
    const auto hvsc = [&](std::uint32_t subtune) -> std::optional<std::uint32_t> {
        if (subtune == 0 || subtune > hvscLengths.size() ||
            hvscLengths[subtune - 1] == library::SongLengths::unknownLength) {
            return std::nullopt;
        }
        return hvscLengths[subtune - 1];
    };
    const auto without = [&](std::uint32_t subtune) {
        const auto ms = hvsc(subtune);
        return ms ? formatSongLength(*ms) + " from Songlengths"
                  : "Songlengths doesn't know it (the default is " + formatSongLength(defaultLengthMs) + ")";
    };
    const auto user = [&](std::uint32_t subtune) -> std::optional<std::uint32_t> {
        if (userLengths == nullptr || subtune == 0 || subtune > userLengths->ms.size() ||
            userLengths->ms[subtune - 1] == 0) {
            return std::nullopt;
        }
        return userLengths->ms[subtune - 1];
    };
    if (everywhere != nullptr) {
        add(sections.global, everywhere->chip, everywhere->profile, "everywhere");
    }
    for (std::uint32_t s = 1; userLengths != nullptr && s <= userLengths->ms.size(); ++s) {
        if (const auto ms = user(s)) {
            sections.global.push_back({"Length", "subtune " + std::to_string(s) + ": " + formatSongLength(*ms) +
                                          " everywhere; " + without(s)});
        }
    }
    if (entry != nullptr) {
        const std::string where = "in this playlist";
        add(sections.playlist, entry->chip, entry->profile, where);
        if (entry->lengthMs && entry->subtune != 0) {
            const auto mine = user(entry->subtune);
            sections.playlist.push_back({"Length", formatSongLength(*entry->lengthMs) + " " + where + "; " +
                                          (mine ? formatSongLength(*mine) + " everywhere" : without(entry->subtune))});
        }
    }
    return sections;
}

std::string speedRuns(const library::TuneInfo& info)
{
    const std::uint32_t songs = std::max<std::uint32_t>(info.songs, 1);
    const auto name = [](SongSpeed speed) { return speed == SongSpeed::Vbi ? "VBI" : "CIA"; };
    std::string text;
    std::uint32_t first = 1;
    for (std::uint32_t s = 2; s <= songs + 1; ++s) {
        if (s <= songs && info.songSpeed(s) == info.songSpeed(first)) {
            continue;
        }
        if (first == 1 && s == songs + 1) {
            return name(info.songSpeed(1)); // all the same
        }
        text += text.empty() ? "" : middleDot;
        text += std::to_string(first);
        if (s - 1 > first) {
            text += enDash + std::to_string(s - 1);
        }
        text += std::string(" ") + name(info.songSpeed(first));
        first = s;
    }
    return text;
}

std::string hexAddress(std::uint16_t address)
{
    char text[8];
    std::snprintf(text, sizeof(text), "$%04X", address);
    return text;
}

TuneDetails tuneDetails(const LibraryIndex& index, std::uint32_t tune, std::uint32_t defaultLengthMs,
                        const TuneInfo* playing)
{
    TuneDetails details;
    if (tune >= index.size()) {
        return details;
    }
    const LibraryTune& t = index.tune(tune);
    details.empty = false;
    details.tune = tune;
    details.title = tuneTitle(t);
    details.author = std::string(t.author);
    details.released = std::string(t.released);

    const std::optional<library::TuneInfo> info = index.tuneInfo(t);
    if (info) {
        addHeaderRows(details, *info);
    } else if (playing != nullptr) {
        // Songlengths.md5 alone has no header, but the player read the file.
        if (!playing->title.empty()) {
            details.title = playing->title;
        }
        details.author = playing->author;
        details.released = playing->released;
        addPlayerHeaderRows(details, *playing);
    } else {
        addRow(details.header, "Header", "not read: only Songlengths.md5 is loaded, without the "
               "collection", false, false, true);
        addRow(details.header, "Subtunes", subtunesText(t.songs, t.startSong));
    }

    addRow(details.library, "HVSC path", std::string(t.path), false, true);
    addRow(details.library, "MD5", t.md5.hex(), true, true);
    if (const std::filesystem::path file = index.filePath(t); !file.empty()) {
        const std::u8string text = file.u8string();
        addFileRow(details.library, std::string(text.begin(), text.end()));
    } else if (playing != nullptr) {
        addFileRow(details.library, playing->path);
    }

    addLengths(details, index.lengthsMs(t), t.songs, t.startSong,
               index.sources().songLengths != nullptr, defaultLengthMs, info ? &*info : nullptr);

    if (const auto entry = index.stilEntryOfAnyCopy(t)) {
        details.stil = stilSections(*entry);
        if (entry->path() != t.path) {
            details.stilFrom = "From the entry of the same tune at " + std::string(entry->path());
        }
    }
    if (const auto& stil = index.sources().stil) {
        if (const auto entry = stil->findDirectory(t.path)) {
            details.folderStilPath = std::string(entry->path());
            details.folderStil = stilSections(*entry);
        }
    }
    details.bugs = bugLines(index.bugReports(t));
    return details;
}

TuneDetails folderDetails(const LibraryIndex& index, std::uint32_t folder)
{
    TuneDetails details;
    if (folder >= index.folders().size()) {
        return details;
    }
    const library::LibraryFolder& f = index.folders()[folder];
    details.empty = false;
    details.folder = true;
    details.title = f.name.empty() ? std::string("The whole collection") : std::string(f.name);
    const std::uint32_t tunes = f.tuneEnd - f.firstTune;
    const std::uint32_t own = f.ownTuneEnd - f.firstTune;
    addRow(details.header, "Tunes", groupedNumber(tunes));
    if (own != tunes && own != 0) {
        addRow(details.header, "Of them here", groupedNumber(own));
    }
    const auto subfolders = index.childFolders(folder).size();
    if (subfolders > 0) {
        addRow(details.header, "Folders", groupedNumber(subfolders));
    }
    addRow(details.library, "HVSC path", std::string(f.path), false, true);
    if (const auto& stil = index.sources().stil; stil != nullptr && folder != 0) {
        if (const auto entry = stil->findDirectory(f.path)) {
            details.stil = stilSections(*entry);
        }
    }
    return details;
}

TuneDetails likedSongsDetails(const LibraryIndex* index, const LikedSongs& liked)
{
    TuneDetails details;
    details.empty = false;
    details.folder = true;
    details.title = "Liked Songs";
    const auto& songs = liked.songs();
    addRow(details.header, "Songs", groupedNumber(songs.size()));
    std::vector<library::Md5> tunes;
    std::uint64_t totalMs = 0;
    std::size_t unknownLengths = 0;
    std::size_t outside = 0;
    for (const LikedSong& song : songs) {
        tunes.push_back(song.md5);
        const auto found = index != nullptr ? index->findMd5(song.md5) : std::span<const std::uint32_t>();
        if (found.empty()) {
            ++outside;
            ++unknownLengths;
            continue;
        }
        if (const auto ms = index->lengthMs(index->tune(found.front()), song.subtune)) {
            totalMs += *ms;
        } else {
            ++unknownLengths;
        }
    }
    std::ranges::sort(tunes, [](const library::Md5& a, const library::Md5& b) { return a.hex() < b.hex(); });
    const auto distinct = static_cast<std::size_t>(std::ranges::distance(tunes.begin(), std::unique(tunes.begin(), tunes.end())));
    if (distinct != songs.size()) {
        addRow(details.header, "Tunes", groupedNumber(distinct));
    }
    if (!songs.empty()) {
        std::string length = formatSongLength(static_cast<std::uint32_t>(
            std::min<std::uint64_t>(totalMs, std::numeric_limits<std::uint32_t>::max())));
        if (unknownLengths > 0) {
            length += " and " + groupedNumber(unknownLengths) + " of unknown length";
        }
        addRow(details.header, "Length", length);
    }
    if (outside > 0) {
        addRow(details.header, "Not in the collection", groupedNumber(outside), false, false, true);
    }
    if (!songs.empty()) {
        // Newest first; the dates as ISO 8601 has them, without the time.
        addRow(details.header, "Last liked", isoUtc(songs.front().likedAt).substr(0, 10));
        addRow(details.header, "First liked", isoUtc(songs.back().likedAt).substr(0, 10));
    }
    return details;
}

namespace {

// A tune the index doesn't have, by its MD5: Songlengths.md5 may still know it, and its
// comment says where HVSC has it, which STIL and BUGlist go by. The library rows and the
// lengths, for playingDetails() and fileDetails().
void addOutsideRows(TuneDetails& details, std::string_view md5Hex, std::string_view file,
                    std::uint32_t songs, std::uint32_t startSong, const LibraryIndex* index,
                    std::uint32_t defaultLengthMs, const library::TuneInfo* header)
{
    const std::optional<library::Md5> md5 = library::Md5::fromHex(md5Hex);
    const SongLengths* songLengths =
        index != nullptr ? index->sources().songLengths.get() : nullptr;
    std::string_view hvscPath;
    std::span<const std::uint32_t> lengths;
    if (md5 && songLengths != nullptr) {
        hvscPath = songLengths->pathHint(*md5);
        lengths = songLengths->lengthsMs(*md5);
    }
    if (!hvscPath.empty()) {
        addRow(details.library, "HVSC path", std::string(hvscPath), false, true);
    }
    addRow(details.library, "MD5", std::string(md5Hex), true, true);
    addFileRow(details.library, std::string(file));

    // No header and no lengths (a file that can't be read): no rows, and no note on them.
    if (songs > 0 || !lengths.empty()) {
        addLengths(details, lengths, songs, startSong, songLengths != nullptr, defaultLengthMs,
                   header);
    }

    if (index != nullptr && !hvscPath.empty()) {
        if (const auto& stil = index->sources().stil) {
            if (const auto entry = stil->find(hvscPath)) {
                details.stil = stilSections(*entry);
            }
            if (const auto entry = stil->findDirectory(hvscPath)) {
                details.folderStilPath = std::string(entry->path());
                details.folderStil = stilSections(*entry);
            }
        }
        if (const auto& bugs = index->sources().bugList) {
            details.bugs = bugLines(bugs->reports(hvscPath));
        }
    }
}

// The file's own name, for a tune whose header has no title.
std::string fileName(std::string_view path)
{
    const auto slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

} // namespace

TuneDetails playingDetails(const TuneInfo& tune, const LibraryIndex* index,
                           std::uint32_t defaultLengthMs)
{
    TuneDetails details;
    details.empty = false;
    details.title = tune.title.empty() ? fileName(tune.path) : tune.title;
    details.author = tune.author;
    details.released = tune.released;

    addPlayerHeaderRows(details, tune);
    addOutsideRows(details, tune.md5, tune.path, tune.subtunes, tune.startSubtune, index,
                   defaultLengthMs, nullptr);
    return details;
}

TuneDetails fileDetails(const library::TuneInfo& header, const library::Md5& md5,
                        std::string_view file, const LibraryIndex* index,
                        std::uint32_t defaultLengthMs)
{
    TuneDetails details;
    details.empty = false;
    details.title = header.title.empty() ? fileName(file) : header.title;
    details.author = header.author;
    details.released = header.released;

    addHeaderRows(details, header);
    addOutsideRows(details, md5.hex(), file, header.songs, header.startSong, index,
                   defaultLengthMs, &header);
    if (index != nullptr) { // none yet (it loads), or none at all: nothing to say of it
        addRow(details.library, "Collection", "Not in the collection", false, false, true);
    }
    return details;
}

TuneDetails fileDetails(std::string_view file, const library::Md5& md5, const LibraryIndex* index,
                        std::uint32_t defaultLengthMs, std::string_view title, std::string_view author)
{
    // A tune is a few KB (64 KB of C64 memory at most), so the selection's read is short.
    constexpr std::uintmax_t maxTuneBytes = 4 * 1024 * 1024;
    std::string text;
    std::string error;
    const char* why = "The file can't be read";
    if (!file.empty() && fileio::readWholeFile(fileio::pathFromUtf8(file), text, error, maxTuneBytes)) {
        const std::vector<std::uint8_t> data(text.begin(), text.end());
        if (library::hvscMd5(data) != md5) {
            why = "The file has changed since it was added";
        } else if (const auto header = library::parseTuneHeader(data)) {
            return fileDetails(*header, md5, file, index, defaultLengthMs);
        } else {
            why = "Not a SID tune";
        }
    } else if (file.empty()) {
        why = "No file";
    }
    TuneDetails details;
    details.empty = false;
    details.title = title.empty() ? fileName(file) : std::string(title);
    details.author = author;
    addRow(details.header, "Header", why, false, false, true);
    addOutsideRows(details, md5.hex(), file, 0, 0, index, defaultLengthMs, nullptr);
    if (index != nullptr) {
        addRow(details.library, "Collection", "Not in the collection", false, false, true);
    }
    return details;
}

std::vector<std::string> authorNames(std::string_view author)
{
    std::vector<std::string> names;
    std::size_t depth = 0; // a "," inside brackets isn't between names
    std::string name;
    const auto finish = [&] {
        const std::size_t first = name.find_first_not_of(' ');
        const std::size_t last = name.find_last_not_of(' ');
        if (first != std::string::npos) {
            std::string trimmed = name.substr(first, last - first + 1);
            if (!isUnknownText(trimmed)) {
                names.push_back(std::move(trimmed));
            }
        }
        name.clear();
    };
    for (const char c : author) {
        depth += c == '(' ? 1 : 0;
        depth -= c == ')' && depth > 0 ? 1 : 0;
        if (depth == 0 && (c == ',' || c == '&')) {
            finish();
        } else {
            name.push_back(c);
        }
    }
    finish();
    return names;
}

} // namespace flipsid::ui
