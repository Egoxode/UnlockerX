// strings.h — every text of the interface, in Russian and English.
//
// The language is chosen once at start (lang::Init): "--lang ru|en" on the
// command line, else the user's choice from the window menu (HKCU: Russian,
// English, or that of Windows), else English.
// Texts with "%1", "%2"... take arguments (T with a list): word order differs
// between the languages, so values are never glued around a text.
#pragma once
#include <initializer_list>
#include <string>

enum class Lang { Ru, En };

// One entry per text; the table in strings.cpp has a row for each, in this
// order (checked when it compiles).
enum class Str {
    // Main window
    ColProcess, ColPid, ColHandle, ColLockedPath,
    ActNone, ActDelete, ActRename, ActMove,
    BtnKill, BtnUnlock, BtnUnlockAll, BtnClose,
    AccAction, AccLocks, SystemName,
    // "Nothing holds it" window and the small dialogs
    NoLockText, BtnOk, BtnCancel, BtnYes, BtnNo,
    RenameTitle, TitleDone, TitleError, PickTarget, PickFolder,
    // Window menu
    MenuRegister, MenuUnregister, MenuLanguage, MenuLangWindows, MenuLangRu,
    MenuLangEn,
    // Result of an action
    Deleted, Renamed, Moved, Unlocked,
    DeleteFailed, RenameFailed, MoveFailed,
    AskDeleteAtBoot, AskRenameAtBoot, AskMoveAtBoot,
    Scheduled, ScheduleFailed,
    PartialDone, PartialQueued, PartialDeleted, PartialLinks,
    DeleteBootBlocked, MoveBootBlocked,
    // Questions before an action
    AskReplace, RootNotDeleted, AskDeleteSystem, AskKill,
    KillSkipsSystem, KillSkipsCritical,
    // Unlocking
    SystemLock, CriticalLock, HeldBySystem, HeldByCritical,NotAllUnlocked, NotAllCritical, SelectLocks,
    NoHandleToClose, SelectProcesses, Unverified,
    LanguageNextStart, UnlockFailed, KillFailed, MoreFailures,
    // Start and the Explorer menu
    NotFound, NetworkUnreachable, NoAccess, ScanFailed, PickerFailed,
    FilePickerFailed, PickedPathFailed, ElevateFailed,
    ShellAdded, ShellAddFailed, AskShellUnsafe, ShellRemoved, ShellRemoveFailed,
    // Errors of the core
    NameEmpty, NameTooLong, NameNotAllowed, NameControlChars, NameBadChars,
    NameTrailing, NameReserved,
    LinkDeleteFailed, FolderOpenFailed, FolderSwapped, TargetSwapped,
    TargetCheckFailed, FileDeleteFailed,
    FolderDeleteFailed, QueueDeleteFailed, LinksNotQueued,
    FolderIntoItself, FolderOtherDrive, BootOtherDrive, CopyLeftOriginal,
    ProcessUnverified, ProcessUnavailable, ProcessGone, ProcessCritical,
    ProcessCriticalUnknown, ProcessNotStopped, NoHandleApi, HandleListFailed, DeviceUnknown, OutOfMemory,
    ExplorerNotRunning, PipeIntruder,
    RegKeyNotCreated, RegWriteFailed, RegKeyNotDeleted,
    ErrorCode,
    Count
};

// The text in the current language.
const wchar_t* T(Str s);
// The same with "%1", "%2"... replaced by `args`, in order.
std::wstring T(Str s, std::initializer_list<std::wstring> args);

namespace lang {

Lang Current();
void Set(Lang l);
// Russian for a Russian Windows (its display language), English otherwise.
Lang FromWindows();
// "ru" / "en" (any case); false for anything else, `out` then untouched.
bool Parse(const std::wstring& code, Lang* out);
const wchar_t* Code(Lang l);

// The choice from the window menu: "ru", "en", kAsWindows, or "" (none).
constexpr wchar_t kAsWindows[] = L"windows";
std::wstring Saved();
// Saves `code` ("" removes the choice); a Win32 error, 0 on success.
long Save(const std::wstring& code);
// The language a saved choice gives: English when there is none.
Lang FromSaved(const std::wstring& saved);

// At start: `fromCommandLine` ("--lang <code>") wins, then
// FromSaved(Saved()).
void Init(const std::wstring& fromCommandLine);

// Tests: the text of `s` in `l`, and the first fault of the table (an empty
// text, or "%n" used in one language only); "" if there is none.
const wchar_t* Text(Str s, Lang l);
std::wstring CheckTable();

} // namespace lang
