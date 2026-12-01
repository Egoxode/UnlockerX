#include "FileActions.h"

#include "strings.h"
#include "util.h"

#include <aclapi.h> // GetSecurityInfo
#include <sddl.h>   // ConvertStringSidToSid
#include <shlobj.h> // SHGetKnownFolderPath

#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace {

using util::TrimSeparators;

// Comparable form of a folder: its NT path, so that 8.3 names, SUBST drives
// and other spellings of the same folder compare equal; no trailing separator.
std::wstring FolderKey(const std::wstring& path) {
    std::wstring key = util::FinalNtPath(path);
    if (key.empty())
        key = path;
    while (!key.empty() && key.back() == L'\\')
        key.pop_back();
    return key;
}

// A link the delete must not follow: a junction or a symbolic link, the
// "name surrogate" reparse points (as util::IsLink). Other reparse points,
// such as cloud files (OneDrive placeholders), are plain files and folders
// here: a cloud folder is emptied like any other.
bool IsLink(DWORD attrs, DWORD tag) {
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(tag);
}

// Is the existing folder `dir` on another volume than `path`, as MoveFileEx
// sees it? A network path and a local one never share one, two shares are
// two volumes, and local paths compare by volume serial number.
bool OnOtherVolume(const std::wstring& path, const std::wstring& dir) {
    const std::wstring a = util::NetworkShare(path), b = util::NetworkShare(dir);
    if (!a.empty() || !b.empty())
        return !util::IEquals(a, b);
    auto serial = [](const std::wstring& p, DWORD& s) {
        HANDLE h = CreateFileW(p.c_str(), 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        BY_HANDLE_FILE_INFORMATION info{};
        const bool ok = GetFileInformationByHandle(h, &info) != FALSE;
        CloseHandle(h);
        s = info.dwVolumeSerialNumber;
        return ok;
    };
    DWORD x = 0, y = 0;
    return serial(path, x) && serial(dir, y) && x != y;
}

bool IsLink(const WIN32_FIND_DATAW& fd) {
    return IsLink(fd.dwFileAttributes, fd.dwReserved0); // the entry's reparse tag
}

std::wstring ParentOf(const std::wstring& path) {
    size_t s = path.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : path.substr(0, s);
}

// The first failure of an action: what to tell the user, and the Win32 error
// and the object it came from, to tell "in use" from other causes (InUse).
// Also counts what a delete at boot did before it (see PartialDelete).
struct Failure {
    std::wstring* err = nullptr;
    DWORD code = ERROR_SUCCESS;
    std::wstring path;
    PartialDelete done;
};

// Attributes SetFileAttributes accepts.
constexpr DWORD kSettable = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN |
                            FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE |
                            FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
                            FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_TEMPORARY;

// Set the attributes of `path` itself: a link found there (also one put in
// place of a listed file meanwhile) gets them, not what it points to
// (finding 10 of the release audit).
void SetAttributes(const std::wstring& path, DWORD attrs) {
    attrs &= kSettable;
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    FILE_BASIC_INFO info{}; // zero times: left as they are
    info.FileAttributes = attrs ? attrs : FILE_ATTRIBUTE_NORMAL;
    SetFileInformationByHandle(h, FileBasicInfo, &info, sizeof(info));
    CloseHandle(h);
}

// DeleteFile and RemoveDirectory refuse a read-only object, so that flag (and
// only that one) is cleared first. Returns whether it was; the caller puts it
// back if the delete still fails, so a failed delete leaves the object as it
// was.
bool ClearReadOnly(const std::wstring& path, DWORD attrs) {
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_READONLY))
        return false;
    SetAttributes(path, attrs & ~FILE_ATTRIBUTE_READONLY);
    return true;
}

// Record GetLastError() for `path`; call it right after the failed call.
// The message is the system's text, or `what` with the path as %1 and that
// text as %2.
bool Fail(Failure& f, const std::wstring& path) {
    f.code = GetLastError();
    f.path = path;
    if (f.err)
        *f.err = util::FormatError(f.code);
    return false;
}

bool Fail(Failure& f, Str what, const std::wstring& path) {
    f.code = GetLastError();
    f.path = path;
    if (f.err)
        *f.err = T(what, { util::DisplayPath(path), util::FormatError(f.code) });
    return false;
}

