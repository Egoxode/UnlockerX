#include "LockFinder.h"

#include "ntapi.h"
#include "strings.h"
#include "util.h"

#include <RestartManager.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#pragma comment(lib, "rstrtmgr.lib")

#ifdef UNLOCKERX_TEST_HOOKS
void (*g_beforeNameQuery)(HANDLE h) = nullptr;
#endif

namespace {

// Name lookups that take longer than this are abandoned.
constexpr DWORD kNameTimeoutMs = 1000;
// How often a waiting lookup checks whether the scan was cancelled.
constexpr DWORD kCancelPollMs = 50;

// --------------------------------------------------------------------------
// Resolves object names on a dedicated worker thread so that a handle whose
// name query blocks forever cannot hang the whole enumeration. On timeout the
// stuck thread is terminated and a fresh one is started.
//
// Terminating a thread is only safe if it holds no user-mode locks, so the
// worker never allocates: everything it touches lives in a Slot allocated up
// front by the calling thread, and all string building happens on the caller's
// side after the worker has signalled completion.
// --------------------------------------------------------------------------
class NameResolver {
public:
    enum class Result { Ok, Failed, NotDisk, TimedOut, Cancelled };

    NameResolver() { Start(); }
    ~NameResolver() { Stop(); }
    NameResolver(const NameResolver&) = delete;
    NameResolver& operator=(const NameResolver&) = delete;

    // Looks up the NT name of `dup`, a handle owned by THIS process. The
    // resolver takes ownership of `dup` and closes it here, on the calling
    // thread, also after a timeout: the worker never closes it, so a copy of
    // a lock never outlives the lookup. Only disk files are named; pipes and
    // devices report NotDisk without a name query (that query is what hangs).
    // Setting `cancel` (if given) ends the wait within kCancelPollMs.
    Result Resolve(HANDLE dup, std::wstring& name, DWORD timeoutMs,
                   const std::atomic<bool>* cancel = nullptr) {
        if (!slot_) {
            CloseHandle(dup);
            return Result::Failed;
        }
        slot_->req = dup;
        SetEvent(slot_->start);
        Result late = Result::TimedOut;
        for (DWORD waited = 0;;) {
            const DWORD slice = (std::min)(kCancelPollMs, timeoutMs - waited);
            if (WaitForSingleObject(slot_->done, slice) == WAIT_OBJECT_0)
                break;
            waited += slice;
            if (cancel && *cancel)
                late = Result::Cancelled;
            else if (waited < timeoutMs)
                continue;
            Abandon();
            Start();
            // Safe even if the worker is still stuck in the query: the kernel
            // keeps its own reference for that, and the worker never uses the
            // value again. Closing releases what the copy holds of the file.
            CloseHandle(dup);
            return late;
        }
        CloseHandle(dup);
        auto r = static_cast<Result>(slot_->status);
        if (r == Result::Ok) {
            auto* oni = reinterpret_cast<OBJECT_NAME_INFORMATION_X*>(slot_->buf);
            if (oni->Name.Buffer && oni->Name.Length)
                name.assign(oni->Name.Buffer, oni->Name.Length / sizeof(wchar_t));
            else
                r = Result::Failed;
        }
        return r;
    }

private:
    struct Slot {
        HANDLE start = nullptr;
        HANDLE done = nullptr;
        HANDLE req = nullptr;
        PFN_NtQueryObject query = nullptr;
        volatile LONG status = 0;
        volatile bool stop = false;
        // Object names are UNICODE_STRINGs, so they never exceed 64 KB.
        alignas(8) BYTE buf[sizeof(OBJECT_NAME_INFORMATION_X) + 0x10000];
    };

    Slot* slot_ = nullptr;
    HANDLE thread_ = nullptr;

    void Start() {
        auto* s = new Slot;
        s->start = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        s->done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        s->query = NtApi::Get().NtQueryObject;
        thread_ = (s->start && s->done && s->query)
                      ? CreateThread(nullptr, 0, &NameResolver::ThreadProc, s,
                                     0, nullptr)
                      : nullptr;
        if (!thread_) {
            FreeSlot(s);
            s = nullptr;
        }
        slot_ = s;
    }

