// FileActions.h — perform the actual file operation once the lock is cleared.
#pragma once

#include <windows.h>
#include <string>
#include <vector>

enum class ActionType { None, Delete, Rename, Move };

// Delete a file, or a directory (recursively). Junctions and symbolic links
// inside the tree are removed as links; what they point to is never touched.
// With `onReboot`, everything is queued for deletion at the next boot instead,
// except links: those are removed at once (the boot-time delete would not
// treat them as links).
//
// On failure `err` gets a Russian message, and `inUse` tells whether the cause
// is that the object is in use (another process holds it, or it is a running
// program), which an action at the next boot gets past, rather than missing
// rights, a bad name and the like, which a reboot does not fix. A failed
// delete leaves the object's attributes as they were.
//
// With `onReboot`, a folder's contents that can be deleted right away are,
// and only the rest is queued; `done` gets what was queued, deleted at once
// and which links were removed at once before a failure. None of it is
// undone: those items still go at the next boot, the rest is gone already.
struct PartialDelete {
    size_t queued = 0;
    size_t deletedNow = 0;
    size_t linksRemoved = 0;
};
bool DeletePath(const std::wstring& path, bool onReboot, std::wstring* err,
                bool* inUse = nullptr, PartialDelete* done = nullptr);

#ifdef UNLOCKERX_TEST_HOOKS
// Test harness only (build.bat test): called by the tree delete right before
// it opens a folder it listed, to swap that folder for a junction there.
extern void (*g_beforeEnterFolder)(const std::wstring& dir);
// Called by MovePath right after MoveFileEx succeeded, to put something new
// at the old path (a program recreating its log there).
extern void (*g_afterMoveFile)(const std::wstring& src);
// Called by the tree delete right before it clears the read-only flag of a
// file it listed and deletes it, to swap that file for a link there.
extern void (*g_beforeDeleteFile)(const std::wstring& file);
#endif

// Objects whose deletion would wreck Windows or other people's data: a volume
// root, or one of the folders Windows itself depends on (the Windows folder,
// System32, Program Files, ProgramData, the folder of all profiles, every
// profile in it and every profile Windows knows of) or a folder that contains
// one of them; over the network, the same folders on a whole drive shared as
// "X$" ("\\server\C$\Windows", also through a mapped letter). A volume
// root is never deleted (DeletePath refuses it too), the folders only after
// a question (see GateForDelete); everything else is deleted without one. A
// link is none of them: deleting it removes only the link.
enum class ProtectedKind { None, VolumeRoot, SystemFolder };
ProtectedKind ProtectedFolderKind(const std::wstring& path);

// The queue at boot holds paths, resolved again at the boot, and the boot-time
// delete does not tell a junction from a folder. Someone who can swap a
// folder on such a path for a junction before the reboot thus redirects the
// delete, which runs with full rights. Returns the first folder above `path`,
// or (for a folder) in it, that users other than this one, Administrators,
// SYSTEM and TrustedInstaller could swap, judged by its permissions; empty
// if there is none. Without `inside`, only the folders above `path` count:
// for a move at boot, which does not go into the object, and for its
// destination, which need not exist yet.
std::wstring SwappableFolder(const std::wstring& path, bool inside = true);

// The Explorer entry runs the program from where it lies, for every user,
// and asks for administrator rights. Could users other than this one,
// Administrators, SYSTEM and TrustedInstaller (as for SwappableFolder) put
// another program at `file` meanwhile: by writing or deleting the file,
// by taking it out of its folder, or by swapping that folder or one above
// for a junction? Returns what they could change (the file or a folder), or
// empty if nothing. Permissions that cannot be read count as open.
std::wstring OthersCanReplace(const std::wstring& file);

// The immediate actions go by path, so someone who can write to a folder above
// the object could swap that folder for a junction between the scan and the
// click, and the elevated action would hit what the junction points to.
// Hence the object and every folder above it, up to the volume root, are
// identified (volume and file ID, each opened as itself, not followed) when
// the object is scanned, and checked again right before the action (decided
// with the user, 2026-11-26).
struct PathIdentity {
    struct Level {
        std::wstring path; // long form ("\\?\...")
        FILE_ID_INFO id{};
    };
    std::wstring path;         // the object, long form
    DWORD error = ERROR_SUCCESS; // why the object could not be identified
    std::vector<Level> levels; // the object first, then each folder above it
};
PathIdentity CapturePath(const std::wstring& path);

// Checks a PathIdentity and keeps it true: each folder is opened as itself
// (from the root down) and compared, then held without FILE_SHARE_DELETE, so
// nobody can rename, move or delete it, or swap it, while the guard lives;
// the object itself is compared and left free for the action. A folder
// someone else holds with delete access cannot be held: it is compared only.
class PathGuard {
public:
    PathGuard() = default;
    ~PathGuard() { Release(); }
    PathGuard(const PathGuard&) = delete;
    PathGuard& operator=(const PathGuard&) = delete;

    // False, with `err` saying which level, if a level is not what it was or
    // cannot be checked; nothing is held then.
    bool Hold(const PathIdentity& identity, std::wstring* err);
    void Release();

private:
    std::vector<HANDLE> held_;
};

// Why `name` cannot be the new name of an object, as a Russian sentence, or
// empty if it can: a name, not a path (no "\" or "/", so a rename never moves
// the object elsewhere), no characters Windows forbids, not "." or "..", no
// trailing dot or space (Windows would drop them), no reserved device name
// (CON, NUL, COM1...), at most 255 characters.
std::wstring BadNameReason(const std::wstring& name);

// Rename within the same directory, or move to another location. An existing
// `dst` is overwritten only when `replace` is true; otherwise the call fails.
// With `onReboot`, the move is queued via MoveFileEx(MOVEFILE_DELAY_UNTIL_REBOOT).
// A folder is never moved inside itself. `err` and `inUse` as for DeletePath.
bool MovePath(const std::wstring& src, const std::wstring& dst, bool onReboot,
              bool replace, std::wstring* err, bool* inUse = nullptr);