// Can `path` be opened with `access`? A sharing violation means someone holds
// it, which counts as yes here: only missing rights make it a no.
bool Opens(const std::wstring& path, DWORD access) {
    HANDLE h = CreateFileW(path.c_str(), access,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(h);
    return true;
}

// Did the action fail because the object is in use, which an action at the
// next boot gets past? Sharing and lock violations say so. "Access denied"
// also comes from a running program or from a folder with something open
// inside, but equally from missing rights: it counts only if the object
// opens for deletion and, for a move, the destination folder (`dstDir`)
// takes new entries.
bool InUse(const Failure& f, const std::wstring& dstDir = L"") {
    if (f.code == ERROR_SHARING_VIOLATION || f.code == ERROR_LOCK_VIOLATION)
        return true;
    if (f.code != ERROR_ACCESS_DENIED || f.path.empty() || !Opens(f.path, DELETE))
        return false;
    return dstDir.empty() ||
           Opens(dstDir, util::IsDirectory(f.path) ? FILE_ADD_SUBDIRECTORY
                                                   : FILE_ADD_FILE);
}

// Remove a junction or symbolic link itself, never its target. Neither
// RemoveDirectory nor DeleteFile follows a reparse point.
bool RemoveLink(const std::wstring& path, DWORD attrs, Failure& f) {
    BOOL ok = (attrs & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(path.c_str())
                                                 : DeleteFileW(path.c_str());
    return ok || Fail(f, Str::LinkDeleteFailed, path);
}

// A folder opened as itself (a link there is not followed) and held so that
// nobody can rename, move or delete it, or a folder above it, while we work
// inside: no FILE_SHARE_DELETE, and FILE_LIST_DIRECTORY, which (unlike
// attribute access alone) takes part in sharing checks. Its attributes come
// from the open folder, so one swapped for a link after it was listed is
// seen as what it is now.
class HeldFolder {
public:
    explicit HeldFolder(const std::wstring& dir) {
        h_ = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                         nullptr);
        FILE_ATTRIBUTE_TAG_INFO info{};
        if (h_ == INVALID_HANDLE_VALUE ||
            !GetFileInformationByHandleEx(h_, FileAttributeTagInfo, &info,
                                          sizeof(info))) {
            error_ = GetLastError();
        } else {
            attrs_ = info.FileAttributes;
            tag_ = info.ReparseTag;
        }
    }
    ~HeldFolder() { Release(); }
    HeldFolder(const HeldFolder&) = delete;
    HeldFolder& operator=(const HeldFolder&) = delete;

    DWORD Attributes() const { return attrs_; } // INVALID_FILE_ATTRIBUTES: failed
    bool IsLink() const { return ::IsLink(attrs_, tag_); }
    DWORD Error() const { return error_; }
    void Release() {
        if (h_ != INVALID_HANDLE_VALUE)
            CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    DWORD attrs_ = INVALID_FILE_ATTRIBUTES;
    DWORD tag_ = 0;
    DWORD error_ = ERROR_SUCCESS;
};

// Open and hold `dir` to walk it (see HeldFolder). Returns false, with the
// failure recorded, if it cannot be opened or is no folder any more.
bool HoldToWalk(HeldFolder& held, const std::wstring& dir, Failure& f) {
    if (held.Attributes() == INVALID_FILE_ATTRIBUTES) {
        SetLastError(held.Error());
        return Fail(f, Str::FolderOpenFailed, dir);
    }
    if (!(held.Attributes() & FILE_ATTRIBUTE_DIRECTORY)) {
        SetLastError(ERROR_DIRECTORY);
        return Fail(f, Str::FolderSwapped, dir);
    }
    return true;
}

#ifdef UNLOCKERX_TEST_HOOKS
} // namespace
void (*g_beforeEnterFolder)(const std::wstring& dir) = nullptr;
void (*g_afterMoveFile)(const std::wstring& src) = nullptr;
void (*g_beforeDeleteFile)(const std::wstring& file) = nullptr;
namespace {
#endif

// Recursively delete a directory tree. Returns false on the first hard error.
// Every folder is held while it is emptied (HeldFolder), and one that turned
// into a link since it was listed is removed as a link: the delete never
// follows a link out of the tree, also when someone swaps a folder meanwhile.
bool DeleteTree(const std::wstring& dir, Failure& f) {
#ifdef UNLOCKERX_TEST_HOOKS
    if (g_beforeEnterFolder)
        g_beforeEnterFolder(dir);
#endif
    HeldFolder held(dir);
    if (!HoldToWalk(held, dir, f))
        return false;
    if (held.IsLink()) {
        held.Release();
        return RemoveLink(dir, held.Attributes(), f);
    }
    std::wstring spec = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(spec.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        // Empty or inaccessible; try to remove the dir itself below.
    } else {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..")
                continue;
            std::wstring child = dir + L"\\" + name;
            bool ok;
            if (IsLink(fd)) {
                ok = RemoveLink(child, fd.dwFileAttributes, f);
            } else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                ok = DeleteTree(child, f);
            } else {
#ifdef UNLOCKERX_TEST_HOOKS
                if (g_beforeDeleteFile)
                    g_beforeDeleteFile(child);
#endif
                const bool cleared = ClearReadOnly(child, fd.dwFileAttributes);
                ok = DeleteFileW(child.c_str()) ||
                     Fail(f, Str::FileDeleteFailed, child);
                if (!ok && cleared)
                    SetAttributes(child, fd.dwFileAttributes);
            }
            if (!ok) {
                FindClose(h);
                return false;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    held.Release(); // a folder cannot be removed while it is open
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    const bool cleared = ClearReadOnly(dir, attrs);
    if (RemoveDirectoryW(dir.c_str()))
        return true;
    Fail(f, Str::FolderDeleteFailed, dir);
    if (cleared)
        SetAttributes(dir, attrs);
    return false;
}

bool ScheduleDelete(const std::wstring& path, Failure& f) {
    if (!MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
        return Fail(f, Str::QueueDeleteFailed, path);
    ++f.done.queued;
    return true;
}

// A junction or symbolic link is never queued: the boot-time delete does not
// treat it as a link (seen on Windows 11 26300: a queued junction survived the
// reboot while everything queued around it went; its target was not empty, so
// the delete most likely went to the target). Nothing holds a link itself
// open, so remove it right away instead.
bool RemoveLinkNow(const std::wstring& path, DWORD attrs, Failure& f) {
    if (RemoveLink(path, attrs, f)) {
        ++f.done.linksRemoved;
        return true;
    }
    if (f.err)
        *f.err += L" " + std::wstring(T(Str::LinksNotQueued));
    return false;
}

// Delete a file or empty folder of a tree to be deleted at boot right away
// if it can be; only what cannot (in use, typically) is queued. The queue
// holds paths that someone could redirect before the reboot (SwappableFolder),
// so the less is in it, the less there is to redirect.
bool DeleteNowOrSchedule(const std::wstring& path, DWORD attrs, Failure& f) {
    const bool cleared = ClearReadOnly(path, attrs);
    const BOOL gone = (attrs & FILE_ATTRIBUTE_DIRECTORY) ? RemoveDirectoryW(path.c_str())
                                                         : DeleteFileW(path.c_str());
    if (gone) {
        ++f.done.deletedNow;
        return true;
    }
    if (cleared)
        SetAttributes(path, attrs);
    return ScheduleDelete(path, f);
}

// Delete a whole tree at boot: what can go now goes now (DeleteNowOrSchedule),
// the rest is queued. A directory can only be removed at boot once it is
// empty, and queued operations run in the order they were added, so every
// child is queued before its parent. Links inside the tree are removed at
// once (see RemoveLinkNow). Folders are held while listed, as in DeleteTree,
// so what is queued is what is really there.
bool ScheduleTreeDelete(const std::wstring& dir, Failure& f) {
    HeldFolder held(dir);
    if (!HoldToWalk(held, dir, f))
        return false;
    if (held.IsLink()) {
        held.Release();
        return RemoveLinkNow(dir, held.Attributes(), f);
    }
    std::wstring spec = dir + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(spec.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..")
                continue;
            std::wstring child = dir + L"\\" + name;
            bool ok;
            if (IsLink(fd))
                ok = RemoveLinkNow(child, fd.dwFileAttributes, f);
            else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                ok = ScheduleTreeDelete(child, f);
            else
                ok = DeleteNowOrSchedule(child, fd.dwFileAttributes, f);
            if (!ok) {
                FindClose(h);
                return false;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    const DWORD attrs = held.Attributes();
    held.Release(); // a folder cannot be removed while it is open
    return DeleteNowOrSchedule(dir, attrs, f);
}

// --- Who else could swap a folder (for the queue at boot) -------------------

// The parent folder of `path`, as a path that names it ("C:\" for "C:\a").
std::wstring ParentFolder(const std::wstring& path) {
    std::wstring p = ParentOf(path);
    if (!p.empty() && p.back() == L':') // "C:", "\\?\C:"
        p += L'\\';
    return p;
}

bool IsVolumeRoot(const std::wstring& path) {
    std::vector<wchar_t> volume(path.size() + MAX_PATH);
    return GetVolumePathNameW(path.c_str(), volume.data(), (DWORD)volume.size()) &&
           util::IEquals(TrimSeparators(volume.data()), TrimSeparators(path));
}

// The folders Windows and its users depend on, as local paths: the Windows
// folder, System32, SysWOW64, Program Files (both), ProgramData, the folder
// of all profiles, and every profile Windows knows of (ProfileList: also
// those of other users and of services), the current user's included.
std::vector<std::wstring> SystemFolders() {
    std::vector<std::wstring> out;
    static const KNOWNFOLDERID* const kFolders[] = {
        &FOLDERID_Windows,      &FOLDERID_System,       &FOLDERID_SystemX86,
        &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
        &FOLDERID_ProgramData,  &FOLDERID_UserProfiles, &FOLDERID_Profile,
    };
    for (const KNOWNFOLDERID* id : kFolders) {
        PWSTR known = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &known)))
            out.push_back(known);
        CoTaskMemFree(known);
    }
    HKEY list = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList", 0,
                      KEY_READ, &list) == ERROR_SUCCESS) {
        wchar_t sid[256];
        for (DWORD i = 0;; ++i) {
            DWORD n = _countof(sid);
            if (RegEnumKeyExW(list, i, sid, &n, nullptr, nullptr, nullptr, nullptr) !=
                ERROR_SUCCESS)
                break;
            wchar_t dir[MAX_PATH * 2] = L"";
            DWORD size = sizeof(dir);
            // RRF_RT_REG_EXPAND_SZ is expanded ("%SystemRoot%\...").
            if (RegGetValueW(list, sid, L"ProfileImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                             nullptr, dir, &size) == ERROR_SUCCESS &&
                dir[0])
                out.push_back(dir);
        }
        RegCloseKey(list);
    }
    return out;
}

// A drive root ("X:\", also a SUBST drive, whose volume is another one's) or
// a volume root, also one mounted in a folder or a share's. `path` is full,
// in either form.
bool IsDriveRoot(const std::wstring& path) {
    const std::wstring shown = util::DisplayPath(TrimSeparators(path));
    return (shown.size() == 3 && shown[1] == L':') || IsVolumeRoot(path);
}

// This user, Administrators, SYSTEM, TrustedInstaller, the owner placeholders
// (the owner is judged on its own) and app container SIDs: everyone else, any
// other user, group or service, is "others".
class TrustedSids {
public:
    TrustedSids() {
        HANDLE token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            DWORD size = 0;
            GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            user_.resize(size);
            if (!GetTokenInformation(token, TokenUser, user_.data(), size, &size))
                user_.clear();
            CloseHandle(token);
        }
        for (WELL_KNOWN_SID_TYPE t : { WinBuiltinAdministratorsSid, WinLocalSystemSid,
                                       WinCreatorOwnerSid, WinCreatorOwnerRightsSid }) {
            std::vector<BYTE> sid(SECURITY_MAX_SID_SIZE);
            DWORD size = (DWORD)sid.size();
            if (CreateWellKnownSid(t, nullptr, sid.data(), &size))
                known_.push_back(sid);
        }
        PSID ti = nullptr; // NT SERVICE\TrustedInstaller
        if (ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-"
                                   L"1853292631-2271478464", &ti)) {
            const BYTE* b = static_cast<const BYTE*>(ti);
            known_.emplace_back(b, b + GetLengthSid(ti));
            LocalFree(ti);
        }
    }
    bool Has(PSID sid) const {
        // App package and capability SIDs (S-1-15-...) only narrow what an
        // app container of some user may do; they let no one else in.
        const SID_IDENTIFIER_AUTHORITY* auth = GetSidIdentifierAuthority(sid);
        static const SID_IDENTIFIER_AUTHORITY kAppPackage =
            SECURITY_APP_PACKAGE_AUTHORITY;
        if (auth && !memcmp(auth, &kAppPackage, sizeof(kAppPackage)))
            return true;
        if (!user_.empty() &&
            EqualSid(sid, reinterpret_cast<const TOKEN_USER*>(user_.data())->User.Sid))
            return true;
        for (const auto& k : known_)
            if (EqualSid(sid, (PSID)k.data()))
                return true;
        return false;
    }

private:
    std::vector<BYTE> user_;
    std::vector<std::vector<BYTE>> known_;
};

