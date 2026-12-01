// main.cpp — UnlockerX: a modern, driver-free file unlocker (Win32/C++).
//
// The UI follows the original Unlocker: the object comes from the command line
// (Explorer's context menu) or a browse dialog; if something locks it, one
// window lists the locks with an action picker and Kill/Unlock/Unlock all/Quit,
// otherwise a small prompt offers the action anyway. After unlocking, the
// chosen action runs at once; if it fails, it can be deferred to the next boot.
#include <windows.h>
#include <commctrl.h>
#include <oleacc.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "resource.h"
#include "LockFinder.h"
#include "Unlocker.h"
#include "ActionFlow.h"
#include "FileActions.h"
#include "ShellIntegration.h"
#include "strings.h"
#include "theme.h"
#include "Unelevated.h"
#include "util.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")

// System-menu commands: below 0xF000, low 4 bits clear.
constexpr UINT kSysRegister = 0x0110;
constexpr UINT kSysUnregister = 0x0120;
constexpr UINT kSysLangWindows = 0x0130; // the "Язык (Language)" submenu
constexpr UINT kSysLangRu = 0x0140;
constexpr UINT kSysLangEn = 0x0150;

// Posted on WM_DPICHANGED: redo the content-based layout once the dialog
// manager has rescaled the font and controls for the new DPI.
constexpr UINT kRelayout = WM_APP + 1;

static const wchar_t kAppName[] = L"UnlockerX";

static HINSTANCE g_hInst = nullptr;
static std::wstring g_target;          // the file or folder being unlocked
static std::vector<LockInfo> g_locks;  // current scan result for g_target
static PathIdentity g_targetId;        // g_target and its folders at the first scan
static bool g_debugPrivilege = false;  // SeDebugPrivilege enabled at start

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
// Like MessageBox (MB_OK or MB_YESNO, an MB_ICON* flag, MB_DEFBUTTON2), but
// in our own dialog so it follows the light/dark theme. Defined below.
static int ShowMessage(HWND owner, const std::wstring& text, const wchar_t* title,
                       UINT type);

static void Info(HWND owner, const std::wstring& text) {
    ShowMessage(owner, text, T(Str::TitleDone), MB_OK | MB_ICONINFORMATION);
}

static void Error(HWND owner, const std::wstring& text) {
    ShowMessage(owner, text, T(Str::TitleError), MB_OK | MB_ICONERROR);
}

static bool Ask(HWND owner, const std::wstring& text) {
    return ShowMessage(owner, text, kAppName, MB_YESNO | MB_ICONQUESTION) == IDYES;
}

// The texts of a dialog's controls (the templates in app.rc have none);
// controls the dialog does not have are skipped.
static void SetTexts(HWND dlg, std::initializer_list<std::pair<int, Str>> texts) {
    for (const auto& t : texts)
        if (HWND c = GetDlgItem(dlg, t.first))
            SetWindowTextW(c, T(t.second));
}

static std::wstring BaseOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

// The shell's tree has no TVS_LINESATROOT, so the root (the desktop) gets no
// expand button and sits flush against the border. With it, the root lines up
// like Explorer's navigation pane.
static BOOL CALLBACK IndentTreeRoot(HWND child, LPARAM) {
    wchar_t cls[32];
    if (GetClassNameW(child, cls, _countof(cls)) && !lstrcmpiW(cls, WC_TREEVIEWW)) {
        SetWindowLongPtrW(child, GWL_STYLE,
                          GetWindowLongPtrW(child, GWL_STYLE) | TVS_LINESATROOT);
        InvalidateRect(child, nullptr, TRUE);
    }
    return TRUE;
}

#ifdef UNLOCKERX_PREVIEW
// Tests: the item for `path` built folder by folder, as the tree does when
// it is clicked through (parsing the whole path stops at MAX_PATH).
static LPITEMIDLIST ItemForPath(const std::wstring& path) {
    IShellFolder* desk = nullptr;
    if (FAILED(SHGetDesktopFolder(&desk)))
        return nullptr;
    size_t pos = path.find(L'\\');
    std::wstring root = path.substr(0, pos == std::wstring::npos ? path.size() : pos + 1);
    LPITEMIDLIST full = nullptr;
    IShellFolder* cur = nullptr;
    if (SUCCEEDED(desk->ParseDisplayName(nullptr, nullptr, &root[0], nullptr, &full,
                                         nullptr)))
        desk->BindToObject(full, nullptr, IID_IShellFolder, (void**)&cur);
    desk->Release();
    while (cur && pos != std::wstring::npos && pos + 1 < path.size()) {
        const size_t next = path.find(L'\\', pos + 1);
        std::wstring part = path.substr(pos + 1, next == std::wstring::npos
                                                     ? std::wstring::npos
                                                     : next - pos - 1);
        pos = next;
        LPITEMIDLIST rel = nullptr;
        IShellFolder* child = nullptr;
        if (FAILED(cur->ParseDisplayName(nullptr, nullptr, &part[0], nullptr, &rel,
                                         nullptr))) {
            cur->Release();
            cur = nullptr;
            break;
        }
        cur->BindToObject(rel, nullptr, IID_IShellFolder, (void**)&child);
        LPITEMIDLIST joined = ILCombine(full, rel);
        CoTaskMemFree(full);
        CoTaskMemFree(rel);
        full = joined;
        cur->Release();
        cur = child;
    }
    if (cur)
        cur->Release();
    return full;
}
#endif

static int CALLBACK BrowseCallback(HWND dlg, UINT msg, LPARAM, LPARAM) {
    if (msg == BFFM_INITIALIZED) {
        EnumChildWindows(dlg, IndentTreeRoot, 0);
        theme::ApplyForeign(dlg);
#ifdef UNLOCKERX_PREVIEW
        // Tests: start with this path selected (e.g. a very deep folder).
        wchar_t select[2048];
        if (GetEnvironmentVariableW(L"UNLOCKERX_PICK_SELECT", select, _countof(select)))
            if (LPITEMIDLIST item = ItemForPath(select)) {
                SendMessageW(dlg, BFFM_SETSELECTIONW, FALSE, (LPARAM)item);
                CoTaskMemFree(item);
            }
#endif
    }
    return 0;
}

// Shell browse dialog for a folder, or (with `includeFiles`) a file or folder.
static std::wstring BrowseFor(HWND owner, const wchar_t* title,
                              bool includeFiles) {
    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.lpfn = BrowseCallback;
    bi.ulFlags = BIF_NEWDIALOGSTYLE |
                 (includeFiles ? BIF_BROWSEINCLUDEFILES | BIF_NONEWFOLDERBUTTON
                               : BIF_RETURNONLYFSDIRS);
    // The shell loads third-party extensions into this (elevated) process for
    // the folder tree: they get no SeDebugPrivilege while it is open.
    if (g_debugPrivilege)
        util::EnablePrivilege(SE_DEBUG_NAME, false);
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (g_debugPrivilege)
        util::EnablePrivilege(SE_DEBUG_NAME, true);
    if (!pidl)
        return L"";
    // Not SHGetPathFromIDList: its MAX_PATH buffer turns a deeper choice into
    // nothing, as if the dialog had been cancelled.
    std::vector<wchar_t> buf(32768);
    std::wstring out;
    if (SHGetPathFromIDListEx(pidl, buf.data(), (DWORD)buf.size(), GPFIDL_DEFAULT))
        out = buf.data();
    else
        Error(owner, T(Str::PickedPathFailed));
    CoTaskMemFree(pidl);
    return out;
}

static const wchar_t* PickTitle(bool target) {
    return T(target ? Str::PickTarget : Str::PickFolder);
}

// Pick the object (`target`) or the folder to move it into. Elevated, the
// picker runs in a copy of UnlockerX that is not (see Unelevated.h), so the
// shell extensions it loads never get administrator rights. If that copy
// cannot be started (no Explorer), no picker is shown at all: the user is
// told why (decided with the user, 2026-10-26).
static std::wstring PickPath(HWND owner, bool target) {
#ifdef UNLOCKERX_PREVIEW
    // Tests and window shots: answer at once, here as in the copy.
    wchar_t autoPick[2048];
    if (!IsElevated() &&
        GetEnvironmentVariableW(target ? L"UNLOCKERX_PICK_AUTO"
                                       : L"UNLOCKERX_PICK_AUTO_FOLDER",
                                autoPick, _countof(autoPick)))
        return autoPick;
#endif
    if (!IsElevated())
        return BrowseFor(owner, PickTitle(target), target);
    // The copy's picker gets no owner: a process that is not elevated cannot
    // own its window to an elevated one (the picker would close at once).
    // `owner` stays disabled meanwhile instead. It speaks our language, which
    // its user's own choice (HKCU) need not be.
    const std::wstring args = std::wstring(target ? L"--pick-target" : L"--pick-folder") +
                              L" --lang " + lang::Code(lang::Current());
    std::wstring out, err;
    UnelevatedResult r = UnelevatedResult::Unavailable;
#ifdef UNLOCKERX_PREVIEW
    // Tests: as if Explorer were not running.
    if (GetEnvironmentVariableW(L"UNLOCKERX_NO_EXPLORER", nullptr, 0))
        err = T(Str::ExplorerNotRunning);
    else
#endif
        r = RunUnelevated(args, owner, out, &err);
    if (r == UnelevatedResult::Ok)
        return out;
    if (r == UnelevatedResult::Unavailable)
        Error(owner, T(Str::PickerFailed, { err }));
    return L"";
}

