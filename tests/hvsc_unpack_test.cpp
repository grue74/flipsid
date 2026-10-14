// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// hvsc/unpack.h on fixtures/data/unpack_sample.7z: 870 bytes, hand-made (no HVSC file in
// it), packed the way HVSC packs its releases: one solid block of PPMd for the documents
// and one of LZMA with BCJ2 for the tunes, BCJ2's side streams stored raw. That layout is
// what the LZMA SDK's small reader doesn't know (DESIGN §8.1). Made with
//   7z a -ms=on -m0=PPMd:o11:mem=1m sample.7z C64Music/DOCUMENTS C64Music/readme.1st C64Music/EMPTY
//   7z a -ms=on -m0=BCJ2 -m1=LZMA:d=64k -mb0s0:1 sample.7z C64Music/MUSICIANS

#include <flipsid/hvsc/unpack.h>

#include "fixtures/skip.h"
#include "fixtures/temp_dir.h"

#include <flipsid/common/file_io.h>

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

using namespace flipsid;
using namespace flipsid::hvsc;
namespace fs = std::filesystem;

namespace {

fs::path samplePath()
{
    return fs::path(FLIPSID_SOURCE_DIR) / "tests" / "fixtures" / "data" / "unpack_sample.7z";
}

std::string read(const fs::path& path)
{
    std::string data;
    std::string error;
    REQUIRE_MESSAGE(fileio::readWholeFile(path, data, error), error);
    return data;
}

std::string name(const fs::path& path)
{
    return path.generic_string();
}

} // namespace

TEST_CASE("unpackArchive: a 7z packed like an HVSC release")
{
    test::TempDir dir("flipsid-unpack");
    const fs::path into = dir / "out";
    UnpackProgress last;
    int calls = 0;
    const UnpackResult result = unpackArchive(samplePath(), into, [&](const UnpackProgress& p) {
        CHECK(p.files == static_cast<std::uint64_t>(++calls));
        CHECK(p.bytes >= last.bytes);
        CHECK(p.archiveSize == 870);
        last = p;
        return true;
    });
    REQUIRE_MESSAGE(result.ok(), result.message);
    CHECK(result.files == 5);
    CHECK(result.bytes == 45 + 800 + 10 + 772 + 1504);
    CHECK(result.skipped == 0);
    CHECK(calls == 5);
    CHECK(last.bytes == result.bytes);
    CHECK(last.archiveRead > 0);
    CHECK(last.archiveRead <= 870);

    const fs::path root = into / "C64Music";
    CHECK(read(root / "DOCUMENTS" / "hv_sids.txt") == "# hand-made test fixture, not HVSC\nRelease 1\n");
    CHECK(read(root / "DOCUMENTS" / "Notes.txt").size() == 800);
    CHECK(read(root / "readme.1st") == "root file\n");
    // An empty folder is made too.
    CHECK(fs::is_directory(root / "EMPTY"));
    const std::string one = read(root / "MUSICIANS" / "T" / "Tester" / "One.sid");
    REQUIRE(one.size() == 772);
    CHECK(one.substr(0, 4) == "PSID");
    CHECK(static_cast<unsigned char>(one[4 + 255]) == 255);
    CHECK(static_cast<unsigned char>(one[4 + 256]) == 0);
    const std::string two = read(root / "MUSICIANS" / "T" / "Tester" / "Two.sid");
    REQUIRE(two.size() == 1504);
    CHECK(static_cast<unsigned char>(two[4 + 100]) == 700 % 256);

    // Again over the same folder: the files are replaced.
    std::ofstream(root / "readme.1st") << "changed";
    REQUIRE(unpackArchive(samplePath(), into).ok());
    CHECK(read(root / "readme.1st") == "root file\n");
}

TEST_CASE("unpackArchive: stops when the progress function says so")
{
    test::TempDir dir("flipsid-unpack");
    const UnpackResult result =
        unpackArchive(samplePath(), dir / "out", [](const UnpackProgress& p) { return p.files < 2; });
    CHECK(result.error == UnpackError::Cancelled);
    CHECK(result.files == 2);
}

