// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Thin helpers over yyjson for flipSID's own files (settings now; profiles and playlists
// later, DESIGN §4.2, §4.4). They read forgivingly: a member that is missing keeps the
// caller's default, and one of the wrong type or out of range does too, with a note saying
// which ("engine.chip: expected one of ..."), so one bad value never costs the rest of the
// file.

#pragma once

#include <yyjson.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace flipsid::json {

struct DocFree {
    void operator()(yyjson_doc* doc) const noexcept { yyjson_doc_free(doc); }
};
struct MutDocFree {
    void operator()(yyjson_mut_doc* doc) const noexcept { yyjson_mut_doc_free(doc); }
};
using Doc = std::unique_ptr<yyjson_doc, DocFree>;
using MutDoc = std::unique_ptr<yyjson_mut_doc, MutDocFree>;

// Objects and arrays nested deeper than this aren't flipSID's (its files are a few levels
// deep), and parse() refuses them.
inline constexpr int maxDepth = 64;

// Parses JSON the way people edit it: comments, trailing commas and a byte order mark are
// allowed, and strings that aren't valid UTF-8 are kept as their bytes. On failure returns
// null and says what and where in error ("unexpected character at line 3, column 7").
Doc parse(std::string_view text, std::string& error);

// Pretty-printed with two-space indents and a newline at the end, strings that aren't
// valid UTF-8 as their bytes; empty on failure (out of memory, or a NaN or infinity).
std::string write(const yyjson_mut_doc* doc);

// The members of an object, read with type checks. Notes go to `notes` (may be null),
// prefixed with the object's path.
class Reader {
public:
    Reader() = default;
    Reader(yyjson_val* object, std::string path, std::vector<std::string>* notes);

    // Whether this is an object at all (a missing member reads as an empty Reader).
    bool valid() const { return object_ != nullptr; }
    yyjson_val* value() const { return object_; }
    const std::string& path() const { return path_; }

    // The member's value, or null when it's missing (or this isn't an object).
    yyjson_val* get(std::string_view key) const;

    std::optional<bool> boolean(std::string_view key) const;
    // Any JSON number within [min, max].
    std::optional<double> number(std::string_view key, double min, double max) const;
    // A whole number within [min, max] (1.0 counts; 1.5 doesn't).
    std::optional<std::int64_t> integer(std::string_view key, std::int64_t min,
                                        std::int64_t max) const;
    // A string. null reads as an empty string: how unset paths are written.
    std::optional<std::string> string(std::string_view key) const;
    // An array of strings. One that isn't a string is noted and left out.
    std::optional<std::vector<std::string>> strings(std::string_view key) const;
    // A string that is one of `names`, ignoring ASCII case; returns its index.
    std::optional<std::size_t> oneOf(std::string_view key,
                                     std::span<const std::string_view> names) const;
    // A nested object. Missing: an invalid Reader, and no note; not an object: noted.
    Reader object(std::string_view key) const;

    // Adds "<path>.<key>: <problem>" to the notes.
    void note(std::string_view key, std::string_view problem) const;

private:
    yyjson_val* object_ = nullptr;
    std::string path_;
    std::vector<std::string>* notes_ = nullptr;
};

// Adds members to a new object, in the order they're written. Keys and strings are copied.
class Writer {
public:
    Writer(yyjson_mut_doc* doc, yyjson_mut_val* object) : doc_(doc), object_(object) {}

    yyjson_mut_doc* doc() const { return doc_; }
    yyjson_mut_val* value() const { return object_; }

    void boolean(std::string_view key, bool value);
    void number(std::string_view key, double value);
    // Written with float's shortest digits: 0.1f as 0.1, not 0.10000000149011612.
    void floatNumber(std::string_view key, float value);
    void integer(std::string_view key, std::int64_t value);
    void string(std::string_view key, std::string_view value);
    // An empty string is written as null: an unset path.
    void stringOrNull(std::string_view key, std::string_view value);
    void strings(std::string_view key, std::span<const std::string> values);
    // A new, empty object member.
    Writer object(std::string_view key);

private:
    void add(std::string_view key, yyjson_mut_val* value);

    yyjson_mut_doc* doc_;
    yyjson_mut_val* object_;
};

// Copies the members of `from` that `to` lacks into it, recursively for objects both have,
// after the members `to` already has. Arrays and other values that both have are left as
// `to` has them. It keeps what a newer version of flipSID (or the user) put in a file when
// this version writes the file again.
void mergeMissing(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_val* from);

// The members of `from` into `to`, replacing what `to` has, recursively for objects both
// have: for applying a few changed settings on top of a whole set of them.
void mergeOver(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_val* from);

// The other half of mergeMissing(): a new object with the members of `from` that `known`
// lacks, recursively for objects both have. Null when there are none.
yyjson_mut_val* missingMembers(yyjson_mut_doc* doc, yyjson_val* from, yyjson_mut_val* known);

// A copy of `value` with every object's members in byte order of their keys, arrays as
// they are: one spelling for one content, whatever order a file had.
yyjson_mut_val* sortedCopy(yyjson_mut_doc* doc, yyjson_mut_val* value);

// `value` as compact JSON (no spaces, no newline), strings that aren't valid UTF-8 as
// their bytes; empty on failure.
std::string writeCompact(yyjson_mut_val* value);

} // namespace flipsid::json
