#include "util.h"

#include "strings.h"

#include <algorithm>
#include <vector>

namespace util {

bool EnablePrivilege(const wchar_t* privilegeName, bool enable) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        return false;
    }
    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, privilegeName, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = enable ? SE_PRIVILEGE_ENABLED : 0;
        if (AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr,
                                  nullptr)) {
            ok = (GetLastError() == ERROR_SUCCESS);
        }
    }
    CloseHandle(token);
    return ok;
}

bool IEquals(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() &&
           CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(),
                                (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool IStartsWith(const std::wstring& s, const std::wstring& prefix) {
    if (s.size() < prefix.size())
        return false;
    return CompareStringOrdinal(s.c_str(), (int)prefix.size(), prefix.c_str(),
                                (int)prefix.size(), TRUE) == CSTR_EQUAL;
}

// Network paths. Handles name network files "\Device\Mup\server\share\...",
// also when they were opened through a mapped drive (whose own device name,
// "\Device\LanmanRedirector\;Z:<logon id>\server\share", never matches).
// Leading components starting with ';' are redirector bookkeeping, as in
// "\Device\Mup\;LanmanRedirector\;Z:0000000000012345\server\share\file".
static bool NetworkNtPathToUnc(const std::wstring& ntPath, std::wstring& unc) {
    for (const wchar_t* prefix :
         { L"\\Device\\Mup\\", L"\\Device\\LanmanRedirector\\" }) {
        if (!IStartsWith(ntPath, prefix))
            continue;
        size_t pos = wcslen(prefix);
        while (pos < ntPath.size() && ntPath[pos] == L';') {
            pos = ntPath.find(L'\\', pos);
            if (pos == std::wstring::npos)
                return false;
            ++pos;
        }
        if (pos >= ntPath.size())
            return false;
        unc = L"\\\\" + ntPath.substr(pos);
        return true;
    }
    return false;
}

bool NtPathToDosPath(const std::wstring& ntPath, std::wstring& dosPath) {
    // Build a map of drive letters to their device names and match a prefix.
    wchar_t drives[512];
    DWORD len = GetLogicalDriveStringsW(_countof(drives), drives);
    if (len == 0 || len > _countof(drives))
        return NetworkNtPathToUnc(ntPath, dosPath);

    for (wchar_t* p = drives; *p; p += wcslen(p) + 1) {
        wchar_t drive[3] = { p[0], L':', 0 };
        wchar_t device[MAX_PATH];
        if (QueryDosDeviceW(drive, device, _countof(device)) == 0)
            continue;
        std::wstring dev = device;
        if (IStartsWith(ntPath, dev) &&
            (ntPath.size() == dev.size() || ntPath[dev.size()] == L'\\')) {
            dosPath = std::wstring(drive) + ntPath.substr(dev.size());
            return true;
        }
    }
    return NetworkNtPathToUnc(ntPath, dosPath);
}

// A network path as "\\server\share\...": UNC (also "\\?\UNC\"), or a drive
// letter mapped to a share ("Z:\...", "\\?\Z:\..."). False for a local path.
static bool NetworkUnc(const std::wstring& pathIn, std::wstring& unc) {
    if (IStartsWith(pathIn, L"\\\\?\\UNC\\")) {
        unc = L"\\\\" + pathIn.substr(8);
        return true;
    }
    const std::wstring path = IStartsWith(pathIn, L"\\\\?\\") ? pathIn.substr(4) : pathIn;
    if (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\' && path[2] != L'?' &&
        path[2] != L'.') {
        unc = path;
        return true;
    }
    if (path.size() >= 2 && path[1] == L':') {
        wchar_t drive[3] = { path[0], L':', 0 };
        wchar_t device[MAX_PATH];
        std::wstring share;
        if (QueryDosDeviceW(drive, device, _countof(device)) == 0 ||
            !NetworkNtPathToUnc(device, share))
            return false;
        unc = share + path.substr(2);
        return true;
    }
    return false;
}

bool NetworkNtPath(const std::wstring& path, std::wstring& ntPath) {
    std::wstring unc;
    // An 8.3 short name has to be asked of the server; leave it to FinalNtPath.
    if (!NetworkUnc(path, unc) || unc.find(L'~') != std::wstring::npos)
        return false;
    ntPath = L"\\Device\\Mup" + unc.substr(1);
    return true;
}

std::wstring NetworkPath(const std::wstring& path) {
    std::wstring unc;
    return NetworkUnc(path, unc) ? unc : L"";
}

std::wstring NetworkShare(const std::wstring& path) {
    std::wstring unc;
    if (!NetworkUnc(path, unc))
        return L"";
    const size_t server = unc.find(L'\\', 2);
    const size_t share = server == std::wstring::npos ? server : unc.find(L'\\', server + 1);
    return share == std::wstring::npos ? unc : unc.substr(0, share);
}

bool EntryAttributes(const std::wstring& path, DWORD& attrs, DWORD& tag) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(LongPath(path).c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        FindClose(h);
        attrs = fd.dwFileAttributes;
        tag = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ? fd.dwReserved0 : 0;
        return true;
    }
    // A share or volume root has no directory entry of its own.
    attrs = GetFileAttributesW(LongPath(path).c_str());
    tag = 0;
    return attrs != INVALID_FILE_ATTRIBUTES;
}

std::wstring DosPathToNtPath(const std::wstring& dosPath) {
    if (dosPath.size() < 2 || dosPath[1] != L':')
        return L"";
    wchar_t drive[3] = { dosPath[0], L':', 0 };
    wchar_t device[MAX_PATH];
    if (QueryDosDeviceW(drive, device, _countof(device)) == 0)
        return L"";
    return std::wstring(device) + dosPath.substr(2);
}

std::wstring FinalNtPath(const std::wstring& path, bool ofLink) {
    // FILE_READ_ATTRIBUTES is not subject to share-mode checks, so this opens
    // even a file someone holds exclusively. BACKUP_SEMANTICS allows folders.
    HANDLE h = CreateFileW(LongPath(path).c_str(), FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS |
                               (ofLink ? FILE_FLAG_OPEN_REPARSE_POINT : 0),
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return L"";
    const DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_NT;
    std::wstring out;
    DWORD need = GetFinalPathNameByHandleW(h, nullptr, 0, flags);
    if (need) {
        std::vector<wchar_t> buf(need);
        DWORD got = GetFinalPathNameByHandleW(h, buf.data(), need, flags);
        if (got && got < need)
            out.assign(buf.data(), got);
    }
    CloseHandle(h);
    return out;
}

bool IsLink(const std::wstring& path) {
    // The directory entry carries the reparse tag (dwReserved0).
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(LongPath(path).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    FindClose(h);
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           IsReparseTagNameSurrogate(fd.dwReserved0);
}

ULONGLONG ProcessStartTime(HANDLE process) {
    FILETIME created, exited, kernel, user;
    if (!process || !GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    return (ULONGLONG(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

static bool IsSeparator(wchar_t c) { return c == L'\\' || c == L'/'; }

// What GetFullPathNameW makes of `path`, or `path` itself if it fails.
static std::wstring WindowsFullPath(const std::wstring& path) {
    DWORD need = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (need == 0)
        return path;
    std::vector<wchar_t> buf(need);
    DWORD got = GetFullPathNameW(path.c_str(), need, buf.data(), nullptr);
    if (got == 0 || got >= need)
        return path;
    return std::wstring(buf.data(), got);
}

// Length of the root of `path` that ".." never goes above: "\\server\share\"
// (the separator after the share included), "C:\" or "C:", "\", or 0 for a
// relative path.
static size_t RootLength(const std::wstring& path) {
    const size_t n = path.size();
    if (n >= 2 && IsSeparator(path[0]) && IsSeparator(path[1])) {
        size_t i = 2;
        for (int part = 0; part < 2; ++part) { // server, then share
            while (i < n && !IsSeparator(path[i]))
                ++i;
            if (i < n)
                ++i;
        }
        return i;
    }
    if (n >= 2 && path[1] == L':')
        return n >= 3 && IsSeparator(path[2]) ? 3 : 2;
    return n >= 1 && IsSeparator(path[0]) ? 1 : 0;
}

// A name Windows would cut: it ends in a dot or a space ("x.", "x "), and is
// not "." or "..".
static bool EndsInDotOrSpace(const std::wstring& name) {
    return !name.empty() && name != L"." && name != L".." &&
           (name.back() == L'.' || name.back() == L' ');
}

std::wstring GetFullPath(const std::wstring& path) {
    // The long form is already as Windows will take it.
    if (IStartsWith(path, L"\\\\?\\"))
        return path;
    // GetFullPathNameW drops a trailing dot or space of every name, so "x."
    // or "x " (made through "\\?\", and the kind Explorer cannot delete)
    // would become its neighbour "x". Windows resolves the part before the
    // first such name; the rest is joined here as it is, with "." and ".."
    // still stepping.
    const size_t root = RootLength(path);
    size_t cut = std::wstring::npos;
    for (size_t i = root; i < path.size();) {
        size_t end = i;
        while (end < path.size() && !IsSeparator(path[end]))
            ++end;
        if (EndsInDotOrSpace(path.substr(i, end - i))) {
            cut = i;
            break;
        }
        i = end + 1;
    }
    if (cut == std::wstring::npos)
        return WindowsFullPath(path);

    std::wstring out = WindowsFullPath(cut ? path.substr(0, cut) : L".");
    if (out.empty() || !IsSeparator(out.back()))
        out += L'\\';
    const size_t outRoot = RootLength(out);
    for (size_t i = cut; i < path.size();) {
        size_t end = i;
        while (end < path.size() && !IsSeparator(path[end]))
            ++end;
        const std::wstring name = path.substr(i, end - i);
        i = end + 1;
        if (name.empty() || name == L".")
            continue;
        if (name == L"..") {
            // Drop the last name of `out` (it ends in a separator).
            size_t s = out.size() - 1;
            while (s > outRoot && !IsSeparator(out[s - 1]))
                --s;
            out.resize((std::max)(s, outRoot));
            continue;
        }
        out += name + L"\\";
    }
    if (!IsSeparator(path.back()) && out.size() > outRoot)
        out.pop_back();
    return out;
}

std::wstring LongPath(const std::wstring& path) {
    if (IStartsWith(path, L"\\\\?\\") || IStartsWith(path, L"\\\\.\\"))
        return path;
    const std::wstring full = GetFullPath(path);
    if (full.size() >= 3 && full[1] == L':' && full[2] == L'\\')
        return L"\\\\?\\" + full;
    if (IStartsWith(full, L"\\\\"))
        return L"\\\\?\\UNC\\" + full.substr(2);
    return full;
}

std::wstring DisplayPath(const std::wstring& path) {
    if (IStartsWith(path, L"\\\\?\\UNC\\"))
        return L"\\\\" + path.substr(8);
    if (IStartsWith(path, L"\\\\?\\"))
        return path.substr(4);
    return path;
}

std::wstring TrimSeparators(std::wstring path) {
    // Keep the one of a root: "C:\" and the long form "\\?\C:\".
    auto isRoot = [&] {
        size_t n = path.size();
        return n >= 3 && path[n - 2] == L':' && (n == 3 || IStartsWith(path, L"\\\\?\\"));
    };
    while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/') &&
           !isRoot())
        path.pop_back();
    return path;
}

PathState CheckPath(const std::wstring& path, DWORD* code) {
    DWORD err = ERROR_SUCCESS;
    if (GetFileAttributesW(LongPath(path).c_str()) == INVALID_FILE_ATTRIBUTES)
        err = GetLastError();
    if (code)
        *code = err;
    switch (err) {
        case ERROR_SUCCESS:
            return PathState::Exists;
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
        case ERROR_INVALID_NAME:
        case ERROR_BAD_PATHNAME:
            return PathState::Missing;
        case ERROR_BAD_NETPATH:          // no such server
        case ERROR_BAD_NET_NAME:         // no such share
        case ERROR_NETNAME_DELETED:
        case ERROR_UNEXP_NET_ERR:
        case ERROR_REM_NOT_LIST:
        case ERROR_NETWORK_BUSY:
        case ERROR_DEV_NOT_EXIST:
        case ERROR_SEM_TIMEOUT:
        case ERROR_NETWORK_UNREACHABLE:
        case ERROR_HOST_UNREACHABLE:
        case ERROR_NO_NET_OR_BAD_PATH:
        case ERROR_NO_NETWORK:
            return PathState::Unreachable;
        default:
            return PathState::Inaccessible;
    }
}

bool PathExists(const std::wstring& path) {
    return GetFileAttributesW(LongPath(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::wstring& path) {
    DWORD a = GetFileAttributesW(LongPath(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring FormatError(DWORD err) {
    // In the interface's language if Windows has its texts, else in Windows'.
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const LANGID want = lang::Current() == Lang::Ru
                            ? MAKELANGID(LANG_RUSSIAN, SUBLANG_DEFAULT)
                            : MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    LPWSTR msg = nullptr;
    DWORD n = FormatMessageW(flags, nullptr, err, want,
                             reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    if (!n)
        n = FormatMessageW(flags, nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                           reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::wstring result;
    if (n && msg) {
        result.assign(msg, n);
        while (!result.empty() &&
               (result.back() == L'\r' || result.back() == L'\n' ||
                result.back() == L' '))
            result.pop_back();
    }
    if (msg)
        LocalFree(msg);
    if (result.empty())
        result = T(Str::ErrorCode, { std::to_wstring(err) });
    return result;
}

} // namespace util