// What "others" (see TrustedSids) are allowed on the folder itself, by the
// allow entries that apply to it, and whether one of them owns it. Deny
// entries are ignored, which can only make the answer more cautious.
struct OthersRights {
    ACCESS_MASK mask = 0;
    bool owner = false;
};

// The rights and the SID of an allow entry of any kind: plain, conditional
// (callback; counted as if its condition always held) or object (its GUIDs
// skipped). False for any other entry.
bool AllowEntry(ACE_HEADER* ace, ACCESS_MASK& mask, PSID& sid) {
    switch (ace->AceType) {
        case ACCESS_ALLOWED_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_ACE_TYPE: {
            auto* a = reinterpret_cast<ACCESS_ALLOWED_ACE*>(ace);
            mask = a->Mask;
            sid = &a->SidStart;
            return true;
        }
        case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
        case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE: {
            auto* a = reinterpret_cast<ACCESS_ALLOWED_OBJECT_ACE*>(ace);
            BYTE* p = reinterpret_cast<BYTE*>(&a->ObjectType);
            if (a->Flags & ACE_OBJECT_TYPE_PRESENT)
                p += sizeof(GUID);
            if (a->Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
                p += sizeof(GUID);
            mask = a->Mask;
            sid = p;
            return true;
        }
        default:
            return false;
    }
}

// False when the permissions of `dir` cannot be read; the callers then take
// the worst (finding 11 of the release audit).
bool OthersRightsOn(const std::wstring& dir, const TrustedSids& trusted,
                    OthersRights& out) {
    HANDLE h = CreateFileW(dir.c_str(), READ_CONTROL,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD r = GetSecurityInfo(h, SE_FILE_OBJECT,
                              OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              &owner, nullptr, &dacl, nullptr, &sd);
    CloseHandle(h);
    if (r != ERROR_SUCCESS)
        return false;
    out = OthersRights{};
    out.owner = owner && !trusted.Has(owner);
    if (!dacl) {
        out.mask = FILE_ALL_ACCESS; // no DACL: everyone may do anything
    } else {
        GENERIC_MAPPING map = { FILE_GENERIC_READ, FILE_GENERIC_WRITE,
                                FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
        for (DWORD i = 0; i < dacl->AceCount; ++i) {
            ACE_HEADER* ace = nullptr;
            ACCESS_MASK m = 0;
            PSID sid = nullptr;
            if (!GetAce(dacl, i, (LPVOID*)&ace) || (ace->AceFlags & INHERIT_ONLY_ACE) ||
                !AllowEntry(ace, m, sid) || trusted.Has(sid))
                continue;
            MapGenericMask(&m, &map);
            out.mask |= m;
        }
    }
    LocalFree(sd);
    return true;
}

// Could others swap folder `dir` for a junction? They would have to take it
// out of its parent (delete or rename it: DELETE on it, or "delete subfolders
// and files" on the parent) and create the junction there ("create folders"
// on the parent). Owning, or being allowed to rewrite the permissions of,
// either folder is as good as any of that. `self` and `up` are the rights of
// others on the folder and on its parent.
bool CanSwap(const OthersRights& self, const OthersRights& up) {
    const ACCESS_MASK rewrite = WRITE_DAC | WRITE_OWNER;
    const bool canRemove = self.owner || up.owner ||
                           (self.mask & (DELETE | rewrite)) ||
                           (up.mask & (FILE_DELETE_CHILD | rewrite));
    const bool canCreate = up.owner || (up.mask & (FILE_ADD_SUBDIRECTORY | rewrite));
    return canRemove && canCreate;
}

// The same for folder `dir` given by path; a volume root cannot be swapped.
// Permissions of it or its parent that cannot be read count as "yes".
bool OthersCanSwap(const std::wstring& dir, const TrustedSids& trusted) {
    const std::wstring parent = ParentFolder(dir);
    if (parent.empty() || IsVolumeRoot(dir))
        return false;
    OthersRights self, up;
    if (!OthersRightsOn(dir, trusted, self) || !OthersRightsOn(parent, trusted, up))
        return true;
    return CanSwap(self, up);
}

// The first folder below `dir` (whose rights for others are `rights`) that
// others could swap, or empty. Links are left out: they are removed at once.
std::wstring SwappableBelow(const std::wstring& dir, const OthersRights& rights,
                            const TrustedSids& trusted) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return L"";
    std::wstring found;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L".." ||
            !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            IsLink(fd))
            continue;
        const std::wstring child = dir + L"\\" + name;
        OthersRights own;
        if (!OthersRightsOn(child, trusted, own))
            found = child; // permissions unreadable: taken as swappable
        else
            found = CanSwap(own, rights) ? child : SwappableBelow(child, own, trusted);
    } while (found.empty() && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

// --- The object and the folders above it, checked before an action ---------

// Open `path` as itself (a link there is not followed) for its identity,
// sharing everything, or with `hold` without FILE_SHARE_DELETE, so that it
// can be neither renamed nor deleted while the handle is open.
HANDLE OpenAsItself(const std::wstring& path, bool hold) {
    return CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | (hold ? FILE_LIST_DIRECTORY : 0),
                       FILE_SHARE_READ | FILE_SHARE_WRITE | (hold ? 0 : FILE_SHARE_DELETE),
                       nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

// Volume and 128-bit file ID (as ReFS needs) of an open file or folder.
bool IdOf(HANDLE h, FILE_ID_INFO& id) {
    if (GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof(id)))
        return true;
    // Some file systems and servers answer only the older query.
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info))
        return false;
    id = FILE_ID_INFO{};
    id.VolumeSerialNumber = info.dwVolumeSerialNumber;
    const ULONGLONG index = (ULONGLONG(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
    memcpy(id.FileId.Identifier, &index, sizeof(index));
    return true;
}

bool SameId(const FILE_ID_INFO& a, const FILE_ID_INFO& b) {
    return a.VolumeSerialNumber == b.VolumeSerialNumber &&
           !memcmp(a.FileId.Identifier, b.FileId.Identifier, sizeof(a.FileId.Identifier));
}

} // namespace

PathIdentity CapturePath(const std::wstring& pathIn) {
    PathIdentity out;
    out.path = util::LongPath(TrimSeparators(util::GetFullPath(pathIn)));
    std::wstring d = out.path;
    // Up to the volume root, or to the first level that cannot be opened
    // (above a share's root, for one): nothing there to compare.
    while (!d.empty()) {
        HANDLE h = OpenAsItself(d, false);
        PathIdentity::Level level;
        level.path = d;
        const bool ok = h != INVALID_HANDLE_VALUE && IdOf(h, level.id);
        if (!ok && out.levels.empty())
            out.error = GetLastError();
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        if (!ok)
            break;
        out.levels.push_back(std::move(level));
        // A drive root is its own parent ("\\?\X:\"), also when Windows
        // does not count it as a volume root (a SUBST drive).
        const std::wstring up = ParentFolder(d);
        if (IsVolumeRoot(d) || util::IEquals(up, d))
            break;
        d = up;
    }
    return out;
}

bool PathGuard::Hold(const PathIdentity& identity, std::wstring* err) {
    Release();
    if (identity.levels.empty()) {
        // The object was not identified at the scan: nothing to compare with.
        if (err)
            *err = T(Str::TargetCheckFailed,
                     { util::DisplayPath(identity.path),
                       util::FormatError(identity.error ? identity.error
                                                        : ERROR_FILE_NOT_FOUND) });
        return false;
    }
    // From the root down: once a folder is held, nothing above or below it
    // changes its place, so each next level is reached through held ones.
    const size_t n = identity.levels.size();
    for (size_t k = n; k-- > 0;) {
        const PathIdentity::Level& level = identity.levels[k];
        const bool folder = k > 0 && k + 1 < n; // the object and the root stay free
        HANDLE h = folder ? OpenAsItself(level.path, true) : INVALID_HANDLE_VALUE;
        bool held = h != INVALID_HANDLE_VALUE;
        if (!held)
            h = OpenAsItself(level.path, false); // someone holds it: compare only
        FILE_ID_INFO now{};
        const bool known = h != INVALID_HANDLE_VALUE && IdOf(h, now);
        const DWORD code = GetLastError();
        if (!known || !SameId(now, level.id)) {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
            Release();
            if (err)
                *err = known ? T(Str::TargetSwapped, { util::DisplayPath(level.path) })
                             : T(Str::TargetCheckFailed, { util::DisplayPath(level.path),
                                                           util::FormatError(code) });
            return false;
        }
        if (held)
            held_.push_back(h);
        else
            CloseHandle(h);
    }
    return true;
}

void PathGuard::Release() {
    for (HANDLE h : held_)
        CloseHandle(h);
    held_.clear();
}

ProtectedKind ProtectedFolderKind(const std::wstring& pathIn) {
    const std::wstring path = TrimSeparators(util::GetFullPath(pathIn));
    // A link (a junction, also a folder a volume is mounted in) goes alone:
    // what it points to is never touched.
    if (!util::IsDirectory(path) || util::IsLink(path))
        return ProtectedKind::None;
    if (IsDriveRoot(path))
        return ProtectedKind::VolumeRoot;

    const std::vector<std::wstring> known = SystemFolders();
    std::wstring users;
    if (PWSTR p = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProfiles, 0,
                                                         nullptr, &p))) {
        users = p;
        CoTaskMemFree(p);
    } else {
        CoTaskMemFree(p);
    }
    // `self` is one of the folders, or contains one (by the same comparable
    // form); a folder right in the folder of all profiles is a profile too,
    // also one Windows does not list (a user whose account is gone).
    auto protects = [](const std::wstring& self, const std::wstring& folder) {
        return util::IEquals(folder, self) || util::IStartsWith(folder, self + L"\\");
    };

    // Over the network: a whole drive shared as "X$" (also through a mapped
    // drive letter), with these folders at their usual places on it, as on
    // this computer ("\\server\C$\Windows"). Compared by the path after the
    // share, not by the server's own layout, which cannot be asked.
    const std::wstring unc = util::NetworkPath(path);
    if (!unc.empty()) {
        const std::wstring share = util::NetworkShare(unc);
        const std::wstring name = share.substr(share.find_last_of(L'\\') + 1);
        if (name.size() != 2 || name[1] != L'$' || !iswalpha(name[0]))
            return ProtectedKind::None;
        const std::wstring rest = TrimSeparators(unc.substr(share.size()));
        auto tail = [](const std::wstring& local) { // "C:\Windows" -> "\Windows"
            return local.size() > 2 && local[1] == L':' ? TrimSeparators(local.substr(2))
                                                        : std::wstring();
        };
        for (const std::wstring& k : known) {
            const std::wstring t = tail(k);
            if (!t.empty() && protects(rest, t))
                return ProtectedKind::SystemFolder;
        }
        const std::wstring u = tail(users);
        return !u.empty() && util::IEquals(ParentOf(rest), u) ? ProtectedKind::SystemFolder
                                                              : ProtectedKind::None;
    }

    const std::wstring target = FolderKey(path);
    for (const std::wstring& k : known)
        if (protects(target, FolderKey(k)))
            return ProtectedKind::SystemFolder;
    if (!users.empty() && util::IEquals(ParentOf(target), FolderKey(users)))
        return ProtectedKind::SystemFolder;
    return ProtectedKind::None;
}

