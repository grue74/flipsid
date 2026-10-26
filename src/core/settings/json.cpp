// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/settings/json.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace flipsid::json {
namespace {

// The 1-based line and column of a byte position, for error messages people can act on.
std::string locate(std::string_view text, std::size_t position)
{
    std::size_t line = 1;
    std::size_t column = 1;
    for (std::size_t i = 0; i < position && i < text.size(); ++i) {
        if (text[i] == '\n') {
            ++line;
            column = 1;
        } else {
            ++column;
        }
    }
    return "line " + std::to_string(line) + ", column " + std::to_string(column);
}

bool equalsIgnoringCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

std::string typeName(yyjson_val* value)
{
    const char* desc = yyjson_get_type_desc(value);
    return desc != nullptr ? desc : "unknown";
}

// Whether objects and arrays nest more than `levels` deep under value. Stops looking at
// that depth, so it's quick however deep they go.
bool nestedDeeperThan(yyjson_val* value, int levels)
{
    if (!yyjson_is_ctn(value)) {
        return false;
    }
    if (levels == 0) {
        return true;
    }
    if (yyjson_is_obj(value)) {
        yyjson_obj_iter iter = yyjson_obj_iter_with(value);
        while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
            if (nestedDeeperThan(yyjson_obj_iter_get_val(key), levels - 1)) {
                return true;
            }
        }
        return false;
    }
    yyjson_arr_iter iter = yyjson_arr_iter_with(value);
    while (yyjson_val* item = yyjson_arr_iter_next(&iter)) {
        if (nestedDeeperThan(item, levels - 1)) {
            return true;
        }
    }
    return false;
}

} // namespace

Doc parse(std::string_view text, std::string& error)
{
    // Strings that aren't valid UTF-8 are read as their bytes: a path from a Linux file
    // system can be any bytes, and a hand edit saved in Latin-1 shouldn't cost the whole
    // file. write() writes them back the same way.
    constexpr yyjson_read_flag flags = YYJSON_READ_ALLOW_COMMENTS |
                                       YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_BOM |
                                       YYJSON_READ_ALLOW_INVALID_UNICODE;
    yyjson_read_err err{};
    // Without YYJSON_READ_INSITU yyjson only reads the text, whatever the cast says.
    Doc doc(yyjson_read_opts(const_cast<char*>(text.data()), text.size(), flags, nullptr, &err));
    if (!doc) {
        error = std::string(err.msg != nullptr ? err.msg : "invalid JSON") + " at " +
                locate(text, err.pos);
    } else if (nestedDeeperThan(yyjson_doc_get_root(doc.get()), maxDepth)) {
        // Pretty-printed, each level repeats the indent of all above it: 10,000 levels in a
        // 20 KB file would be written back as 200 MB.
        error = "nested more than " + std::to_string(maxDepth) + " levels deep";
        doc.reset();
    }
    return doc;
}

std::string write(const yyjson_mut_doc* doc)
{
    constexpr yyjson_write_flag flags = YYJSON_WRITE_PRETTY_TWO_SPACES |
                                        YYJSON_WRITE_NEWLINE_AT_END |
                                        YYJSON_WRITE_ALLOW_INVALID_UNICODE;
    std::size_t length = 0;
    char* text = yyjson_mut_write(doc, flags, &length);
    if (text == nullptr) {
        return {};
    }
    std::string out(text, length);
    std::free(text);
    return out;
}

Reader::Reader(yyjson_val* object, std::string path, std::vector<std::string>* notes)
    : object_(yyjson_is_obj(object) ? object : nullptr), path_(std::move(path)), notes_(notes)
{
}

yyjson_val* Reader::get(std::string_view key) const
{
    return object_ != nullptr ? yyjson_obj_getn(object_, key.data(), key.size()) : nullptr;
}

void Reader::note(std::string_view key, std::string_view problem) const
{
    if (notes_ == nullptr) {
        return;
    }
    std::string where = path_;
    if (!where.empty()) {
        where += '.';
    }
    where += key;
    notes_->push_back(where + ": " + std::string(problem));
}

std::optional<bool> Reader::boolean(std::string_view key) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (!yyjson_is_bool(value)) {
        note(key, "expected true or false, not " + typeName(value));
        return std::nullopt;
    }
    return yyjson_get_bool(value);
}

std::optional<double> Reader::number(std::string_view key, double min, double max) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (!yyjson_is_num(value)) {
        note(key, "expected a number, not " + typeName(value));
        return std::nullopt;
    }
    const double number = yyjson_get_num(value);
    if (!(number >= min && number <= max)) {
        note(key, "out of range");
        return std::nullopt;
    }
    return number;
}

