// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
#include <flipsid/library/catalog.h>

#include <flipsid/common/file_io.h>

#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace flipsid::library {
namespace {

// The cache file: this header, then the payload.
//
//   +0   magic "flipSIDi"
//   +8   u32 schema (Catalog::cacheSchema)
//   +12  u32 flags, 0
//   +16  u64 payload size
//   +24  MD5 of the payload (16 bytes)
//   +40  payload
//
// The payload: the root (u32 size, UTF-8), u32 HVSC version, u32 parser version, u32
// folder, file and text byte counts, the folder records, the file records, then the text.
// All numbers are little-endian and records have fixed sizes, so the file is the same on
// every platform (the modification times aren't comparable across platforms, but they're
// only ever compared with the same machine's).
constexpr char magic[8] = {'f', 'l', 'i', 'p', 'S', 'I', 'D', 'i'};
constexpr std::size_t headerSize = 40;
// Far above HVSC #85's cache (about 12 MB), low enough to refuse a wrong file at once.
constexpr std::uintmax_t maxCacheBytes = 512u * 1024 * 1024;

class Writer {
public:
    explicit Writer(std::string& out) : out_(out) {}

    void u8(std::uint8_t value) { out_.push_back(static_cast<char>(value)); }
    void u16(std::uint16_t value)
    {
        u8(static_cast<std::uint8_t>(value));
        u8(static_cast<std::uint8_t>(value >> 8));
    }
    void u32(std::uint32_t value)
    {
        u16(static_cast<std::uint16_t>(value));
        u16(static_cast<std::uint16_t>(value >> 16));
    }
    void u64(std::uint64_t value)
    {
        u32(static_cast<std::uint32_t>(value));
        u32(static_cast<std::uint32_t>(value >> 32));
    }
    void i64(std::int64_t value) { u64(static_cast<std::uint64_t>(value)); }
    void text(TextRef ref)
    {
        u32(ref.offset);
        u32(ref.size);
    }
    void bytes(const void* data, std::size_t size)
    {
        out_.append(static_cast<const char*>(data), size);
    }

private:
    std::string& out_;
};

// Reads what Writer wrote; a read past the end sets failed() and returns 0.
class Reader {
public:
    explicit Reader(std::string_view data) : data_(data) {}

    bool failed() const { return failed_; }
    std::size_t remaining() const { return data_.size() - position_; }

    std::uint8_t u8()
    {
        if (!need(1)) {
            return 0;
        }
        return static_cast<std::uint8_t>(data_[position_++]);
    }
    std::uint16_t u16()
    {
        const std::uint16_t low = u8();
        return static_cast<std::uint16_t>(low | (u8() << 8));
    }
    std::uint32_t u32()
    {
        const std::uint32_t low = u16();
        return low | (static_cast<std::uint32_t>(u16()) << 16);
    }
    std::uint64_t u64()
    {
        const std::uint64_t low = u32();
        return low | (static_cast<std::uint64_t>(u32()) << 32);
    }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    TextRef text()
    {
        TextRef ref;
        ref.offset = u32();
        ref.size = u32();
        return ref;
    }
    Md5 md5()
    {
        Md5 out;
        const std::string_view in = bytes(out.bytes.size());
        if (in.size() == out.bytes.size()) {
            std::memcpy(out.bytes.data(), in.data(), in.size());
        }
        return out;
    }
    std::string_view bytes(std::size_t size)
    {
        if (!need(size)) {
            return {};
        }
        const std::string_view out = data_.substr(position_, size);
        position_ += size;
        return out;
    }

private:
    bool need(std::size_t size)
    {
        if (failed_ || data_.size() - position_ < size) {
            failed_ = true;
            return false;
        }
        return true;
    }

