#include "ntapi.h"

const NtApi& NtApi::Get() {
    static NtApi api = [] {
        NtApi a;
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            a.NtQuerySystemInformation =
                reinterpret_cast<PFN_NtQuerySystemInformation>(
                    GetProcAddress(ntdll, "NtQuerySystemInformation"));
            a.NtQueryObject = reinterpret_cast<PFN_NtQueryObject>(
                GetProcAddress(ntdll, "NtQueryObject"));
            a.NtDuplicateObject = reinterpret_cast<PFN_NtDuplicateObject>(
                GetProcAddress(ntdll, "NtDuplicateObject"));
            a.NtSuspendProcess = reinterpret_cast<PFN_NtSuspendProcess>(
                GetProcAddress(ntdll, "NtSuspendProcess"));
            a.NtResumeProcess = reinterpret_cast<PFN_NtResumeProcess>(
                GetProcAddress(ntdll, "NtResumeProcess"));
        }
        return a;
    }();
    return api;
}