    void Stop() {
        if (!thread_)
            return;
        slot_->stop = true;
        SetEvent(slot_->start);
        if (WaitForSingleObject(thread_, 1000) != WAIT_OBJECT_0)
            Abandon();
        else
            Retire(true);
    }

    // Kill a worker stuck on a handle (Resolve then closes the handle).
    void Abandon() {
        TerminateThread(thread_, 0);
        // A thread stuck in the kernel may take long to die; its slot is then
        // leaked rather than waited for.
        Retire(WaitForSingleObject(thread_, 100) == WAIT_OBJECT_0);
    }

    // Drop the current worker. Its slot is freed only once the thread is known
    // to be gone; otherwise it could still write into it, so it is leaked.
    void Retire(bool threadGone) {
        CloseHandle(thread_);
        thread_ = nullptr;
        if (threadGone)
            FreeSlot(slot_);
        slot_ = nullptr;
    }

    static void FreeSlot(Slot* s) {
        if (!s)
            return;
        if (s->start) CloseHandle(s->start);
        if (s->done) CloseHandle(s->done);
        delete s;
    }

    // Runs on the worker. Must not allocate (see the class comment).
    static DWORD WINAPI ThreadProc(LPVOID p) {
        auto* s = static_cast<Slot*>(p);
        for (;;) {
            WaitForSingleObject(s->start, INFINITE);
            if (s->stop)
                return 0;
            HANDLE h = s->req;
            LONG st = static_cast<LONG>(Result::Failed);
            if (GetFileType(h) != FILE_TYPE_DISK) {
                st = static_cast<LONG>(Result::NotDisk);
            } else {
#ifdef UNLOCKERX_TEST_HOOKS
                if (g_beforeNameQuery)
                    g_beforeNameQuery(h);
#endif
                ULONG retLen = 0;
                if (NT_SUCCESS(s->query(h, ObjectNameInformationX, s->buf,
                                        sizeof(s->buf), &retLen)))
                    st = static_cast<LONG>(Result::Ok);
            }
            s->status = st;
            SetEvent(s->done);
        }
    }
};

// A handle on the process behind `dupCapable` (opened with PROCESS_DUP_HANDLE)
// that can read its times and image name. Duplicating the process's own
// pseudo-handle out of it gives one: as Windows documents, PROCESS_DUP_HANDLE
// is as good as full access. Null if that fails too.
HANDLE HandleVia(HANDLE dupCapable, DWORD access) {
    HANDLE q = nullptr;
    if (!dupCapable ||
        !DuplicateHandle(dupCapable, GetCurrentProcess(), GetCurrentProcess(), &q,
                         access, FALSE, 0))
        return nullptr;
    return q;
}

HANDLE QueryHandleVia(HANDLE dupCapable) {
    return HandleVia(dupCapable, PROCESS_QUERY_LIMITED_INFORMATION);
}

// Open an owner to copy its handles: with query rights if they are granted,
// otherwise with PROCESS_DUP_HANDLE alone. Null if neither is.
HANDLE OpenOwner(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, pid);
    return h ? h : OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
}

// Creation time of the process `h` from OpenOwner, even one opened without
// query rights; 0 if it cannot be read.
ULONGLONG StartTimeOf(HANDLE h) {
    ULONGLONG start = util::ProcessStartTime(h);
    if (!start) {
        HANDLE q = QueryHandleVia(h);
        start = util::ProcessStartTime(q);
        if (q)
            CloseHandle(q);
    }
    return start;
}

// Cache of opened owner processes (PROCESS_DUP_HANDLE) keyed by PID, with the
// creation time captured when the process was opened.
class ProcCache {
public:
    struct Entry {
        HANDLE    h = nullptr;
        ULONGLONG start = 0;
    };

    const Entry& Get(DWORD pid) {
        auto it = map_.find(pid);
        if (it != map_.end())
            return it->second;
        Entry e;
        e.h = OpenOwner(pid);
        e.start = StartTimeOf(e.h);
        return map_[pid] = e; // a null handle caches the failure too
    }

