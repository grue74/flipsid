// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Windows: the per-user registration (HKCU\Software\Classes, no elevation):
//   Classes\flipSID.sid                      a ProgID: "SID tune", DefaultIcon, shell\open\command
//   Classes\.sid, .psid, .rsid               OpenWithProgids\flipSID.sid (and, when the user
//                                            asks for it, the ProgID as the default value
//                                            where the extension had none)
//   Classes\Applications\flipsid.exe         SupportedTypes, so "Open with" lists it
//   Software\flipSID\Capabilities            FileAssociations, and
//   Software\RegisteredApplications\flipSID  so Default apps knows the name
// Windows 10 and 11 keep the user's choice in UserChoice, hashed, which no app may set:
// an extension another app owns stays with it until the user picks flipSID in
// Settings > Default apps (openDefaultAppsForSid() takes them there).
//
// Not compiled on the development Mac: check it on Windows (#163).

#include <flipsid/platform/file_associations.h>

#include <iterator>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

namespace flipsid::platform {

namespace {

constexpr const wchar_t* progId = L"flipSID.sid";

bool setString(HKEY root, const wchar_t* key, const wchar_t* name, const std::wstring& value)
{
    HKEY handle = nullptr;
    if (RegCreateKeyExW(root, key, 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &handle,
                        nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS status =
        RegSetValueExW(handle, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(handle);
    return status == ERROR_SUCCESS;
}

bool hasDefault(HKEY root, const wchar_t* key)
{
    HKEY handle = nullptr;
    if (RegOpenKeyExW(root, key, 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS) {
        return false;
    }
    DWORD size = 0;
    const LSTATUS status = RegQueryValueExW(handle, nullptr, nullptr, nullptr, nullptr, &size);
    RegCloseKey(handle);
    return status == ERROR_SUCCESS && size > sizeof(wchar_t);
}

// Whether HKCU's key for an extension has flipSID's ProgID as its default value.
bool isOurs(const wchar_t* key)
{
    HKEY handle = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &handle) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[64] = {};
    DWORD size = sizeof(value) - sizeof(wchar_t); // room left for the terminator
    DWORD type = 0;
    const bool ours = RegQueryValueExW(handle, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(value), &size) ==
                          ERROR_SUCCESS &&
                      type == REG_SZ && std::wstring(value) == progId;
    RegCloseKey(handle);
    return ours;
}

// The registration. `claim`: the user asked flipSID to open SID files, so an extension
// with no program gets it as its default; `anyNew`: one did, or flipSID had it already.
bool writeRegistration(std::string& error, bool claim, bool& anyNew)
{
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        error = "couldn't get the executable's path";
        return false;
    }
    const std::wstring path(exe, length);
    const std::wstring command = L"\"" + path + L"\" \"%1\"";
    const std::wstring icon = path + L",0";
    bool ok = true;
    // The ProgID.
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid", nullptr, L"SID tune");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid\\DefaultIcon", nullptr, icon);
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid\\shell\\open\\command", nullptr, command);
    // The extensions: in "Open with" always; the default where none was set, when asked.
    anyNew = false;
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        const std::wstring key = std::wstring(L"Software\\Classes\\") + ext;
        ok &= setString(HKEY_CURRENT_USER, (key + L"\\OpenWithProgids").c_str(), progId, L"");
        if (!claim) {
            continue;
        }
        if (isOurs(key.c_str())) {
            anyNew = true; // claimed before: still flipSID's, not another program's
        } else if (!hasDefault(HKEY_CURRENT_USER, key.c_str()) && !hasDefault(HKEY_CLASSES_ROOT, ext)) {
            ok &= setString(HKEY_CURRENT_USER, key.c_str(), nullptr, progId);
            anyNew = true;
        }
    }
    // The application, for "Open with" and Default apps. FriendlyAppName names it there
    // (the exe's FileDescription does too, but the shell may have cached the file name
    // from before it had one, #608).
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\flipsid.exe\\shell\\open\\command",
                    nullptr, command);
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\flipsid.exe", L"FriendlyAppName",
                    L"flipSID");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid\\shell\\open", L"FriendlyAppName",
                    L"flipSID");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\flipsid.exe\\SupportedTypes", L".sid", L"");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\flipsid.exe\\SupportedTypes", L".psid", L"");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\flipsid.exe\\SupportedTypes", L".rsid", L"");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\flipSID\\Capabilities", L"ApplicationName", L"flipSID");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\flipSID\\Capabilities", L"ApplicationDescription",
                    L"A small, fast player for Commodore 64 SID music");
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        ok &= setString(HKEY_CURRENT_USER, L"Software\\flipSID\\Capabilities\\FileAssociations", ext, progId);
    }
    ok &= setString(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"flipSID",
                    L"Software\\flipSID\\Capabilities");
    if (!ok) {
        error = "couldn't write the registration under HKEY_CURRENT_USER";
        return false;
    }
    // The shell picks the change up.
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

} // namespace

bool registerSidFiles(std::string& error)
{
    bool anyNew = false;
    return writeRegistration(error, false, anyNew);
}

bool undoUnaskedSidDefault()
{
    bool any = false;
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        const std::wstring key = std::wstring(L"Software\\Classes\\") + ext;
        HKEY handle = nullptr;
        if (!isOurs(key.c_str()) ||
            RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &handle) != ERROR_SUCCESS) {
            continue;
        }
        any |= RegDeleteValueW(handle, nullptr) == ERROR_SUCCESS;
        RegCloseKey(handle);
    }
    if (any) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return any;
}

FileAssociation claimSidFiles()
{
    FileAssociation result;
    bool anyNew = false;
    if (!writeRegistration(result.error, true, anyNew)) {
        return result;
    }
    // Decided by the shell's answer, not by the keys just written: the user's choice of
    // another program (UserChoice) outranks them, and Windows 11 didn't honour a default
    // written only under Classes even for an extension nobody had (#607).
    result.claimed = sidFilesDefault().flipsid;
    result.userMustChoose = !result.claimed;
    (void)anyNew;
    return result;
}

SidFilesDefault sidFilesDefault()
{
    // The shell's own answer, the user's choice (UserChoice) included, which the registry
    // keys above don't show.
    SidFilesDefault result;
    int ours = 0;
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        wchar_t value[256] = {};
        DWORD size = static_cast<DWORD>(std::size(value));
        const HRESULT hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_PROGID, ext, nullptr, value, &size);
        const std::wstring got = SUCCEEDED(hr) ? std::wstring(value) : std::wstring(L"no program");
        if (got == progId) {
            ++ours;
            continue;
        }
        if (!result.holder.empty()) {
            result.holder += ", ";
        }
        char narrow[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, got.c_str(), -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
        for (const wchar_t* c = ext; *c != L'\0'; ++c) {
            result.holder += static_cast<char>(*c); // ASCII
        }
        result.holder += std::string(": ") + narrow;
    }
    result.flipsid = ours == 3;
    if (result.flipsid) {
        result.holder = "flipSID.sid";
    }
    return result;
}

bool openDefaultAppsForSid()
{
    // flipSID's own page in Default apps (the name under RegisteredApplications): it lists
    // .sid, .psid and .rsid with the program each has, one click from choosing flipSID.
    // The bare page left the user at the top of a long list with a search field (user
    // test, 2026-12-13). Windows 10 ignores the parameter and opens the bare page.
    const HINSTANCE r = ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=flipSID",
                                      nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

} // namespace flipsid::platform
