// SPDX-License-Identifier: GPL-2.0-or-later
#include <flipsid/settings/json.h>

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

} // namespace

Doc parse(std::string_view text, std::string& error)
{
    constexpr yyjson_read_flag flags =
        YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_BOM;
    yyjson_read_err err{};
    // Without YYJSON_READ_INSITU yyjson only reads the text, whatever the cast says.
    Doc doc(yyjson_read_opts(const_cast<char*>(text.data()), text.size(), flags, nullptr, &err));
    if (!doc) {
        error = std::string(err.msg != nullptr ? err.msg : "invalid JSON") + " at " +
                locate(text, err.pos);
    }
    return doc;
}

std::string write(const yyjson_mut_doc* doc)
{
    constexpr yyjson_write_flag flags =
        YYJSON_WRITE_PRETTY_TWO_SPACES | YYJSON_WRITE_NEWLINE_AT_END;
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

} // namespace flipsid::json
