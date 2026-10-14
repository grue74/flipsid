// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/buglist.h>

#include <charconv>
#include <utility>

namespace flipsid::library {
namespace {

// "Subtune #5 falls out of sync upon looping": the list names a subtune in the text
// rather than with "(#5)". Only a single subtune at the very start counts, so that
// "Subtune #3 and #4 ..." stays about the file.
unsigned subtuneInText(std::string_view text)
{
    constexpr std::string_view prefix = "Subtune #";
    if (!text.starts_with(prefix)) {
        return 0;
    }
    unsigned subtune = 0;
    const char* first = text.data() + prefix.size();
    const char* last = text.data() + text.size();
    const auto [end, error] = std::from_chars(first, last, subtune);
    if (error != std::errc() || end == first || end == last || *end != ' ' ||
        text.find('#', prefix.size()) != std::string_view::npos) {
        return 0;
    }
    return subtune;
}

} // namespace

BugList BugList::parse(std::string_view text)
{
    return BugList(StilDatabase::parse(text));
}

std::optional<BugList> BugList::load(const std::filesystem::path& file, std::string& error)
{
    std::optional<StilDatabase> db = StilDatabase::load(file, error);
    if (!db) {
        return std::nullopt;
    }
    return BugList(std::move(*db));
}

std::vector<BugList::Report> BugList::reports(std::string_view hvscPath, unsigned subtune) const
{
    std::vector<Report> found;
    const std::optional<StilEntry> entry = db_.find(hvscPath);
    if (!entry) {
        return found;
    }
    for (const StilBlock block : *entry) {
        // A credit line belongs to the bug above it in the same block.
        bool creditable = false;
        for (const StilField field : block) {
            if (field.kind == StilFieldKind::Bug) {
                const unsigned about =
                    block.subtune() != 0 ? block.subtune() : subtuneInText(field.text);
                creditable = subtune == 0 || about == 0 || about == subtune;
                if (creditable) {
                    found.push_back({about, field.text, {}});
                }
            } else if (field.kind == StilFieldKind::Credit && creditable) {
                found.back().credit = field.text;
                creditable = false;
            }
        }
    }
    return found;
}

bool BugList::listed(std::string_view hvscPath, unsigned subtune) const
{
    return !reports(hvscPath, subtune).empty();
}

} // namespace flipsid::library