// The copy PickPath starts: "--pick-target [--lang <code>] <pipe>" or the
// same with "--pick-folder". Shows the picker and sends the choice (empty:
// cancelled).
static int RunPicker(int argc, wchar_t** argv) {
    const bool target = !lstrcmpW(argv[1], L"--pick-target");
    const std::wstring pipe = argv[argc - 1];
    lang::Init(argc >= 5 && !lstrcmpW(argv[2], L"--lang") ? argv[3] : L"");
    std::wstring path;
#ifdef UNLOCKERX_PREVIEW
    // Tests: answer at once with this path, and note how this copy runs.
    wchar_t buf[2048];
    if (GetEnvironmentVariableW(L"UNLOCKERX_PICK_LOG", buf, _countof(buf))) {
        FILE* log = nullptr;
        // UNLOCKERX_PICK_LOG_VAR=<name>: also note whether that variable of
        // the elevated side reached this copy (it must not, finding 22).
        wchar_t name[256];
        int seen = -1;
        if (GetEnvironmentVariableW(L"UNLOCKERX_PICK_LOG_VAR", name, _countof(name)))
            seen = GetEnvironmentVariableW(name, nullptr, 0) ? 1 : 0;
        if (!_wfopen_s(&log, buf, L"a, ccs=UTF-8") && log) {
            fwprintf(log, L"picker pid=%lu elevated=%d var=%d\n", GetCurrentProcessId(),
                     IsElevated() ? 1 : 0, seen);
            fclose(log);
        }
    }
    if (GetEnvironmentVariableW(target ? L"UNLOCKERX_PICK_AUTO"
                                       : L"UNLOCKERX_PICK_AUTO_FOLDER",
                                buf, _countof(buf))) {
        const bool sent = WriteToElevated(pipe, buf);
        // UNLOCKERX_PICK_EXIT_DELAY=<ms>: hang on the way out after answering
        // (as an Explorer extension might); the elevated side must not wait.
        wchar_t delay[32];
        if (GetEnvironmentVariableW(L"UNLOCKERX_PICK_EXIT_DELAY", delay, _countof(delay)))
            Sleep((DWORD)_wtoi(delay));
        return sent ? 0 : 1;
    }
#endif
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    theme::Init();
    if (SUCCEEDED(com))
        path = BrowseFor(nullptr, PickTitle(target), target);
    const bool sent = WriteToElevated(pipe, path);
    if (SUCCEEDED(com))
        CoUninitialize();
    return sent ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Actions on the object
// ---------------------------------------------------------------------------

// Rename dialog: g_nameIn is the initial text, g_nameOut the accepted name.
static std::wstring g_nameIn, g_nameOut;

// The name box is as tall as the buttons; a single-line edit would draw its
// text at the top. It is a multiline edit kept to one line (no wrap; Enter
// still presses OK, line breaks fail the name check), whose text area is
// put in the middle here, and again after a DPI change.
static void CenterEditText(HWND edit) {
    RECT rc{}, area{};
    GetClientRect(edit, &rc);
    SendMessageW(edit, EM_GETRECT, 0, (LPARAM)&area);
    HDC dc = GetDC(edit);
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(edit, WM_GETFONT, 0, 0));
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(edit, dc);
    area.top = (rc.bottom - tm.tmHeight) / 2;
    area.bottom = area.top + tm.tmHeight;
    SendMessageW(edit, EM_SETRECT, 0, (LPARAM)&area);
}