    std::string_view data_;
    std::size_t position_ = 0;
    bool failed_ = false;
};

// Record sizes, which a reader checks the counts against before allocating anything.
constexpr std::size_t folderRecordSize = 8 + 8 + 4 + 4 + 4;
constexpr std::size_t fileRecordSize = 4 + 8 + 8 + 8 + 16 + 2 + 3 * 8 + (4 + 4 + 7 * 2 + 7);

void writeFolder(Writer& w, const CatalogFolder& folder)
{
    w.text(folder.path);
    w.i64(folder.modified);
    w.u32(folder.parent);
    w.u32(folder.firstFile);
    w.u32(folder.fileCount);
}

void writeFile(Writer& w, const CatalogFile& file)
{
    w.u32(file.folder);
    w.text(file.name);
    w.u64(file.size);
    w.i64(file.modified);
    w.bytes(file.md5.bytes.data(), file.md5.bytes.size());
    w.u8(static_cast<std::uint8_t>(file.status));
    w.u8(static_cast<std::uint8_t>(file.headerError));
    w.text(file.title);
    w.text(file.author);
    w.text(file.released);
    const TuneHeaderFields& h = file.header;
    w.u32(h.speed);
    w.u32(h.dataSize);
    w.u16(h.loadAddress);
    w.u16(h.initAddress);
    w.u16(h.playAddress);
    w.u16(h.songs);
    w.u16(h.startSong);
    w.u16(h.flags);
    w.u16(h.dataOffset);
    w.u8(static_cast<std::uint8_t>(h.format));
    w.u8(h.version);
    w.u8(h.loadAddressInData ? 1 : 0);
    w.u8(h.relocStartPage);
    w.u8(h.relocPages);
    w.u8(h.secondSidByte);
    w.u8(h.thirdSidByte);
}

bool validText(TextRef ref, std::size_t textSize)
{
    return ref.offset <= textSize && ref.size <= textSize - ref.offset;
}

std::optional<Catalog> fail(std::string& error, std::string why)
{
    error = std::move(why);
    return std::nullopt;
}

} // namespace

TextRef Catalog::addText(std::string_view value)
{
    if (text.size() + value.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("the catalog's text is over 4 GB");
    }
    TextRef ref;
    ref.offset = static_cast<std::uint32_t>(text.size());
    ref.size = static_cast<std::uint32_t>(value.size());
    text.append(value);
    return ref;
}

Catalog withoutFiles(const Catalog& catalog, std::span<const std::string> hvscPaths, std::size_t& removed)
{
    const std::unordered_set<std::string_view> gone(hvscPaths.begin(), hvscPaths.end());
    Catalog out;
    out.root = catalog.root;
    out.hvscVersion = catalog.hvscVersion;
    out.parserVersion = catalog.parserVersion;
    out.folders = catalog.folders;
    out.text = catalog.text; // what the removed ones used stays, unreferenced
    out.files.reserve(catalog.files.size());
    removed = 0;
    // Each folder's files are contiguous and in the folders' order, so firstFile is where
    // its kept ones start.
    for (CatalogFolder& folder : out.folders) {
        const std::uint32_t first = folder.firstFile;
        const std::uint32_t count = folder.fileCount;
        folder.firstFile = static_cast<std::uint32_t>(out.files.size());
        folder.fileCount = 0;
        for (std::uint32_t f = first; f < first + count; ++f) {
            const CatalogFile& file = catalog.files[f];
            if (!gone.empty() && gone.contains(catalog.hvscPath(file))) {
                ++removed;
                continue;
            }
            out.files.push_back(file);
            ++folder.fileCount;
        }
    }
    return out;
}

std::string Catalog::hvscPath(const CatalogFile& file) const
{
    const std::string_view folder = view(folders[file.folder].path);
    const std::string_view name = view(file.name);
    std::string path;
    path.reserve(folder.size() + name.size() + 2);
    path += '/';
    if (!folder.empty()) {
        path += folder;
        path += '/';
    }
    path += name;
    return path;
}

std::optional<TuneInfo> Catalog::tuneInfo(const CatalogFile& file) const
{
    if (file.status != CatalogFileStatus::Tune) {
        return std::nullopt;
    }
    TuneInfo info = tuneInfoFromFields(file.header);
    info.title = view(file.title);
    info.author = view(file.author);
    info.released = view(file.released);
    return info;
}

TuneInfo tuneInfoFromFields(const TuneHeaderFields& h)
{
    TuneInfo info;
    info.speed = h.speed;
    info.dataSize = h.dataSize;
    info.loadAddress = h.loadAddress;
    info.initAddress = h.initAddress;
    info.playAddress = h.playAddress;
    info.songs = h.songs;
    info.startSong = h.startSong;
    info.flags = h.flags;
    info.dataOffset = h.dataOffset;
    info.format = h.format;
    info.version = h.version;
    info.loadAddressInData = h.loadAddressInData;
    info.relocStartPage = h.relocStartPage;
    info.relocPages = h.relocPages;
    info.secondSidByte = h.secondSidByte;
    info.thirdSidByte = h.thirdSidByte;
    return info;
}

std::size_t Catalog::tuneCount() const
{
    std::size_t count = 0;
    for (const CatalogFile& file : files) {
        count += file.status == CatalogFileStatus::Tune ? 1 : 0;
    }
    return count;
}