    ~ProcCache() {
        for (auto& kv : map_)
            if (kv.second.h)
                CloseHandle(kv.second.h);
    }

private:
    std::map<DWORD, Entry> map_;
};

// Image path and creation time of a process, either of which may be empty/0,
// and whether it is critical to Windows (false if unknown).
void ProcessIdentity(DWORD pid, std::wstring& path, ULONGLONG& start,
                     bool& critical) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) { // maybe only handles may be copied: see QueryHandleVia
        HANDLE dup = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid);
        h = QueryHandleVia(dup);
        if (dup)
            CloseHandle(dup);
    }
    if (!h)
        return;
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = _countof(buf);
    if (QueryFullProcessImageNameW(h, 0, buf, &sz))
        path.assign(buf, sz);
    start = util::ProcessStartTime(h);
    BOOL isCritical = FALSE;
    critical = IsProcessCritical(h, &isCritical) && isCritical;
    CloseHandle(h);
}

std::wstring BaseName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

ULONGLONG FileTimeToU64(const FILETIME& ft) {
    return (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// Find the global object-type index of File objects: `probe` is a file handle
// this process opened BEFORE the snapshot was taken, so it is in the table.
bool FindFileTypeIndex(PSYSTEM_HANDLE_INFORMATION_EX info, DWORD selfPid,
                       HANDLE probe, USHORT& fileTypeIndex) {
    for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
        const auto& e = info->Handles[i];
        if (e.UniqueProcessId == selfPid && (HANDLE)e.HandleValue == probe) {
            fileTypeIndex = e.ObjectTypeIndex;
            return true;
        }
    }
    return false;
}

HANDLE OpenProbe() {
    wchar_t selfPath[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, selfPath, _countof(selfPath));
    return CreateFileW(selfPath, FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, 0, nullptr);
}

// `targetNt` is the NT path of the target. For a folder, a handle matches if it
// names the folder itself or anything below it.
std::vector<LockInfo> ScanHandles(const std::wstring& targetNt, bool isDir,
                                  std::wstring* err, ScanStats& stats,
                                  ScanControl* control) {
    std::vector<LockInfo> result;
    const NtApi& nt = NtApi::Get();
    if (!nt.Ok()) {
        if (err) *err = T(Str::NoHandleApi);
        return result;
    }

    // The probe must exist before the snapshot so it shows up in it.
    HANDLE probe = OpenProbe();

    // Snapshot all system handles (grow the buffer until it fits).
    std::vector<BYTE> buf(1 << 20);
    NTSTATUS st;
    for (;;) {
        ULONG retLen = 0;
        st = nt.NtQuerySystemInformation(SystemExtendedHandleInformation,
                                         buf.data(), (ULONG)buf.size(), &retLen);
        if (st == STATUS_INFO_LENGTH_MISMATCH) {
            buf.resize(buf.size() * 2);
            continue;
        }
        break;
    }
    if (!NT_SUCCESS(st)) {
        if (probe != INVALID_HANDLE_VALUE)
            CloseHandle(probe);
        if (err) {
            wchar_t code[16];
            swprintf_s(code, L"0x%08X", (unsigned)st);
            *err = T(Str::HandleListFailed, { code });
        }
        return result;
    }

    auto* info = reinterpret_cast<PSYSTEM_HANDLE_INFORMATION_EX>(buf.data());
    DWORD selfPid = GetCurrentProcessId();

    USHORT fileTypeIndex = 0;
    if (probe != INVALID_HANDLE_VALUE) {
        stats.fileTypeKnown =
            FindFileTypeIndex(info, selfPid, probe, fileTypeIndex);
        CloseHandle(probe);
    }

    // "\Device\HarddiskVolume3\dir" -> base without a trailing separator, and
    // the prefix every child path starts with. For a volume root the base is
    // the volume device itself and the prefix is "\Device\HarddiskVolume3\".
    std::wstring base = targetNt;
    while (!base.empty() && base.back() == L'\\')
        base.pop_back();
    const std::wstring childPrefix = base + L"\\";
    // A handle to one of the object's streams ("file.txt:extra") holds the
    // object too: it cannot be deleted or moved while that is open.
    const std::wstring streamPrefix = base + L":";

    auto candidate = [&](const SYSTEM_HANDLE_TABLE_ENTRY_INFO_EX& e) {
        return e.UniqueProcessId != selfPid &&
               (!stats.fileTypeKnown || e.ObjectTypeIndex == fileTypeIndex);
    };
    if (control) {
        size_t total = 0;
        for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i)
            total += candidate(info->Handles[i]) ? 1 : 0;
        control->total = total;
    }

    ProcCache procs;
    NameResolver resolver;
    HANDLE self = GetCurrentProcess();

    for (ULONG_PTR i = 0; i < info->NumberOfHandles; ++i) {
        const auto& e = info->Handles[i];
        if (!candidate(e))
            continue;
        if (control) {
            if (control->cancel)
                break;
            ++control->done;
        }

        const ProcCache::Entry& owner = procs.Get((DWORD)e.UniqueProcessId);
        if (!owner.h)
            continue;

        HANDLE dup = nullptr;
        NTSTATUS dst = nt.NtDuplicateObject(owner.h, (HANDLE)e.HandleValue, self,
                                            &dup, 0, 0, DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(dst) || !dup)
            continue;

        std::wstring ntName;
        ++stats.namesQueried;
        auto r = resolver.Resolve(dup, ntName, kNameTimeoutMs,
                                  control ? &control->cancel : nullptr);
        if (r == NameResolver::Result::TimedOut)
            ++stats.timeouts;
        if (r != NameResolver::Result::Ok)
            continue;

        bool match = util::IEquals(ntName, base) ||
                     util::IStartsWith(ntName, streamPrefix) ||
                     (isDir && util::IStartsWith(ntName, childPrefix));
        if (!match)
            continue;

        LockInfo li;
        li.pid = (DWORD)e.UniqueProcessId;
        li.startTime = owner.start;
        li.handleValue = e.HandleValue;
        li.lockedNtPath = ntName;
        if (!util::NtPathToDosPath(ntName, li.lockedPath))
            li.lockedPath = ntName;
        li.source = LockSource::Handle;
        result.push_back(std::move(li));
    }
    return result;
}

