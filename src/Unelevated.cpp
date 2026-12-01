#include "Unelevated.h"

#include "strings.h"
#include "util.h"

#include <objbase.h>
#include <sddl.h>
#include <userenv.h>

#include <algorithm>
#include <cwchar>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "userenv.lib") // delay-loaded (build.bat, CMakeLists.txt)

namespace {

// Closes a handle when it goes out of scope.
struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE v) : h(v == INVALID_HANDLE_VALUE ? nullptr : v) {}
    ~Handle() { if (h) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

// A primary token of the desktop's Explorer, i.e. of the person at the
// computer, not elevated; and its user's SID as a string.
bool DesktopToken(Handle& token, std::wstring& sid, std::wstring* err) {
    DWORD pid = 0;
    HWND shell = GetShellWindow();
    if (!shell || !GetWindowThreadProcessId(shell, &pid) || !pid) {
        if (err)
            *err = T(Str::ExplorerNotRunning);
        return false;
    }
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    HANDLE raw = nullptr;
    if (!process.h || !OpenProcessToken(process.h, TOKEN_DUPLICATE | TOKEN_QUERY, &raw)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return false;
    }
    Handle shellToken(raw);
    HANDLE dup = nullptr;
    if (!DuplicateTokenEx(shellToken.h,
                          TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY |
                              TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID |
                              TOKEN_IMPERSONATE, // CreateEnvironmentBlock
                          nullptr, SecurityImpersonation, TokenPrimary, &dup)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return false;
    }
    token.h = dup;
    BYTE user[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    DWORD size = 0;
    LPWSTR text = nullptr;
    if (!GetTokenInformation(token.h, TokenUser, user, sizeof(user), &size) ||
        !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, &text)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return false;
    }
    sid = text;
    LocalFree(text);
    return true;
}

// The environment of the token's user (profile, APPDATA, TEMP ...), not ours:
// when an administrator's password was typed into UAC, ours is that
// administrator's, and the picker of the user at the computer would show an
// empty folder tree (release audit, finding 22). The preview build also
// passes on its own UNLOCKERX_* test switches.
bool UserEnvironment(HANDLE token, std::vector<wchar_t>& block, std::wstring* err) {
    void* raw = nullptr;
    if (!CreateEnvironmentBlock(&raw, token, FALSE)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return false;
    }
    std::vector<std::wstring> vars;
    for (const wchar_t* p = static_cast<const wchar_t*>(raw); *p; p += wcslen(p) + 1)
        vars.emplace_back(p);
    DestroyEnvironmentBlock(raw);
#ifdef UNLOCKERX_PREVIEW
    const auto isSwitch = [](const wchar_t* s) {
        return _wcsnicmp(s, L"UNLOCKERX_", 10) == 0;
    };
    vars.erase(std::remove_if(vars.begin(), vars.end(),
                              [&](const std::wstring& v) { return isSwitch(v.c_str()); }),
               vars.end());
    if (LPWCH own = GetEnvironmentStringsW()) {
        for (const wchar_t* p = own; *p; p += wcslen(p) + 1)
            if (isSwitch(p))
                vars.emplace_back(p);
        FreeEnvironmentStringsW(own);
    }
#endif
    // Kept sorted by name, as Windows keeps an environment block.
    std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    block.clear();
    for (const std::wstring& v : vars) {
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    if (vars.empty())
        block.push_back(L'\0');
    block.push_back(L'\0');
    return true;
}

// A pipe name nobody can guess beforehand.
std::wstring NewPipeName() {
    GUID g{};
    CoCreateGuid(&g);
    wchar_t buf[96];
    swprintf_s(buf,
               L"\\\\.\\pipe\\unlockerx-%lu-%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x",
               GetCurrentProcessId(), g.Data1, g.Data2, g.Data3, g.Data4[0],
               g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5],
               g.Data4[6], g.Data4[7]);
    return buf;
}

// How long the copy may take to end once it has answered (or turned out not
// to be the one that answered): it has nothing left to do but exit.
constexpr DWORD kHelperExitMs = 5000;

// Wait for `h` (up to `ms`) while keeping the windows of this thread
// painted; false if it is still not signalled.
bool WaitPumping(HANDLE h, DWORD ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now >= until ? 0 : (DWORD)(until - now);
        DWORD r = MsgWaitForMultipleObjects(1, &h, FALSE, left, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0)
            return true;
        if (r != WAIT_OBJECT_0 + 1)
            return false;
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

// The copy has answered: let it end, but not forever - an Explorer extension
// it loaded may hang its exit, and our window stays disabled meanwhile.
// It is our own copy, running as the user at the desktop.
void LetHelperEnd(HANDLE process) {
    if (!WaitPumping(process, kHelperExitMs))
        TerminateProcess(process, 1);
}

} // namespace

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION e{};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size);
    CloseHandle(token);
    return ok && e.TokenIsElevated;
}

