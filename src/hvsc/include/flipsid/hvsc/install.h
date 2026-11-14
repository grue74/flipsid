// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Putting an unpacked HVSC release in place of the collection that is there (DESIGN §8.1).
//
// The rule the user is told before it starts (user decision, 2026-10-11): what the release
// has at its top (HVSC's folders DEMOS, GAMES, MUSICIANS, DOCUMENTS, update, and its files
// there) replaces what the collection has under the same name, with everything inside;
// every other folder and file at the collection's top is the user's own and stays as it
// is. A file the user put inside one of HVSC's folders goes with that folder.
//
// Nothing is copied: entries are renamed, so the release must be on the same volume as the
// collection (the updater unpacks it beside it). The old entries are moved aside first and
// only deleted when every new one is in place; a failure on the way moves them back, so
// the collection is either the old one or the new one.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace flipsid::hvsc {

// What installRelease() would do, for the text shown before it: names at the collection's
// top, sorted, folders with a trailing '/'.
struct InstallPlan {
    std::vector<std::string> added;     // the release has them, the collection doesn't yet
    std::vector<std::string> replaced;  // both have them: the collection's goes
    std::vector<std::string> kept;      // only the collection has them: the user's own

    bool operator==(const InstallPlan&) const = default;
};

// `release` is the unpacked release's "C64Music" folder, `collection` the folder it goes
// into (which may not exist yet).
InstallPlan planInstall(const std::filesystem::path& release, const std::filesystem::path& collection);

struct InstallResult {
    bool ok = false;
    std::string message; // what failed; empty when ok
    InstallPlan plan;    // what was done
};

// Moves the release's entries into the collection as planInstall() says. Afterwards the
// release folder is empty and removed, and the old entries are deleted. On a failure the
// collection is as it was (unless undoing failed too, which the message says) and the
// release folder still has its entries.
InstallResult installRelease(const std::filesystem::path& release, const std::filesystem::path& collection);

// The collection's top entries that an update leaves alone, for the text shown before the
// download, when there is no unpacked release to plan with yet: everything at its top but
// what HVSC has there. Named like InstallPlan's (sorted, folders with a trailing '/');
// empty for a folder that isn't there.
//
// HVSC's own are taken to be the folders DEMOS, DOCUMENTS, GAMES, MUSICIANS and update,
// and the file readme.1st: those are certain (DESIGN §8.1). The disk images at the top of
// a #85 collection (10_Years_HVSC*.d64/.d71/.d81/.dfi, 20_Years_HVSC.d64 and
// HVSC_Intro_41-44.d64) are HVSC's as well: #85's archive has them (16 entries at its top,
// seen in a fresh install on 2026-10-12). The pattern they are matched by
// ("<n>_Years_HVSC..." and "HVSC_Intro_..." files) is a guess, meant to take the next
// anniversary's too, in any spelling. A wrong guess this way only leaves a kept file off
// the list; the other way the list would promise to keep what the update replaces.
//
// The certain names are asked of the file system, as installRelease() does: on a volume
// that ignores case (what macOS and Windows make by default) a folder spelled "Demos" is
// what "DEMOS" finds, so it is HVSC's and is replaced; on one that tells them apart it is
// the user's own. planInstall() decides the same way.
std::vector<std::string> ownTopEntries(const std::filesystem::path& collection);
// The other part: the top entries a release replaces. For a folder that isn't an HVSC
// these are things of the user's that only share a name with HVSC's, which a download
// into it would delete (update.h's updateObstacle() refuses it).
std::vector<std::string> hvscTopEntries(const std::filesystem::path& collection);

// The release number a collection says it is ("DOCUMENTS/hv_sids.txt"); nullopt for a
// folder that isn't an HVSC or has no such file.
std::optional<int> installedRelease(const std::filesystem::path& collection);

// The oldest release flipSID takes (DESIGN §8.1): #68 brought Songlengths.md5, keyed by
// the MD5 of the whole file, which is the identity tunes have here (§4.1); #67 and before
// had only Songlengths.txt with another hash, so their song lengths can't be read. An
// older collection is refused as the HVSC folder and offered the update, which replaces
// HVSC's folders and leaves the user's own. (That #68 is the first with the file is from
// memory of HVSC's release notes, not verified against them.)
inline constexpr int minSupportedRelease = 68;
// The release flipSID was built and tested against; an older one in use gets a warning
// that says so, since nothing has tried the releases between.
inline constexpr int testedRelease = 85;

// Free disk space an update needs before it starts: the archive, and the release unpacked
// beside the old collection (4.4 times the archive for #85; 6 times is asked for, plus
// 32 MiB: 542.5 MB for #85, which the window shows as "543 MB"). The old collection's
// space comes back only at the end.
std::uint64_t requiredFreeBytes(std::uint64_t archiveBytes);

// Free space on the volume `path` is or will be on (its nearest folder that exists);
// nullopt when the system doesn't say.
std::optional<std::uint64_t> freeBytesAt(const std::filesystem::path& path);

} // namespace flipsid::hvsc