std::wstring SwappableFolder(const std::wstring& pathIn, bool inside) {
    // The long form for the walk (deep trees), the usual one for the answer.
    const std::wstring path =
        util::LongPath(TrimSeparators(util::GetFullPath(pathIn)));
    TrustedSids trusted;
    auto found = [&]() -> std::wstring {
        // The folders above the object, up to the volume root (or the drive
        // root of a SUBST drive, which is its own parent)...
        for (std::wstring d = ParentFolder(path); !d.empty() && !IsDriveRoot(d);
             d = ParentFolder(d))
            if (OthersCanSwap(d, trusted))
                return d;
        // ...and, for a folder, it and every folder in it.
        if (!inside || !util::IsDirectory(path) || util::IsLink(path))
            return L"";
        if (OthersCanSwap(path, trusted))
            return path;
        OthersRights rights;
        return OthersRightsOn(path, trusted, rights)
                   ? SwappableBelow(path, rights, trusted)
                   : path; // unreadable (OthersCanSwap took it already)
    }();
    return util::DisplayPath(found);
}

std::wstring OthersCanReplace(const std::wstring& fileIn) {
    const std::wstring file = util::LongPath(TrimSeparators(util::GetFullPath(fileIn)));
    const std::wstring folder = ParentFolder(file);
    TrustedSids trusted;
    OthersRights own, dir;
    // Permissions that cannot be read count as open to anyone.
    // The file itself: rewritten, or deleted and made anew...
    if (!OthersRightsOn(file, trusted, own) || own.owner ||
        (own.mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER)))
        return util::DisplayPath(file);
    // ...taken out of its folder, which takes another in its place...
    if (folder.empty() || !OthersRightsOn(folder, trusted, dir) || dir.owner ||
        (dir.mask & (FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER)))
        return util::DisplayPath(folder);
    // ...or its folder, or one above, swapped for a junction.
    return SwappableFolder(file, false);
}

