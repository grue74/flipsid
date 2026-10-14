// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// HVSC's list of tunes with known bugs (DOCUMENTS/BUGlist.txt): bad rips, wrong notes,
// tunes that fall out of sync. It's in STIL's format (stil.h), with BUG fields that are
// each followed by a "(Name)" line crediting who reported it:
//
//   /MUSICIANS/S/Svensson_Roger/Walliball.sid
//       BUG: Subtune #5 falls out of sync upon looping
//   (Wilfred)
//
// As in STIL, bugs of one subtune may come under a "(#n)" line. HVSC #85's list has none
// and starts the text with "Subtune #5 ..." instead, so that counts too. Works on its own,
// without the collection, and loads like STIL.txt: blocking (0.1 ms for HVSC #85's 7 KB),
// and the same rules for sharing it between threads.

#pragma once

#include <flipsid/library/stil.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace flipsid::library {

class BugList {
public:
    struct Report {
        // 1-based, from "(#n)" or a text that starts "Subtune #n "; 0 when it's about the
        // file as a whole.
        unsigned subtune = 0;
        std::string_view text;   // UTF-8, lines joined by '\n' as in StilField
        std::string_view credit; // who reported it; "" when nobody is credited
    };

    BugList() = default; // empty

    static BugList parse(std::string_view text);
    // Reads and parses a file. Blocking. Returns nothing, with the reason in error, when
    // the file can't be read or is too large.
    static std::optional<BugList> load(const std::filesystem::path& file, std::string& error);

    bool empty() const { return db_.empty(); }
    std::size_t size() const { return db_.size(); }

    // The entry for an HVSC path, as StilDatabase::find() (ASCII case ignored and so on).
    std::optional<StilEntry> find(std::string_view hvscPath) const { return db_.find(hvscPath); }
    // The bugs that concern a subtune (1-based): those listed for the whole file plus the
    // subtune's own. Subtune 0 means every bug listed for the tune.
    std::vector<Report> reports(std::string_view hvscPath, unsigned subtune = 0) const;
    // Whether reports() would find anything.
    bool listed(std::string_view hvscPath, unsigned subtune = 0) const;

    // Everything in the file, including fields other than BUG.
    const StilDatabase& entries() const { return db_; }
    unsigned hvscVersion() const { return db_.hvscVersion(); } // "as of HVSC 85"
    const StilStats& stats() const { return db_.stats(); }
    std::size_t memoryBytes() const { return db_.memoryBytes(); }

private:
    explicit BugList(StilDatabase db) : db_(std::move(db)) {}

    StilDatabase db_;
};

} // namespace flipsid::library
