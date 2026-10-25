// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/ui/browser_tree.h>

#include <flipsid/ui/format.h>
#include <flipsid/ui/search_format.h>

#include <algorithm>
#include <string>
#include <utility>

namespace flipsid::ui {
namespace {

using library::Category;
using library::LibraryFolder;
using library::LibraryIndex;
using library::LibraryTune;
using library::SidModel;

// MUSICIANS, GAMES, DEMOS: the order HVSC's own documents and most players list them in.
int topRank(const LibraryFolder& folder)
{
    switch (library::categoryOf(folder.path)) {
    case Category::Musicians:
        return 0;
    case Category::Games:
        return 1;
    case Category::Demos:
        return 2;
    case Category::Other:
        break;
    }
    return 3;
}

std::string_view modelText(SidModel model)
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

} // namespace

void BrowserTree::setIndex(std::shared_ptr<const LibraryIndex> index)
{
    if (index == index_) {
        return;
    }
    std::vector<std::string_view> openPaths;
    if (index_ != nullptr) {
        for (std::uint32_t f = 0; f < open_.size(); ++f) {
            if (open_[f] != 0) {
                openPaths.push_back(index_->folders()[f].path);
            }
        }
    }
    const std::shared_ptr<const LibraryIndex> old = std::move(index_); // keeps the paths alive
    index_ = std::move(index);
    const std::size_t folders = index_ != nullptr ? index_->folders().size() : 0;
    open_.assign(folders, 0);
    closedWhileFiltering_.assign(folders, 0);
    if (index_ != nullptr) {
        for (const std::string_view path : openPaths) {
            if (const auto folder = index_->findFolder(path)) {
                open_[*folder] = 1;
            }
        }
    }
    if (filter_ != nullptr && filter_->index != index_) {
        filter_.reset();
    }
    stale_ = true;
}

void BrowserTree::setSort(library::SearchSort sort)
{
    if (sort != sort_) {
        sort_ = sort;
        stale_ = true;
    }
}

void BrowserTree::setFilter(std::shared_ptr<const library::TreeFilterResult> filter)
{
    if (filter != nullptr && filter->index != index_) {
        filter.reset();
    }
    if (filter == filter_) {
        return;
    }
    if (filter == nullptr || filter_ == nullptr || filter->text != filter_->text) {
        std::fill(closedWhileFiltering_.begin(), closedWhileFiltering_.end(), 0);
        likedClosedWhileFiltering_ = false;
    }
    filter_ = std::move(filter);
    stale_ = true;
}

bool BrowserTree::isOpen(const BrowserRow& row) const
{
    if (row.kind == BrowserRow::Kind::PlaylistsFolder) {
        return filter_ != nullptr ? !playlistsClosedWhileFiltering_ : playlistsOpen_;
    }
    if (row.kind == BrowserRow::Kind::LikedFolder) {
        return filter_ != nullptr ? !likedClosedWhileFiltering_ : likedOpen_;
    }
    if (row.kind == BrowserRow::Kind::Playlist) {
        return row.item < playlists_.size() &&
               std::find(openPlaylists_.begin(), openPlaylists_.end(), playlists_[row.item]) !=
                   openPlaylists_.end();
    }
    if (row.kind == BrowserRow::Kind::Tune) {
        return index_ != nullptr && row.item < index_->size() && openTunes_.contains(index_->tune(row.item).path);
    }
    return row.kind == BrowserRow::Kind::Folder && isOpen(row.item);
}

bool BrowserTree::opens(const BrowserRow& row) const
{
    if (row.kind == BrowserRow::Kind::Tune) {
        return index_ != nullptr && row.item < index_->size() && index_->tune(row.item).songs > 1;
    }
    return row.isFolder();
}

void BrowserTree::setOpen(const BrowserRow& row, bool open)
{
    if (row.kind == BrowserRow::Kind::PlaylistsFolder) {
        if (isOpen(row) != open) {
            if (filter_ != nullptr) {
                playlistsClosedWhileFiltering_ = !open;
            } else {
                playlistsOpen_ = open;
            }
            stale_ = true;
        }
    } else if (row.kind == BrowserRow::Kind::LikedFolder) {
        if (isOpen(row) != open) {
            if (filter_ != nullptr) {
                likedClosedWhileFiltering_ = !open;
            } else {
                likedOpen_ = open;
            }
            stale_ = true;
        }
    } else if (row.kind == BrowserRow::Kind::Playlist) {
        if (row.item < playlists_.size() && isOpen(row) != open) {
            if (open) {
                openPlaylists_.push_back(playlists_[row.item]);
            } else {
                std::erase(openPlaylists_, playlists_[row.item]);
            }
            stale_ = true;
        }
    } else if (row.kind == BrowserRow::Kind::Folder) {
        setOpen(row.item, open);
    } else if (row.kind == BrowserRow::Kind::Tune && opens(row) && isOpen(row) != open) {
        const std::string path(index_->tune(row.item).path);
        if (open) {
            openTunes_.insert(path);
        } else {
            openTunes_.erase(path);
        }
        stale_ = true;
    }
}

void BrowserTree::setLiked(std::shared_ptr<const LikedSongs> liked)
{
    if (liked != liked_) {
        liked_ = std::move(liked);
        stale_ = true;
    }
}

std::optional<std::uint32_t> BrowserTree::likedTune(std::uint32_t song) const
{
    if (index_ == nullptr || liked_ == nullptr || song >= liked_->songs().size()) {
        return std::nullopt;
    }
    const LikedSong& s = liked_->songs()[song];
    const auto tunes = index_->findMd5(s.md5);
    if (tunes.empty()) {
        return std::nullopt;
    }
    // A tune can be in HVSC twice (and in the user's own folders): the liked path first.
    for (const std::uint32_t tune : tunes) {
        if (index_->tune(tune).path == s.hvscPath) {
            return tune;
        }
    }
    return tunes.front();
}

bool BrowserTree::likedShown(std::uint32_t song) const
{
    if (filter_ == nullptr) {
        return true;
    }
    const auto tune = likedTune(song);
    return tune && filter_->contains(*tune);
}

std::uint32_t BrowserTree::likedCount() const
{
    if (liked_ == nullptr) {
        return 0;
    }
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < liked_->songs().size(); ++i) {
        count += likedShown(i) ? 1 : 0;
    }
    return count;
}