void AddRestartManager(const std::wstring& target,
                       std::vector<LockInfo>& items) {
    DWORD session = 0;
    WCHAR key[CCH_RM_SESSION_KEY + 1] = {};
    if (RmStartSession(&session, 0, key) != ERROR_SUCCESS)
        return;

    // The long form: in the usual one Restart Manager drops a trailing dot or
    // space of the name and lists the holders of the neighbour "x" for "x ".
    const std::wstring longTarget = util::LongPath(target);
    LPCWSTR files[1] = { longTarget.c_str() };
    if (RmRegisterResources(session, 1, files, 0, nullptr, 0, nullptr) !=
        ERROR_SUCCESS) {
        RmEndSession(session);
        return;
    }

    // More processes may open the file between asking for the count and for
    // the list; then ask again with room for them (a few times at most).
    UINT nProcInfoNeeded = 0, nProcInfo = 0;
    DWORD reboot = 0;
    std::vector<RM_PROCESS_INFO> procInfo;
    DWORD r = ERROR_MORE_DATA;
    for (int attempt = 0; attempt < 5 && r == ERROR_MORE_DATA; ++attempt) {
        nProcInfo = (UINT)procInfo.size();
        r = RmGetList(session, &nProcInfoNeeded, &nProcInfo,
                      procInfo.empty() ? nullptr : procInfo.data(), &reboot);
        if (r == ERROR_MORE_DATA)
            procInfo.resize(nProcInfoNeeded + 4);
    }
    if (r == ERROR_SUCCESS)
        procInfo.resize(nProcInfo);
    if (r == ERROR_SUCCESS) {
        for (UINT i = 0; i < nProcInfo; ++i) {
            DWORD pid = procInfo[i].Process.dwProcessId;
            std::wstring friendly = procInfo[i].strAppName;
            bool merged = false;
            for (auto& it : items) {
                if (it.pid == pid) {
                    if (it.appFriendly.empty())
                        it.appFriendly = friendly;
                    it.source = LockSource::Both;
                    merged = true;
                }
            }
            if (!merged) {
                LockInfo li;
                li.pid = pid;
                li.startTime = FileTimeToU64(procInfo[i].Process.ProcessStartTime);
                li.appFriendly = friendly;
                li.source = LockSource::RestartManager;
                items.push_back(std::move(li));
            }
        }
    }
    RmEndSession(session);
}

} // namespace