static INT_PTR CALLBACK RenameProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR themed;
    if (theme::HandleMessage(dlg, msg, wp, lp, themed))
        return themed;
    switch (msg) {
        case WM_DPICHANGED: // the dialog manager rescales first, then we
            PostMessageW(dlg, kRelayout, 0, 0);
            break;
        case kRelayout:
            CenterEditText(GetDlgItem(dlg, IDC_NAME));
            return TRUE;
        case WM_INITDIALOG: {
            SetWindowTextW(dlg, T(Str::RenameTitle));
            SetTexts(dlg, { { IDOK, Str::BtnOk }, { IDCANCEL, Str::BtnCancel } });
            theme::Apply(dlg);
            CenterEditText(GetDlgItem(dlg, IDC_NAME));
            SetDlgItemTextW(dlg, IDC_NAME, g_nameIn.c_str());
            // Like Explorer: preselect the name without its extension.
            size_t dot = g_nameIn.find_last_of(L'.');
            int end = (dot == std::wstring::npos || dot == 0 ||
                       util::IsDirectory(g_target))
                          ? -1
                          : (int)dot;
            HWND edit = GetDlgItem(dlg, IDC_NAME);
            SetFocus(edit);
            SendMessageW(edit, EM_SETSEL, 0, end);
            return FALSE; // focus set by hand
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {
                // The whole text (no fixed buffer cutting it short); a name
                // that will not do keeps the dialog open with the reason.
                HWND edit = GetDlgItem(dlg, IDC_NAME);
                std::wstring name(GetWindowTextLengthW(edit) + 1, L'\0');
                name.resize(GetWindowTextW(edit, &name[0], (int)name.size()));
                if (name != g_nameIn) {
                    std::wstring bad = BadNameReason(name);
                    if (!bad.empty()) {
                        Error(dlg, bad);
                        SetFocus(edit);
                        SendMessageW(edit, EM_SETSEL, 0, -1);
                        return TRUE;
                    }
                }
                g_nameOut = name;
                EndDialog(dlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wp) == IDCANCEL) {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

// "name (PID n)", one process per line, for the questions and messages.
static std::wstring ProcessList(const std::map<DWORD, const LockInfo*>& procs) {
    std::wstring out;
    for (const auto& kv : procs)
        out += (out.empty() ? L"" : L"\n") + kv.second->processName + L" (PID " +
               std::to_wstring(kv.first) + L")";
    return out;
}

// After an operation failed: if the object is in use, offer to run it at the
// next boot instead; any other cause (no rights, a bad name...) a reboot does
// not fix, so just say why. `blocked` says why the next boot is not offered
// even so. Returns true if it was scheduled.
template <class Schedule>
static bool OfferReboot(HWND owner, Str failed, const std::wstring& err, bool inUse,
                        Str question, Schedule schedule,
                        const std::wstring& blocked = L"") {
    std::wstring why = T(failed, { err });
    if (inUse) {
        // Locks that are never released: say who holds it, so the next boot
        // offered below makes sense (see UnreleasableHolders).
        const Unreleasable held = UnreleasableHolders(g_locks);
        if (!held.critical.empty())
            why += L"\n\n" + T(Str::HeldByCritical, { ProcessList(held.critical) });
        if (held.system)
            why += L"\n\n" + std::wstring(T(Str::HeldBySystem));
    }
    if (!inUse || !blocked.empty()) {
        Error(owner, why + (inUse ? L"\n\n" + blocked : L""));
        return false;
    }
    if (!Ask(owner, why + L"\n\n" + T(question)))
        return false;
    std::wstring err2;
    if (schedule(&err2)) {
        Info(owner, T(Str::Scheduled));
        return true;
    }
    Error(owner, T(Str::ScheduleFailed, { err2 }));
    return false;
}

// Right before an action: the object and the folders above it must still be
// the ones of the first scan, and the folders stay put while `guard` lives
// (see PathGuard; decided with the user, 2026-11-26). Says why if not.
static bool HoldTarget(HWND owner, PathGuard& guard) {
    std::wstring why;
    if (guard.Hold(g_targetId, &why))
        return true;
    Error(owner, why);
    return false;
}

// Rename or move the object to `dst`. An existing `dst` (other than the object
// itself, e.g. a case-only rename) is replaced only after asking. `done` is
// the message shown on success. Returns true when the window should close, as
// PerformAction.
static bool MoveObject(HWND owner, const std::wstring& dst, const std::wstring& done,
                       Str failed, Str question) {
    bool replace = false;
    if (NeedsReplaceQuestion(g_target, dst)) {
        if (ShowMessage(owner, T(Str::AskReplace, { dst }), kAppName,
                        MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
            return false;
        replace = true;
    }
    std::wstring err;
    bool inUse = false;
    bool moved;
    {
        PathGuard guard;
        if (!HoldTarget(owner, guard))
            return true; // not the object that was scanned: nothing to retry
        moved = MovePath(g_target, dst, false, replace, &err, &inUse);
    }
    if (moved) {
        Info(owner, done);
        return true;
    }
    // As for a delete at boot: the paths are resolved again at boot, so it is
    // not offered if others could swap a folder above the object or the
    // destination (decided with the user, 2026-10-26).
    std::wstring blocked;
    if (inUse) {
        std::wstring where = SwappableFolder(g_target, false);
        if (where.empty())
            where = SwappableFolder(dst, false);
        if (!where.empty())
            blocked = T(Str::MoveBootBlocked, { where });
    }
    return OfferReboot(owner, failed, err, inUse, question, [&](std::wstring* e) {
        PathGuard guard;
        return guard.Hold(g_targetId, e) && MovePath(g_target, dst, true, replace, e);
    }, blocked);
}

// "Delete" asks nothing, except for a folder Windows relies on, and refuses a
// volume root (see GateForDelete). Returns true to go ahead.
static bool ConfirmDelete(HWND owner) {
    switch (GateForDelete(ProtectedFolderKind(g_target))) {
        case DeleteGate::Go:
            return true;
        case DeleteGate::Refuse:
            Error(owner, T(Str::RootNotDeleted, { g_target }));
            return false;
        case DeleteGate::Ask:
        default:
            return ShowMessage(owner, T(Str::AskDeleteSystem, { g_target }), kAppName,
                               MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES;
    }
}

// Run `action` on the object. Returns true when the window should close (done
// or scheduled for the next boot), false when the user cancelled or declined,
// so they can try something else, e.g. kill the process still holding it.
// `deleteConfirmed`: the question of ConfirmDelete was asked and answered
// "Yes" already, before unlocking (see AskDeleteBeforeUnlock).
static bool PerformAction(HWND owner, ActionType action, bool deleteConfirmed = false) {
    if (action == ActionType::None)
        return true;
    if (!util::PathExists(g_target)) {
        Error(owner, T(Str::NotFound, { g_target }));
        return true;
    }
    std::wstring err;
    bool inUse = false;
    switch (action) {
        case ActionType::Delete: {
            if (!deleteConfirmed && !ConfirmDelete(owner))
                return false;
            bool deleted;
            {
                PathGuard guard;
                if (!HoldTarget(owner, guard))
                    return true; // not the object that was scanned
                deleted = DeletePath(g_target, false, &err, &inUse);
            }
            if (deleted) {
                Info(owner, T(Str::Deleted));
                return true;
            }
            // The queue is resolved again at boot: not offered if others
            // could redirect it by swapping a folder for a link meanwhile
            // (decided with the user, 2026-10-26).
            std::wstring blocked;
            if (inUse) {
                // Reads the permissions of every folder in a tree: can take
                // a moment for a big one.
                HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
                std::wstring where = SwappableFolder(g_target);
                SetCursor(old);
                if (!where.empty())
                    blocked = T(Str::DeleteBootBlocked, { where });
            }
            return OfferReboot(
                owner, Str::DeleteFailed, err, inUse, Str::AskDeleteAtBoot,
                [](std::wstring* e) {
                    // A tree is queued item by item; a failure half-way does
                    // not undo the rest, so say what will happen anyway.
                    PartialDelete done;
                    PathGuard guard;
                    if (!guard.Hold(g_targetId, e))
                        return false;
                    if (DeletePath(g_target, true, e, nullptr, &done))
                        return true;
                    if (done.queued || done.deletedNow || done.linksRemoved) {
                        *e += L"\n\n" + std::wstring(T(Str::PartialDone));
                        if (done.queued)
                            *e += L"\n" + T(Str::PartialQueued,
                                            { std::to_wstring(done.queued) });
                        if (done.deletedNow)
                            *e += L"\n" + T(Str::PartialDeleted,
                                            { std::to_wstring(done.deletedNow) });
                        if (done.linksRemoved)
                            *e += L"\n" + T(Str::PartialLinks,
                                            { std::to_wstring(done.linksRemoved) });
                    }
                    return false;
                },
                blocked);
        }

        case ActionType::Rename: {
            g_nameIn = BaseOf(g_target);
            g_nameOut.clear();
            if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_RENAME), owner,
                                RenameProc, 0) != IDOK ||
                g_nameOut.empty() || g_nameOut == g_nameIn)
                return false;
            return MoveObject(owner, RenamedPath(g_target, g_nameOut), T(Str::Renamed),
                              Str::RenameFailed, Str::AskRenameAtBoot);
        }

        case ActionType::Move: {
            std::wstring folder = PickPath(owner, false);
            if (folder.empty())
                return false;
            // Say where it went: the folder was picked in another window.
            return MoveObject(owner, MovedPath(g_target, folder),
                              T(Str::Moved, { util::DisplayPath(folder) }),
                              Str::MoveFailed, Str::AskMoveAtBoot);
        }

        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// Shared window setup
// ---------------------------------------------------------------------------
// Title-bar and taskbar icons at the sizes for the window's DPI; called again
// after a DPI change so they stay sharp.
static void SetAppIcons(HWND dlg) {
    const UINT dpi = GetDpiForWindow(dlg);
    auto set = [&](WPARAM which, int metric) {
        int size = GetSystemMetricsForDpi(metric, dpi);
        HICON icon = nullptr;
        LoadIconWithScaleDown(g_hInst, MAKEINTRESOURCEW(IDI_APP), size, size, &icon);
        if (HICON old = (HICON)SendMessageW(dlg, WM_SETICON, which, (LPARAM)icon))
            DestroyIcon(old);
    };
    set(ICON_BIG, SM_CXICON);
    set(ICON_SMALL, SM_CXSMICON);
}

// The icons SetAppIcons gave the window, freed when it is destroyed (the
// window does not own them).
static void FreeAppIcons(HWND dlg) {
    for (WPARAM which : { (WPARAM)ICON_BIG, (WPARAM)ICON_SMALL })
        if (HICON icon = (HICON)SendMessageW(dlg, WM_SETICON, which, 0))
            DestroyIcon(icon);
}

// A window with no owner (a message or the progress before the main window
// exists) gets its own taskbar button, with the application icon.
static void ShowOnTaskbar(HWND dlg) {
    SetWindowLongPtrW(dlg, GWL_EXSTYLE,
                      GetWindowLongPtrW(dlg, GWL_EXSTYLE) | WS_EX_APPWINDOW);
    SetAppIcons(dlg);
}

// A name for screen readers (Narrator). A control without one is named after
// the text before it: the action list would be read as the window's message.
static void SetAccessibleName(HWND control, const wchar_t* name) {
    // CLSID_AccPropServices and PROPID_ACC_NAME (oleacc.h); no import
    // library defines them.
    static const GUID kAccPropServices = {
        0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } };
    static const GUID kAccName = {
        0x608d3df8, 0x8128, 0x4aa7, { 0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91 } };
    IAccPropServices* props = nullptr;
    if (control && SUCCEEDED(CoCreateInstance(kAccPropServices, nullptr,
                                              CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&props)))) {
        props->SetHwndPropStr(control, OBJID_CLIENT, CHILDID_SELF, kAccName, name);
        props->Release();
    }
}

// The "Язык (Language)" submenu of the window menu, the only one there.
static HMENU LanguageMenu(HWND dlg) {
    HMENU sys = GetSystemMenu(dlg, FALSE);
    for (int i = GetMenuItemCount(sys) - 1; i >= 0; --i)
        if (HMENU sub = GetSubMenu(sys, i))
            return sub;
    return nullptr;
}

// Marks the saved choice, English if there is none (not what this run uses:
// "--lang" may differ).
static void CheckLanguageItem(HWND dlg) {
    const std::wstring saved = lang::Saved();
    const UINT id = saved == L"ru"              ? kSysLangRu
                    : saved == lang::kAsWindows ? kSysLangWindows
                                                : kSysLangEn;
    CheckMenuRadioItem(LanguageMenu(dlg), kSysLangWindows, kSysLangEn, id,
                       MF_BYCOMMAND);
}

static void InitWindow(HWND dlg) {
    SetWindowTextW(dlg, kAppName);
    SetAppIcons(dlg);
    SetTexts(dlg, { { IDC_KILL, Str::BtnKill },
                    { IDC_UNLOCK, Str::BtnUnlock },
                    { IDC_UNLOCK_ALL, Str::BtnUnlockAll },
                    { IDOK, Str::BtnOk },
                    { IDCANCEL, Str::BtnClose } });
    SetAccessibleName(GetDlgItem(dlg, IDC_ACTION), T(Str::AccAction));
    SetAccessibleName(GetDlgItem(dlg, IDC_LIST), T(Str::AccLocks));

    HMENU sys = GetSystemMenu(dlg, FALSE);
    AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sys, MF_STRING, kSysRegister, T(Str::MenuRegister));
    AppendMenuW(sys, MF_STRING, kSysUnregister, T(Str::MenuUnregister));
    HMENU language = CreatePopupMenu();
    AppendMenuW(language, MF_STRING, kSysLangWindows, T(Str::MenuLangWindows));
    AppendMenuW(language, MF_STRING, kSysLangRu, T(Str::MenuLangRu));
    AppendMenuW(language, MF_STRING, kSysLangEn, T(Str::MenuLangEn));
    AppendMenuW(sys, MF_POPUP, (UINT_PTR)language, T(Str::MenuLanguage));
    CheckLanguageItem(dlg);

    HWND combo = GetDlgItem(dlg, IDC_ACTION);
    for (Str a : { Str::ActNone, Str::ActDelete, Str::ActRename, Str::ActMove })
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)T(a));
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

// Before the Explorer entry is added: if others could put another program
// where this one lies, say so and ask, "No" by default (decided with the
// user, 2026-11-26). Returns true to go ahead.
static bool ConfirmShellPlace(HWND owner) {
    wchar_t exe[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(nullptr, exe, _countof(exe));
    const std::wstring where = len && len < _countof(exe) ? OthersCanReplace(exe) : L"?";
    return where.empty() ||
           ShowMessage(owner, T(Str::AskShellUnsafe, { where }), kAppName,
                       MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES;
}

static bool HandleSysCommand(HWND dlg, WPARAM wp) {
    std::wstring err;
    const UINT id = (UINT)(wp & 0xFFF0);
    switch (id) {
        case kSysRegister: {
            if (!ConfirmShellPlace(dlg))
                return true;
            if (!RegisterShell(&err)) {
                Error(dlg, T(Str::ShellAddFailed, { err }));
                return true;
            }
            // The entry runs the exe from where it is now (e.g. Downloads).
            wchar_t exe[MAX_PATH * 2];
            GetModuleFileNameW(nullptr, exe, _countof(exe));
            Info(dlg, T(Str::ShellAdded, { exe }));
            return true;
        }
        case kSysUnregister:
            if (UnregisterShell(&err))
                Info(dlg, T(Str::ShellRemoved));
            else
                Error(dlg, T(Str::ShellRemoveFailed, { err }));
            return true;
        case kSysLangWindows:
        case kSysLangRu:
        case kSysLangEn: {
            // Kept for the next start: the windows are laid out for this one.
            const wchar_t* code = id == kSysLangRu   ? L"ru"
                                  : id == kSysLangEn ? L"en"
                                                     : lang::kAsWindows;
            if (const long r = lang::Save(code)) {
                Error(dlg, util::FormatError((DWORD)r));
                return true;
            }
            CheckLanguageItem(dlg);
            if (lang::FromSaved(code) != lang::Current())
                Info(dlg, T(Str::LanguageNextStart));
            return true;
        }
    }
    return false;
}

static ActionType SelectedAction(HWND dlg) {
    LRESULT i = SendDlgItemMessageW(dlg, IDC_ACTION, CB_GETCURSEL, 0, 0);
    return i == CB_ERR ? ActionType::None : static_cast<ActionType>(i);
}

// ---------------------------------------------------------------------------
// Main window: the list of locks
// ---------------------------------------------------------------------------

// --- Layout helpers: windows are sized to their content -------------------

// Dialog units to pixels for this dialog's font and DPI.
struct Dlu {
    RECT base;
    explicit Dlu(HWND dlg) : base{ 0, 0, 4, 8 } { MapDialogRect(dlg, &base); }
    int X(int d) const { return MulDiv(d, base.right, 4); }
    int Y(int d) const { return MulDiv(d, base.bottom, 8); }
};

static std::wstring TextOf(HWND h) {
    std::wstring s(GetWindowTextLengthW(h) + 1, L'\0');
    s.resize(GetWindowTextW(h, &s[0], (int)s.size()));
    return s;
}

// Size of `text` in the dialog font; wrapped at `wrapWidth` if non-zero, the
// way a static with SS_EDITCONTROL wraps (long paths break mid-word).
static SIZE MeasureText(HWND dlg, const std::wstring& text, int wrapWidth = 0) {
    HDC dc = GetDC(dlg);
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0));
    RECT r{ 0, 0, wrapWidth, 0 };
    DrawTextW(dc, text.c_str(), (int)text.size(), &r,
              DT_CALCRECT | DT_NOPREFIX |
                  (wrapWidth ? DT_WORDBREAK | DT_EDITCONTROL : 0));
    SelectObject(dc, old);
    ReleaseDC(dlg, dc);
    return { r.right - r.left, r.bottom - r.top };
}

// Spacing shared by the layouts. Buttons take the height of the closed action
// picker so the bottom row lines up; without one, the same height from the
// font.
struct Metrics {
    int margin, marginV, gap, rowH;
    explicit Metrics(HWND dlg) {
        Dlu u(dlg);
        margin = u.X(7);
        marginV = u.Y(7);
        gap = u.X(4);
        if (HWND combo = GetDlgItem(dlg, IDC_ACTION)) {
            RECT r;
            GetWindowRect(combo, &r);
            rowH = r.bottom - r.top;
        } else {
            rowH = MeasureText(dlg, L"Ag").cy + u.Y(6);
        }
    }
};

static int ButtonWidth(HWND dlg, int id) {
    Dlu u(dlg);
    int text = MeasureText(dlg, TextOf(GetDlgItem(dlg, id))).cx;
    return (std::max)(u.X(44), text + u.X(16));
}

static int ComboWidth(HWND dlg) {
    HWND combo = GetDlgItem(dlg, IDC_ACTION);
    int widest = 0;
    int n = (int)SendMessageW(combo, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < n; ++i) {
        wchar_t item[64];
        if (SendMessageW(combo, CB_GETLBTEXTLEN, i, 0) < _countof(item)) {
            SendMessageW(combo, CB_GETLBTEXT, i, (LPARAM)item);
            widest = (std::max)(widest, (int)MeasureText(dlg, item).cx);
        }
    }
    return widest + GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(dlg)) +
           Dlu(dlg).X(12);
}

