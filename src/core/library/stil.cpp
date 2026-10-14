// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/stil.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <system_error>
#include <utility>

namespace flipsid::library {
namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 7> labels = {
    "NAME", "AUTHOR", "TITLE", "ARTIST", "COMMENT", "BUG", "CREDIT",
};
// Credit has no label: it's a "(Name)" line.
constexpr std::size_t labelledKinds = 6;

// Labels are right-aligned so that the ':' is in column 8 ("   NAME: ", "COMMENT: "), and
// the text, including the continuation lines', starts in column 9.
constexpr std::size_t colonColumn = 7; // 0-based
constexpr std::size_t textColumn = 9;
constexpr std::size_t maxLineBytes = 90;
constexpr unsigned maxSubtune = 256; // the PSID format's limit

// A field that wraps is joined into paragraphs only when its longest line is at least this
// long; below it, the lines are taken as meant to be lines (reflowStilText()). Chosen by
// looking at HVSC #85: authors wrap at 70-80 columns, so the text is 60-71 wide.
constexpr std::size_t minWrapWidth = 60;

// Windows-1252's characters for 0x80-0x9F; the five bytes it leaves undefined become U+FFFD.
constexpr std::array<char32_t, 32> windows1252 = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, //
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, //
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, //
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178, //
};

void appendCodePoint(std::string& out, char32_t c)
{
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        // Nothing here is beyond the BMP.
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
}

// Strict: no overlong forms, surrogates or code points past U+10FFFF. Latin-1 text is
// almost never valid UTF-8, since a lead byte (an accented capital) would have to be
// followed by bytes in 0x80-0xBF, which are C1 controls and rare symbols in Latin-1.
bool isValidUtf8(std::string_view text)
{
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        std::size_t length = 0;
        char32_t codePoint = 0;
        if (c >= 0xC2 && c <= 0xDF) {
            length = 2;
            codePoint = c & 0x1F;
        } else if (c >= 0xE0 && c <= 0xEF) {
            length = 3;
            codePoint = c & 0x0F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            length = 4;
            codePoint = c & 0x07;
        } else {
            return false;
        }
        if (text.size() - i < length) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3F);
        }
        if ((length == 3 && (codePoint < 0x800 || (codePoint >= 0xD800 && codePoint <= 0xDFFF))) ||
            (length == 4 && (codePoint < 0x10000 || codePoint > 0x10FFFF))) {
            return false;
        }
        i += length;
    }
    return true;
}

// Appends a line of the file as UTF-8, with control characters made spaces.
void appendUtf8(std::string& out, std::string_view raw, StilStats& stats)
{
    bool plain = true;
    bool ascii = true;
    for (const char ch : raw) {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            ascii = false;
            plain = false;
        } else if (c < 0x20 || c == 0x7F) {
            plain = false;
        }
    }
    if (plain) {
        out += raw;
        return;
    }
    const bool utf8 = !ascii && isValidUtf8(raw);
    if (utf8) {
        ++stats.utf8Lines;
    }
    for (const char ch : raw) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F) {
            ++stats.controlChars;
            out += ' ';
        } else if (c < 0x80 || utf8) {
            out += ch;
        } else if (c < 0xA0) {
            ++stats.c1Bytes;
            appendCodePoint(out, windows1252[c - 0x80]);
        } else {
            appendCodePoint(out, c);
        }
    }
}

std::string_view trimRight(std::string_view text)
{
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

std::string_view trimLeft(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    return text;
}

char pathKeyChar(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c == '\\' ? '/' : c;
}

// HVSC is meant to work on case-insensitive file systems, so no two of its paths differ
// only in case, and a path typed or taken from Windows may not match the file's case.
int comparePathKeys(std::string_view a, std::string_view b)
{
    const std::size_t common = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < common; ++i) {
        const auto x = static_cast<unsigned char>(pathKeyChar(a[i]));
        const auto y = static_cast<unsigned char>(pathKeyChar(b[i]));
        if (x != y) {
            return x < y ? -1 : 1;
        }
    }
    if (a.size() == b.size()) {
        return 0;
    }
    return a.size() < b.size() ? -1 : 1;
}