std::wstring BadNameReason(const std::wstring& name) {
    if (name.empty())
        return T(Str::NameEmpty);
    if (name.size() > 255)
        return T(Str::NameTooLong);
    if (name == L"." || name == L"..")
        return T(Str::NameNotAllowed);
    for (wchar_t c : name) {
        if (c < 32)
            return T(Str::NameControlChars);
        if (wcschr(L"\\/:*?\"<>|", c))
            return T(Str::NameBadChars);
    }
    if (name.back() == L'.' || name.back() == L' ')
        return T(Str::NameTrailing);
    // Device names are reserved with any extension too ("nul.txt").
    std::wstring stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ')
        stem.pop_back();
    static const wchar_t* const kReserved[] = {
        L"CON",  L"PRN",  L"AUX",  L"NUL",  L"COM1", L"COM2", L"COM3", L"COM4",
        L"COM5", L"COM6", L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3",
        L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9",
    };
    for (const wchar_t* r : kReserved)
        if (util::IEquals(stem, r))
            return T(Str::NameReserved, { stem });
    return L"";
}

bool DeletePath(const std::wstring& pathIn, bool onReboot, std::wstring* err,
                bool* inUse, PartialDelete* done) {
    // The long form throughout: deep trees go past MAX_PATH.
    const std::wstring path = util::LongPath(TrimSeparators(pathIn));
    Failure f;
    f.err = err;
    bool ok = [&] {
        DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES)
            return Fail(f, L"");
        const bool link = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) && util::IsLink(path);
        bool isTree = (attrs & FILE_ATTRIBUTE_DIRECTORY) && !link;
        // Never a whole drive (decided with the user, 2026-11-26); the
        // windows refuse before this, this holds whoever asks. A link, also
        // a folder a volume is mounted in, is only the link.
        if (isTree && IsDriveRoot(path)) {
            if (err)
                *err = T(Str::RootNotDeleted, { util::DisplayPath(path) });
            return false;
        }

        if (onReboot) {
            if (link)
                return RemoveLinkNow(path, attrs, f);
            return isTree ? ScheduleTreeDelete(path, f) : ScheduleDelete(path, f);
        }

        if (link)
            return RemoveLink(path, attrs, f);
        if (isTree)
            return DeleteTree(path, f);

        const bool cleared = ClearReadOnly(path, attrs);
        if (DeleteFileW(path.c_str()))
            return true;
        Fail(f, path);
        if (cleared)
            SetAttributes(path, attrs);
        return false;
    }();
    if (inUse)
        *inUse = !ok && !onReboot && InUse(f);
    if (done)
        *done = f.done;
    return ok;
}