static void Place(HWND dlg, int id, int x, int y, int w, int h) {
    SetWindowPos(GetDlgItem(dlg, id), nullptr, x, y, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

// Outer size of the dialog for a client area of `w` x `h`.
static SIZE WindowSizeFor(HWND dlg, int w, int h) {
    RECT r{ 0, 0, w, h };
    AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongPtrW(dlg, GWL_STYLE), FALSE,
                             (DWORD)GetWindowLongPtrW(dlg, GWL_EXSTYLE),
                             GetDpiForWindow(dlg));
    return { r.right - r.left, r.bottom - r.top };
}

static RECT WorkArea(HWND dlg) {
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(dlg, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

// Give the dialog a client area of `w` x `h`, centred over its owner window
// (or its monitor), and kept on screen. With `keepPos` (after a DPI change)
// the top-left corner stays where it is instead.
static void FitWindow(HWND dlg, int w, int h, bool keepPos = false) {
    SIZE s = WindowSizeFor(dlg, w, h);
    RECT work = WorkArea(dlg);
    RECT around = work;
    HWND owner = GetWindow(dlg, GW_OWNER);
    if (keepPos)
        GetWindowRect(dlg, &around);
    else if (owner && IsWindowVisible(owner))
        GetWindowRect(owner, &around);
    int x = keepPos ? (int)around.left
                    : (int)around.left + (around.right - around.left - s.cx) / 2;
    int y = keepPos ? (int)around.top
                    : (int)around.top + (around.bottom - around.top - s.cy) / 2;
    x = (std::max)((int)work.left, (std::min)(x, (int)work.right - (int)s.cx));
    y = (std::max)((int)work.top, (std::min)(y, (int)work.bottom - (int)s.cy));
    SetWindowPos(dlg, nullptr, x, y, s.cx, s.cy, SWP_NOZORDER | SWP_NOACTIVATE);
}

// --- Message box that follows the theme ------------------------------------

struct MessageArgs {
    std::wstring text;
    const wchar_t* title;
    UINT type;
    bool YesNo() const { return (type & MB_TYPEMASK) == MB_YESNO; }
};

static LPCWSTR MessageIcon(UINT type) {
    switch (type & MB_ICONMASK) {
        case MB_ICONERROR: return IDI_ERROR;
        case MB_ICONWARNING: return IDI_WARNING;
        case MB_ICONQUESTION: return IDI_QUESTION;
        default: return IDI_INFORMATION;
    }
}

// The standard icon for `type` at the size for the dialog's current DPI.
static void SetMessageIcon(HWND dlg, UINT type) {
    int size = GetSystemMetricsForDpi(SM_CXICON, GetDpiForWindow(dlg));
    HICON icon = nullptr;
    LoadIconWithScaleDown(nullptr, MessageIcon(type), size, size, &icon);
    HICON old = (HICON)SendDlgItemMessageW(dlg, IDC_MSG_ICON, STM_SETICON,
                                           (WPARAM)icon, 0);
    if (old)
        DestroyIcon(old);
}

// Icon and text on top (text centred against the icon when short), buttons
// right-aligned below.
static void LayoutMessage(HWND dlg, const MessageArgs& a, bool keepPos = false) {
    Metrics m(dlg);
    Dlu u(dlg);
    const int icon = GetSystemMetricsForDpi(SM_CXICON, GetDpiForWindow(dlg));
    const int textX = m.margin + icon + u.X(7);
    const std::vector<int> ids =
        a.YesNo() ? std::vector<int>{ IDYES, IDNO } : std::vector<int>{ IDOK };

    int buttonsW = -m.gap;
    for (int id : ids)
        buttonsW += ButtonWidth(dlg, id) + m.gap;
    int textW = (std::min)((int)MeasureText(dlg, a.text).cx, u.X(260));
    textW = (std::max)(textW, buttonsW - (textX - m.margin));
    const int textH = MeasureText(dlg, a.text, textW).cy;
    const int contentH = (std::max)(icon, textH);

    Place(dlg, IDC_MSG_ICON, m.margin, m.marginV + (contentH - icon) / 2, icon,
          icon);
    Place(dlg, IDC_MSG_TEXT, textX, m.marginV + (contentH - textH) / 2, textW,
          textH);
    const int clientW = textX + textW + m.margin;
    const int y = m.marginV + contentH + u.Y(10);
    int x = clientW - m.margin;
    for (int i = (int)ids.size() - 1; i >= 0; --i) {
        int w = ButtonWidth(dlg, ids[i]);
        x -= w;
        Place(dlg, ids[i], x, y, w, m.rowH);
        x -= m.gap;
    }
    FitWindow(dlg, clientW, y + m.rowH + m.marginV, keepPos);
}

static INT_PTR CALLBACK MessageProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR themed;
    if (theme::HandleMessage(dlg, msg, wp, lp, themed))
        return themed;
    auto* a = reinterpret_cast<MessageArgs*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
        case WM_INITDIALOG: {
            a = reinterpret_cast<MessageArgs*>(lp);
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            SetWindowTextW(dlg, a->title);
            if (!GetWindow(dlg, GW_OWNER)) // e.g. an error before any window
                ShowOnTaskbar(dlg);
            SetDlgItemTextW(dlg, IDC_MSG_TEXT, a->text.c_str());
            SetTexts(dlg, { { IDOK, Str::BtnOk },
                            { IDYES, Str::BtnYes },
                            { IDNO, Str::BtnNo } });
            SetMessageIcon(dlg, a->type);

            ShowWindow(GetDlgItem(dlg, IDOK), a->YesNo() ? SW_HIDE : SW_SHOW);
            ShowWindow(GetDlgItem(dlg, IDYES), a->YesNo() ? SW_SHOW : SW_HIDE);
            ShowWindow(GetDlgItem(dlg, IDNO), a->YesNo() ? SW_SHOW : SW_HIDE);
            int def = !a->YesNo() ? IDOK
                      : (a->type & MB_DEFMASK) == MB_DEFBUTTON2 ? IDNO
                                                                : IDYES;
            SendMessageW(dlg, DM_SETDEFID, def, 0);

            theme::Apply(dlg);
            LayoutMessage(dlg, *a);
            SetFocus(GetDlgItem(dlg, def));
            MessageBeep(a->type & MB_ICONMASK);
            return FALSE; // focus set by hand
        }
        case WM_DPICHANGED: // the dialog manager rescales first, then we
            PostMessageW(dlg, kRelayout, 0, 0);
            break;
        case kRelayout:
            if (a) {
                SetMessageIcon(dlg, a->type);
                LayoutMessage(dlg, *a, true);
            }
            return TRUE;
        case WM_DESTROY:
            if (HICON icon = (HICON)SendDlgItemMessageW(dlg, IDC_MSG_ICON,
                                                        STM_SETICON, 0, 0))
                DestroyIcon(icon);
            FreeAppIcons(dlg);
            break;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDOK:
                case IDYES:
                case IDNO:
                    EndDialog(dlg, LOWORD(wp));
                    return TRUE;
                case IDCANCEL: // Esc or the close button: the safe answer
                    EndDialog(dlg, a && a->YesNo() ? IDNO : IDOK);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static int ShowMessage(HWND owner, const std::wstring& text, const wchar_t* title,
                       UINT type) {
    MessageArgs a{ text, title, type };
    return (int)DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_MESSAGE), owner,
                                MessageProc, (LPARAM)&a);
}

// --- Work with a progress window --------------------------------------------

// Scans and unlocking run on a worker thread, so the window keeps answering
// (Windows offers to close a window that does not, and closing UnlockerX
// while it holds an owner stopped would leave that stopped). Work that
// finishes within kShowAfterMs never shows a window; longer work gets the
// progress window, which cancels it when closed.
constexpr DWORD kShowAfterMs = 300;
constexpr UINT_PTR kProgressTimer = 1;
constexpr UINT kProgressTickMs = 50;

struct WorkJob {
    ScanControl control;       // progress, and the cancel the window sets
    HANDLE finished = nullptr; // manual-reset event, set when the work is done
    HANDLE thread = nullptr;   // the worker, to cancel its blocking I/O
};

struct ScanJob : WorkJob {
    std::wstring target;
    std::vector<LockInfo> result;
    std::wstring err;
    // With `check`, the worker first makes sure the target can be reached
    // (on a dead network that alone takes ~10 s) and scans only if so.
    bool check = false;
    util::PathState state = util::PathState::Exists;
    DWORD stateCode = ERROR_SUCCESS;
};

static void RunScan(ScanJob& job) {
    if (job.check) {
        job.state = util::CheckPath(job.target, &job.stateCode);
        if (job.state != util::PathState::Exists || job.control.cancel)
            return;
    }
#ifdef UNLOCKERX_PREVIEW
    // UNLOCKERX_SCAN_DELAY=<ms>: a fake slow phase that fills the bar before
    // the real scan, to see (and cancel) the progress window.
    wchar_t delay[16];
    if (GetEnvironmentVariableW(L"UNLOCKERX_SCAN_DELAY", delay, _countof(delay))) {
        const int steps = (std::max)(1, _wtoi(delay) / 50);
        job.control.total = steps;
        for (int i = 0; i < steps && !job.control.cancel; ++i) {
            Sleep(50);
            ++job.control.done;
        }
        job.control.done = 0;
    }
#endif
    try {
        job.result = FindLockers(job.target, &job.err, nullptr, &job.control);
    } catch (const std::exception&) {
        job.result.clear();
        job.err = T(Str::OutOfMemory);
    }
}

// Closing the handles of the picked locks ("Unlock", "Unlock all"), one by
// one; a cancel stops it between two handles. CloseLock stops the owner only
// for the close of one handle and lets it run again before returning, so a
// cancel never leaves an owner stopped.
struct UnlockJob : WorkJob {
    std::vector<LockInfo> locks; // copies: the worker never touches g_locks
    std::vector<CloseResult> results;
    std::vector<std::wstring> errors;
};

static void RunUnlock(UnlockJob& job) {
    job.control.total = job.locks.size();
#ifdef UNLOCKERX_PREVIEW
    // Window shots and checks: UNLOCKERX_UNLOCK_DELAY=<ms> before each handle,
    // to see (and cancel) the progress window; UNLOCKERX_FORCE_UNVERIFIED: as
    // if the owner's start time were unknown.
    wchar_t delay[16] = L"";
    GetEnvironmentVariableW(L"UNLOCKERX_UNLOCK_DELAY", delay, _countof(delay));
    const bool unverified =
        GetEnvironmentVariableW(L"UNLOCKERX_FORCE_UNVERIFIED", nullptr, 0) != 0;
#endif
    for (const LockInfo& li : job.locks) {
        if (job.control.cancel)
            break;
        std::wstring e;
        CloseResult r = CloseResult::Failed;
#ifdef UNLOCKERX_PREVIEW
        Sleep(_wtoi(delay));
        if (unverified)
            r = CloseResult::Unverified;
        else
#endif
        try {
            // CloseLock re-checks the lock, and refuses an owner that turns
            // out to be critical; either is left to the rescan.
            r = CloseLock(li, &e);
        } catch (const std::exception&) {
            e = T(Str::OutOfMemory);
        }
        job.results.push_back(r);
        job.errors.push_back(std::move(e));
        ++job.control.done;
    }
}

static void LayoutProgress(HWND dlg, bool keepPos = false) {
    Metrics m(dlg);
    Dlu u(dlg);
    // The bar keeps the original's proportions; there is nothing to fit.
    const int barW = u.X(137), barH = u.Y(12);
    Place(dlg, IDC_PROGRESS, m.margin, m.marginV, barW, barH);
    FitWindow(dlg, 2 * m.margin + barW, 2 * m.marginV + barH, keepPos);
}

static INT_PTR CALLBACK ProgressProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR themed;
    if (theme::HandleMessage(dlg, msg, wp, lp, themed))
        return themed;
    auto* job = reinterpret_cast<WorkJob*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
        case WM_INITDIALOG:
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            if (!GetWindow(dlg, GW_OWNER)) // the first scan, before any window
                ShowOnTaskbar(dlg);
            theme::Apply(dlg);
            LayoutProgress(dlg);
            SetTimer(dlg, kProgressTimer, kProgressTickMs, nullptr);
            return TRUE;
        case WM_TIMER:
            if (wp != kProgressTimer || !job)
                break;
            if (WaitForSingleObject(job->finished, 0) == WAIT_OBJECT_0) {
                KillTimer(dlg, kProgressTimer);
                EndDialog(dlg, 0);
            } else if (size_t total = job->control.total) {
                HWND bar = GetDlgItem(dlg, IDC_PROGRESS);
                SendMessageW(bar, PBM_SETRANGE32, 0, (LPARAM)total);
                SendMessageW(bar, PBM_SETPOS, (WPARAM)job->control.done.load(), 0);
            }
            return TRUE;
        case WM_DPICHANGED: // the dialog manager rescales first, then we
            PostMessageW(dlg, kRelayout, 0, 0);
            break;
        case kRelayout:
            LayoutProgress(dlg, true);
            return TRUE;
        case WM_DESTROY:
            FreeAppIcons(dlg);
            break;
        case WM_COMMAND:
            if (LOWORD(wp) == IDCANCEL && job) {
                // The worker stops at its next handle; the timer then closes
                // the window. A wait on a dead network ends at once.
                job->control.cancel = true;
                if (job->thread)
                    CancelSynchronousIo(job->thread);
                SendDlgItemMessageW(dlg, IDC_PROGRESS, PBM_SETSTATE, PBST_PAUSED, 0);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

// Input that piled up while the UI thread waited for the work (e.g. a second
// click on "Unlock") must not act on the new result.
static void DropQueuedInput() {
    MSG m;
    while (PeekMessageW(&m, nullptr, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE)) {
    }
    while (PeekMessageW(&m, nullptr, WM_MOUSEFIRST, WM_MOUSELAST, PM_REMOVE)) {
    }
}

// Run `work(job)` on a worker thread, with the progress window over `owner`
// if it takes a while; returns once the work is done (or stopped, after a
// cancel: job.control.cancel). Without a thread to spare, the work runs right
// here, with no window and so no cancel.
template <class Job>
static void RunWithProgress(HWND owner, Job& job, void (*work)(Job&)) {
    job.finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::thread worker;
    if (job.finished) {
        try {
            worker = std::thread([&job, work] {
                work(job);
                SetEvent(job.finished);
            });
        } catch (const std::system_error&) {
            // no thread to spare: below
        }
    }
    if (worker.joinable()) {
        job.thread = worker.native_handle();
        if (WaitForSingleObject(job.finished, kShowAfterMs) != WAIT_OBJECT_0)
            DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_PROGRESS), owner,
                            ProgressProc, (LPARAM)static_cast<WorkJob*>(&job));
        worker.join();
    } else {
        work(job);
    }
    SetCursor(old);
    if (job.finished)
        CloseHandle(job.finished);
    job.finished = nullptr;
    job.thread = nullptr;
    DropQueuedInput();
}