// UTF-8 code points, for line widths.
std::size_t codePoints(std::string_view utf8)
{
    std::size_t count = 0;
    for (const char c : utf8) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

std::optional<StilFieldKind> kindOfLabel(std::string_view label)
{
    for (std::size_t i = 0; i < labelledKinds; ++i) {
        if (labels[i] == label) {
            return static_cast<StilFieldKind>(i);
        }
    }
    return std::nullopt;
}

// "COMMENT" from "COMMENT: text": the upper-case word before a ':', or "".
std::string_view labelOf(std::string_view content)
{
    std::size_t i = 0;
    while (i < content.size() && content[i] >= 'A' && content[i] <= 'Z') {
        ++i;
    }
    if (i < 2 || i >= content.size() || content[i] != ':') {
        return {};
    }
    return content.substr(0, i);
}

} // namespace

std::string_view fieldLabel(StilFieldKind kind)
{
    const auto index = static_cast<std::size_t>(kind);
    return index < labels.size() ? labels[index] : std::string_view("?");
}

std::uint32_t StilStats::oddities() const
{
    return c1Bytes + utf8Lines + controlChars + longLines + misalignedLabels + unknownLabels +
           misindentedLines + strayLines + blankLinesInEntries + unsortedSubtunes +
           emptyBlocks + emptyFields + orphanLines + badSubtuneMarkers + skippedLines +
           emptyEntries + duplicatePaths;
}

std::string StilStats::describeOddities() const
{
    const std::pair<const char*, std::uint32_t> counts[] = {
        {"c1Bytes", c1Bytes},
        {"utf8Lines", utf8Lines},
        {"controlChars", controlChars},
        {"longLines", longLines},
        {"misalignedLabels", misalignedLabels},
        {"unknownLabels", unknownLabels},
        {"misindentedLines", misindentedLines},
        {"strayLines", strayLines},
        {"blankLinesInEntries", blankLinesInEntries},
        {"unsortedSubtunes", unsortedSubtunes},
        {"emptyBlocks", emptyBlocks},
        {"emptyFields", emptyFields},
        {"orphanLines", orphanLines},
        {"badSubtuneMarkers", badSubtuneMarkers},
        {"skippedLines", skippedLines},
        {"emptyEntries", emptyEntries},
        {"duplicatePaths", duplicatePaths},
    };
    std::string text;
    for (const auto& [name, count] : counts) {
        if (count != 0) {
            if (!text.empty()) {
                text += ' ';
            }
            text += name;
            text += '=';
            text += std::to_string(count);
        }
    }
    return text;
}

// Builds a StilDatabase line by line. Text goes straight into the database's text_, so an
// entry's fields end up next to each other (that's searchText()) and the field being read
// is always at the end, where continuation lines can extend it.
class StilParser {
public:
    explicit StilParser(StilDatabase& db) : db_(db), stats_(db.stats_) {}

