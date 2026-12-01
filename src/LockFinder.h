// LockFinder.h — discover which processes keep a file or folder locked.
#pragma once

#include <windows.h>
#include <atomic>
#include <string>
#include <vector>

enum class LockSource { Handle, RestartManager, Both };

struct LockInfo {
    DWORD        pid = 0;
    ULONGLONG    startTime = 0;   // process creation time; 0 if unknown
    std::wstring processName;  // image file name, e.g. "notepad.exe"
    std::wstring processPath;  // full image path, if obtainable
    std::wstring appFriendly;  // friendly name from Restart Manager
    ULONG_PTR    handleValue = 0; // handle in the owner process (0 if unknown)
    std::wstring lockedPath;   // the path held, DOS form for display
    std::wstring lockedNtPath; // the same path as the handle reports it (NT form)
    LockSource   source = LockSource::Handle;
    bool         critical = false; // owner is critical to Windows (IsProcessCritical):
                                   // if it dies or breaks, the system stops
};

// A lock held by the kernel (the System process, PID 4), e.g. a file opened
// over the network through this machine's file server. Its handles cannot be
// duplicated or closed and the process cannot be ended: only an action at the
// next boot gets past it.
inline bool IsSystemLock(const LockInfo& li) { return li.pid == 4; }

// Diagnostics from the handle scan.
struct ScanStats {
    bool   fileTypeKnown = false; // File object type identified (filter active)
    size_t namesQueried = 0;      // handles whose name was looked up
    size_t timeouts = 0;          // name lookups abandoned after the timeout
    bool   network = false;       // network target named from its path alone
};

// Progress and cancellation for a scan running on another thread. The scan
// sets `total` (handles to check) and advances `done`; once `cancel` is set it
// stops at the next handle and returns what it has, which is incomplete.
struct ScanControl {
    std::atomic<size_t> done{ 0 };
    std::atomic<size_t> total{ 0 };
    std::atomic<bool>   cancel{ false };
};

// Find everything locking `target` (a file or a folder). On a folder, any
// handle to a path inside the folder counts. `err` receives a human-readable
// message on hard failure (returns empty list).
std::vector<LockInfo> FindLockers(const std::wstring& target,
                                  std::wstring* err = nullptr,
                                  ScanStats* stats = nullptr,
                                  ScanControl* control = nullptr);

// Close the handle of lock `li` in its owner, but only if it is still that
// lock. PIDs and handle values are reused by Windows, so a stale scan result
// must not be acted on blindly: one handle on the owner is used throughout
// (it is the instance that was scanned, by its start time), the handle must
// still name the locked path, and right before the close the value must still
// refer to the very object that was checked, and from that check to the close
// the owner is stopped, so it cannot swap the handle in between. This pulls
// the handle out of the owner without its knowledge; it may misbehave
// afterwards, which is inherent to the operation. Stale: no longer that lock,
// left alone. Unverified: the owner's start time is unknown (in the scan or
// now), so it cannot be told from a later process with the same PID; left
// alone, and the user is told. Critical: the owner is critical to Windows (or
// that cannot be told), never touched. Failed: `err` says why - among others,
// the owner did not stop within 2 s, and its handle was left alone.
enum class CloseResult { Closed, Stale, Unverified, Critical, Failed };
CloseResult CloseLock(const LockInfo& li, std::wstring* err = nullptr);

#ifdef UNLOCKERX_TEST_HOOKS
// Test harness only (build.bat test): called by CloseLock after the name
// check and before the final one, to swap the owner's handle there.
extern void (*g_beforeCloseHandle)(const LockInfo& li);
// Called by CloseLock after its final check, right before the close, with
// whether the owner is stopped meanwhile (it is, unless critical).
extern void (*g_beforeFinalClose)(const LockInfo& li, bool ownerStopped);
// Called on the thread that waits for the owner's threads to stop, before it
// asks them, to stall it there (an owner that does not stop).
extern void (*g_whileStopping)();
// Called on the name-lookup worker right before it asks for the name of disk
// handle `h`, to stall it there (a lookup that hangs). It must not allocate.
extern void (*g_beforeNameQuery)(HANDLE h);
#endif