TEST_CASE("unpackArchive: a missing, a foreign and a damaged archive")
{
    test::TempDir dir("flipsid-unpack");
    const UnpackResult missing = unpackArchive(dir / "none.7z", dir / "a");
    CHECK(missing.error == UnpackError::Open);
    CHECK_FALSE(missing.message.empty());

    std::ofstream(dir / "text.7z") << "this is not an archive, just some text that is long enough";
    CHECK(unpackArchive(dir / "text.7z", dir / "b").error == UnpackError::Open);

    // A byte of the packed tunes flipped: LZMA decodes to something else, and the file's
    // CRC says so.
    std::string bytes = read(samplePath());
    REQUIRE(bytes.size() == 870);
    bytes[40] = static_cast<char>(bytes[40] ^ 0x55);
    std::ofstream(dir / "bad.7z", std::ios::binary) << bytes;
    const UnpackResult damaged = unpackArchive(dir / "bad.7z", dir / "c");
    CHECK(damaged.error == UnpackError::Format);
    CHECK_FALSE(damaged.message.empty());

    // Cut short: the headers are at the end of a 7z.
    std::ofstream(dir / "short.7z", std::ios::binary) << read(samplePath()).substr(0, 400);
    CHECK_FALSE(unpackArchive(dir / "short.7z", dir / "d").ok());
}

TEST_CASE("safeEntryPath: only names that stay inside the folder")
{
    CHECK(name(*safeEntryPath("C64Music/MUSICIANS/H/Hubbard_Rob/Commando.sid")) ==
          "C64Music/MUSICIANS/H/Hubbard_Rob/Commando.sid");
    CHECK(name(*safeEntryPath("C64Music\\DOCUMENTS\\STIL.txt")) == "C64Music/DOCUMENTS/STIL.txt");
    CHECK(name(*safeEntryPath("./a//b/./c/")) == "a/b/c");
    CHECK(name(*safeEntryPath("a/..b/c..")) == "a/..b/c..");

    CHECK_FALSE(safeEntryPath(""));
    CHECK_FALSE(safeEntryPath("/etc/passwd"));
    CHECK_FALSE(safeEntryPath("\\Windows\\x"));
    CHECK_FALSE(safeEntryPath("C:\\Windows\\x"));
    CHECK_FALSE(safeEntryPath("C:x"));
    CHECK_FALSE(safeEntryPath("../x"));
    CHECK_FALSE(safeEntryPath("a/../../x"));
    CHECK_FALSE(safeEntryPath("a\\..\\x"));
    CHECK_FALSE(safeEntryPath("a/b:stream"));
    CHECK_FALSE(safeEntryPath(std::string_view("a/b\0c", 5)));
    CHECK_FALSE(safeEntryPath("a/\nb"));
    CHECK_FALSE(safeEntryPath("./"));
    CHECK_FALSE(safeEntryPath("."));
}

// A real release, when FLIPSID_HVSC_ARCHIVE names one (HVSC_85-all-of-them.7z: 85 MB, about
// 430 MB of memory and 376 MB of disk for a moment). It is never in the repo.
TEST_SUITE("hvsc")
{
    TEST_CASE("unpackArchive: a real HVSC release")
    {
        const char* archive = std::getenv("FLIPSID_HVSC_ARCHIVE");
        if (!archive || !*archive) {
            MESSAGE("FLIPSID_HVSC_ARCHIVE isn't set, skipping");
            test::markSkipped();
            return;
        }
        test::TempDir dir("flipsid-unpack-hvsc");
        std::uint64_t furthest = 0;
        bool forward = true;
        const UnpackResult result =
            unpackArchive(fileio::pathFromUtf8(archive), dir / "out", [&](const UnpackProgress& p) {
                forward = forward && p.archiveRead >= furthest && p.archiveRead <= p.archiveSize;
                furthest = p.archiveRead;
                return true;
            });
        REQUIRE_MESSAGE(result.ok(), result.message);
        MESSAGE(result.files << " files, " << result.bytes << " bytes, the reader got to " << furthest);
        CHECK(result.files > 50'000);
        CHECK(forward);
        const fs::path root = dir / "out" / "C64Music";
        CHECK(fs::is_regular_file(root / "DOCUMENTS" / "Songlengths.md5"));
        CHECK(fs::is_regular_file(root / "DOCUMENTS" / "STIL.txt"));
        CHECK(read(root / "MUSICIANS" / "H" / "Hubbard_Rob" / "Commando.sid").substr(0, 4) == "PSID");
    }
}