    void parse(std::string_view text)
    {
        if (text.starts_with("\xEF\xBB\xBF")) {
            text.remove_prefix(3);
        }
        // Continuation lines lose their indentation and the labels go, so the text is
        // smaller than the file unless much of it needs UTF-8's second byte.
        db_.text_.reserve(text.size() + text.size() / 32);

        std::size_t start = 0;
        while (start < text.size()) {
            std::size_t end = text.find_first_of("\r\n", start);
            if (end == std::string_view::npos) {
                end = text.size();
            }
            ++stats_.lines;
            line(text.substr(start, end - start));
            start = end;
            if (start < text.size() && text[start] == '\r') {
                ++start;
            }
            if (start < text.size() && text[start] == '\n') {
                ++start;
            }
        }
        finishEntry();
        db_.blocks_.push_back({static_cast<std::uint32_t>(db_.fields_.size()), 0});
        sortEntries();
        countKept();

        db_.text_.shrink_to_fit();
        db_.header_.shrink_to_fit();
        db_.fields_.shrink_to_fit();
        db_.blocks_.shrink_to_fit();
        db_.entries_.shrink_to_fit();
    }

private:
    void line(std::string_view raw)
    {
        const std::string_view text = trimRight(raw);
        if (text.size() > maxLineBytes) {
            ++stats_.longLines;
        }
        if (text.empty()) {
            if (inEntry_) {
                blank_ = true;
            }
            return;
        }
        if (text.front() == '#') {
            finishEntry();
            if (text.starts_with("### ")) {
                ++stats_.sectionHeaders;
            } else if (!seenEntry_) {
                headerLine(text);
            }
            return;
        }
        if (text.front() == '/') {
            startEntry(text);
            return;
        }
        if (!inEntry_) {
            ++stats_.orphanLines;
            return;
        }

        const std::size_t indent = text.find_first_not_of(" \t");
        const std::string_view content = text.substr(indent);
        const bool tabbed = text.substr(0, indent).find('\t') != std::string_view::npos;
        if (indent < textColumn && content.starts_with("(#")) {
            subtuneMarker(content);
            return;
        }
        if (skipping_) {
            ++stats_.skippedLines;
            return;
        }
        if (indent >= textColumn && !tabbed) {
            // Deeper indentation is kept: it lines up lists and verse.
            continueField(text.substr(textColumn), false);
            return;
        }
        if (content.front() == '(' && content.back() == ')' && content.size() > 2) {
            const std::string_view credit = content.substr(1, content.size() - 2);
            addField(StilFieldKind::Credit, trimLeft(trimRight(credit)));
            return;
        }
        if (const std::string_view label = labelOf(content); !label.empty()) {
            if (const auto kind = kindOfLabel(label)) {
                if (indent + label.size() != colonColumn || tabbed) {
                    ++stats_.misalignedLabels;
                }
                addField(*kind, trimLeft(content.substr(label.size() + 1)));
            } else {
                ++stats_.unknownLabels;
                addField(StilFieldKind::Comment, content);
            }
            return;
        }
        if (indent > 0) {
            ++stats_.misindentedLines;
        } else {
            ++stats_.strayLines;
        }
        continueField(content, true);
    }

    void headerLine(std::string_view text)
    {
        const std::size_t first = text.find_first_not_of("# \t");
        if (first == std::string_view::npos) {
            return; // a border
        }
        const std::size_t last = text.find_last_not_of("# \t");
        if (!db_.header_.empty()) {
            db_.header_ += '\n';
        }
        appendUtf8(db_.header_, text.substr(first, last + 1 - first), stats_);
    }

    void startEntry(std::string_view path)
    {
        finishEntry();
        seenEntry_ = true;
        inEntry_ = true;
        pendingSubtune_ = 0;
        lastSubtune_ = 0;
        entry_ = {};
        entry_.path = size32(db_.text_.size());
        appendUtf8(db_.text_, path, stats_);
        db_.text_ += '\n';
        entry_.text = size32(db_.text_.size());
        entry_.firstBlock = size32(db_.blocks_.size());
    }

    void finishEntry()
    {
        if (!inEntry_) {
            return;
        }
        finishField();
        if (markerPending_) {
            ++stats_.emptyBlocks;
        }
        inEntry_ = false;
        blank_ = false;
        skipping_ = false;
        blockOpen_ = false;
        markerPending_ = false;
        if (db_.blocks_.size() == entry_.firstBlock) {
            ++stats_.emptyEntries;
            db_.text_.resize(entry_.path);
            return;
        }
        entry_.textEnd = size32(db_.text_.size());
        entry_.blockEnd = size32(db_.blocks_.size());
        db_.entries_.push_back(entry_);
    }

    void subtuneMarker(std::string_view content)
    {
        finishField();
        noteBlank();
        if (markerPending_) {
            ++stats_.emptyBlocks;
        }
        blockOpen_ = false;
        markerPending_ = false;

        unsigned subtune = 0;
        const char* first = content.data() + 2;
        const char* last = content.data() + content.size();
        const auto [end, error] = std::from_chars(first, last, subtune);
        const std::string_view rest(end, static_cast<std::size_t>(last - end));
        const bool valid = error == std::errc() && end != first && trimLeft(rest) == ")" &&
                           subtune >= 1 && subtune <= maxSubtune;
        if (!valid) {
            ++stats_.badSubtuneMarkers;
            skipping_ = true;
            return;
        }
        skipping_ = false;
        if (subtune <= lastSubtune_) {
            ++stats_.unsortedSubtunes;
        }
        lastSubtune_ = subtune;
        pendingSubtune_ = subtune;
        markerPending_ = true;
    }

