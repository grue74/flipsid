// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/settings/json_file.h>

#include <flipsid/common/file_io.h>
#include <flipsid/settings/json.h>

#include <system_error>

namespace flipsid::json {

std::filesystem::path badCopyPath(const std::filesystem::path& file)
{
    std::filesystem::path bad = file;
    bad += ".bad";
    return bad;
}

FileStatus loadFile(const std::filesystem::path& file, std::uintmax_t maxBytes,
                    std::string_view what, const std::function<bool(const std::string&)>& parse,
                    std::string& text, std::vector<std::string>& notes)
{
    text.clear();
    const std::string notSaving = "; not saving " + std::string(what) + " this session";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        if (ec) {
            // Can't even tell: don't risk replacing a file that is there.
            notes.push_back("can't check for " + fileio::utf8FromPath(file) + ": " +
                            ec.message() + notSaving);
            return FileStatus::Unreadable;
        }
        return FileStatus::Missing;
    }

    std::string data;
    std::string error;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    const bool tooLarge = !ec && size > maxBytes;
    if (!tooLarge && !fileio::readWholeFile(file, data, error, maxBytes)) {
        notes.push_back("can't read " + fileio::utf8FromPath(file) + ": " + error + notSaving);
        return FileStatus::Unreadable;
    }

    if (!tooLarge && parse(data)) {
        text = std::move(data);
        return FileStatus::Loaded;
    }

    // Not ours at all. Keep a copy for the user (and for a bug report), then start from
    // the defaults; the next save replaces the file.
    if (tooLarge) {
        notes.push_back("the file is too large (" + std::to_string(size) + " bytes)");
    }
    const std::filesystem::path bad = badCopyPath(file);
    std::filesystem::copy_file(file, bad, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        notes.push_back("couldn't keep a copy as " + fileio::utf8FromPath(bad) + ": " +
                        ec.message());
    } else {
        notes.push_back("kept a copy as " + fileio::utf8FromPath(bad));
    }
    return FileStatus::Corrupt;
}

std::string readObjectFile(const std::filesystem::path& file, std::uintmax_t maxBytes)
{
    std::string text;
    std::string error;
    if (!fileio::readWholeFile(file, text, error, maxBytes)) {
        return {};
    }
    const Doc doc = parse(text, error);
    if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc.get()))) {
        return {};
    }
    return text;
}

} // namespace flipsid::json