std::vector<LockInfo> FindLockers(const std::wstring& targetIn,
                                  std::wstring* err, ScanStats* stats,
                                  ScanControl* control) {
    ScanStats localStats;
    ScanStats& st = stats ? *stats : localStats;
    st = ScanStats{};

    // No trailing separator, except for a drive root like "C:\".
    const std::wstring target = util::TrimSeparators(util::GetFullPath(targetIn));

    // A link as the target (a junction, a symbolic link) is the object itself:
    // its own name is matched, not what it points to, and nothing "inside" it
    // counts. Deleting it removes only the link, so the locks behind it are
    // not its locks.
    //
    // Handles report NT paths, so compare in that form. FinalNtPath resolves
    // short names, SUBST drives and mount points to what handles report. A
    // network target is named from its path instead (NetworkNtPath): every
    // question asked of the server is a round trip, so the target is looked
    // at once (EntryAttributes) and neither opened nor given to Restart
    // Manager, which cannot see the server's holders anyway; local holders
    // of the network file are found by their handles.
    std::wstring targetNt;
    const bool network = util::NetworkNtPath(target, targetNt);
    st.network = network;
    bool isLink, isDir;
    if (network) {
        DWORD attrs = 0, tag = 0;
        const bool known = util::EntryAttributes(target, attrs, tag);
        isLink = known && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
                 IsReparseTagNameSurrogate(tag);
        isDir = known && !isLink && (attrs & FILE_ATTRIBUTE_DIRECTORY);
    } else {
        isLink = util::IsLink(target);
        isDir = !isLink && util::IsDirectory(target);
        targetNt = util::FinalNtPath(target, isLink);
        if (targetNt.empty())
            targetNt = util::DosPathToNtPath(target);
    }

    std::vector<LockInfo> items;
    if (control && control->cancel)
        return items;
    if (!targetNt.empty())
        items = ScanHandles(targetNt, isDir, err, st, control);
    else if (err)
        *err = T(Str::DeviceUnknown);
    if (control && control->cancel)
        return items; // incomplete anyway; skip the rest
    if (!isLink && !network) // Restart Manager would follow the link
        AddRestartManager(target, items);

    // Fill in image name/path (and any missing start time) for every PID.
    struct Identity {
        std::wstring path;
        ULONGLONG start = 0;
        bool critical = false;
    };
    std::map<DWORD, Identity> idCache;
    for (auto& it : items) {
        auto cit = idCache.find(it.pid);
        if (cit == idCache.end()) {
            Identity id;
            ProcessIdentity(it.pid, id.path, id.start, id.critical);
            cit = idCache.emplace(it.pid, std::move(id)).first;
        }
        it.processPath = cit->second.path;
        it.critical = cit->second.critical;
        if (!it.startTime)
            it.startTime = cit->second.start;
        it.processName = it.processPath.empty()
                             ? L"(pid " + std::to_wstring(it.pid) + L")"
                             : BaseName(it.processPath);
    }
    return items;
}

#ifdef UNLOCKERX_TEST_HOOKS
void (*g_beforeCloseHandle)(const LockInfo& li) = nullptr;
void (*g_beforeFinalClose)(const LockInfo& li, bool ownerStopped) = nullptr;
void (*g_whileStopping)() = nullptr;
#endif