// Scan `target` for locks, with a progress window over `owner` if it takes a
// while. Returns false if the user cancelled; `out` is then left untouched.
// With `state`, the target's reachability is checked first, on the worker as
// well (see ScanJob); `out` is filled only if it exists.
static bool ScanWithProgress(HWND owner, const std::wstring& target,
                             std::vector<LockInfo>& out, std::wstring* err,
                             util::PathState* state = nullptr,
                             DWORD* stateCode = nullptr) {
    ScanJob job;
    job.target = target;
    job.check = state != nullptr;
    RunWithProgress(owner, job, RunScan);

    if (job.control.cancel)
        return false;
    if (state) {
        *state = job.state;
        if (stateCode)
            *stateCode = job.stateCode;
        if (job.state != util::PathState::Exists)
            return true;
    }
    out = std::move(job.result);
#ifdef UNLOCKERX_PREVIEW
    // Window shots: as if every owner were critical to Windows (so nothing
    // gets released).
    if (GetEnvironmentVariableW(L"UNLOCKERX_FORCE_CRITICAL", nullptr, 0))
        for (LockInfo& li : out)
            li.critical = true;
#endif
    if (err)
        *err = job.err;
    return true;
}

// --- Main window layout ----------------------------------------------------

static const int kMainButtons[] = { IDC_KILL, IDC_UNLOCK, IDC_UNLOCK_ALL,
                                    IDCANCEL };