std::optional<std::int64_t> Reader::integer(std::string_view key, std::int64_t min,
                                            std::int64_t max) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (yyjson_is_int(value)) {
        // A uint above INT64_MAX reads as negative here, and fails the range check.
        const std::int64_t number = yyjson_is_sint(value)
                                        ? yyjson_get_sint(value)
                                        : static_cast<std::int64_t>(yyjson_get_uint(value));
        if ((yyjson_is_uint(value) && yyjson_get_uint(value) > static_cast<std::uint64_t>(max)) ||
            number < min || number > max) {
            note(key, "out of range");
            return std::nullopt;
        }
        return number;
    }
    if (yyjson_is_real(value)) {
        const double number = yyjson_get_real(value);
        if (std::trunc(number) != number) {
            note(key, "expected a whole number");
            return std::nullopt;
        }
        if (!(number >= static_cast<double>(min) && number <= static_cast<double>(max))) {
            note(key, "out of range");
            return std::nullopt;
        }
        return static_cast<std::int64_t>(number);
    }
    note(key, "expected a number, not " + typeName(value));
    return std::nullopt;
}

std::optional<std::vector<std::string>> Reader::strings(std::string_view key) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (!yyjson_is_arr(value)) {
        note(key, "expected an array of strings, not " + typeName(value));
        return std::nullopt;
    }
    std::vector<std::string> out;
    std::size_t index = 0;
    yyjson_arr_iter iter = yyjson_arr_iter_with(value);
    while (yyjson_val* item = yyjson_arr_iter_next(&iter)) {
        if (yyjson_is_str(item)) {
            out.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
        } else {
            note(key, "item " + std::to_string(index + 1) + ": expected a string, not " + typeName(item));
        }
        ++index;
    }
    return out;
}

std::optional<std::string> Reader::string(std::string_view key) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (yyjson_is_null(value)) {
        return std::string();
    }
    if (!yyjson_is_str(value)) {
        note(key, "expected a string, not " + typeName(value));
        return std::nullopt;
    }
    return std::string(yyjson_get_str(value), yyjson_get_len(value));
}

std::optional<std::size_t> Reader::oneOf(std::string_view key,
                                         std::span<const std::string_view> names) const
{
    yyjson_val* value = get(key);
    if (value == nullptr) {
        return std::nullopt;
    }
    if (yyjson_is_str(value)) {
        const std::string_view text(yyjson_get_str(value), yyjson_get_len(value));
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (equalsIgnoringCase(text, names[i])) {
                return i;
            }
        }
    }
    std::string expected = "expected one of";
    for (std::size_t i = 0; i < names.size(); ++i) {
        expected += (i == 0 ? " \"" : ", \"") + std::string(names[i]) + "\"";
    }
    note(key, expected);
    return std::nullopt;
}

Reader Reader::object(std::string_view key) const
{
    yyjson_val* value = get(key);
    std::string path = path_.empty() ? std::string(key) : path_ + "." + std::string(key);
    if (value != nullptr && !yyjson_is_obj(value)) {
        note(key, "expected an object, not " + typeName(value));
        value = nullptr;
    }
    return Reader(value, std::move(path), notes_);
}

void Writer::add(std::string_view key, yyjson_mut_val* value)
{
    yyjson_mut_obj_add(object_, yyjson_mut_strncpy(doc_, key.data(), key.size()), value);
}

void Writer::boolean(std::string_view key, bool value)
{
    add(key, yyjson_mut_bool(doc_, value));
}

void Writer::number(std::string_view key, double value)
{
    add(key, yyjson_mut_real(doc_, value));
}

void Writer::floatNumber(std::string_view key, float value)
{
    add(key, yyjson_mut_float(doc_, value));
}

void Writer::integer(std::string_view key, std::int64_t value)
{
    add(key, yyjson_mut_sint(doc_, value));
}

void Writer::string(std::string_view key, std::string_view value)
{
    add(key, yyjson_mut_strncpy(doc_, value.data(), value.size()));
}

void Writer::strings(std::string_view key, std::span<const std::string> values)
{
    yyjson_mut_val* list = yyjson_mut_arr(doc_);
    for (const std::string& value : values) {
        yyjson_mut_arr_add_strncpy(doc_, list, value.data(), value.size());
    }
    add(key, list);
}

void Writer::stringOrNull(std::string_view key, std::string_view value)
{
    if (value.empty()) {
        add(key, yyjson_mut_null(doc_));
    } else {
        string(key, value);
    }
}

Writer Writer::object(std::string_view key)
{
    yyjson_mut_val* child = yyjson_mut_obj(doc_);
    add(key, child);
    return Writer(doc_, child);
}