namespace {

// Do two handles refer to the same kernel object? CompareObjectHandles
// (Windows 10) lives in kernelbase.dll, which the SDK has no import library
// for; without it nothing counts as the same, so nothing is closed.
bool SameObject(HANDLE a, HANDLE b) {
    using Fn = BOOL(WINAPI*)(HANDLE, HANDLE);
    static const Fn compare = reinterpret_cast<Fn>(GetProcAddress(
        GetModuleHandleW(L"kernelbase.dll"), "CompareObjectHandles"));
    return compare && compare(a, b);
}

// Is `owner` (with PROCESS_DUP_HANDLE) critical to Windows, or can that not
// be told? Either way it is treated as critical.
bool CriticalOrUnknown(HANDLE owner) {
    HANDLE q = QueryHandleVia(owner);
    BOOL critical = TRUE;
    const bool known = q && IsProcessCritical(q, &critical);
    if (q)
        CloseHandle(q);
    return !known || critical;
}

// The owner `owner` (with PROCESS_DUP_HANDLE) stopped for the last check and
// the close of one of its handles, so that it cannot close the handle and get
// the same value for another file in between; restarted when this goes out of
// scope. A process critical to Windows (or one whose criticality is unknown)
// is never stopped: if UnlockerX died meanwhile it would stay stopped, and
// with it the system. Stopped() is false then, or if stopping failed.
class StoppedProcess {
public:
    StoppedProcess(HANDLE owner, DWORD pid) {
#ifdef UNLOCKERX_TEST_NO_STOP // a harness build that shows the race
        return;
#endif
        const NtApi& nt = NtApi::Get();
        if (!nt.NtSuspendProcess || !nt.NtResumeProcess || CriticalOrUnknown(owner))
            return;
        h_ = HandleVia(owner, PROCESS_SUSPEND_RESUME);
        if (h_ && !NT_SUCCESS(nt.NtSuspendProcess(h_))) {
            CloseHandle(h_);
            h_ = nullptr;
        }
        if (h_ && !WaitUntilStopped(pid, kStopTimeoutMs))
            timedOut_ = true; // resumed all the same when this goes
    }
    ~StoppedProcess() {
        if (h_) {
            NtApi::Get().NtResumeProcess(h_);
            CloseHandle(h_);
        }
    }
    StoppedProcess(const StoppedProcess&) = delete;
    StoppedProcess& operator=(const StoppedProcess&) = delete;

    bool Stopped() const { return h_ != nullptr && !timedOut_; }
    // Asked to stop, but some thread had not stopped in time: the owner may
    // still be running, so the last check would not hold until the close.
    bool TimedOut() const { return timedOut_; }

private:
    static constexpr DWORD kStopTimeoutMs = 2000;
    HANDLE h_ = nullptr;
    bool timedOut_ = false;

    // Signalled by the waiting thread; shared with it, since it may outlive
    // the wait (a thread that never stops keeps it waiting).
    struct StopWait {
        HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~StopWait() {
            if (done)
                CloseHandle(done);
        }
    };

    // Stopping is asynchronous: a thread stops only on its way out of the
    // system call it is in. Asking a thread for its context waits until it
    // has really stopped - with no limit, so it is asked on a thread of its
    // own and waited for at most `ms`.
    static bool WaitUntilStopped(DWORD pid, DWORD ms) {
        auto w = std::make_shared<StopWait>();
        if (!w->done)
            return false;
        try {
            std::thread([w, pid] {
#ifdef UNLOCKERX_TEST_HOOKS
                if (g_whileStopping)
                    g_whileStopping();
#endif
                AskEveryThread(pid);
                SetEvent(w->done);
            }).detach();
        } catch (...) {
            return false;
        }
        return WaitForSingleObject(w->done, ms) == WAIT_OBJECT_0;
    }

    static void AskEveryThread(DWORD pid) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return;
        THREADENTRY32 te{ sizeof(te) };
        for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != pid)
                continue;
            HANDLE t = OpenThread(THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
            if (!t)
                continue;
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL;
            GetThreadContext(t, &ctx);
            CloseHandle(t);
        }
        CloseHandle(snap);
    }
};

} // namespace