constexpr int kMaxVisibleRows = 12; // taller lists scroll

// Action picker on the left, buttons on the right, with some air between.
static int BottomRowWidth(HWND dlg, const Metrics& m) {
    int w = ComboWidth(dlg) + Dlu(dlg).X(12);
    for (int id : kMainButtons)
        w += ButtonWidth(dlg, id) + m.gap;
    return w - m.gap;
}

// The last column (the locked path) takes whatever width is left, so
// the list has no empty strip on the right.
static void FitLastColumn(HWND dlg) {
    HWND list = GetDlgItem(dlg, IDC_LIST);
    RECT cr;
    GetClientRect(list, &cr);
    int others = 0;
    for (int i = 0; i < 3; ++i)
        others += ListView_GetColumnWidth(list, i);
    int last = (std::max)(Dlu(dlg).X(60), (int)cr.right - others);
    ListView_SetColumnWidth(list, 3, last);
}

// The list fills the window above the bottom row.
static void LayoutMain(HWND dlg) {
    RECT rc;
    GetClientRect(dlg, &rc);
    Metrics m(dlg);
    const int W = rc.right, H = rc.bottom;
    const int y = H - m.marginV - m.rowH;
    Place(dlg, IDC_ACTION, m.margin, y, ComboWidth(dlg), Dlu(dlg).Y(120));
    int x = W - m.margin;
    for (int i = _countof(kMainButtons) - 1; i >= 0; --i) {
        int w = ButtonWidth(dlg, kMainButtons[i]);
        x -= w;
        Place(dlg, kMainButtons[i], x, y, w, m.rowH);
        x -= m.gap;
    }
    Place(dlg, IDC_LIST, m.margin, m.marginV, W - 2 * m.margin,
          y - 2 * m.marginV);
    FitLastColumn(dlg);
    InvalidateRect(dlg, nullptr, TRUE);
}

// Size the main window to its content: columns as wide as their text (paths
// capped), the list as tall as its rows (up to kMaxVisibleRows). Also redone
// after a DPI change, when column widths are still in the old DPI's pixels.
static void SizeMainToContent(HWND dlg, bool keepPos = false) {
    HWND list = GetDlgItem(dlg, IDC_LIST);
    Metrics m(dlg);
    const UINT dpi = GetDpiForWindow(dlg);
    const int sbW = GetSystemMetricsForDpi(SM_CXVSCROLL, dpi);
    const int sbH = GetSystemMetricsForDpi(SM_CYHSCROLL, dpi);

    // At most 90% of the screen, and no wider than ~1000 px at 100% scaling
    // however long the paths are; the last column grows if the user widens.
    RECT work = WorkArea(dlg);
    SIZE frame = WindowSizeFor(dlg, 0, 0); // title bar and borders
    const int maxClientW = (std::min)(
        (int)(work.right - work.left) * 9 / 10 - (int)frame.cx, Dlu(dlg).X(580));
    const int maxClientH = (int)(work.bottom - work.top) * 9 / 10 - (int)frame.cy;

    // Columns as wide as their content; each path column at most ~45%.
    const int pathCap = (maxClientW - 2 * m.margin) * 45 / 100;
    for (int i = 0; i < 3; ++i)
        ListView_SetColumnWidth(list, i, LVSCW_AUTOSIZE_USEHEADER);
    // (LVSCW_AUTOSIZE_USEHEADER on the last column would fill the control.)
    ListView_SetColumnWidth(list, 3, LVSCW_AUTOSIZE);
    int last = (std::max)(ListView_GetColumnWidth(list, 3),
                          ListView_GetStringWidth(list, T(Str::ColLockedPath)) +
                              Dlu(dlg).X(12));
    ListView_SetColumnWidth(list, 0,
                            (std::min)(ListView_GetColumnWidth(list, 0), pathCap));
    last = (std::min)(last, pathCap);
    int columns = last;
    for (int i = 0; i < 3; ++i)
        columns += ListView_GetColumnWidth(list, i);

    // List frame, without any scroll bars it currently shows.
    RECT wr, cr;
    GetWindowRect(list, &wr);
    GetClientRect(list, &cr);
    int frameW = (wr.right - wr.left) - cr.right;
    int frameH = (wr.bottom - wr.top) - cr.bottom;
    LONG_PTR style = GetWindowLongPtrW(list, GWL_STYLE);
    if (style & WS_VSCROLL)
        frameW -= sbW;
    if (style & WS_HSCROLL)
        frameH -= sbH;

    // Row 0 starts right below the header.
    int count = ListView_GetItemCount(list);
    int rows = (std::max)(1, (std::min)(count, kMaxVisibleRows));
    RECT item{};
    ListView_GetItemRect(list, 0, &item, LVIR_BOUNDS);
    int listW = columns + frameW + (count > rows ? sbW : 0);
    int listH = item.top + rows * (item.bottom - item.top) + frameH;

    int clientW = (std::max)(listW, BottomRowWidth(dlg, m)) + 2 * m.margin;
    int clientH = 3 * m.marginV + listH + m.rowH;
    FitWindow(dlg, (std::min)(clientW, maxClientW), (std::min)(clientH, maxClientH),
              keepPos);
}

static void InitColumns(HWND dlg) {
    HWND list = GetDlgItem(dlg, IDC_LIST);
    const wchar_t* cols[] = { T(Str::ColProcess), T(Str::ColPid), T(Str::ColHandle),
                              T(Str::ColLockedPath) };
    LVCOLUMNW c{};
    c.mask = LVCF_TEXT | LVCF_WIDTH;
    c.cx = 50; // sized to the content later
    for (int i = 0; i < 4; ++i) {
        c.pszText = const_cast<wchar_t*>(cols[i]);
        ListView_InsertColumn(list, i, &c);
    }
    ListView_SetExtendedListViewStyle(list,
                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
}

static void PopulateList(HWND dlg) {
    HWND list = GetDlgItem(dlg, IDC_LIST);
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < g_locks.size(); ++i) {
        const LockInfo& li = g_locks[i];
        std::wstring proc = IsSystemLock(li)          ? T(Str::SystemName)
                            : !li.processPath.empty() ? li.processPath
                            : !li.appFriendly.empty() ? li.appFriendly
                                                      : li.processName;
        std::wstring pid = std::to_wstring(li.pid);
        wchar_t handle[24] = L"—"; // Restart Manager entry: no handle known
        if (li.handleValue)
            swprintf_s(handle, L"0x%llX", (unsigned long long)li.handleValue);
        std::wstring held = li.lockedPath.empty() ? g_target : li.lockedPath;

        LVITEMW it{};
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)i;
        it.pszText = const_cast<wchar_t*>(proc.c_str());
        it.lParam = (LPARAM)i;
        int row = ListView_InsertItem(list, &it);
        ListView_SetItemText(list, row, 1, const_cast<wchar_t*>(pid.c_str()));
        ListView_SetItemText(list, row, 2, handle);
        ListView_SetItemText(list, row, 3, const_cast<wchar_t*>(held.c_str()));
    }
}

static std::vector<size_t> SelectedRows(HWND dlg) {
    HWND list = GetDlgItem(dlg, IDC_LIST);
    std::vector<size_t> out;
    int i = -1;
    while ((i = ListView_GetNextItem(list, i, LVNI_SELECTED)) != -1) {
        LVITEMW it{};
        it.mask = LVIF_PARAM;
        it.iItem = i;
        ListView_GetItem(list, &it);
        out.push_back((size_t)it.lParam);
    }
    return out;
}

