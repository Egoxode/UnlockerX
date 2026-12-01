#include "ActionFlow.h"

#include "util.h"

#include <algorithm>

namespace {

std::wstring FolderOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"" : p.substr(0, s);
}

std::wstring NameOf(const std::wstring& p) {
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

// `folder` + "\" + `name`, without doubling the separator of a root.
std::wstring Join(const std::wstring& folder, const std::wstring& name) {
    if (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/'))
        return folder + name;
    return folder + L"\\" + name;
}

} // namespace

AfterUnlockStep NextAfterUnlock(const std::vector<LockInfo>& locks, bool proceed,
                                ActionType action) {
    const bool stuck =
        !locks.empty() && std::all_of(locks.begin(), locks.end(), IsUnreleasable);
    if (!locks.empty() && !proceed && !stuck)
        return AfterUnlockStep::KeepWindow;
    if (action != ActionType::None)
        return AfterUnlockStep::RunAction;
    if (locks.empty())
        return AfterUnlockStep::Unlocked;
    if (!stuck)
        return AfterUnlockStep::NotAllUnlocked;
    return std::all_of(locks.begin(), locks.end(), IsSystemLock)
               ? AfterUnlockStep::ExplainSystem
               : AfterUnlockStep::ExplainCritical;
}

Unreleasable UnreleasableHolders(const std::vector<LockInfo>& locks) {
    Unreleasable out;
    for (const LockInfo& li : locks) {
        if (li.critical)
            out.critical.emplace(li.pid, &li);
        else if (IsSystemLock(li))
            out.system = true;
    }
    return out;
}

KillPlan PlanKill(const std::vector<LockInfo>& locks,
                  const std::vector<size_t>& rows) {
    KillPlan plan;
    for (size_t k : rows) {
        if (k >= locks.size())
            continue;
        if (IsSystemLock(locks[k]))
            plan.skippedSystem = true;
        else if (locks[k].critical)
            plan.critical.emplace(locks[k].pid, &locks[k]);
        else
            plan.procs.emplace(locks[k].pid, &locks[k]);
    }
    return plan;
}

UnlockPlan PlanUnlock(const std::vector<LockInfo>& locks,
                      const std::vector<size_t>& rows) {
    UnlockPlan plan;
    for (size_t k : rows) {
        if (k >= locks.size())
            continue;
        if (locks[k].critical)
            plan.critical.emplace(locks[k].pid, &locks[k]);
        else if (IsSystemLock(locks[k]))
            plan.system = true;
        else if (locks[k].handleValue)
            plan.closable.push_back(k);
        else
            plan.noHandle = true;
    }
    return plan;
}

NothingToClose WhyNothingToClose(const UnlockPlan& plan) {
    if (!plan.closable.empty())
        return NothingToClose::No;
    if (plan.noHandle)
        return NothingToClose::NoHandle;
    if (!plan.critical.empty())
        return NothingToClose::Critical;
    return plan.system ? NothingToClose::System : NothingToClose::No;
}

DeleteGate GateForDelete(ProtectedKind kind) {
    switch (kind) {
        case ProtectedKind::VolumeRoot:
            return DeleteGate::Refuse;
        case ProtectedKind::SystemFolder:
            return DeleteGate::Ask;
        default:
            return DeleteGate::Go;
    }
}

bool AskDeleteBeforeUnlock(ActionType action, ProtectedKind kind) {
    return action == ActionType::Delete && kind != ProtectedKind::None;
}

std::wstring RenamedPath(const std::wstring& target, const std::wstring& name) {
    return Join(FolderOf(target), name);
}

std::wstring MovedPath(const std::wstring& target, const std::wstring& folder) {
    return Join(folder, NameOf(target));
}

bool NeedsReplaceQuestion(const std::wstring& target, const std::wstring& dst) {
    return util::PathExists(dst) && !util::IEquals(dst, target);
}
