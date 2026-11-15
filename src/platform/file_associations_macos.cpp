// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// macOS: Launch Services. The bundle is registered first (a build run from its folder
// isn't until something launches it through Launch Services), then made the default
// handler of org.sidmusic.sidtune, the type Info.plist imports for .sid. Setting a file
// type's handler doesn't prompt the user (the browser and mail defaults do).

#include <flipsid/platform/file_associations.h>

#include <string>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>

namespace flipsid::platform {

FileAssociation claimSidFiles()
{
    FileAssociation result;
    CFBundleRef bundle = CFBundleGetMainBundle();
    CFStringRef bundleId = bundle != nullptr ? CFBundleGetIdentifier(bundle) : nullptr;
    if (bundleId == nullptr) {
        result.error = "not running from an app bundle";
        return result;
    }
    if (CFURLRef url = CFBundleCopyBundleURL(bundle); url != nullptr) {
        LSRegisterURL(url, true);
        CFRelease(url);
    }
    const OSStatus status =
        LSSetDefaultRoleHandlerForContentType(CFSTR("org.sidmusic.sidtune"), kLSRolesAll, bundleId);
    if (status != noErr) {
        result.error = "LSSetDefaultRoleHandlerForContentType failed with " + std::to_string(status);
        return result;
    }
    result.claimed = true;
    return result;
}

bool openDefaultAppsForSid()
{
    return false;
}

} // namespace flipsid::platform