// The critical processes among the owners of `locks` (see IsUnreleasable).
static std::map<DWORD, const LockInfo*> CriticalOwners(const std::vector<LockInfo>& locks) {
    std::map<DWORD, const LockInfo*> out;
    for (const LockInfo& li : locks)
        if (li.critical)
            out.emplace(li.pid, &li);
    return out;
}

// The failures of several closes or kills, each told once: the first few, one
// per line, then how many more (all of them would not fit on the screen).
class Failures {
public:
    void Add(const std::wstring& text) {
        if (text.empty())
            return;
        for (const std::wstring& t : texts_)
            if (t == text)
                return;
        texts_.push_back(text);
    }
    std::wstring Text() const {
        constexpr size_t kShown = 8;
        std::wstring out;
        for (size_t i = 0; i < texts_.size() && i < kShown; ++i)
            out += (out.empty() ? L"" : L"\n") + texts_[i];
        if (texts_.size() > kShown)
            out += L"\n" + T(Str::MoreFailures, { std::to_wstring(texts_.size() - kShown) });
        return out;
    }

private:
    std::vector<std::wstring> texts_;
};

// After closing handles or killing processes: rescan, then run the chosen
// action once nothing locks the object any more, or right away when the user
// asked to unlock everything (`proceed`), as the original did. After a
// cancel (`cancelled`), only the list is brought up to date: the user
// stopped, so nothing runs. `deleteConfirmed` as for PerformAction.
static void AfterUnlock(HWND dlg, bool proceed, const std::wstring& lastErr,
                        bool deleteConfirmed = false, bool cancelled = false) {
    std::wstring scanErr;
    if (!ScanWithProgress(dlg, g_target, g_locks, &scanErr)) {
        // Cancelled: keep the old list (acting on it re-checks every handle)
        // and do not run the action on an unknown state.
        if (!lastErr.empty())
            Error(dlg, lastErr);
        return;
    }
    PopulateList(dlg);
    LayoutMain(dlg); // a scroll bar may have come or gone

    if (!lastErr.empty())
        Error(dlg, lastErr);
    if (cancelled)
        return;
    const ActionType action = SelectedAction(dlg);
    switch (NextAfterUnlock(g_locks, proceed, action)) {
        case AfterUnlockStep::KeepWindow:
            break;
        case AfterUnlockStep::Unlocked:
            Info(dlg, T(Str::Unlocked));
            EndDialog(dlg, 0);
            break;
        case AfterUnlockStep::ExplainSystem:
            Error(dlg, T(Str::SystemLock));
            break;
        case AfterUnlockStep::ExplainCritical:
            Error(dlg, T(Str::CriticalLock, { ProcessList(CriticalOwners(g_locks)) }));
            break;
        case AfterUnlockStep::NotAllUnlocked:
            Error(dlg, T(Str::NotAllUnlocked, { std::to_wstring(g_locks.size()) }) +
                           (CriticalOwners(g_locks).empty()
                                ? L""
                                : L"\n\n" + std::wstring(T(Str::NotAllCritical))));
            break;
        case AfterUnlockStep::RunAction:
            if (PerformAction(dlg, action, deleteConfirmed))
                EndDialog(dlg, 0);
            break;
    }
}

static void OnUnlock(HWND dlg, bool all) {
    std::vector<size_t> rows;
    if (all) {
        for (size_t k = 0; k < g_locks.size(); ++k)
            rows.push_back(k);
    } else {
        rows = SelectedRows(dlg);
        if (rows.empty()) {
            Error(dlg, T(Str::SelectLocks));
            return;
        }
    }
    // Locks of System and of processes Windows cannot run without are never
    // released (see IsUnreleasable), and Restart Manager rows have no handle:
    // the plan leaves them out. Picked on their own, they get the reason;
    // with "Unlock all" the rescan below leads to it, or to the action and
    // its offer of the next boot.
    const UnlockPlan plan = PlanUnlock(g_locks, rows);
    if (!all) {
        switch (WhyNothingToClose(plan)) {
            case NothingToClose::No:
                break;
            case NothingToClose::NoHandle:
                Error(dlg, T(Str::NoHandleToClose, { T(Str::BtnKill) }));
                return;
            case NothingToClose::Critical:
                Error(dlg, T(Str::CriticalLock, { ProcessList(plan.critical) }));
                return;
            case NothingToClose::System:
                Error(dlg, T(Str::SystemLock));
                return;
        }
    }
    // A delete of a volume root or a system folder may follow: ask before
    // closing handles all over it, not after.
    bool deleteConfirmed = false;
    if (AskDeleteBeforeUnlock(SelectedAction(dlg), ProtectedFolderKind(g_target))) {
        if (!ConfirmDelete(dlg))
            return;
        deleteConfirmed = true;
    }

    // On a worker, with the progress window and its cancel (see UnlockJob).
    UnlockJob job;
    for (size_t k : plan.closable)
        job.locks.push_back(g_locks[k]);
    if (!job.locks.empty())
        RunWithProgress(dlg, job, RunUnlock);

    Failures failures;
    std::map<DWORD, const LockInfo*> unverified;
    for (size_t i = 0; i < job.results.size(); ++i) {
        const LockInfo& li = g_locks[plan.closable[i]];
        if (job.results[i] == CloseResult::Failed)
            failures.Add(T(Str::UnlockFailed, { std::to_wstring(li.pid), job.errors[i] }));
        else if (job.results[i] == CloseResult::Unverified)
            unverified.emplace(li.pid, &li);
    }
    std::wstring lastErr = failures.Text();
    if (!unverified.empty()) {
        const std::wstring u = T(Str::Unverified, { ProcessList(unverified) });
        lastErr = lastErr.empty() ? u : lastErr + L"\n\n" + u;
    }
    AfterUnlock(dlg, all, lastErr, deleteConfirmed, job.control.cancel);
}