    void addField(StilFieldKind kind, std::string_view text)
    {
        finishField();
        noteBlank();
        if (!blockOpen_) {
            db_.blocks_.push_back({size32(db_.fields_.size()),
                                   static_cast<std::uint16_t>(pendingSubtune_)});
            blockOpen_ = true;
            markerPending_ = false;
        }
        if (db_.text_.size() > entry_.text) {
            db_.text_ += '\n';
        }
        db_.fields_.push_back({size32(db_.text_.size()),
                               static_cast<std::uint32_t>(kind) << StilDatabase::kindShift});
        appendUtf8(db_.text_, text, stats_);
        fieldOpen_ = true;
    }

    // A line that continues the field being read. counted: it was already counted as odd.
    void continueField(std::string_view text, bool counted)
    {
        if (!fieldOpen_) {
            // Right after a path or "(#n)": nothing to continue.
            if (!counted) {
                ++stats_.strayLines;
            }
            addField(StilFieldKind::Comment, text);
            return;
        }
        // A blank line inside a comment reads as a paragraph break.
        db_.text_ += blank_ ? "\n\n" : "\n";
        noteBlank();
        appendUtf8(db_.text_, text, stats_);
    }

    void finishField()
    {
        if (!fieldOpen_) {
            return;
        }
        StilDatabase::FieldRecord& field = db_.fields_.back();
        const std::size_t length = db_.text_.size() - field.offset;
        if (length == 0) {
            ++stats_.emptyFields;
        }
        // The 64 MB file limit keeps fields far below the 512 MB lengthMask allows.
        field.lengthAndKind |= static_cast<std::uint32_t>(length) & StilDatabase::lengthMask;
        fieldOpen_ = false;
    }

    // Something other than the entry's end followed a blank line.
    void noteBlank()
    {
        if (blank_) {
            ++stats_.blankLinesInEntries;
            blank_ = false;
        }
    }

    void sortEntries()
    {
        using Entry = StilDatabase::EntryRecord;
        auto& entries = db_.entries_;
        const auto compare = [this](const Entry& a, const Entry& b) {
            return comparePathKeys(db_.pathOf(a), db_.pathOf(b));
        };
        // Stable, so that of two entries for one path the file's first is kept.
        std::stable_sort(entries.begin(), entries.end(),
                         [&](const Entry& a, const Entry& b) { return compare(a, b) < 0; });
        const auto same = [&](const Entry& a, const Entry& b) { return compare(a, b) == 0; };
        const auto kept = std::unique(entries.begin(), entries.end(), same);
        stats_.duplicatePaths = size32(static_cast<std::size_t>(entries.end() - kept));
        entries.erase(kept, entries.end());
    }

    void countKept()
    {
        stats_.entries = size32(db_.entries_.size());
        for (const StilDatabase::EntryRecord& entry : db_.entries_) {
            if (db_.pathOf(entry).ends_with('/')) {
                ++stats_.directoryEntries;
            }
            stats_.blocks += entry.blockEnd - entry.firstBlock;
            stats_.fields +=
                db_.blocks_[entry.blockEnd].firstField - db_.blocks_[entry.firstBlock].firstField;
        }
    }

    static std::uint32_t size32(std::size_t size) { return static_cast<std::uint32_t>(size); }

    StilDatabase& db_;
    StilStats& stats_;
    StilDatabase::EntryRecord entry_{};
    unsigned pendingSubtune_ = 0; // the block the next field opens: 0 or the last "(#n)"
    unsigned lastSubtune_ = 0;
    bool seenEntry_ = false;     // the header is the comment lines before the first entry
    bool inEntry_ = false;
    bool blockOpen_ = false;
    bool fieldOpen_ = false;
    bool markerPending_ = false; // "(#n)" read, no field for it yet
    bool skipping_ = false;      // after a bad "(#...)"
    bool blank_ = false;         // a blank line since the entry's last line
};

StilDatabase StilDatabase::parse(std::string_view text)
{
    StilDatabase db;
    StilParser(db).parse(text);
    return db;
}