bool MovePath(const std::wstring& srcIn, const std::wstring& dstIn, bool onReboot,
              bool replace, std::wstring* err, bool* inUse) {
    const std::wstring src = util::LongPath(TrimSeparators(srcIn));
    const std::wstring dst = util::LongPath(TrimSeparators(dstIn));
    if (inUse)
        *inUse = false;
    // A folder cannot go inside itself; Windows says only "access denied",
    // which would pass for a lock.
    if (util::IsDirectory(src)) {
        const std::wstring self = FolderKey(src);
        const std::wstring into = FolderKey(ParentOf(util::GetFullPath(dst)));
        if (util::IEquals(into, self) || util::IStartsWith(into, self + L"\\")) {
            if (err)
                *err = T(Str::FolderIntoItself);
            return false;
        }
    }
    // Onto another volume Windows moves a file by copying it, never a
    // folder, and nothing at all at boot: say so instead of failing vaguely
    // or queueing what would not happen.
    const bool otherVolume = OnOtherVolume(src, ParentOf(util::GetFullPath(dst)));
    if (otherVolume && util::IsDirectory(src)) {
        if (err)
            *err = T(Str::FolderOtherDrive);
        return false;
    }
    if (otherVolume && onReboot) {
        if (err)
            *err = T(Str::BootOtherDrive);
        return false;
    }
    DWORD flags = onReboot ? MOVEFILE_DELAY_UNTIL_REBOOT : MOVEFILE_COPY_ALLOWED;
    if (replace)
        flags |= MOVEFILE_REPLACE_EXISTING;
    // The object as it is now, to tell it later from something new that
    // turns up at its path once it is gone.
    FILE_ID_INFO before{};
    bool known = false;
    DWORD unknownWhy = ERROR_SUCCESS;
    if (otherVolume && !onReboot) {
        HANDLE h = OpenAsItself(src, false);
        known = h != INVALID_HANDLE_VALUE && IdOf(h, before);
        if (!known)
            unknownWhy = GetLastError();
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    if (MoveFileExW(src.c_str(), dst.c_str(), flags)) {
#ifdef UNLOCKERX_TEST_HOOKS
        if (g_afterMoveFile)
            g_afterMoveFile(src);
#endif
        // Onto another volume Windows copies and then deletes the original;
        // when that delete fails (a running program, for one) it still
        // reports success. Then the original is deleted here, or the user
        // is told it is still there. Only then, and only if what is at the
        // old path is still the original: a program may have made a new file
        // there meanwhile (its log), which is none of ours. Within a volume
        // the object itself moved, whatever is at the old path now.
        if (onReboot || !otherVolume || !util::PathExists(src))
            return true;
        FILE_ID_INFO now{};
        HANDLE h = OpenAsItself(src, false);
        const bool same = known && h != INVALID_HANDLE_VALUE && IdOf(h, now) &&
                          SameId(now, before);
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        if (!same && known)
            return true; // something new: the original went
        if (!same) {
            // The original could not be identified before: nothing is
            // deleted on a guess; the user is told both are there.
            if (err)
                *err = T(Str::CopyLeftOriginal, { util::DisplayPath(dst),
                                                   util::DisplayPath(src),
                                                   util::FormatError(unknownWhy) });
            return false;
        }
        const DWORD attrs = GetFileAttributesW(src.c_str());
        const bool cleared = ClearReadOnly(src, attrs);
        if (DeleteFileW(src.c_str()))
            return true;
        const DWORD code = GetLastError();
        if (cleared)
            SetAttributes(src, attrs);
        if (err)
            *err = T(Str::CopyLeftOriginal, { util::DisplayPath(dst),
                                               util::DisplayPath(src),
                                               util::FormatError(code) });
        return false; // not "in use": a move at boot onto the copy would fail
    }
    Failure f;
    f.err = err;
    Fail(f, src);
    const bool busy = !onReboot && InUse(f, ParentOf(util::GetFullPath(dst)));
    if (busy && otherVolume) {
        // In use, but a move at boot cannot help here: explain, offer nothing.
        if (err)
            *err += L"\n\n" + std::wstring(T(Str::BootOtherDrive));
    } else if (inUse) {
        *inUse = busy;
    }
    return false;
}