UnelevatedResult RunUnelevated(const std::wstring& args, HWND owner,
                               std::wstring& out, std::wstring* err) {
    out.clear();
    Handle token;
    std::wstring sid;
    if (!DesktopToken(token, sid, err))
        return UnelevatedResult::Unavailable;

    // Only the desktop user may write into the pipe (and SYSTEM and
    // administrators); its label lets a process that is not elevated in.
    const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;" + sid +
                              L")S:(ML;;NW;;;ME)";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),
                                                              SDDL_REVISION_1, &sd,
                                                              nullptr)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return UnelevatedResult::Unavailable;
    }
    SECURITY_ATTRIBUTES sa{ sizeof(sa), sd, FALSE };
    const std::wstring name = NewPipeName();
    Handle pipe(CreateNamedPipeW(
        name.c_str(),
        PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 0, 64 * 1024, 0, &sa));
    const DWORD pipeError = GetLastError();
    LocalFree(sd);
    if (!pipe.h) {
        if (err)
            *err = util::FormatError(pipeError);
        return UnelevatedResult::Unavailable;
    }

    wchar_t exe[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(nullptr, exe, _countof(exe));
    if (!len || len >= _countof(exe)) {
        if (err)
            *err = util::FormatError(GetLastError());
        return UnelevatedResult::Unavailable;
    }
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + args + L" " + name;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    // Its user's environment, not ours (see UserEnvironment).
    std::vector<wchar_t> env;
    if (!UserEnvironment(token.h, env, err))
        return UnelevatedResult::Unavailable;
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessWithTokenW(
        token.h, 0, exe, cmdBuf.data(), CREATE_UNICODE_ENVIRONMENT, env.data(), nullptr,
        &si, &pi);
    const DWORD startError = GetLastError();
    if (!started) {
        if (err)
            *err = util::FormatError(startError);
        return UnelevatedResult::Unavailable;
    }
    Handle process(pi.hProcess), thread(pi.hThread);
    AllowSetForegroundWindow(pi.dwProcessId); // its picker comes to the front

    const bool wasEnabled = owner && !EnableWindow(owner, FALSE);
    Handle connected(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED ov{};
    ov.hEvent = connected.h;
    bool ok = false;
    // Already connected, or even written and closed again: the data waits.
    if (ConnectNamedPipe(pipe.h, &ov) || GetLastError() == ERROR_PIPE_CONNECTED ||
        GetLastError() == ERROR_NO_DATA) {
        ok = true;
    } else if (GetLastError() == ERROR_IO_PENDING) {
        // Until it connects or ends without connecting (it crashed).
        HANDLE both[2] = { connected.h, process.h };
        for (;;) {
            DWORD r = MsgWaitForMultipleObjects(2, both, FALSE, INFINITE, QS_ALLINPUT);
            if (r == WAIT_OBJECT_0) {
                DWORD n = 0;
                ok = GetOverlappedResult(pipe.h, &ov, &n, FALSE) != FALSE;
                break;
            }
            if (r != WAIT_OBJECT_0 + 2) {
                // The process ended first; a connection may still be there.
                CancelIoEx(pipe.h, &ov);
                DWORD n = 0;
                ok = GetOverlappedResult(pipe.h, &ov, &n, TRUE) != FALSE;
                break;
            }
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    // Only the process just started may answer.
    ULONG client = 0;
    std::wstring text;
    if (ok && GetNamedPipeClientProcessId(pipe.h, &client) &&
        client == pi.dwProcessId) {
        std::vector<char> data;
        char buf[4096];
        for (;;) {
            OVERLAPPED rov{};
            rov.hEvent = connected.h;
            ResetEvent(connected.h);
            DWORD n = 0;
            if (!ReadFile(pipe.h, buf, sizeof(buf), nullptr, &rov) &&
                GetLastError() != ERROR_IO_PENDING)
                break;
            if (!GetOverlappedResult(pipe.h, &rov, &n, TRUE) || n == 0)
                break;
            data.insert(data.end(), buf, buf + n);
            if (data.size() > 64 * 1024)
                break; // no path is that long
        }
        text.assign(reinterpret_cast<const wchar_t*>(data.data()),
                    data.size() / sizeof(wchar_t));
    } else if (ok) {
        if (err)
            *err = T(Str::PipeIntruder);
        DisconnectNamedPipe(pipe.h);
        LetHelperEnd(process.h);
        if (owner && wasEnabled)
            EnableWindow(owner, TRUE);
        return UnelevatedResult::Unavailable;
    }
    LetHelperEnd(process.h);
    if (owner && wasEnabled) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (text.empty())
        return UnelevatedResult::Cancelled;
    out = text;
    return UnelevatedResult::Ok;
}

bool WriteToElevated(const std::wstring& pipe, const std::wstring& text) {
    // Identification only: the elevated end gets no way to act as this one.
    HANDLE h = CreateFileW(pipe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD n = 0;
    const DWORD bytes = (DWORD)(text.size() * sizeof(wchar_t));
    const bool ok = !bytes || WriteFile(h, text.data(), bytes, &n, nullptr);
    CloseHandle(h);
    return ok;
}
