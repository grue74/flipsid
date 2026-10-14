// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// HVSC's SID Tune Information List (DOCUMENTS/STIL.txt, format in DOCUMENTS/STIL.faq):
// what's known about a tune beyond its header, such as the tunes it covers, the names and
// composers of its subtunes, and comments, often the composer's own. BUGlist.txt uses the
// same format (buglist.h). Either file works on its own, without the collection (DESIGN
// §1 goal 6).
//
// An entry is keyed by the tune's HVSC path and holds blocks: first the part before any
// "(#n)" line, which is about the whole file (or its only tune), then one per subtune that
// has something of its own. A block is a list of fields in file order, since one subtune
// can cover several tunes (TITLE, ARTIST and COMMENT repeated, with timestamps). Entries
// whose path ends in '/' are about a directory, usually a composer's.
//
//   std::string error;
//   auto stil = StilDatabase::load(hvsc / "DOCUMENTS" / "STIL.txt", error);
//   if (auto entry = stil->find("/MUSICIANS/H/Hubbard_Rob/Commando.sid")) {
//       for (StilBlock block : *entry) {
//           for (StilField field : block) { ... }
//       }
//   }
//
// HVSC #85's STIL (3.7 MB, 18.9k entries) loads in 11 ms in Release with the file cached
// (37 ms cold; Mac mini M2) and takes 3.7 MB of memory. That's still too long for the UI
// thread: load it on another one, e.g. with std::async, and wake the UI when it's done.
// Nothing changes after parse() or load(), so any number of threads may read one
// database. The views (StilEntry, StilBlock, StilField::text) point into the database
// object: they stay valid while it lives and isn't moved or assigned to, so share it as a
// std::shared_ptr<const StilDatabase>.
//
// Parsing never fails on content. HVSC's files keep to the format, but an older or
// hand-edited one may not, so oddities (a misaligned label, a stray line, a bad "(#n)")
// are tolerated and counted in stats().

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace flipsid::library {

enum class StilFieldKind : std::uint8_t {
    Name,    // "   NAME:" the (sub)tune's own name, e.g. from a demo's menu
    Author,  // " AUTHOR:" its composer, in a file by several composers
    Title,   // "  TITLE:" a covered tune: "Title [from Album] (0:18-0:35)"
    Artist,  // " ARTIST:" the covered tune's composer
    Comment, // "COMMENT:" anything else; also text the parser couldn't place
    Bug,     // "    BUG:" BUGlist.txt (early STILs had it too)
    Credit,  // BUGlist.txt's "(Name)" line after a bug: who reported it
};

// The label as the file spells it, "NAME" to "BUG"; "CREDIT" for Credit.
std::string_view fieldLabel(StilFieldKind kind);

struct StilField {
    StilFieldKind kind = StilFieldKind::Comment;
    // UTF-8, without the label or the indentation. A field wrapped over several lines keeps
    // its line breaks as '\n'; reflowStilText() joins them into paragraphs.
    std::string_view text;
};

// What parse() found, and the oddities it tolerated. The oddities are 0 for HVSC #85's
// STIL.txt and BUGlist.txt except the few bytes counted in c1Bytes.
struct StilStats {
    std::uint32_t lines = 0;
    std::uint32_t entries = 0; // kept, directories included
    std::uint32_t directoryEntries = 0;
    std::uint32_t blocks = 0;
    std::uint32_t fields = 0;
    std::uint32_t sectionHeaders = 0; // "### /MUSICIANS/H/Hubbard_Rob ###"-style lines

    // Encoding. STIL is Latin-1; it's read as Windows-1252, its superset, because the few
    // bytes in 0x80-0x9F that HVSC #85 has are Windows-1252 ("Hru\x9Ake"). Lines that are
    // valid UTF-8 are kept as they are, for files edited with today's tools.
    std::uint32_t c1Bytes = 0;      // 0x80-0x9F, read as Windows-1252
    std::uint32_t utf8Lines = 0;    // non-ASCII lines that were already UTF-8
    std::uint32_t controlChars = 0; // tabs and other control characters, made spaces

    // Kept, but not as the format says.
    std::uint32_t longLines = 0;         // over the format's 90 characters
    std::uint32_t misalignedLabels = 0;  // the ':' not in column 8
    std::uint32_t unknownLabels = 0;     // "WORD: ..." that isn't a field: kept as a COMMENT
    std::uint32_t misindentedLines = 0;  // continuation lines not indented by 9 spaces
    std::uint32_t strayLines = 0;        // unindented text in an entry: continues the field
    std::uint32_t blankLinesInEntries = 0; // blank lines followed by more of the entry
    std::uint32_t unsortedSubtunes = 0;  // "(#n)" not after a lower one (repeats too)
    std::uint32_t emptyBlocks = 0;       // "(#n)" with no fields
    std::uint32_t emptyFields = 0;       // a label with no text

    // Dropped.
    std::uint32_t orphanLines = 0;        // text outside any entry
    std::uint32_t badSubtuneMarkers = 0;  // "(#...)" that isn't (#1)..(#256): skipped
    std::uint32_t skippedLines = 0;       // what followed a bad marker, up to the next one
    std::uint32_t emptyEntries = 0;       // a path with nothing after it
    std::uint32_t duplicatePaths = 0;     // later entries for a path (ASCII case ignored)

    // The sum of the oddities above (encoding included), 0 for a file as the format says.
    std::uint32_t oddities() const;
    // The nonzero oddities as "name=count" pairs, for logs and tests; "" when there are none.
    std::string describeOddities() const;
};

class StilDatabase;
class StilEntry;
class StilBlock;

// Range-for support for the views: yields them by value.
template <typename View>
class StilIterator {
public:
    using value_type = View;
    using reference = View;
    using difference_type = std::ptrdiff_t;
    using iterator_category = std::input_iterator_tag;

    StilIterator() = default;
    View operator*() const;
    StilIterator& operator++()
    {
        ++index_;
        return *this;
    }
    StilIterator operator++(int)
    {
        StilIterator old = *this;
        ++index_;
        return old;
    }
    bool operator==(const StilIterator&) const = default;

private:
    friend class StilDatabase;
    friend class StilEntry;
    friend class StilBlock;
    StilIterator(const StilDatabase* db, std::uint32_t index) : db_(db), index_(index) {}

    const StilDatabase* db_ = nullptr;
    std::uint32_t index_ = 0;
};

// A subtune's fields, or the file's.
class StilBlock {
public:
    // 1-based; 0 for the block before any "(#n)", about the whole file or its only tune.
    unsigned subtune() const;
    std::size_t size() const;
    StilField operator[](std::size_t i) const;
    StilIterator<StilField> begin() const;
    StilIterator<StilField> end() const;
    // The first field of a kind, e.g. the subtune's NAME; "" when there's none.
    std::string_view first(StilFieldKind kind) const;

private:
    friend class StilDatabase;
    friend class StilEntry;
    friend class StilIterator<StilBlock>;
    StilBlock(const StilDatabase* db, std::uint32_t index) : db_(db), index_(index) {}

    const StilDatabase* db_;
    std::uint32_t index_;
};

// One tune's (or directory's) entry.
class StilEntry {
public:
    // As the file has it: "/MUSICIANS/H/Hubbard_Rob/Commando.sid", or ".../Hubbard_Rob/".
    std::string_view path() const;
    bool isDirectory() const;

    // The blocks in file order: the file's block (if any) first, then the subtunes'.
    std::size_t size() const;
    StilBlock operator[](std::size_t i) const;
    StilIterator<StilBlock> begin() const;
    StilIterator<StilBlock> end() const;

    // The block before any "(#n)", about the whole file or its only tune.
    std::optional<StilBlock> fileBlock() const;
    // Subtune n's own block (1-based), if the entry has one; subtune(0) is fileBlock().
    // What applies to a subtune is its own block plus fileBlock().
    std::optional<StilBlock> subtune(unsigned n) const;

    // Every field's text, separated by '\n', for search (DESIGN §5.4). Points into the
    // database, so it costs nothing.
    std::string_view searchText() const;

private:
    friend class StilDatabase;
    friend class StilIterator<StilEntry>;
    StilEntry(const StilDatabase* db, std::uint32_t index) : db_(db), index_(index) {}

    const StilDatabase* db_;
    std::uint32_t index_;
};

class StilDatabase {
public:
    // Far above HVSC's STIL (3.7 MB in #85), low enough to refuse a wrong file at once.
    static constexpr std::uintmax_t maxFileBytes = 64 * 1024 * 1024;

    StilDatabase() = default; // empty

    // Parses STIL.txt's contents, or BUGlist.txt's.
    static StilDatabase parse(std::string_view text);
    // Reads and parses a file. Blocking. Returns nothing, with the reason in error, when
    // the file can't be read or is over maxFileBytes.
    static std::optional<StilDatabase> load(const std::filesystem::path& file,
                                            std::string& error);

    // The entries sorted by path, ignoring ASCII case.
    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }
    StilEntry operator[](std::size_t i) const;
    StilIterator<StilEntry> begin() const;
    StilIterator<StilEntry> end() const;

    // The entry for an HVSC path such as "/MUSICIANS/H/Hubbard_Rob/Commando.sid". ASCII
    // case doesn't matter, '\' counts as '/', and the leading '/' may be left out.
    std::optional<StilEntry> find(std::string_view hvscPath) const;
    // The entry for the directory part of an HVSC path ("/MUSICIANS/H/Hubbard_Rob/" for a
    // tune in it), usually about its composer: e.g. that "(RH)" marks Hubbard's own words.
    std::optional<StilEntry> findDirectory(std::string_view hvscPath) const;

    // The comment lines before the first entry, without the '#' borders, joined by '\n':
    // "STIL v85 - SID Tune Information List (June 28, 2026)\n...".
    std::string_view header() const { return header_; }
    // The HVSC release the file comes with, from the header ("STIL v85", "as of HVSC 85"),
    // or 0 when it doesn't say.
    unsigned hvscVersion() const;

    const StilStats& stats() const { return stats_; }
    // Heap bytes held, for the load-time report.
    std::size_t memoryBytes() const;

private:
    friend class StilParser;
    friend class StilEntry;
    friend class StilBlock;
    template <typename View>
    friend class StilIterator;

    // Fields, blocks and entries are packed: 8, 8 and 20 bytes, with all text in text_.
    struct FieldRecord {
        std::uint32_t offset; // in text_
        std::uint32_t lengthAndKind; // length in the low 29 bits, StilFieldKind above
    };
    struct BlockRecord {
        std::uint32_t firstField; // its fields run to the next block's firstField
        std::uint16_t subtune;
    };
    struct EntryRecord {
        std::uint32_t path;       // in text_, followed by '\n' and then the fields' text
        std::uint32_t text;       // where the fields' text starts; the path ends before it
        std::uint32_t textEnd;
        std::uint32_t firstBlock;
        std::uint32_t blockEnd;
    };
    static constexpr unsigned kindShift = 29;
    static constexpr std::uint32_t lengthMask = (1u << kindShift) - 1;

    StilField field(std::uint32_t index) const;
    std::string_view pathOf(const EntryRecord& entry) const;

    std::string text_;
    std::vector<FieldRecord> fields_;
    std::vector<BlockRecord> blocks_; // plus one past the end, marking the last one's end
    std::vector<EntryRecord> entries_;
    std::string header_;
    StilStats stats_;
};

// Joins the lines of a wrapped field into paragraphs, for a panel that wraps text itself.
// STIL wraps at about 80 columns by hand, so a line break is taken as a wrap when the next
// line's first word wouldn't have fitted on the line (judged against the field's longest
// line), and kept when it would have, unless the next line starts in lower case. Lines
// indented further (lists, verse) and blank lines keep their breaks.
std::string reflowStilText(std::string_view text);

// When a covered tune plays in the file, as a TITLE ends: "Traz (3:27)" from 3:27 on (to
// the next one, in a medley), "Kaljinka (0:15-1:01)" for that stretch.
struct StilTitleTime {
    std::string_view title; // without the time: "Traz"
    std::uint32_t startMs = 0;
    std::optional<std::uint32_t> endMs;
};
// nullopt when the text doesn't end in "(m:ss)" or "(m:ss-m:ss)".
std::optional<StilTitleTime> stilTitleTime(std::string_view text);

template <typename View>
View StilIterator<View>::operator*() const
{
    if constexpr (std::is_same_v<View, StilField>) {
        return db_->field(index_);
    } else {
        return View(db_, index_);
    }
}

} // namespace flipsid::library
