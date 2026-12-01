#include "Unlocker.h"

#include "strings.h"
#include "util.h"

#ifdef UNLOCKERX_TEST_HOOKS
BOOL (WINAPI* g_isProcessCritical)(HANDLE, PBOOL) = IsProcessCritical;
#define IsProcessCritical g_isProcessCritical
#endif

bool TerminateProcessById(DWORD pid, ULONGLONG expectedStartTime,
                          std::wstring* err) {
    if (!expectedStartTime) {
        if (err) *err = T(Str::ProcessUnverified);
        return false;
    }
    HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, pid);
    if (!h) {
        if (err) *err = T(Str::ProcessUnavailable, { util::FormatError(GetLastError()) });
        return false;
    }
    if (util::ProcessStartTime(h) != expectedStartTime) {
        CloseHandle(h);
        if (err) *err = T(Str::ProcessGone);
        return false;
    }
    // Not ended if it is critical, nor if that cannot be told: as CloseLock,
    // "never touch a critical process" must not rest on a check that failed.
    BOOL critical = TRUE;
    if (!IsProcessCritical(h, &critical)) {
        const DWORD gle = GetLastError();
        CloseHandle(h);
        if (err) *err = T(Str::ProcessCriticalUnknown, { util::FormatError(gle) });
        return false;
    }
    if (critical) {
        CloseHandle(h);
        if (err) *err = T(Str::ProcessCritical);
        return false;
    }
    BOOL ok = TerminateProcess(h, 1);
    DWORD gle = GetLastError();
    CloseHandle(h);
    if (!ok) {
        if (err) *err = util::FormatError(gle);
        return false;
    }
    return true;
}