void BrowserTree::setPlaylists(std::vector<std::string> ids, std::vector<std::uint32_t> sizes)
{
    sizes.resize(ids.size());
    if (ids != playlists_ || sizes != playlistSizes_) {
        playlists_ = std::move(ids);
        playlistSizes_ = std::move(sizes);
        // A deleted playlist's id isn't kept: one made later doesn't start open.
        std::erase_if(openPlaylists_, [this](const std::string& id) {
            return std::find(playlists_.begin(), playlists_.end(), id) == playlists_.end();
        });
        stale_ = true;
    }
}

void BrowserTree::addPlaylists()
{
    // With a filter, only for Liked Songs' matching songs; the playlists' names aren't
    // what it looks for. Without one, always there (Liked Songs can be found before
    // anything's liked).
    const bool liked = liked_ != nullptr && (filter_ == nullptr || likedCount() > 0);
    if (!liked && (filter_ != nullptr || playlists_.empty())) {
        return;
    }
    const BrowserRow folder{BrowserRow::Kind::PlaylistsFolder, 0, 0};
    rows_.push_back(folder);
    if (!isOpen(folder)) {
        return;
    }
    if (liked) {
        addLiked(1);
    }
    if (filter_ == nullptr) {
        for (std::uint32_t i = 0; i < playlists_.size(); ++i) {
            const BrowserRow playlist{BrowserRow::Kind::Playlist, 1, i};
            rows_.push_back(playlist);
            for (std::uint32_t e = 0; isOpen(playlist) && e < playlistSizes_[i]; ++e) {
                rows_.push_back({BrowserRow::Kind::PlaylistEntry, 2, e, i});
            }
        }
    }
}

