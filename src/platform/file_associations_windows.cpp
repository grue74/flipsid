// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// Windows: the per-user registration (HKCU\Software\Classes, no elevation):
//   Classes\flipSID.sid                      a ProgID: "SID tune", DefaultIcon, shell\open\command
//   Classes\.sid, .psid, .rsid               OpenWithProgids\flipSID.sid (never the default
//                                            value: Windows 11 ignored it, and versions up to
//                                            2026-12-13 left it behind, #607)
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

// A string value under HKCU, or nothing when it isn't there.
bool readString(const wchar_t* key, const wchar_t* name, std::wstring& value)
{
    wchar_t buffer[1024] = {};
    DWORD size = sizeof(buffer) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) {
        return false;
    }
    value = buffer;
    return true;
}

// The open command that names this executable.
bool openCommand(std::wstring& command)
{
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    command = L"\"" + std::wstring(exe, length) + L"\" \"%1\"";
    return true;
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

// The registration: flipSID in "Open with" and Default apps, never anyone's default. The
// default is the user's to pick (UserChoice); a claim used to write the extension's
// default value too, which Windows 11 didn't honour (the shell answered OpenWith.exe
// for an extension with only that) and which the next unasked start then took back as
// an old flipSID's, with a log line that misled (#607, 2026-12-13).
bool writeRegistration(std::string& error)
{
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring command;
    if (length == 0 || length >= MAX_PATH || !openCommand(command)) {
        error = "couldn't get the executable's path";
        return false;
    }
    const std::wstring icon = std::wstring(exe, length) + L",0";
    bool ok = true;
    // The ProgID.
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid", nullptr, L"SID tune");
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid\\DefaultIcon", nullptr, icon);
    ok &= setString(HKEY_CURRENT_USER, L"Software\\Classes\\flipSID.sid\\shell\\open\\command", nullptr, command);
    // The extensions, in "Open with".
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        const std::wstring key = std::wstring(L"Software\\Classes\\") + ext;
        ok &= setString(HKEY_CURRENT_USER, (key + L"\\OpenWithProgids").c_str(), progId, L"");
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
    return writeRegistration(error);
}

bool sidFilesRegistered()
{
    std::wstring command;
    std::wstring value;
    if (!openCommand(command) ||
        !readString(L"Software\\Classes\\flipSID.sid\\shell\\open\\command", nullptr, value) ||
        value != command ||
        !readString(L"Software\\Classes\\Applications\\flipsid.exe\\shell\\open\\command", nullptr, value) ||
        value != command || !readString(L"Software\\RegisteredApplications", L"flipSID", value)) {
        return false;
    }
    for (const wchar_t* ext : {L".sid", L".psid", L".rsid"}) {
        const std::wstring key = std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids";
        if (!readString(key.c_str(), progId, value)) {
            return false;
        }
    }
    return true;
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
    // Registered (a copy moved since its first start is found again), then the shell's
    // answer, the user's choice included, decides (#607).
    FileAssociation result;
    if (!writeRegistration(result.error)) {
        return result;
    }
    result.claimed = sidFilesDefault().flipsid;
    result.userMustChoose = !result.claimed;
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
