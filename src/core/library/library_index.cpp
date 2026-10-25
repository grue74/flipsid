// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/library_index.h>

#include <flipsid/common/file_io.h>
#include <flipsid/library/text_fold.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <numeric>
#include <utility>

namespace flipsid::library {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::string_view rootPath = "/";

char lowerAscii(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// How paths are looked up: ASCII case ignored, '\' as '/'.
char pathKey(char c)
{
    return c == '\\' ? '/' : lowerAscii(c);
}

int comparePathKeys(std::string_view a, std::string_view b)
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const auto x = static_cast<unsigned char>(pathKey(a[i]));
        const auto y = static_cast<unsigned char>(pathKey(b[i]));
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    return a.size() < b.size() ? -1 : (a.size() > b.size() ? 1 : 0);
}

// A path as the lookups store them: a leading '/', no trailing one.
std::string lookupPath(std::string_view path)
{
    std::string out;
    out.reserve(path.size() + 1);
    if (path.empty() || (path.front() != '/' && path.front() != '\\')) {
        out.push_back('/');
    }
    out.append(path);
    while (out.size() > 1 && (out.back() == '/' || out.back() == '\\')) {
        out.pop_back();
    }
    return out;
}

// ASCII characters as appendFolded() folds them, by table: the sort compares names about
// a million times.
constexpr std::array<unsigned char, 128> asciiFolds = [] {
    std::array<unsigned char, 128> table{};
    for (unsigned c = 0; c < 128; ++c) {
        table[c] = static_cast<unsigned char>(c <= 0x20 || c == 0x7F ? ' '
                                              : c >= 'A' && c <= 'Z' ? c - 'A' + 'a'
                                                                     : c);
    }
    return table;
}();

int foldAscii(unsigned char c)
{
    return asciiFolds[c];
}

// A name as appendFolded() folds it, a byte at a time, for ordering: "Öhman" next to
// "ohman" rather than after "Zak". Each character is folded on its own (runs of spaces
// aren't merged), and without allocating: the sort compares names about a million times.
class FoldedName {
public:
    explicit FoldedName(std::string_view name) : name_(name) {}

