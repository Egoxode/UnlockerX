// ntapi.h — Minimal NT native API declarations used for system-wide handle
// enumeration. These structures are documented by the community (not in the
// public SDK headers) and are resolved from ntdll.dll at runtime.
#pragma once

#include <windows.h>
#include <winternl.h> // NTSTATUS, SYSTEM_INFORMATION_CLASS, UNICODE_STRING

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#ifndef STATUS_INFO_LENGTH_MISMATCH
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xC0000004L)
#endif

// --- System information classes we use ---
constexpr SYSTEM_INFORMATION_CLASS SystemExtendedHandleInformation =
    static_cast<SYSTEM_INFORMATION_CLASS>(0x40); // 64

// --- Object information classes ---
typedef enum _OBJECT_INFORMATION_CLASS_X {
    ObjectBasicInformationX = 0,
    ObjectNameInformationX  = 1,
    ObjectTypeInformationX  = 2,
} OBJECT_INFORMATION_CLASS_X;

typedef struct _UNICODE_STRING_X {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} UNICODE_STRING_X;

typedef struct _OBJECT_NAME_INFORMATION_X {
    UNICODE_STRING_X Name;
} OBJECT_NAME_INFORMATION_X;

typedef struct _OBJECT_TYPE_INFORMATION_X {
    UNICODE_STRING_X TypeName;
    ULONG            Reserved[22];
} OBJECT_TYPE_INFORMATION_X;

// SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX (extended, pointer-sized aware)
typedef struct _SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX {
    PVOID        Object;
    ULONG_PTR    UniqueProcessId;
    ULONG_PTR    HandleValue;
    ULONG        GrantedAccess;
    USHORT       CreatorBackTraceIndex;
    USHORT       ObjectTypeIndex;
    ULONG        HandleAttributes;
    ULONG        Reserved;
} SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX, *PSYSTEM_HANDLE_TABLE_ENTRY_INFO_EX;

typedef struct _SYSTEM_HANDLE_INFORMATION_EX {
    ULONG_PTR                         NumberOfHandles;
    ULONG_PTR                         Reserved;
    SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX Handles[1];
} SYSTEM_HANDLE_INFORMATION_EX, *PSYSTEM_HANDLE_INFORMATION_EX;

// --- ntdll function pointer types ---
typedef NTSTATUS(NTAPI* PFN_NtQuerySystemInformation)(
    SYSTEM_INFORMATION_CLASS SystemInformationClass,
    PVOID                    SystemInformation,
    ULONG                    SystemInformationLength,
    PULONG                   ReturnLength);

typedef NTSTATUS(NTAPI* PFN_NtQueryObject)(
    HANDLE                     Handle,
    OBJECT_INFORMATION_CLASS_X ObjectInformationClass,
    PVOID                      ObjectInformation,
    ULONG                      ObjectInformationLength,
    PULONG                     ReturnLength);

typedef NTSTATUS(NTAPI* PFN_NtDuplicateObject)(
    HANDLE      SourceProcessHandle,
    HANDLE      SourceHandle,
    HANDLE      TargetProcessHandle,
    PHANDLE     TargetHandle,
    ACCESS_MASK DesiredAccess,
    ULONG       HandleAttributes,
    ULONG       Options);

// Stop and restart every thread of a process at once (PROCESS_SUSPEND_RESUME).
typedef NTSTATUS(NTAPI* PFN_NtSuspendProcess)(HANDLE ProcessHandle);
typedef NTSTATUS(NTAPI* PFN_NtResumeProcess)(HANDLE ProcessHandle);

// Resolves the ntdll entry points once. Ok() is false if one the handle scan
// needs is missing.
struct NtApi {
    PFN_NtQuerySystemInformation NtQuerySystemInformation = nullptr;
    PFN_NtQueryObject            NtQueryObject            = nullptr;
    PFN_NtDuplicateObject        NtDuplicateObject        = nullptr;
    PFN_NtSuspendProcess         NtSuspendProcess         = nullptr;
    PFN_NtResumeProcess          NtResumeProcess          = nullptr;

    static const NtApi& Get();
    bool Ok() const {
        return NtQuerySystemInformation && NtQueryObject && NtDuplicateObject;
    }
};