void BrowserTree::addLiked(std::uint16_t depth)
{
    const BrowserRow folder{BrowserRow::Kind::LikedFolder, depth, 0};
    rows_.push_back(folder);
    if (!isOpen(folder)) {
        return;
    }
    for (std::uint32_t i = 0; i < liked_->songs().size(); ++i) {
        if (likedShown(i)) {
            rows_.push_back({BrowserRow::Kind::Liked, static_cast<std::uint16_t>(depth + 1), i});
        }
    }
}

bool BrowserTree::isOpen(std::uint32_t folder) const
{
    if (folder >= open_.size()) {
        return false;
    }
    return filter_ != nullptr ? closedWhileFiltering_[folder] == 0 : open_[folder] != 0;
}

void BrowserTree::setOpen(std::uint32_t folder, bool open)
{
    if (folder >= open_.size() || isOpen(folder) == open) {
        return;
    }
    if (filter_ != nullptr) {
        closedWhileFiltering_[folder] = static_cast<std::uint8_t>(open ? 0 : 1);
    } else {
        open_[folder] = static_cast<std::uint8_t>(open ? 1 : 0);
    }
    stale_ = true;
}

std::span<const BrowserRow> BrowserTree::rows()
{
    if (stale_) {
        rebuild();
    }
    return rows_;
}

std::optional<std::size_t> BrowserTree::findRow(const BrowserRow& row)
{
    const auto all = rows();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].same(row)) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> BrowserTree::findTuneRow(std::uint32_t tune)
{
    return findRow({BrowserRow::Kind::Tune, 0, tune});
}

std::optional<std::size_t> BrowserTree::findFolderRow(std::uint32_t folder)
{
    return findRow({BrowserRow::Kind::Folder, 0, folder});
}