std::size_t Catalog::memoryBytes() const
{
    return folders.capacity() * sizeof(CatalogFolder) + files.capacity() * sizeof(CatalogFile) +
           text.capacity() + root.capacity();
}

TuneHeaderFields headerFields(const TuneInfo& info)
{
    TuneHeaderFields h;
    h.speed = info.speed;
    h.dataSize = info.dataSize;
    h.loadAddress = info.loadAddress;
    h.initAddress = info.initAddress;
    h.playAddress = info.playAddress;
    h.songs = info.songs;
    h.startSong = info.startSong;
    h.flags = info.flags;
    h.dataOffset = info.dataOffset;
    h.format = info.format;
    h.version = info.version;
    h.loadAddressInData = info.loadAddressInData;
    h.relocStartPage = info.relocStartPage;
    h.relocPages = info.relocPages;
    h.secondSidByte = info.secondSidByte;
    h.thirdSidByte = info.thirdSidByte;
    return h;
}

std::string serializeCatalog(const Catalog& catalog)
{
    std::string payload;
    payload.reserve(64 + catalog.root.size() + catalog.folders.size() * folderRecordSize +
                    catalog.files.size() * fileRecordSize + catalog.text.size());
    Writer w(payload);
    w.u32(static_cast<std::uint32_t>(catalog.root.size()));
    w.bytes(catalog.root.data(), catalog.root.size());
    w.u32(catalog.hvscVersion);
    w.u32(catalog.parserVersion);
    w.u32(static_cast<std::uint32_t>(catalog.folders.size()));
    w.u32(static_cast<std::uint32_t>(catalog.files.size()));
    w.u32(static_cast<std::uint32_t>(catalog.text.size()));
    for (const CatalogFolder& folder : catalog.folders) {
        writeFolder(w, folder);
    }
    for (const CatalogFile& file : catalog.files) {
        writeFile(w, file);
    }
    w.bytes(catalog.text.data(), catalog.text.size());

    std::string out;
    out.reserve(headerSize + payload.size());
    Writer h(out);
    h.bytes(magic, sizeof(magic));
    h.u32(Catalog::cacheSchema);
    h.u32(0);
    h.u64(payload.size());
    const Md5 check = md5Of(std::span(reinterpret_cast<const std::uint8_t*>(payload.data()),
                                      payload.size()));
    h.bytes(check.bytes.data(), check.bytes.size());
    out += payload;
    return out;
}

