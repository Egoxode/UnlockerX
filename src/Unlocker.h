// Unlocker.h — release a lock by killing the process that holds it. (Closing
// a single handle is CloseLock in LockFinder.h, which re-checks it first.)
#pragma once

#include <windows.h>
#include <string>

// Terminate process `pid`, but only if it is still the instance that was
// scanned (its creation time equals `expectedStartTime`) and it is not marked
// critical to the system, whose termination would crash Windows (nor when
// that cannot be told).
bool TerminateProcessById(DWORD pid, ULONGLONG expectedStartTime,
                          std::wstring* err = nullptr);

#ifdef UNLOCKERX_TEST_HOOKS
// Test harness only (build.bat test): how TerminateProcessById asks whether
// the process is critical (IsProcessCritical), to make that question fail.
extern BOOL (WINAPI* g_isProcessCritical)(HANDLE process, PBOOL critical);
#endif
