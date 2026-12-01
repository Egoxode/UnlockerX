// ActionFlow.h — the decisions behind the windows, without any window, so the
// harness can check them (tests/test_find.cpp --self-test). main.cpp asks
// these what to do and only shows the result.
#pragma once

#include "FileActions.h"
#include "LockFinder.h"

#include <map>
#include <string>
#include <vector>

// Locks UnlockerX never releases: those of System, and those of processes
// critical to Windows, whose broken handles can stop or freeze the system
// (seen in Windows Sandbox: it took the computer around it down too; decided
// with the user, 2026-10-27). Only an action at the next boot gets past them.
inline bool IsUnreleasable(const LockInfo& li) { return IsSystemLock(li) || li.critical; }

// After closing handles or killing processes and the rescan: what next.
enum class AfterUnlockStep {
    KeepWindow,     // some locks remain: the user deals with them
    Unlocked,       // nothing locks the object and no action: "unlocked", close
    ExplainSystem,  // only System holds it and no action: explain what to do
    ExplainCritical,// only critical processes (and System) hold it, no action
    NotAllUnlocked, // locks remain and no action: say how many
    RunAction,      // run the chosen action
};
// `proceed`: the user pressed "Unlock all", which runs the action even if
// locks remain, as the original did. Unreleasable locks never go away, so
// when only they are left the action runs then too: its failure offers the
// next boot.
AfterUnlockStep NextAfterUnlock(const std::vector<LockInfo>& locks, bool proceed,
                                ActionType action);

// An action that failed because the object is in use while unreleasable locks
// are on it ("Unlock all" runs it anyway): the holders to name with the error,
// so the user sees why only the next boot helps (finding 15 of the release
// audit). Critical processes by name; System is only told of.
struct Unreleasable {
    bool system = false;
    std::map<DWORD, const LockInfo*> critical;
};
Unreleasable UnreleasableHolders(const std::vector<LockInfo>& locks);

// "End process" on the selected `rows` of `locks`: one entry per process
// (a process can hold several handles), System and critical processes left
// out, as they cannot be ended.
struct KillPlan {
    std::map<DWORD, const LockInfo*> procs;
    std::map<DWORD, const LockInfo*> critical; // left out
    bool skippedSystem = false;
};
KillPlan PlanKill(const std::vector<LockInfo>& locks, const std::vector<size_t>& rows);

// "Unlock" on `rows`: the rows with a handle to close. Rows of critical
// processes are left out and listed in `critical`, those of System are left
// out (`system`), and Restart Manager rows have no handle (`noHandle`): it
// sees that a program uses the object, not how, so only ending it helps.
struct UnlockPlan {
    std::vector<size_t> closable;
    std::map<DWORD, const LockInfo*> critical;
    bool system = false;
    bool noHandle = false;
};
UnlockPlan PlanUnlock(const std::vector<LockInfo>& locks,
                      const std::vector<size_t>& rows);

// "Unlock" on picked rows that leave nothing to close: what to tell the user
// instead of doing nothing silently. With several reasons, the one the user
// can act on comes first (end the process), then critical, then System.
enum class NothingToClose { No, NoHandle, Critical, System };
NothingToClose WhyNothingToClose(const UnlockPlan& plan);

// "Delete" on an object by its kind: go ahead without a question (as the
// original), ask first, default "No" (a system folder or one containing it),
// or refuse with an explanation (a volume root: UnlockerX never deletes a
// whole drive; decided with the user, 2026-11-26).
enum class DeleteGate { Go, Ask, Refuse };
DeleteGate GateForDelete(ProtectedKind kind);

// Does "Unlock" / "Unlock all" go through that gate (ConfirmDelete) before it
// closes anything? Yes, when "Delete" is chosen for a protected object: the
// delete may follow the unlock, and a "No" or a refusal afterwards would not
// reopen the handles closed all over the volume or the folder (finding 8 of
// the release audit). The action then does not ask again.
bool AskDeleteBeforeUnlock(ActionType action, ProtectedKind kind);

// Where the object goes: renamed to `name` in its folder, or moved into
// `folder` under its own name. A drive root as the folder gives "D:\x", not
// "D:\\x".
std::wstring RenamedPath(const std::wstring& target, const std::wstring& name);
std::wstring MovedPath(const std::wstring& target, const std::wstring& folder);

// Does a rename or move to `dst` replace something, so the user is asked
// first? Not when `dst` is the object itself (a rename that only changes
// letter case).
bool NeedsReplaceQuestion(const std::wstring& target, const std::wstring& dst);