std::optional<Catalog> deserializeCatalog(std::string_view data, std::string& error)
{
    if (data.size() < headerSize || std::memcmp(data.data(), magic, sizeof(magic)) != 0) {
        return fail(error, "not a flipSID index cache");
    }
    Reader header(data.substr(sizeof(magic), headerSize - sizeof(magic)));
    const std::uint32_t schema = header.u32();
    const std::uint32_t flags = header.u32();
    const std::uint64_t payloadSize = header.u64();
    const Md5 check = header.md5();
    if (schema != Catalog::cacheSchema) {
        return fail(error, "the cache has schema " + std::to_string(schema) + ", not " +
                               std::to_string(Catalog::cacheSchema));
    }
    if (flags != 0) {
        return fail(error, "the cache has flags this version doesn't know");
    }
    const std::string_view payload = data.substr(headerSize);
    if (payload.size() != payloadSize) {
        return fail(error, "the cache is truncated");
    }
    if (md5Of(std::span(reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size())) !=
        check) {
        return fail(error, "the cache is corrupt (its checksum doesn't match)");
    }

    Reader r(payload);
    Catalog catalog;
    const std::uint32_t rootSize = r.u32();
    catalog.root = std::string(r.bytes(rootSize));
    catalog.hvscVersion = r.u32();
    catalog.parserVersion = r.u32();
    const std::uint32_t folderCount = r.u32();
    const std::uint32_t fileCount = r.u32();
    const std::uint32_t textSize = r.u32();
    if (r.failed() || folderCount == 0 ||
        r.remaining() != static_cast<std::uint64_t>(folderCount) * folderRecordSize +
                             static_cast<std::uint64_t>(fileCount) * fileRecordSize + textSize) {
        return fail(error, "the cache's sizes don't add up");
    }

    catalog.folders.resize(folderCount);
    for (std::uint32_t i = 0; i < folderCount; ++i) {
        CatalogFolder& folder = catalog.folders[i];
        folder.path = r.text();
        folder.modified = r.i64();
        folder.parent = r.u32();
        folder.firstFile = r.u32();
        folder.fileCount = r.u32();
        if (!validText(folder.path, textSize) || (i > 0 && folder.parent >= i) ||
            (i == 0 && folder.parent != 0) || folder.firstFile > fileCount ||
            folder.fileCount > fileCount - folder.firstFile) {
            return fail(error, "the cache has a bad folder record");
        }
    }
    catalog.files.resize(fileCount);
    for (CatalogFile& file : catalog.files) {
        file.folder = r.u32();
        file.name = r.text();
        file.size = r.u64();
        file.modified = r.i64();
        file.md5 = r.md5();
        const std::uint8_t status = r.u8();
        const std::uint8_t headerError = r.u8();
        file.title = r.text();
        file.author = r.text();
        file.released = r.text();
        TuneHeaderFields& h = file.header;
        h.speed = r.u32();
        h.dataSize = r.u32();
        h.loadAddress = r.u16();
        h.initAddress = r.u16();
        h.playAddress = r.u16();
        h.songs = r.u16();
        h.startSong = r.u16();
        h.flags = r.u16();
        h.dataOffset = r.u16();
        const std::uint8_t format = r.u8();
        h.version = r.u8();
        h.loadAddressInData = r.u8() != 0;
        h.relocStartPage = r.u8();
        h.relocPages = r.u8();
        h.secondSidByte = r.u8();
        h.thirdSidByte = r.u8();
        if (file.folder >= folderCount || status > 2 ||
            headerError > static_cast<std::uint8_t>(TuneHeaderError::NoData) || format > 1 ||
            !validText(file.name, textSize) || !validText(file.title, textSize) ||
            !validText(file.author, textSize) || !validText(file.released, textSize) ||
            h.songs == 0 || h.songs > maxSongs || h.startSong == 0 || h.startSong > h.songs) {
            return fail(error, "the cache has a bad file record");
        }
        file.status = static_cast<CatalogFileStatus>(status);
        file.headerError = static_cast<TuneHeaderError>(headerError);
        h.format = static_cast<TuneFormat>(format);
    }
    catalog.text = std::string(r.bytes(textSize));
    if (r.failed()) {
        return fail(error, "the cache is truncated");
    }
    // Files must be where their folders say, as scans write them: each folder's after the
    // one before's.
    std::uint32_t nextFile = 0;
    for (std::uint32_t i = 0; i < folderCount; ++i) {
        const CatalogFolder& folder = catalog.folders[i];
        if (folder.firstFile != nextFile) {
            return fail(error, "the cache's folders and files don't match");
        }
        nextFile += folder.fileCount;
        for (std::uint32_t f = 0; f < folder.fileCount; ++f) {
            const CatalogFile& file = catalog.files[folder.firstFile + f];
            const std::string_view name = catalog.view(file.name);
            if (file.folder != i || name.empty() || name.find('/') != std::string_view::npos) {
                return fail(error, "the cache's folders and files don't match");
            }
        }
    }
    if (nextFile != fileCount) {
        return fail(error, "the cache's folders and files don't match");
    }
    // A tree, as a scan makes it: the root's path is empty, and every other folder's is its
    // parent's plus '/' and a name, each path once. A later scan looks folders up by path.
    std::unordered_set<std::string_view> paths;
    paths.reserve(folderCount);
    for (std::uint32_t i = 0; i < folderCount; ++i) {
        const CatalogFolder& folder = catalog.folders[i];
        const std::string_view path = catalog.view(folder.path);
        if (i == 0) {
            if (!path.empty()) {
                return fail(error, "the cache's root folder has a path");
            }
        } else {
            const std::string_view parent = catalog.view(catalog.folders[folder.parent].path);
            const std::size_t nameStart = parent.empty() ? 0 : parent.size() + 1;
            if (path.size() <= nameStart || path.substr(0, parent.size()) != parent ||
                (!parent.empty() && path[parent.size()] != '/') ||
                path.find('/', nameStart) != std::string_view::npos) {
                return fail(error, "the cache has a folder that isn't in its parent");
            }
        }
        if (!paths.insert(path).second) {
            return fail(error, "the cache has a folder twice");
        }
    }
    return catalog;
}

bool saveCatalog(const std::filesystem::path& file, const Catalog& catalog, std::string& error)
{
    return fileio::writeFileAtomically(file, serializeCatalog(catalog), error);
}

std::optional<Catalog> loadCatalog(const std::filesystem::path& file, std::string& error)
{
    std::string data;
    if (!fileio::readWholeFile(file, data, error, maxCacheBytes)) {
        return std::nullopt;
    }
    return deserializeCatalog(data, error);
}

} // namespace flipsid::library
