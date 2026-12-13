// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// macOS: Launch Services. registerSidFiles() registers the bundle (a build run from its
// folder isn't until something launches it through Launch Services), which puts flipSID
// in Finder's "Open with" for the types Info.plist declares. claimSidFiles() then makes it
// the default handler of org.sidmusic.sidtune, the type imported for .sid; setting a file
// type's handler doesn't prompt the user (the browser and mail defaults do).

#include <flipsid/platform/file_associations.h>

#include <string>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>

namespace flipsid::platform {

bool registerSidFiles(std::string& error)
{
    CFBundleRef bundle = CFBundleGetMainBundle();
    if (bundle == nullptr || CFBundleGetIdentifier(bundle) == nullptr) {
        error = "not running from an app bundle";
        return false;
    }
    OSStatus status = noErr;
    if (CFURLRef url = CFBundleCopyBundleURL(bundle); url != nullptr) {
        status = LSRegisterURL(url, true);
        CFRelease(url);
    }
    if (status != noErr) {
        error = "LSRegisterURL failed with " + std::to_string(status);
        return false;
    }
    return true;
}

FileAssociation claimSidFiles()
{
    FileAssociation result;
    if (!registerSidFiles(result.error)) {
        return result;
    }
    CFStringRef bundleId = CFBundleGetIdentifier(CFBundleGetMainBundle());
    const OSStatus status =
        LSSetDefaultRoleHandlerForContentType(CFSTR("org.sidmusic.sidtune"), kLSRolesAll, bundleId);
    if (status != noErr) {
        result.error = "LSSetDefaultRoleHandlerForContentType failed with " + std::to_string(status);
        return result;
    }
    result.claimed = true;
    return result;
}

SidFilesDefault sidFilesDefault()
{
    SidFilesDefault result;
    CFStringRef bundleId = CFBundleGetIdentifier(CFBundleGetMainBundle());
    if (bundleId == nullptr) {
        result.holder = "not known (not running from an app bundle)";
        return result;
    }
    CFStringRef handler = LSCopyDefaultRoleHandlerForContentType(CFSTR("org.sidmusic.sidtune"), kLSRolesAll);
    if (handler == nullptr) {
        result.holder = "no program";
        return result;
    }
    // Bundle ids compare without case, as Launch Services keeps them.
    result.flipsid = CFStringCompare(handler, bundleId, kCFCompareCaseInsensitive) == kCFCompareEqualTo;
    char text[256] = {};
    result.holder = CFStringGetCString(handler, text, sizeof(text), kCFStringEncodingUTF8) ? text : "a program";
    CFRelease(handler);
    return result;
}

bool sidFilesRegistered()
{
    return true; // see the header: nothing of ours to check here
}

bool undoUnaskedSidDefault()
{
    return false; // registerSidFiles() never set one here
}

bool openDefaultAppsForSid()
{
    return false;
}

} // namespace flipsid::platform