std::optional<StilDatabase> StilDatabase::load(const fs::path& file, std::string& error)
{
    std::error_code ec;
    if (fs::is_directory(file, ec)) {
        error = "it's a folder, not a file";
        return std::nullopt;
    }
    const std::uintmax_t size = fs::file_size(file, ec);
    if (ec) {
        error = ec.message();
        return std::nullopt;
    }
    if (size > maxFileBytes) {
        error = "the file is too large for STIL.txt or BUGlist.txt";
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "can't open the file";
        return std::nullopt;
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size)) {
        error = "can't read the file";
        return std::nullopt;
    }
    return parse(bytes);
}

StilEntry StilDatabase::operator[](std::size_t i) const
{
    return StilEntry(this, static_cast<std::uint32_t>(i));
}

StilIterator<StilEntry> StilDatabase::begin() const
{
    return StilIterator<StilEntry>(this, 0);
}

StilIterator<StilEntry> StilDatabase::end() const
{
    return StilIterator<StilEntry>(this, static_cast<std::uint32_t>(entries_.size()));
}

std::optional<StilEntry> StilDatabase::find(std::string_view hvscPath) const
{
    if (hvscPath.empty()) {
        return std::nullopt;
    }
    // Every stored path starts with '/', so without it the rest compares the same way.
    const std::size_t skip = hvscPath.front() == '/' || hvscPath.front() == '\\' ? 0 : 1;
    const auto key = [&](const EntryRecord& entry) { return pathOf(entry).substr(skip); };
    const auto it = std::lower_bound(entries_.begin(), entries_.end(), hvscPath,
                                     [&](const EntryRecord& entry, std::string_view path) {
                                         return comparePathKeys(key(entry), path) < 0;
                                     });
    if (it == entries_.end() || comparePathKeys(key(*it), hvscPath) != 0) {
        return std::nullopt;
    }
    return StilEntry(this, static_cast<std::uint32_t>(it - entries_.begin()));
}

std::optional<StilEntry> StilDatabase::findDirectory(std::string_view hvscPath) const
{
    const std::size_t slash = hvscPath.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    return find(hvscPath.substr(0, slash + 1));
}

unsigned StilDatabase::hvscVersion() const
{
    for (const std::string_view marker : {std::string_view("STIL v"), std::string_view("HVSC ")}) {
        for (std::size_t at = header_.find(marker); at != std::string::npos;
             at = header_.find(marker, at + 1)) {
            unsigned version = 0;
            const char* first = header_.data() + at + marker.size();
            const char* last = header_.data() + header_.size();
            const auto [end, error] = std::from_chars(first, last, version);
            if (error == std::errc() && end != first) {
                return version;
            }
        }
    }
    return 0;
}

std::size_t StilDatabase::memoryBytes() const
{
    return text_.capacity() + header_.capacity() + fields_.capacity() * sizeof(FieldRecord) +
           blocks_.capacity() * sizeof(BlockRecord) + entries_.capacity() * sizeof(EntryRecord);
}

StilField StilDatabase::field(std::uint32_t index) const
{
    const FieldRecord& record = fields_[index];
    return {static_cast<StilFieldKind>(record.lengthAndKind >> kindShift),
            std::string_view(text_).substr(record.offset, record.lengthAndKind & lengthMask)};
}

std::string_view StilDatabase::pathOf(const EntryRecord& entry) const
{
    return std::string_view(text_).substr(entry.path, entry.text - 1 - entry.path);
}

unsigned StilBlock::subtune() const
{
    return db_->blocks_[index_].subtune;
}

std::size_t StilBlock::size() const
{
    return db_->blocks_[index_ + 1].firstField - db_->blocks_[index_].firstField;
}

StilField StilBlock::operator[](std::size_t i) const
{
    return db_->field(db_->blocks_[index_].firstField + static_cast<std::uint32_t>(i));
}

StilIterator<StilField> StilBlock::begin() const
{
    return StilIterator<StilField>(db_, db_->blocks_[index_].firstField);
}

StilIterator<StilField> StilBlock::end() const
{
    return StilIterator<StilField>(db_, db_->blocks_[index_ + 1].firstField);
}

std::string_view StilBlock::first(StilFieldKind kind) const
{
    for (const StilField field : *this) {
        if (field.kind == kind) {
            return field.text;
        }
    }
    return {};
}