std::optional<std::size_t> BrowserTree::parentRow(std::size_t row)
{
    const auto all = rows();
    if (row >= all.size() || all[row].depth == 0) {
        return std::nullopt;
    }
    // Depth first: the parent is the nearest folder row above that's one level up.
    const auto depth = static_cast<std::uint16_t>(all[row].depth - 1);
    for (std::size_t i = row; i-- > 0;) {
        if (opens(all[i]) && all[i].depth == depth) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> BrowserTree::revealTune(std::uint32_t tune)
{
    if (index_ == nullptr || tune >= index_->size()) {
        return std::nullopt;
    }
    if (filter_ != nullptr && !filter_->contains(tune)) {
        return std::nullopt;
    }
    const std::uint32_t folder = index_->tune(tune).folder;
    revealFolder(folder);
    setOpen(folder, true);
    return findTuneRow(tune);
}

std::optional<std::size_t> BrowserTree::revealFolder(std::uint32_t folder)
{
    if (index_ == nullptr || folder >= index_->folders().size()) {
        return std::nullopt;
    }
    const auto folders = index_->folders();
    for (std::uint32_t f = folders[folder].parent; f != 0; f = folders[f].parent) {
        setOpen(f, true);
    }
    return folder == 0 ? std::nullopt : findFolderRow(folder);
}

std::uint32_t BrowserTree::tuneCount(std::uint32_t folder) const
{
    if (index_ == nullptr || folder >= index_->folders().size()) {
        return 0;
    }
    const LibraryFolder& f = index_->folders()[folder];
    return filter_ != nullptr ? filter_->countIn(f.firstTune, f.tuneEnd) : f.tuneEnd - f.firstTune;
}

bool BrowserTree::shown(std::uint32_t folder) const
{
    return filter_ == nullptr || tuneCount(folder) > 0;
}

std::vector<std::uint32_t> BrowserTree::orderedChildren(std::uint32_t folder) const
{
    const auto children = index_->childFolders(folder);
    std::vector<std::uint32_t> ordered(children.begin(), children.end());
    if (folder == 0) {
        const auto folders = index_->folders();
        std::stable_sort(ordered.begin(), ordered.end(), [&folders](std::uint32_t a, std::uint32_t b) {
            return topRank(folders[a]) < topRank(folders[b]);
        });
    }
    return ordered;
}

void BrowserTree::addChildren(std::uint32_t folder, std::uint16_t depth)
{
    for (const std::uint32_t child : orderedChildren(folder)) {
        if (!shown(child)) {
            continue;
        }
        rows_.push_back({BrowserRow::Kind::Folder, depth, child});
        if (isOpen(child)) {
            addChildren(child, static_cast<std::uint16_t>(depth + 1));
        }
    }
    const LibraryFolder& f = index_->folders()[folder];
    std::vector<library::SearchHit> tunes;
    if (filter_ != nullptr) {
        const auto& matching = filter_->tunes;
        auto it = std::lower_bound(matching.begin(), matching.end(), f.firstTune);
        for (; it != matching.end() && *it < f.ownTuneEnd; ++it) {
            tunes.push_back({*it, 0});
        }
    } else {
        for (std::uint32_t t = f.firstTune; t < f.ownTuneEnd; ++t) {
            tunes.push_back({t, 0});
        }
    }
    // A column's order, within the folder (#375).
    library::sortHits(*index_, tunes, sort_);
    for (const library::SearchHit& tune : tunes) {
        const BrowserRow row{BrowserRow::Kind::Tune, depth, tune.tune};
        rows_.push_back(row);
        // Its subtunes under it, in their order (#374).
        if (!openTunes_.empty() && opens(row) && isOpen(row)) {
            for (std::uint32_t s = 1; s <= index_->tune(tune.tune).songs; ++s) {
                rows_.push_back({BrowserRow::Kind::Subtune, static_cast<std::uint16_t>(depth + 1), tune.tune, s});
            }
        }
    }
}

void BrowserTree::rebuild()
{
    stale_ = false;
    rows_.clear();
    if (index_ == nullptr || index_->folders().empty()) {
        return;
    }
    addPlaylists();
    addChildren(0, 0);
}

TuneRowText tuneRowText(const LibraryIndex& index, const LibraryTune& tune)
{
    TuneRowText text;
    text.name = tuneTitle(tune);
    text.author = std::string(tune.author);
    if (tune.songs > 0) {
        text.songs = std::to_string(tune.songs);
    }
    if (const auto length = index.lengthMs(tune, tune.startSong)) {
        text.length = formatTime(*length);
    }
    text.chip = shortChipText(tune);
    text.covers = coverTag(coverCount(index, tune));
    return text;
}

std::uint32_t coverCount(const LibraryIndex& index, const LibraryTune& tune)
{
    const auto entry = index.stilEntryOfAnyCopy(tune);
    if (!entry) {
        return 0;
    }
    const auto covers = [](const library::StilBlock& block) {
        return !block.first(library::StilFieldKind::Title).empty();
    };
    std::uint32_t count = 0;
    for (std::uint32_t s = 1; s <= std::max<std::uint32_t>(tune.songs, 1); ++s) {
        if (const auto block = entry->subtune(s); block && covers(*block)) {
            ++count;
        }
    }
    // The file's own block: the only subtune's, or about the whole file.
    if (count == 0) {
        if (const auto block = entry->fileBlock(); block && covers(*block)) {
            count = 1;
        }
    }
    return count;
}

std::string coverTag(std::uint32_t covers)
{
    return covers == 0 ? std::string() : covers == 1 ? std::string("cover") : std::to_string(covers) + " covers";
}

std::string shortChipText(const LibraryTune& tune)
{
    if (!tune.hasHeader || tune.sidCount == 0) {
        return {};
    }
    if (tune.sidCount == 1) {
        return std::string(modelText(tune.sidModel));
    }
    std::string text = std::to_string(tune.sidCount) + "\xC3\x97 "; // multiplication sign
    bool first = true;
    for (const SidModel model : {SidModel::Mos6581, SidModel::Mos8580, SidModel::Both, SidModel::Unknown}) {
        if ((tune.sidModels & (1u << static_cast<unsigned>(model))) != 0) {
            text += first ? "" : "/";
            text += modelText(model);
            first = false;
        }
    }
    return text;
}

} // namespace flipsid::ui
