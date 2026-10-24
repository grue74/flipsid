// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// core/playlist: colour markers in the library (#369), markers.json.

#include "fixtures/temp_dir.h"

#include <flipsid/playlist/tune_markers.h>

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

namespace flipsid {
namespace {

library::Md5 md5Of(char digit)
{
    return *library::Md5::fromHex(std::string(32, digit));
}

TEST_CASE("tune markers: set, find, clear, and the file's round trip")
{
    TuneMarkers markers;
    CHECK(markers.set(md5Of('a'), 0, "yellow", "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    CHECK_FALSE(markers.set(md5Of('a'), 0, "yellow", ""));
    CHECK(markers.set(md5Of('a'), 3, "green", "/MUSICIANS/H/Hubbard_Rob/Commando.sid"));
    CHECK(markers.find(md5Of('a')) == "yellow");
    CHECK(markers.find(md5Of('a'), 3) == "green");
    CHECK(markers.find(md5Of('b')).empty());

    const std::string text = serializeTuneMarkers(markers);
    CHECK(text.find("\"marker\": \"green\"") != std::string::npos);
    TuneMarkers read;
    std::vector<std::string> notes;
    REQUIRE(parseTuneMarkers(text, read, notes));
    CHECK(notes.empty());
    CHECK(read == markers);

    CHECK(markers.set(md5Of('a'), 0, "", ""));
    CHECK(markers.find(md5Of('a')).empty());
    CHECK_FALSE(markers.set(md5Of('b'), 0, "", ""));

    // Unknown members stay with their marker.
    TuneMarkers newer;
    REQUIRE(parseTuneMarkers(R"({"schema": 1, "markers": [{"md5": "cccccccccccccccccccccccccccccccc",
        "marker": "teal", "note": "x"}]})", newer, notes));
    CHECK(serializeTuneMarkers(newer).find("\"note\": \"x\"") != std::string::npos);
}

TEST_CASE("tune markers: after a full index, a lost tune's marker follows its path or goes (#369)")
{
    TuneMarkers markers;
    markers.set(md5Of('a'), 0, "yellow", "/A.sid"); // still there
    markers.set(md5Of('b'), 0, "green", "/B.sid");  // B.sid has a new MD5 now
    markers.set(md5Of('c'), 0, "red", "/C.sid");    // gone
    markers.set(md5Of('d'), 2, "blue", "");         // gone, no path
    const auto result = markers.reconcile(
        [](const library::Md5& md5) { return md5 == md5Of('a') || md5 == md5Of('e'); },
        [](const std::string& path) -> std::optional<library::Md5> {
            if (path == "/B.sid") {
                return md5Of('e');
            }
            return std::nullopt;
        });
    CHECK(result.moved == 1);
    CHECK(result.removed == 2);
    CHECK(markers.find(md5Of('a')) == "yellow");
    CHECK(markers.find(md5Of('e')) == "green");
    CHECK(markers.find(md5Of('b')).empty());
    CHECK(markers.markers().size() == 2);
}

TEST_CASE("tune markers: the store")
{
    test::TempDir dir;
    TuneMarkersStore store(dir / "markers.json");
    std::vector<std::string> notes;
    TuneMarkersStore::Status status{};
    CHECK(store.load(notes, &status).empty());
    CHECK(status == TuneMarkersStore::Status::Missing);
    TuneMarkers markers;
    markers.set(md5Of('a'), 0, "purple", "/A.sid");
    std::string error;
    REQUIRE(store.save(markers, error));
    TuneMarkersStore again(dir / "markers.json");
    CHECK(again.load(notes) == markers);
}

} // namespace
} // namespace flipsid
