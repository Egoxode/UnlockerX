#include "ShellIntegration.h"

#include "strings.h"
#include "util.h"

#include <windows.h>
#include <shlobj.h> // SHChangeNotify, SHCNE_ASSOCCHANGED
#include <string>

namespace {

const wchar_t* kVerb = L"UnlockerX";
const wchar_t* kLabel = L"UnlockerX";

// The two class keys under `classes` that cover files and folders.
std::wstring FilesKey(const std::wstring& classes) {
    return classes + L"\\*\\shell\\" + kVerb;
}
std::wstring FoldersKey(const std::wstring& classes) {
    return classes + L"\\Directory\\shell\\" + kVerb;
}

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, buf, _countof(buf));
    return buf;
}

bool WriteKey(HKEY root, const std::wstring& base, const std::wstring& exe,
              std::wstring* err) {
    HKEY key = nullptr;
    LONG r = RegCreateKeyExW(root, base.c_str(), 0, nullptr,
                             REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &key,
                             nullptr);
    if (r != ERROR_SUCCESS) {
        if (err) *err = T(Str::RegKeyNotCreated, { util::FormatError(r) });
        return false;
    }
    auto set = [](HKEY k, const wchar_t* name, const std::wstring& value) {
        return RegSetValueExW(k, name, 0, REG_SZ, (const BYTE*)value.c_str(),
                              (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    };
    r = set(key, nullptr, kLabel);
    if (r == ERROR_SUCCESS)
        r = set(key, L"Icon", exe + L",0");
    HKEY cmd = nullptr;
    if (r == ERROR_SUCCESS)
        r = RegCreateKeyExW(key, L"command", 0, nullptr, REG_OPTION_NON_VOLATILE,
                            KEY_WRITE, nullptr, &cmd, nullptr);
    if (r == ERROR_SUCCESS) {
        r = set(cmd, nullptr, L"\"" + exe + L"\" \"%1\"");
        RegCloseKey(cmd);
    }
    RegCloseKey(key);
    if (r != ERROR_SUCCESS) {
        if (err) *err = T(Str::RegWriteFailed, { util::FormatError(r) });
        return false;
    }
    return true;
}

// Remove `base` and its "command" subkey; a key that is not there is fine.
bool DeleteTreeKey(HKEY root, const std::wstring& base, std::wstring* err) {
    for (const std::wstring& k : { base + L"\\command", base }) {
        LONG r = RegDeleteKeyExW(root, k.c_str(), 0, 0);
        if (r != ERROR_SUCCESS && r != ERROR_FILE_NOT_FOUND) {
            if (err) *err = T(Str::RegKeyNotDeleted, { util::FormatError(r) });
            return false;
        }
    }
    return true;
}

void NotifyShell() {
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

} // namespace

// Earlier versions wrote the entry for the current user only.
static void RemoveUserEntry(const std::wstring& classes) {
    for (const std::wstring& base : { FilesKey(classes), FoldersKey(classes) })
        DeleteTreeKey(HKEY_CURRENT_USER, base, nullptr);
}

bool RegisterShell(std::wstring* err, HKEY root, const std::wstring& classes) {
    std::wstring exe = ExePath();
    for (const std::wstring& base : { FilesKey(classes), FoldersKey(classes) }) {
        if (!WriteKey(root, base, exe, err))
            return false;
    }
    if (root == HKEY_LOCAL_MACHINE)
        RemoveUserEntry(classes); // or it shows twice where HKCU is read
    NotifyShell();
    return true;
}

bool UnregisterShell(std::wstring* err, HKEY root, const std::wstring& classes) {
    bool ok = true;
    for (const std::wstring& base : { FilesKey(classes), FoldersKey(classes) })
        ok = DeleteTreeKey(root, base, err) && ok;
    if (root == HKEY_LOCAL_MACHINE)
        RemoveUserEntry(classes);
    NotifyShell();
    return ok;
}

bool IsShellRegistered(HKEY root, const std::wstring& classes) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, FilesKey(classes).c_str(), 0, KEY_READ,
                      &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return true;
    }
    return false;
}