    // The next byte; -1 at the end.
    int next()
    {
        for (;;) {
            if (at_ < folded_.size()) {
                return static_cast<unsigned char>(folded_[at_++]);
            }
            if (i_ >= name_.size()) {
                return -1;
            }
            const auto c = static_cast<unsigned char>(name_[i_]);
            if (c < 0x80) {
                ++i_;
                return foldAscii(c);
            }
            const std::size_t length = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            const std::string_view character = name_.substr(i_, length);
            i_ += character.size();
            folded_.clear(); // short enough to stay in the string's own buffer
            appendFolded(folded_, character);
            at_ = 0;
        }
    }

private:
    std::string_view name_;
    std::size_t i_ = 0;
    std::string folded_;
    std::size_t at_ = 0;
};

// One name against another: folded (case and accents ignored), then the bytes.
int compareName(std::string_view a, std::string_view b)
{
    // ASCII, as all of HVSC's names are, folds a character to a character: compare it
    // here, and the rest (from the first byte that isn't ASCII) folded.
    const std::size_t n = std::min(a.size(), b.size());
    std::size_t i = 0;
    for (; i < n; ++i) {
        const auto p = static_cast<unsigned char>(a[i]);
        const auto q = static_cast<unsigned char>(b[i]);
        if ((p | q) >= 0x80) {
            break;
        }
        const int x = foldAscii(p);
        const int y = foldAscii(q);
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    if (i == n) {
        // One is the other's start, folded: the shorter comes first, unless all the longer
        // has left folds to nothing (combining accents).
        const std::string_view rest = a.size() > n ? a.substr(n) : b.substr(n);
        if (rest.empty()) {
            const int bytes = a.compare(b);
            return bytes < 0 ? -1 : (bytes > 0 ? 1 : 0);
        }
        if (static_cast<unsigned char>(rest.front()) < 0x80) {
            return a.size() < b.size() ? -1 : 1;
        }
    }
    FoldedName x(a.substr(i));
    FoldedName y(b.substr(i));
    for (;;) {
        const int p = x.next();
        const int q = y.next();
        if (p != q) {
            return p < q ? -1 : 1;
        }
        if (p < 0) {
            break;
        }
    }
    const int bytes = a.compare(b);
    return bytes < 0 ? -1 : (bytes > 0 ? 1 : 0);
}

bool cancelled(const std::atomic<bool>* cancel)
{
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

// A path is usable when it names a file under the root: "/A/b.sid", no empty parts.
bool usablePath(std::string_view path)
{
    if (path.size() < 2 || path.front() != '/' || path.back() == '/') {
        return false;
    }
    return path.find("//") == std::string_view::npos;
}

} // namespace

std::string_view categoryName(Category category)
{
    switch (category) {
    case Category::Musicians:
        return "MUSICIANS";
    case Category::Games:
        return "GAMES";
    case Category::Demos:
        return "DEMOS";
    case Category::Other:
        break;
    }
    return "Other";
}

Category categoryOf(std::string_view hvscPath)
{
    if (!hvscPath.empty() && (hvscPath.front() == '/' || hvscPath.front() == '\\')) {
        hvscPath.remove_prefix(1);
    }
    const std::size_t end = hvscPath.find_first_of("/\\");
    if (end == std::string_view::npos) {
        return Category::Other; // a file in the root
    }
    const std::string_view top = hvscPath.substr(0, end);
    for (const Category category : {Category::Musicians, Category::Games, Category::Demos}) {
        if (comparePathKeys(top, categoryName(category)) == 0) {
            return category;
        }
    }
    return Category::Other;
}

std::uint16_t releaseYear(std::string_view released)
{
    if (released.size() < 4) {
        return 0;
    }
    unsigned year = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        if (released[i] < '0' || released[i] > '9') {
            return 0;
        }
        year = year * 10 + static_cast<unsigned>(released[i] - '0');
    }
    // "19871" isn't a year; "1987-88", "1987 Firebird" and "1987" are.
    if (released.size() > 4 && released[4] >= '0' && released[4] <= '9') {
        return 0;
    }
    return year >= 1900 && year <= 2099 ? static_cast<std::uint16_t>(year) : 0;
}

std::string_view LibraryTune::fileName() const
{
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

int compareBrowserOrder(std::string_view a, std::string_view b)
{
    if (!a.empty() && a.front() == '/') {
        a.remove_prefix(1);
    }
    if (!b.empty() && b.front() == '/') {
        b.remove_prefix(1);
    }
    for (;;) {
        const std::size_t aEnd = a.find('/');
        const std::size_t bEnd = b.find('/');
        const bool aFile = aEnd == std::string_view::npos;
        const bool bFile = bEnd == std::string_view::npos;
        if (aFile != bFile) {
            return aFile ? -1 : 1;
        }
        const int names = compareName(a.substr(0, aEnd), b.substr(0, bEnd));
        if (names != 0 || aFile) {
            return names;
        }
        a.remove_prefix(aEnd + 1);
        b.remove_prefix(bEnd + 1);
    }
}

class IndexBuilder {
public:
    IndexBuilder(IndexSources sources, const std::atomic<bool>* cancel)
        : index_(new LibraryIndex()), cancel_(cancel)
    {
        index_->sources_ = std::move(sources);
    }

    std::shared_ptr<const LibraryIndex> build()
    {
        const auto start = Clock::now();
        LibraryIndex& index = *index_;
        const IndexSources& sources = index.sources_;
        if (sources.catalog != nullptr && sources.catalog->tuneCount() > 0) {
            index.mode_ = IndexMode::Collection;
            collectFromCatalog(*sources.catalog);
        } else if (sources.songLengths != nullptr && !sources.songLengths->empty()) {
            index.mode_ = IndexMode::SongLengthsOnly;
            collectFromSongLengths(*sources.songLengths);
        }
        if (sources.catalog != nullptr) {
            index.hvscVersion_ = sources.catalog->hvscVersion;
        }
        if (index.hvscVersion_ == 0 && sources.stil != nullptr) {
            index.hvscVersion_ = sources.stil->hvscVersion();
        }
        if (cancelled(cancel_)) {
            return nullptr;
        }

        std::sort(raw_.begin(), raw_.end(), [](const Raw& a, const Raw& b) {
            return compareBrowserOrder(a.path, b.path) < 0;
        });
        if (cancelled(cancel_)) {
            return nullptr;
        }
        makeTunes();
        makeFolders();
        if (cancelled(cancel_)) {
            return nullptr;
        }
        makeLookups();
        makeSearchText();
        if (cancelled(cancel_)) {
            return nullptr;
        }
        raw_ = {};
        index.buildSeconds_ = std::chrono::duration<double>(Clock::now() - start).count();
        return std::shared_ptr<const LibraryIndex>(std::move(index_));
    }

private:
    struct Raw {
        std::string path;
        Md5 md5;
        std::uint32_t file = LibraryTune::noFile;
        std::span<const std::uint32_t> lengths; // from Songlengths.md5, when it's the source
    };

    void collectFromCatalog(const Catalog& catalog)
    {
        raw_.reserve(catalog.files.size());
        for (std::uint32_t i = 0; i < catalog.files.size(); ++i) {
            const CatalogFile& file = catalog.files[i];
            if (file.status != CatalogFileStatus::Tune) {
                continue;
            }
            Raw raw;
            raw.path = catalog.hvscPath(file);
            raw.md5 = file.md5;
            raw.file = i;
            raw_.push_back(std::move(raw));
        }
    }

    void collectFromSongLengths(const SongLengths& songLengths)
    {
        raw_.reserve(songLengths.size());
        for (std::size_t i = 0; i < songLengths.size(); ++i) {
            const SongLengths::EntryView entry = songLengths.entry(i);
            // An entry without a path comment can still be found by MD5 through
            // Songlengths.md5 itself, but has no place in the tree.
            std::string path = lookupPath(entry.pathHint);
            std::replace(path.begin(), path.end(), '\\', '/');
            if (entry.pathHint.empty() || !usablePath(path)) {
                continue;
            }
            Raw raw;
            raw.path = std::move(path);
            raw.md5 = entry.md5;
            raw.lengths = entry.lengthsMs;
            raw_.push_back(std::move(raw));
        }
    }

    void makeTunes()
    {
        LibraryIndex& index = *index_;
        const IndexSources& sources = index.sources_;
        std::size_t pathBytes = 0;
        for (const Raw& raw : raw_) {
            pathBytes += raw.path.size();
        }
        index.paths_.reserve(pathBytes);
        for (const Raw& raw : raw_) {
            index.paths_ += raw.path;
        }

        index.tunes_.resize(raw_.size());
        std::size_t pathOffset = 0;
        for (std::size_t i = 0; i < raw_.size(); ++i) {
            const Raw& raw = raw_[i];
            LibraryTune& tune = index.tunes_[i];
            tune.path = std::string_view(index.paths_).substr(pathOffset, raw.path.size());
            pathOffset += raw.path.size();
            tune.md5 = raw.md5;
            tune.file = raw.file;
            tune.category = categoryOf(tune.path);

            std::span<const std::uint32_t> lengths = raw.lengths;
            if (raw.file != LibraryTune::noFile && sources.songLengths != nullptr) {
                lengths = sources.songLengths->lengthsMs(raw.md5);
            }
            tune.firstLength = static_cast<std::uint32_t>(index.lengths_.size());
            tune.lengthCount =
                static_cast<std::uint16_t>(std::min<std::size_t>(lengths.size(), maxSongs));
            index.lengths_.insert(index.lengths_.end(), lengths.begin(),
                                  lengths.begin() + tune.lengthCount);

            if (raw.file != LibraryTune::noFile) {
                const CatalogFile& file = sources.catalog->files[raw.file];
                tune.bytes = static_cast<std::uint32_t>(std::min<std::uint64_t>(file.size, std::numeric_limits<std::uint32_t>::max()));
                setHeader(tune, *sources.catalog, file);
            } else {
                tune.songs = std::max<std::uint16_t>(tune.lengthCount, 1);
            }
            if (sources.stil != nullptr) {
                tune.hasStil = sources.stil->find(tune.path).has_value();
            }
            if (sources.bugList != nullptr) {
                tune.hasBug = sources.bugList->listed(tune.path);
            }
        }
    }

    static void setHeader(LibraryTune& tune, const Catalog& catalog, const CatalogFile& file)
    {
        const TuneInfo info = tuneInfoFromFields(file.header);
        tune.hasHeader = true;
        tune.title = catalog.view(file.title);
        tune.author = catalog.view(file.author);
        tune.released = catalog.view(file.released);
        tune.year = releaseYear(tune.released);
        tune.songs = info.songs;
        tune.startSong = info.startSong;
        tune.format = info.format;
        tune.version = info.version;
        tune.sidCount = static_cast<std::uint8_t>(info.sidCount());
        tune.sidModel = info.sidModel(0);
        for (std::uint32_t sid = 0; sid < tune.sidCount; ++sid) {
            SidModel model = info.sidModel(sid);
            if (sid > 0 && model == SidModel::Unknown) {
                model = tune.sidModel;
            }
            tune.sidModels |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(model));
        }
        tune.clock = info.videoStandard();
        constexpr std::uint8_t bothSpeeds = (1u << static_cast<unsigned>(SongSpeed::Vbi)) |
                                            (1u << static_cast<unsigned>(SongSpeed::Cia));
        for (std::uint32_t song = 1; song <= info.songs && tune.speeds != bothSpeeds; ++song) {
            const auto speed = static_cast<unsigned>(info.songSpeed(song));
            tune.speeds |= static_cast<std::uint8_t>(1u << speed);
        }
    }

    void makeFolders()
    {
        LibraryIndex& index = *index_;
        auto& folders = index.folders_;
        LibraryFolder root;
        root.path = rootPath;
        folders.push_back(root);

        std::vector<std::uint32_t> open = {0};  // the folders the current tune is in
        std::vector<std::string_view> openNames; // their names, below the root
        std::vector<std::string_view> names;
        const auto close = [&](std::uint32_t tuneEnd) {
            LibraryFolder& folder = folders[open.back()];
            folder.subtreeEnd = static_cast<std::uint32_t>(folders.size());
            folder.tuneEnd = tuneEnd;
            open.pop_back();
        };

        for (std::uint32_t t = 0; t < index.tunes_.size(); ++t) {
            LibraryTune& tune = index.tunes_[t];
            const std::string_view path = tune.path;
            names.clear();
            std::size_t begin = 1;
            for (std::size_t slash = path.find('/', begin); slash != std::string_view::npos;
                 slash = path.find('/', begin)) {
                names.push_back(path.substr(begin, slash - begin));
                begin = slash + 1;
            }
            std::size_t common = 0;
            while (common < openNames.size() && common < names.size() &&
                   openNames[common] == names[common]) {
                ++common;
            }
            while (openNames.size() > common) {
                close(t);
                openNames.pop_back();
            }
            for (std::size_t level = common; level < names.size(); ++level) {
                LibraryFolder folder;
                folder.name = names[level];
                const auto nameBegin = static_cast<std::size_t>(names[level].data() - path.data());
                const std::size_t nameEnd = nameBegin + names[level].size();
                folder.path = path.substr(0, nameEnd + 1);
                folder.parent = open.back();
                folder.depth = static_cast<std::uint32_t>(level + 1);
                folder.firstTune = t;
                folder.ownTuneEnd = t;
                open.push_back(static_cast<std::uint32_t>(folders.size()));
                openNames.push_back(names[level]);
                folders.push_back(folder);
            }
            tune.folder = open.back();
            // Own tunes come first in browser order, so this only ever extends the range.
            folders[tune.folder].ownTuneEnd = t + 1;
        }
        const auto tuneCount = static_cast<std::uint32_t>(index.tunes_.size());
        while (!open.empty()) {
            close(tuneCount);
        }

        // Each folder's children, contiguous and in order, since folders are depth first.
        index.childBegin_.assign(folders.size() + 1, 0);
        for (std::size_t f = 1; f < folders.size(); ++f) {
            ++index.childBegin_[folders[f].parent + 1];
        }
        std::partial_sum(index.childBegin_.begin(), index.childBegin_.end(),
                         index.childBegin_.begin());
        index.children_.resize(folders.size() > 0 ? folders.size() - 1 : 0);
        std::vector<std::uint32_t> fill(index.childBegin_.begin(), index.childBegin_.end() - 1);
        for (std::uint32_t f = 1; f < folders.size(); ++f) {
            index.children_[fill[folders[f].parent]++] = f;
        }
    }

    void makeLookups()
    {
        LibraryIndex& index = *index_;
        const auto& tunes = index.tunes_;
        index.byPath_.resize(tunes.size());
        std::iota(index.byPath_.begin(), index.byPath_.end(), 0u);
        std::sort(index.byPath_.begin(), index.byPath_.end(),
                  [&](std::uint32_t a, std::uint32_t b) {
                      const int order = comparePathKeys(tunes[a].path, tunes[b].path);
                      return order != 0 ? order < 0 : a < b;
                  });
        index.byMd5_ = index.byPath_;
        std::sort(index.byMd5_.begin(), index.byMd5_.end(), [&](std::uint32_t a, std::uint32_t b) {
            if (tunes[a].md5 != tunes[b].md5) {
                return tunes[a].md5 < tunes[b].md5;
            }
            const bool aOther = tunes[a].category == Category::Other;
            const bool bOther = tunes[b].category == Category::Other;
            return aOther != bOther ? bOther : a < b;
        });
    }

    void makeSearchText()
    {
        LibraryIndex& index = *index_;
        const IndexSources& sources = index.sources_;
        std::size_t estimate = index.paths_.size() + index.tunes_.size() * 48;
        if (sources.stil != nullptr) {
            estimate += sources.stil->memoryBytes();
        }
        index.text_.reserve(estimate);
        index.textBounds_.resize(index.tunes_.size());
        std::string& text = index.text_;
        for (std::size_t i = 0; i < index.tunes_.size(); ++i) {
            const LibraryTune& tune = index.tunes_[i];
            auto& bounds = index.textBounds_[i];
            const auto field = [&](LibraryIndex::TextField which, std::string_view value) {
                bounds[static_cast<std::size_t>(which)] = static_cast<std::uint32_t>(text.size());
                appendFolded(text, value);
                text.push_back('\x01');
            };
            field(LibraryIndex::TextField::Title, tune.title);
            field(LibraryIndex::TextField::Author, tune.author);
            field(LibraryIndex::TextField::Released, tune.released);
            field(LibraryIndex::TextField::Path, tune.path);
            std::string_view stil;
            if (tune.hasStil) {
                if (const auto entry = sources.stil->find(tune.path)) {
                    stil = entry->searchText();
                }
            }
            field(LibraryIndex::TextField::Stil, stil);
            std::string_view bug;
            if (tune.hasBug) {
                if (const auto entry = sources.bugList->find(tune.path)) {
                    bug = entry->searchText();
                }
            }
            field(LibraryIndex::TextField::Bug, bug);
            bounds[LibraryIndex::textFieldCount] = static_cast<std::uint32_t>(text.size());
            if ((i & 4095) == 0 && cancelled(cancel_)) {
                return;
            }
        }
        for (const char c : text) {
            ++index.byteCounts_[static_cast<unsigned char>(c)];
        }
    }

    std::unique_ptr<LibraryIndex> index_;
    const std::atomic<bool>* cancel_;
    std::vector<Raw> raw_;
};

std::shared_ptr<const LibraryIndex> LibraryIndex::build(IndexSources sources,
                                                        const std::atomic<bool>* cancel)
{
    return IndexBuilder(std::move(sources), cancel).build();
}

std::string_view LibraryIndex::root() const
{
    if (mode_ != IndexMode::Collection) {
        return {};
    }
    return sources_.catalog->root;
}

std::span<const std::uint32_t> LibraryIndex::childFolders(std::uint32_t folder) const
{
    if (folder >= folders_.size()) {
        return {};
    }
    return std::span(children_).subspan(childBegin_[folder],
                                        childBegin_[folder + 1] - childBegin_[folder]);
}

std::optional<std::uint32_t> LibraryIndex::findFolder(std::string_view path) const
{
    const std::string key = lookupPath(path);
    for (std::uint32_t i = 0; i < folders_.size(); ++i) {
        std::string_view folderPath = folders_[i].path;
        if (folderPath.size() > 1) {
            folderPath.remove_suffix(1);
        }
        if (comparePathKeys(folderPath, key) == 0) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> LibraryIndex::findPath(std::string_view hvscPath) const
{
    const std::string key = lookupPath(hvscPath);
    const auto it = std::lower_bound(byPath_.begin(), byPath_.end(), key,
                                     [this](std::uint32_t tune, const std::string& value) {
                                         return comparePathKeys(tunes_[tune].path, value) < 0;
                                     });
    if (it == byPath_.end() || comparePathKeys(tunes_[*it].path, key) != 0) {
        return std::nullopt;
    }
    return *it;
}

std::span<const std::uint32_t> LibraryIndex::findMd5(const Md5& md5) const
{
    struct ByMd5 {
        const std::vector<LibraryTune>& tunes;
        bool operator()(std::uint32_t tune, const Md5& value) const
        {
            return tunes[tune].md5 < value;
        }
        bool operator()(const Md5& value, std::uint32_t tune) const
        {
            return value < tunes[tune].md5;
        }
    };
    const auto [first, last] = std::equal_range(byMd5_.begin(), byMd5_.end(), md5, ByMd5{tunes_});
    return std::span(byMd5_).subspan(static_cast<std::size_t>(first - byMd5_.begin()),
                                     static_cast<std::size_t>(last - first));
}

std::span<const std::uint32_t> LibraryIndex::lengthsMs(const LibraryTune& tune) const
{
    return std::span(lengths_).subspan(tune.firstLength, tune.lengthCount);
}

std::optional<std::uint32_t> LibraryIndex::lengthMs(const LibraryTune& tune,
                                                    std::uint32_t subtune) const
{
    const auto lengths = lengthsMs(tune);
    if (subtune == 0 || subtune > lengths.size() ||
        lengths[subtune - 1] == SongLengths::unknownLength) {
        return std::nullopt;
    }
    return lengths[subtune - 1];
}

std::optional<TuneInfo> LibraryIndex::tuneInfo(const LibraryTune& tune) const
{
    if (tune.file == LibraryTune::noFile || sources_.catalog == nullptr) {
        return std::nullopt;
    }
    return sources_.catalog->tuneInfo(sources_.catalog->files[tune.file]);
}

std::filesystem::path LibraryIndex::filePath(const LibraryTune& tune) const
{
    if (tune.file == LibraryTune::noFile || sources_.catalog == nullptr) {
        return {};
    }
    try {
        return fileio::pathFromUtf8(sources_.catalog->root) /
               fileio::pathFromUtf8(tune.path.substr(1));
    } catch (const std::exception&) {
        return {};
    }
}

std::optional<StilEntry> LibraryIndex::stilEntry(const LibraryTune& tune) const
{
    if (!tune.hasStil || sources_.stil == nullptr) {
        return std::nullopt;
    }
    return sources_.stil->find(tune.path);
}

std::optional<StilEntry> LibraryIndex::stilEntryOfAnyCopy(const LibraryTune& tune) const
{
    if (auto own = stilEntry(tune)) {
        return own;
    }
    for (const std::uint32_t copy : findMd5(tune.md5)) {
        if (auto entry = stilEntry(tunes_[copy])) {
            return entry;
        }
    }
    return std::nullopt;
}

std::vector<BugList::Report> LibraryIndex::bugReports(const LibraryTune& tune,
                                                      unsigned subtune) const
{
    if (!tune.hasBug || sources_.bugList == nullptr) {
        return {};
    }
    return sources_.bugList->reports(tune.path, subtune);
}

std::size_t LibraryIndex::memoryBytes() const
{
    return paths_.capacity() + tunes_.capacity() * sizeof(LibraryTune) +
           folders_.capacity() * sizeof(LibraryFolder) +
           (children_.capacity() + childBegin_.capacity() + lengths_.capacity() +
            byPath_.capacity() + byMd5_.capacity()) *
               sizeof(std::uint32_t) +
           text_.capacity() + textBounds_.capacity() * sizeof(textBounds_[0]);
}

std::size_t LibraryIndex::sourceMemoryBytes() const
{
    std::size_t bytes = 0;
    if (sources_.catalog != nullptr) {
        bytes += sources_.catalog->memoryBytes();
    }
    if (sources_.songLengths != nullptr) {
        bytes += sources_.songLengths->memoryBytes();
    }
    if (sources_.stil != nullptr) {
        bytes += sources_.stil->memoryBytes();
    }
    if (sources_.bugList != nullptr) {
        bytes += sources_.bugList->memoryBytes();
    }
    return bytes;
}

} // namespace flipsid::library