void mergeMissing(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_val* from)
{
    if (!yyjson_mut_is_obj(to) || !yyjson_is_obj(from)) {
        return;
    }
    yyjson_obj_iter iter = yyjson_obj_iter_with(from);
    while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_iter_get_val(key);
        yyjson_mut_val* existing = yyjson_mut_obj_getn(to, yyjson_get_str(key), yyjson_get_len(key));
        if (existing == nullptr) {
            yyjson_mut_obj_add(to, yyjson_val_mut_copy(doc, key), yyjson_val_mut_copy(doc, value));
        } else if (yyjson_mut_is_obj(existing) && yyjson_is_obj(value)) {
            mergeMissing(doc, existing, value);
        }
    }
}

void mergeOver(yyjson_mut_doc* doc, yyjson_mut_val* to, yyjson_val* from)
{
    if (!yyjson_mut_is_obj(to) || !yyjson_is_obj(from)) {
        return;
    }
    yyjson_obj_iter iter = yyjson_obj_iter_with(from);
    while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_iter_get_val(key);
        const char* name = yyjson_get_str(key);
        const std::size_t length = yyjson_get_len(key);
        yyjson_mut_val* existing = yyjson_mut_obj_getn(to, name, length);
        if (existing != nullptr && yyjson_mut_is_obj(existing) && yyjson_is_obj(value)) {
            mergeOver(doc, existing, value);
        } else {
            if (existing != nullptr) {
                yyjson_mut_obj_remove_keyn(to, name, length);
            }
            yyjson_mut_obj_add(to, yyjson_val_mut_copy(doc, key), yyjson_val_mut_copy(doc, value));
        }
    }
}

yyjson_mut_val* missingMembers(yyjson_mut_doc* doc, yyjson_val* from, yyjson_mut_val* known)
{
    if (!yyjson_is_obj(from)) {
        return nullptr;
    }
    yyjson_mut_val* missing = nullptr;
    yyjson_obj_iter iter = yyjson_obj_iter_with(from);
    while (yyjson_val* key = yyjson_obj_iter_next(&iter)) {
        yyjson_val* value = yyjson_obj_iter_get_val(key);
        yyjson_mut_val* existing =
            yyjson_mut_is_obj(known)
                ? yyjson_mut_obj_getn(known, yyjson_get_str(key), yyjson_get_len(key))
                : nullptr;
        yyjson_mut_val* extra = nullptr;
        if (existing == nullptr) {
            extra = yyjson_val_mut_copy(doc, value);
        } else if (yyjson_mut_is_obj(existing)) {
            extra = missingMembers(doc, value, existing);
        }
        if (extra != nullptr) {
            if (missing == nullptr) {
                missing = yyjson_mut_obj(doc);
            }
            yyjson_mut_obj_add(missing, yyjson_val_mut_copy(doc, key), extra);
        }
    }
    return missing;
}

yyjson_mut_val* sortedCopy(yyjson_mut_doc* doc, yyjson_mut_val* value)
{
    if (yyjson_mut_is_arr(value)) {
        yyjson_mut_val* copy = yyjson_mut_arr(doc);
        yyjson_mut_arr_iter iter = yyjson_mut_arr_iter_with(value);
        while (yyjson_mut_val* item = yyjson_mut_arr_iter_next(&iter)) {
            yyjson_mut_arr_append(copy, sortedCopy(doc, item));
        }
        return copy;
    }
    if (!yyjson_mut_is_obj(value)) {
        return yyjson_mut_val_mut_copy(doc, value);
    }
    std::vector<yyjson_mut_val*> keys;
    yyjson_mut_obj_iter iter = yyjson_mut_obj_iter_with(value);
    while (yyjson_mut_val* key = yyjson_mut_obj_iter_next(&iter)) {
        keys.push_back(key);
    }
    const auto text = [](yyjson_mut_val* key) {
        return std::string_view(yyjson_mut_get_str(key), yyjson_mut_get_len(key));
    };
    std::ranges::stable_sort(keys, {}, text);
    yyjson_mut_val* copy = yyjson_mut_obj(doc);
    for (yyjson_mut_val* key : keys) {
        yyjson_mut_obj_add(copy, yyjson_mut_val_mut_copy(doc, key),
                           sortedCopy(doc, yyjson_mut_obj_getn(value, yyjson_mut_get_str(key),
                                                               yyjson_mut_get_len(key))));
    }
    return copy;
}

std::string writeCompact(yyjson_mut_val* value)
{
    std::size_t length = 0;
    char* text = yyjson_mut_val_write(value, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &length);
    if (text == nullptr) {
        return {};
    }
    std::string out(text, length);
    std::free(text);
    return out;
}

} // namespace flipsid::json