CloseResult CloseLock(const LockInfo& li, std::wstring* err) {
    const NtApi& nt = NtApi::Get();
    if (!nt.Ok() || !li.handleValue || li.lockedNtPath.empty())
        return CloseResult::Stale;
    if (!li.startTime) // no way to tell it is the scanned instance
        return CloseResult::Unverified;

    // One handle on the owner for everything below: it pins the process
    // instance, so a later process reusing the PID is never touched.
    HANDLE owner = OpenOwner(li.pid);
    if (!owner) {
        if (err)
            *err = T(Str::ProcessUnavailable, { util::FormatError(GetLastError()) });
        return CloseResult::Failed;
    }
    const ULONGLONG start = StartTimeOf(owner);
    if (!start) {
        CloseHandle(owner);
        return CloseResult::Unverified;
    }
    // Never a handle of a process Windows cannot do without: the windows do
    // not offer these locks (IsUnreleasable), and this holds whoever asks.
    if (CriticalOrUnknown(owner)) {
        CloseHandle(owner);
        return CloseResult::Critical;
    }
    const HANDLE self = GetCurrentProcess();
    const HANDLE value = reinterpret_cast<HANDLE>(li.handleValue);
    CloseResult result = CloseResult::Stale;
    HANDLE kept = nullptr; // our copy of the checked object, held to the end
    if (start == li.startTime &&
        NT_SUCCESS(nt.NtDuplicateObject(owner, value, self, &kept, 0, 0,
                                        DUPLICATE_SAME_ACCESS)) &&
        kept) {
        // The resolver closes the copy it is given, so it gets a second one.
        HANDLE probe = nullptr;
        NameResolver resolver;
        std::wstring name;
        bool same = DuplicateHandle(self, kept, self, &probe, 0, FALSE,
                                    DUPLICATE_SAME_ACCESS) &&
                    resolver.Resolve(probe, name, kNameTimeoutMs) ==
                        NameResolver::Result::Ok &&
                    util::IEquals(name, li.lockedNtPath);
#ifdef UNLOCKERX_TEST_HOOKS
        if (same && g_beforeCloseHandle)
            g_beforeCloseHandle(li);
#endif
        // Right before closing: the value must still name the very object
        // that was checked. Meanwhile the owner may have closed it and got
        // the same value for another file; `kept` keeps the checked object
        // alive, so a new one can never compare equal to it. The owner is
        // stopped from here to the close (unless critical), so it cannot do
        // that between this check and the close either.
        std::optional<StoppedProcess> stopped;
        if (same)
            stopped.emplace(owner, li.pid);
        if (stopped && stopped->TimedOut()) {
            // Not known to be stopped: the check below would not hold to the
            // close, so the handle is left alone (review question 4).
            same = false;
            result = CloseResult::Failed;
            if (err)
                *err = T(Str::ProcessNotStopped);
        }
        HANDLE now = nullptr;
        if (same &&
            NT_SUCCESS(nt.NtDuplicateObject(owner, value, self, &now, 0, 0,
                                            DUPLICATE_SAME_ACCESS)) &&
            now) {
            same = SameObject(kept, now);
            CloseHandle(now);
        } else {
            same = false;
        }
#ifdef UNLOCKERX_TEST_HOOKS
        if (same && g_beforeFinalClose)
            g_beforeFinalClose(li, stopped && stopped->Stopped());
#endif
        if (same) {
            // DUPLICATE_CLOSE_SOURCE closes the handle in the owner; the copy
            // it makes for us is closed right away.
            HANDLE closed = nullptr;
            if (DuplicateHandle(owner, value, self, &closed, 0, FALSE,
                                DUPLICATE_CLOSE_SOURCE)) {
                if (closed)
                    CloseHandle(closed);
                result = CloseResult::Closed;
            } else {
                if (err)
                    *err = util::FormatError(GetLastError());
                result = CloseResult::Failed;
            }
        }
        stopped.reset(); // the owner runs again
        CloseHandle(kept);
    }
    CloseHandle(owner);
    return result;
}