std::string_view StilEntry::path() const
{
    return db_->pathOf(db_->entries_[index_]);
}

bool StilEntry::isDirectory() const
{
    return path().ends_with('/');
}

std::size_t StilEntry::size() const
{
    const StilDatabase::EntryRecord& entry = db_->entries_[index_];
    return entry.blockEnd - entry.firstBlock;
}

StilBlock StilEntry::operator[](std::size_t i) const
{
    return StilBlock(db_, db_->entries_[index_].firstBlock + static_cast<std::uint32_t>(i));
}

StilIterator<StilBlock> StilEntry::begin() const
{
    return StilIterator<StilBlock>(db_, db_->entries_[index_].firstBlock);
}

StilIterator<StilBlock> StilEntry::end() const
{
    return StilIterator<StilBlock>(db_, db_->entries_[index_].blockEnd);
}

std::optional<StilBlock> StilEntry::fileBlock() const
{
    return subtune(0);
}

std::optional<StilBlock> StilEntry::subtune(unsigned n) const
{
    for (const StilBlock block : *this) {
        if (block.subtune() == n) {
            return block;
        }
    }
    return std::nullopt;
}

std::string_view StilEntry::searchText() const
{
    const StilDatabase::EntryRecord& entry = db_->entries_[index_];
    return std::string_view(db_->text_).substr(entry.text, entry.textEnd - entry.text);
}

namespace {

// "m:ss" (also "mm:ss" or "h:mm:ss") as milliseconds.
std::optional<std::uint32_t> parseClock(std::string_view text)
{
    std::uint32_t total = 0;
    std::uint32_t part = 0;
    int digits = 0;
    int colons = 0;
    for (const char c : text) {
        if (c >= '0' && c <= '9') {
            part = part * 10 + static_cast<std::uint32_t>(c - '0');
            if (++digits > 3) {
                return std::nullopt;
            }
        } else if (c == ':' && digits > 0) {
            total = total * 60 + part;
            part = 0;
            digits = 0;
            ++colons;
        } else {
            return std::nullopt;
        }
    }
    // Seconds come in two digits after a colon.
    if (colons == 0 || colons > 2 || digits != 2 || part >= 60) {
        return std::nullopt;
    }
    return (total * 60 + part) * 1000;
}

} // namespace

std::optional<StilTitleTime> stilTitleTime(std::string_view text)
{
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    if (text.empty() || text.back() != ')') {
        return std::nullopt;
    }
    const std::size_t open = text.rfind('(');
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view inside = text.substr(open + 1, text.size() - open - 2);
    StilTitleTime time;
    const std::size_t dash = inside.find('-');
    const auto start = parseClock(inside.substr(0, dash));
    if (!start) {
        return std::nullopt;
    }
    time.startMs = *start;
    if (dash != std::string_view::npos) {
        const auto end = parseClock(inside.substr(dash + 1));
        if (!end) {
            return std::nullopt;
        }
        time.endMs = *end;
    }
    time.title = text.substr(0, open);
    while (!time.title.empty() && (time.title.back() == ' ' || time.title.back() == '\n')) {
        time.title.remove_suffix(1);
    }
    return time;
}

std::string reflowStilText(std::string_view text)
{
    std::vector<std::string_view> lines;
    for (std::size_t start = 0;;) {
        const std::size_t end = text.find('\n', start);
        lines.push_back(text.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    std::size_t width = minWrapWidth;
    for (const std::string_view line : lines) {
        width = std::max(width, codePoints(line));
    }

    std::string out;
    out.reserve(text.size());
    out += lines.front();
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::string_view previous = lines[i - 1];
        const std::string_view line = lines[i];
        bool join = false;
        if (!previous.empty() && !line.empty() && line.front() != ' ') {
            const std::string_view word = line.substr(0, line.find(' '));
            const bool wordFitted = codePoints(previous) + 1 + codePoints(word) <= width;
            const bool continues = line.front() >= 'a' && line.front() <= 'z';
            join = !wordFitted || continues;
        }
        out += join ? ' ' : '\n';
        out += line;
    }
    return out;
}

} // namespace flipsid::library