static void OnKill(HWND dlg) {
    // Killing is destructive, so act only on rows the user picked.
    std::vector<size_t> rows = SelectedRows(dlg);
    if (rows.empty()) {
        Error(dlg, T(Str::SelectProcesses));
        return;
    }
    // One entry per process; System and critical processes cannot be ended
    // and are left out.
    const KillPlan plan = PlanKill(g_locks, rows);
    const auto& procs = plan.procs;
    const bool system = plan.skippedSystem;
    if (procs.empty()) {
        Error(dlg, plan.critical.empty()
                       ? std::wstring(T(Str::SystemLock))
                       : T(Str::CriticalLock, { ProcessList(plan.critical) }));
        return;
    }

    std::wstring prompt = T(Str::AskKill, { ProcessList(procs) });
    if (system)
        prompt += L"\n\n" + T(Str::KillSkipsSystem, { T(Str::SystemName) });
    if (!plan.critical.empty())
        prompt += L"\n\n" + T(Str::KillSkipsCritical, { ProcessList(plan.critical) });
    if (ShowMessage(dlg, prompt, kAppName,
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;

    Failures failures;
    for (const auto& kv : procs) {
        std::wstring e;
        if (!TerminateProcessById(kv.first, kv.second->startTime, &e))
            failures.Add(T(Str::KillFailed, { kv.second->processName,
                                              std::to_wstring(kv.first), e }));
    }
    AfterUnlock(dlg, false, failures.Text());
}

static INT_PTR CALLBACK MainProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR themed;
    if (theme::HandleMessage(dlg, msg, wp, lp, themed))
        return themed;
    switch (msg) {
        case WM_INITDIALOG:
            InitWindow(dlg);
            InitColumns(dlg);
            PopulateList(dlg);
            theme::Apply(dlg); // before measuring: themes change metrics
            SizeMainToContent(dlg);
            LayoutMain(dlg);
            return TRUE;
        case WM_SIZE:
            LayoutMain(dlg);
            return TRUE;
        case WM_DPICHANGED: // the dialog manager rescales first, then we
            PostMessageW(dlg, kRelayout, 0, 0);
            break;
        case kRelayout:
            SetAppIcons(dlg);
            SizeMainToContent(dlg, true);
            LayoutMain(dlg);
            return TRUE;
        case WM_DESTROY:
            FreeAppIcons(dlg);
            break;
        case WM_GETMINMAXINFO: {
            if (!GetDlgItem(dlg, IDC_LIST))
                break; // not created yet; dialog units are not known
            // Narrowest: the bottom row fits. Lowest: room for about one row.
            Metrics m(dlg);
            SIZE s = WindowSizeFor(dlg, BottomRowWidth(dlg, m) + 2 * m.margin,
                                   3 * m.marginV + m.rowH + Dlu(dlg).Y(30));
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = s.cx;
            mmi->ptMinTrackSize.y = s.cy;
            return TRUE;
        }
        case WM_SYSCOMMAND:
            if (HandleSysCommand(dlg, wp))
                return TRUE;
            break;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDC_KILL: OnKill(dlg); return TRUE;
                case IDC_UNLOCK: OnUnlock(dlg, false); return TRUE;
                case IDC_UNLOCK_ALL: OnUnlock(dlg, true); return TRUE;
                case IDCANCEL: EndDialog(dlg, 0); return TRUE;
            }
            break;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// "Nothing locks it" window: offer the action anyway
// ---------------------------------------------------------------------------
// Text on top, then the action picker and the buttons; the window is as wide
// as the longer of the two.
static void LayoutNoLock(HWND dlg, bool keepPos = false) {
    Metrics m(dlg);
    Dlu u(dlg);
    std::wstring text = TextOf(GetDlgItem(dlg, IDC_MESSAGE));
    int comboW = ComboWidth(dlg);
    int okW = ButtonWidth(dlg, IDOK), quitW = ButtonWidth(dlg, IDCANCEL);
    int rowW = comboW + u.X(12) + okW + m.gap + quitW;
    int textW = (std::max)(rowW, (std::min)((int)MeasureText(dlg, text).cx,
                                            u.X(280)));
    int textH = MeasureText(dlg, text, textW).cy;

    Place(dlg, IDC_MESSAGE, m.margin, m.marginV, textW, textH);
    int y = m.marginV + textH + m.marginV;
    Place(dlg, IDC_ACTION, m.margin, y, comboW, u.Y(120));
    Place(dlg, IDCANCEL, m.margin + textW - quitW, y, quitW, m.rowH);
    Place(dlg, IDOK, m.margin + textW - quitW - m.gap - okW, y, okW, m.rowH);
    FitWindow(dlg, 2 * m.margin + textW, y + m.rowH + m.marginV, keepPos);
}

static INT_PTR CALLBACK NoLockProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    INT_PTR themed;
    if (theme::HandleMessage(dlg, msg, wp, lp, themed))
        return themed;
    switch (msg) {
        case WM_INITDIALOG:
            InitWindow(dlg);
            SetDlgItemTextW(dlg, IDC_MESSAGE, T(Str::NoLockText));
            theme::Apply(dlg);
            LayoutNoLock(dlg);
            return TRUE;
        case WM_DPICHANGED: // the dialog manager rescales first, then we
            PostMessageW(dlg, kRelayout, 0, 0);
            break;
        case kRelayout:
            SetAppIcons(dlg);
            LayoutNoLock(dlg, true);
            return TRUE;
        case WM_DESTROY:
            FreeAppIcons(dlg);
            break;
        case WM_SYSCOMMAND:
            if (HandleSysCommand(dlg, wp))
                return TRUE;
            break;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case IDOK:
                    if (PerformAction(dlg, SelectedAction(dlg)))
                        EndDialog(dlg, 0);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(dlg, 0);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------
static std::wstring CleanArg(std::wstring s) {
    while (!s.empty() && iswspace(s.back()))
        s.pop_back();
    while (!s.empty() && iswspace(s.front()))
        s.erase(0, 1);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"')
        s = s.substr(1, s.size() - 2);
    return s;
}

// Why the object at `path` cannot be worked on (see util::CheckPath).
static std::wstring UnreachableText(const std::wstring& path, util::PathState state,
                                    DWORD code) {
    switch (state) {
        case util::PathState::Missing:
            return T(Str::NotFound, { path });
        case util::PathState::Unreachable:
            return T(Str::NetworkUnreachable, { path, util::FormatError(code) });
        default:
            return T(Str::NoAccess, { path, util::FormatError(code) });
    }
}

// Run this exe elevated (UAC) with `args`, wait for it and return its exit
// code; 1 if it could not be started or the prompt was declined.
static int RunElevatedAndWait(const std::wstring& args) {
    wchar_t exe[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(nullptr, exe, _countof(exe));
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = args.c_str();
    // Normal, not hidden: the elevated copy may have a question to show
    // (ConfirmShellPlace); otherwise it shows nothing.
    sei.nShow = SW_SHOWNORMAL;
    if (!len || len >= _countof(exe) || !ShellExecuteExW(&sei) || !sei.hProcess)
        return 1;
    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return (int)code;
}

// Started without administrator rights: pick the object if none was given
// (here, not elevated), then start this exe again elevated (UAC) with it, and
// with `langArg` if "--lang" was given.
static int RestartElevated(std::wstring arg, const std::wstring& langArg) {
    if (arg.empty()) {
        INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
        InitCommonControlsEx(&icc);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        theme::Init();
        if (FAILED(com)) {
            Error(nullptr, T(Str::FilePickerFailed, { util::FormatError(com) }));
            return 1;
        }
        arg = BrowseFor(nullptr, PickTitle(true), true);
        CoUninitialize();
        if (arg.empty())
            return 0; // cancelled
    }
    wchar_t exe[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(nullptr, exe, _countof(exe));
    // Full path: the elevated copy starts in another current directory. It
    // reads the line as it is (CleanArg), so "C:\" in quotes is fine.
    const std::wstring params =
        (langArg.empty() ? L"" : L"--lang " + langArg + L" ") + L"\"" +
        util::TrimSeparators(util::GetFullPath(arg)) + L"\"";
    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (len && len < _countof(exe) && ShellExecuteExW(&sei))
        return 0;
    const DWORD e = GetLastError();
    if (e == ERROR_CANCELLED) // the UAC prompt was declined
        return 0;
    theme::Init();
    Error(nullptr, T(Str::ElevateFailed, { util::FormatError(e) }));
    return 1;
}

// "--lang <code>" in front of the rest of the command line: taken off `line`,
// and its value returned ("" if there is none).
static std::wstring TakeLangOption(std::wstring& line) {
    static const wchar_t kOption[] = L"--lang ";
    const size_t i = line.find_first_not_of(L" \t");
    if (i == std::wstring::npos || line.compare(i, wcslen(kOption), kOption))
        return L"";
    const size_t v = line.find_first_not_of(L" \t", i + wcslen(kOption));
    if (v == std::wstring::npos) {
        line.clear();
        return L"";
    }
    const size_t end = line.find_first_of(L" \t", v);
    const std::wstring value = line.substr(v, end == std::wstring::npos ? end : end - v);
    line = end == std::wstring::npos ? L"" : line.substr(end + 1);
    return value;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    // Elevated and often started from Downloads: never load a DLL from the
    // exe's folder or the current directory, only from System32 (see the
    // linker options in build.bat).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    g_hInst = hInst;

    // The picker copy started by PickPath.
    int argc = 0;
    if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        const bool picker = argc >= 3 && (!lstrcmpW(argv[1], L"--pick-target") ||
                                          !lstrcmpW(argv[1], L"--pick-folder"));
        const int rc = picker ? RunPicker(argc, argv) : 0;
        LocalFree(argv);
        if (picker)
            return rc;
    }

    // "--lang ru|en" first, then the object (or --register / --unregister).
    std::wstring line = lpCmdLine ? lpCmdLine : L"";
    const std::wstring langArg = TakeLangOption(line);
    lang::Init(langArg);

    // Silent shell (de)registration without showing a window. The entry is
    // for all users (HKLM): not elevated, ask for the rights (UAC) and do it
    // in an elevated copy; the exit code is that copy's.
    std::wstring arg = CleanArg(line);
    if (arg == L"--register" || arg == L"--unregister") {
        if (!IsElevated())
            return RunElevatedAndWait(arg);
        if (arg == L"--register") {
            // The one window here: the question of ConfirmShellPlace.
            INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
            InitCommonControlsEx(&icc);
            theme::Init();
            if (!ConfirmShellPlace(nullptr))
                return 1;
        }
        std::wstring e;
        return (arg == L"--register" ? RegisterShell(&e) : UnregisterShell(&e)) ? 0 : 1;
    }

#ifndef UNLOCKERX_PREVIEW
    // Not elevated (started from Explorer or by hand): pick the object here,
    // where the picker's shell extensions have no administrator rights, then
    // start again elevated with it. The preview build stays as it is started.
    if (!IsElevated())
        return RestartElevated(arg, langArg);
#endif

    g_debugPrivilege = util::EnablePrivilege(SE_DEBUG_NAME);
    INITCOMMONCONTROLSEX icc{ sizeof(icc),
                              ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    // COM is only for the browse dialogs (the shell's folder tree).
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    theme::Init();

    // The object comes from Explorer ("%1"); started on its own, ask for it.
    if (arg.empty()) {
        if (FAILED(com)) {
            Error(nullptr, T(Str::FilePickerFailed, { util::FormatError(com) }));
            return 1;
        }
        arg = PickPath(nullptr, true);
    }
    int rc = 0;
    if (!arg.empty()) { // else cancelled
        // "C:\dir\" would give an empty name to rename and a bad move target.
        g_target = util::TrimSeparators(util::GetFullPath(arg));
        std::wstring err;
        // Whether the object can be reached is found out on the scan's
        // worker too: a dead network path blocks for a while, and the
        // progress window lets the user give up.
        util::PathState state = util::PathState::Exists;
        DWORD code = ERROR_SUCCESS;
        if (!ScanWithProgress(nullptr, g_target, g_locks, &err, &state, &code)) {
            // cancelled
        } else if (state != util::PathState::Exists) {
            Error(nullptr, UnreachableText(g_target, state, code));
            rc = 1;
        } else {
            // What the action will be checked against (see HoldTarget).
            g_targetId = CapturePath(g_target);
            if (!err.empty())
                Error(nullptr, T(Str::ScanFailed, { err }));
            DialogBoxParamW(hInst,
                            MAKEINTRESOURCEW(g_locks.empty() ? IDD_NOLOCK : IDD_MAIN),
                            nullptr, g_locks.empty() ? NoLockProc : MainProc, 0);
        }
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    return rc;
}
