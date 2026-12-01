// strings.cpp — the table of texts (see strings.h) and the choice of language.
#include "strings.h"

#include <windows.h>

#include <iterator>

namespace {

struct Row {
    Str id;
    const wchar_t* ru;
    const wchar_t* en;
};

// Russian quotes «…», English “…”. "\n\n" is an empty line.
constexpr Row kRows[] = {
    // Main window
    { Str::ColProcess, L"Процесс", L"Process" },
    { Str::ColPid, L"PID", L"PID" },
    { Str::ColHandle, L"Дескриптор", L"Handle" },
    { Str::ColLockedPath, L"Занятый путь", L"Locked path" },
    { Str::ActNone, L"Ничего не делать", L"No action" },
    { Str::ActDelete, L"Удалить", L"Delete" },
    { Str::ActRename, L"Переименовать", L"Rename" },
    { Str::ActMove, L"Переместить", L"Move" },
    { Str::BtnKill, L"Завершить процесс", L"End process" },
    { Str::BtnUnlock, L"Снять блокировку", L"Unlock" },
    { Str::BtnUnlockAll, L"Снять все", L"Unlock all" },
    { Str::BtnClose, L"Закрыть", L"Close" },
    { Str::AccAction, L"Что сделать с объектом", L"What to do with the object" },
    { Str::AccLocks, L"Блокировки", L"Locks" },
    { Str::SystemName, L"System (ядро Windows)", L"System (Windows kernel)" },

    // "Nothing holds it" window and the small dialogs
    { Str::NoLockText,
      L"Объект ничем не занят.\n"
      L"Его можно удалить, переименовать или переместить — выберите действие.",
      L"Nothing is holding this object.\n"
      L"You can still delete, rename or move it — choose an action." },
    { Str::BtnOk, L"ОК", L"OK" },
    { Str::BtnCancel, L"Отмена", L"Cancel" },
    { Str::BtnYes, L"Да", L"Yes" },
    { Str::BtnNo, L"Нет", L"No" },
    { Str::RenameTitle, L"Новое имя", L"New name" },
    { Str::TitleDone, L"Готово", L"Done" },
    { Str::TitleError, L"Ошибка", L"Error" },
    { Str::PickTarget, L"Выберите файл или папку", L"Choose a file or folder" },
    { Str::PickFolder, L"Выберите папку, куда переместить объект",
      L"Choose the folder to move the object to" },

    // Window menu
    { Str::MenuRegister, L"Добавить в меню Проводника", L"Add to Explorer menu" },
    { Str::MenuUnregister, L"Убрать из меню Проводника", L"Remove from Explorer menu" },
    { Str::MenuLanguage, L"Язык (Language)", L"Language (Язык)" },
    { Str::MenuLangWindows, L"Как в Windows", L"Same as Windows" },
    { Str::MenuLangRu, L"Русский", L"Русский" },
    { Str::MenuLangEn, L"English", L"English" },

    // Result of an action
    { Str::Deleted, L"Удалено.", L"Deleted." },
    { Str::Renamed, L"Переименовано.", L"Renamed." },
    { Str::Moved, L"Перемещено в:\n%1", L"Moved to:\n%1" },
    { Str::Unlocked, L"Блокировки сняты.", L"Unlocked." },
    { Str::DeleteFailed, L"Не удалось удалить.\n%1", L"Could not delete it.\n%1" },
    { Str::RenameFailed, L"Не удалось переименовать.\n%1", L"Could not rename it.\n%1" },
    { Str::MoveFailed, L"Не удалось переместить.\n%1", L"Could not move it.\n%1" },
    { Str::AskDeleteAtBoot, L"Удалить при следующей загрузке Windows?",
      L"Delete it the next time Windows starts?" },
    { Str::AskRenameAtBoot, L"Переименовать при следующей загрузке Windows?",
      L"Rename it the next time Windows starts?" },
    { Str::AskMoveAtBoot, L"Переместить при следующей загрузке Windows?",
      L"Move it the next time Windows starts?" },
    { Str::Scheduled, L"Запланировано на следующую загрузку Windows.",
      L"Scheduled for the next Windows start." },
    { Str::ScheduleFailed, L"Не удалось запланировать: %1", L"Could not schedule it: %1" },
    { Str::PartialDone, L"Часть уже выполнена, и это не отменить:",
      L"Part of it is already done and cannot be undone:" },
    { Str::PartialQueued, L"— удалится при следующей загрузке: %1",
      L"— to be deleted at the next start: %1" },
    { Str::PartialDeleted, L"— удалено сразу: %1", L"— deleted now: %1" },
    { Str::PartialLinks, L"— ссылок удалено сразу: %1", L"— links removed now: %1" },
    { Str::DeleteBootBlocked,
      L"Удалить при следующей загрузке нельзя: папку «%1» могут менять другие "
      L"пользователи. До перезагрузки её можно подменить ссылкой, и удаление при "
      L"загрузке — оно идёт с полными правами — затронуло бы файлы в другом месте, "
      L"например в папке Windows. Закройте программу, которая держит объект, и "
      L"повторите.",
      L"It cannot be deleted at the next start: other users can change the folder "
      L"“%1”. Before the restart they could replace it with a link, and the delete "
      L"at startup, which runs with full rights, would hit files elsewhere, for "
      L"example in the Windows folder. Close the program holding the object and "
      L"try again." },
    { Str::MoveBootBlocked,
      L"Переместить при следующей загрузке нельзя: папку «%1» могут менять другие "
      L"пользователи. До перезагрузки её можно подменить ссылкой, и перемещение при "
      L"загрузке — оно идёт с полными правами — переместило бы другой файл или "
      L"положило этот не туда, например в папку Windows. Закройте программу, "
      L"которая держит объект, и повторите.",
      L"It cannot be moved at the next start: other users can change the folder "
      L"“%1”. Before the restart they could replace it with a link, and the move "
      L"at startup, which runs with full rights, would move another file or put "
      L"this one elsewhere, for example in the Windows folder. Close the program "
      L"holding the object and try again." },

    // Questions before an action
    { Str::AskReplace, L"Уже существует:\n%1\n\nЗаменить?",
      L"This already exists:\n%1\n\nReplace it?" },
    { Str::RootNotDeleted,
      L"Это корень диска:\n%1\n\nДиск целиком UnlockerX не удаляет. Удалите нужные "
      L"папки и файлы на нём по отдельности.",
      L"This is the root of a drive:\n%1\n\nUnlockerX does not delete a whole drive. "
      L"Delete the folders and files on it one by one." },
    { Str::AskDeleteSystem,
      L"Это системная папка или папка, в которой она лежит:\n%1\n\nБез неё Windows "
      L"или программы могут перестать работать. Удалить?",
      L"This is a system folder or contains one:\n%1\n\nWithout it, Windows or "
      L"programs may stop working. Delete it?" },
    { Str::AskKill,
      L"Завершить эти процессы? Несохранённые данные в них пропадут.\n\n%1",
      L"End these processes? Unsaved data in them will be lost.\n\n%1" },
    { Str::KillSkipsSystem, L"%1 завершить нельзя, он пропущен.",
      L"%1 cannot be ended and is skipped." },
    { Str::KillSkipsCritical,
      L"Критические процессы Windows завершить нельзя, они пропущены:\n%1",
      L"Critical Windows processes cannot be ended and are skipped:\n%1" },

    // Unlocking
    { Str::SystemLock,
      L"Объект держит System — ядро Windows (например, файл открыт по сети). Эту "
      L"блокировку не снять, а System не завершить.\n\nВыберите действие и нажмите "
      L"«Снять все» — UnlockerX предложит выполнить его при следующей загрузке "
      L"Windows.",
      L"The object is held by System, the Windows kernel (for example, it is open "
      L"over the network). This lock cannot be released and System cannot be "
      L"ended.\n\nChoose an action and click Unlock all: UnlockerX will offer to do "
      L"it the next time Windows starts." },
    { Str::CriticalLock,
      L"Объект держат критические процессы Windows:\n\n%1\n\nИх блокировки UnlockerX "
      L"не снимает: если закрыть их дескрипторы, Windows может аварийно "
      L"остановиться или зависнуть, а завершить такой процесс нельзя.\n\nВыберите "
      L"действие и нажмите «Снять все» — UnlockerX предложит выполнить его при "
      L"следующей загрузке Windows.",
      L"The object is held by critical Windows processes:\n\n%1\n\nUnlockerX does "
      L"not release their locks: closing their handles can stop or freeze Windows, "
      L"and such a process cannot be ended.\n\nChoose an action and click Unlock "
      L"all: UnlockerX will offer to do it the next time Windows starts." },
    { Str::HeldBySystem,
      L"Объект держит System — ядро Windows (например, файл открыт по сети); эту "
      L"блокировку не снять.",
      L"The object is held by System, the Windows kernel (for example, it is open "
      L"over the network); this lock cannot be released." },
    { Str::HeldByCritical,
      L"Объект держат критические процессы Windows:\n%1\nИх блокировки UnlockerX не "
      L"снимает.",
      L"The object is held by critical Windows processes:\n%1\nUnlockerX does not "
      L"release their locks." },
    { Str::NotAllUnlocked,
      L"Сняты не все блокировки, осталось: %1.\nПроцесс без дескриптора в списке "
      L"можно только завершить («Завершить процесс»).",
      L"Not all locks were released, %1 left.\nA process with no handle in the list "
      L"can only be ended (End process)." },
    { Str::NotAllCritical,
      L"Блокировки критических процессов Windows UnlockerX не снимает.",
      L"UnlockerX does not release locks of critical Windows processes." },
    { Str::SelectLocks, L"Выделите в списке блокировки, которые нужно снять.",
      L"Select the locks to release in the list." },
    { Str::NoHandleToClose,
      L"У выбранных строк нет дескриптора, который можно закрыть: Windows "
      L"сообщает только, что программа использует объект. Освободить его можно, "
      L"завершив процесс (кнопка «%1»).",
      L"The selected rows have no handle that could be closed: Windows only "
      L"reports that the program uses the object. Ending the process (the “%1” "
      L"button) frees it." },
    { Str::SelectProcesses, L"Выделите в списке процессы, которые нужно завершить.",
      L"Select the processes to end in the list." },
    { Str::Unverified,
      L"Не удалось убедиться, что это тот же процесс, что был найден, поэтому его "
      L"блокировки не сняты:\n\n%1\n\nЗакройте эту программу сами.",
      L"Could not make sure this is the same process that was found, so its locks "
      L"were left alone:\n\n%1\n\nClose that program yourself." },
    { Str::LanguageNextStart, L"Язык изменится при следующем запуске UnlockerX.",
      L"The language will change the next time UnlockerX starts." },
    { Str::UnlockFailed, L"Не удалось снять блокировку (PID %1): %2",
      L"Could not release the lock (PID %1): %2" },
    { Str::KillFailed, L"Не удалось завершить %1 (PID %2): %3",
      L"Could not end %1 (PID %2): %3" },
    { Str::MoreFailures, L"Ещё ошибок: %1", L"More errors: %1" },

    // Start and the Explorer menu
    { Str::NotFound, L"Не найдено:\n%1", L"Not found:\n%1" },
    { Str::NetworkUnreachable,
      L"Сетевой путь недоступен:\n%1\n\n%2\n\nПроверьте, что компьютер в сети, а "
      L"папка на нём открыта для общего доступа.",
      L"The network path is not available:\n%1\n\n%2\n\nCheck that the computer is "
      L"on the network and the folder is shared." },
    { Str::NoAccess, L"Нет доступа к объекту:\n%1\n\n%2",
      L"Cannot access the object:\n%1\n\n%2" },
    { Str::ScanFailed, L"Поиск блокировок завершился с ошибкой: %1",
      L"The search for locks failed: %1" },
    { Str::PickerFailed,
      L"Не удалось открыть окно выбора: %1\n\nОкно выбора открывается без прав "
      L"администратора, от имени того, кто работает за компьютером, — иначе "
      L"расширения Проводника получили бы полные права. Запустите UnlockerX из меню "
      L"Проводника или укажите объект в командной строке.",
      L"Could not open the picker: %1\n\nThe picker runs without administrator "
      L"rights, as the person at the computer, so that Explorer extensions never "
      L"get full rights. Start UnlockerX from the Explorer menu or give the object "
      L"on the command line." },
    { Str::FilePickerFailed, L"Не удалось открыть окно выбора файла: %1",
      L"Could not open the file picker: %1" },
    { Str::PickedPathFailed, L"Не удалось получить путь к выбранному объекту.",
      L"Could not get the path of the chosen item." },
    { Str::ElevateFailed, L"Не удалось запустить UnlockerX с правами администратора: %1",
      L"Could not start UnlockerX as administrator: %1" },
    { Str::ShellAdded,
      L"Пункт «UnlockerX» добавлен в меню Проводника для всех пользователей этого "
      L"компьютера (в Windows 11 — в разделе «Показать дополнительные "
      L"параметры»).\n\nОн запускает программу отсюда:\n%1\nЕсли переместите её, "
      L"добавьте пункт заново.",
      L"UnlockerX was added to the Explorer menu for all users of this computer (in "
      L"Windows 11, under Show more options).\n\nIt starts the program from "
      L"here:\n%1\nIf you move the program, add the item again." },
    { Str::ShellAddFailed, L"Не удалось добавить пункт: %1", L"Could not add the item: %1" },
    { Str::AskShellUnsafe,
      L"Программу здесь могут подменить другие пользователи этого компьютера — "
      L"им открыто на изменение:\n%1\n\nПункт меню Проводника появится у всех и "
      L"будет запускать программу отсюда с правами администратора, то есть и "
      L"подмену тоже. Надёжнее сначала переложить UnlockerX в папку, куда пишут "
      L"только администраторы (например, Program Files).\n\nВсё равно добавить?",
      L"Other users of this computer could replace the program here; this is "
      L"open to them for changes:\n%1\n\nThe Explorer entry will appear for "
      L"everyone and run the program from here with administrator rights, a "
      L"replacement too. It is safer to move UnlockerX to a folder only "
      L"administrators write to (such as Program Files) first.\n\nAdd it anyway?" },
    { Str::ShellRemoved, L"Пункт «UnlockerX» убран из меню Проводника.",
      L"UnlockerX was removed from the Explorer menu." },
    { Str::ShellRemoveFailed, L"Не удалось убрать пункт: %1",
      L"Could not remove the item: %1" },

    // Errors of the core
    { Str::NameEmpty, L"Введите новое имя.", L"Enter a new name." },
    { Str::NameTooLong, L"Имя длиннее 255 символов.",
      L"The name is longer than 255 characters." },
    { Str::NameNotAllowed, L"Такое имя недопустимо.", L"This name is not allowed." },
    { Str::NameControlChars, L"Имя не может содержать управляющие символы.",
      L"A name cannot contain control characters." },
    { Str::NameBadChars, L"Имя не может содержать символы \\ / : * ? \" < > |",
      L"A name cannot contain \\ / : * ? \" < > |" },
    { Str::NameTrailing, L"Имя не может заканчиваться точкой или пробелом.",
      L"A name cannot end with a dot or a space." },
    { Str::NameReserved, L"«%1» — имя, зарезервированное Windows.",
      L"“%1” is a name reserved by Windows." },
    { Str::LinkDeleteFailed, L"Не удалось удалить ссылку «%1»: %2",
      L"Could not remove the link “%1”: %2" },
    { Str::FolderOpenFailed, L"Не удалось открыть папку «%1»: %2",
      L"Could not open the folder “%1”: %2" },
    { Str::FolderSwapped, L"Папку «%1» подменили во время удаления: %2",
      L"The folder “%1” was replaced during the delete: %2" },
    { Str::TargetSwapped,
      L"«%1» подменили после поиска: это уже другой объект или другая папка. "
      L"Ничего не сделано. Запустите UnlockerX для объекта ещё раз.",
      L"“%1” has been replaced since the scan: it is another object or folder now. "
      L"Nothing was done. Start UnlockerX on the object again." },
    { Str::TargetCheckFailed,
      L"Не удалось проверить, что «%1» не подменили после поиска: %2\n\n"
      L"Ничего не сделано.",
      L"Could not check that “%1” has not been replaced since the scan: %2\n\n"
      L"Nothing was done." },
    { Str::FileDeleteFailed, L"Не удалось удалить файл «%1»: %2",
      L"Could not delete the file “%1”: %2" },
    { Str::FolderDeleteFailed, L"Не удалось удалить папку «%1»: %2",
      L"Could not delete the folder “%1”: %2" },
    { Str::QueueDeleteFailed, L"Не удалось поставить «%1» в очередь на удаление: %2",
      L"Could not schedule “%1” for deletion: %2" },
    { Str::LinksNotQueued, L"(ссылки удаляются сразу, а не при загрузке)",
      L"(links are removed at once, not at startup)" },
    { Str::FolderIntoItself, L"Нельзя переместить папку внутрь неё самой.",
      L"A folder cannot be moved into itself." },
    { Str::FolderOtherDrive,
      L"Папку нельзя переместить на другой диск: Windows переносит папки только в "
      L"пределах одного диска. Скопируйте её туда, а исходную удалите.",
      L"A folder cannot be moved to another drive: Windows moves folders only "
      L"within one drive. Copy it there and delete the original." },
    { Str::BootOtherDrive,
      L"Перенести на другой диск при следующей загрузке нельзя: при загрузке "
      L"Windows переносит только в пределах одного диска. Закройте программу, "
      L"которая держит объект, или перенесите его на этот же диск.",
      L"It cannot be moved to another drive at the next start: at startup Windows "
      L"moves only within one drive. Close the program holding the object or move "
      L"it within the same drive." },
    { Str::CopyLeftOriginal,
      L"Копия создана в «%1», но исходный файл «%2» удалить не удалось, он остался "
      L"на месте: %3",
      L"A copy was made at “%1”, but the original file “%2” could not be deleted "
      L"and is still there: %3" },
    { Str::ProcessUnverified, L"не удалось проверить, тот ли это процесс",
      L"could not make sure it is the same process" },
    { Str::ProcessUnavailable, L"процесс недоступен: %1",
      L"the process cannot be opened: %1" },
    { Str::ProcessGone, L"прежний процесс уже завершился, его PID теперь у другого процесса",
      L"the process has already ended, and its PID now belongs to another one" },
    { Str::ProcessCritical,
      L"это критический процесс Windows: его завершение остановит систему",
      L"this is a critical Windows process: ending it would stop the system" },
    { Str::ProcessCriticalUnknown,
      L"не удалось проверить, не критический ли это процесс Windows: %1",
      L"could not check whether it is a critical Windows process: %1" },
    { Str::ProcessNotStopped,
      L"процесс не остановился за 2 секунды, его дескриптор не тронут; "
      L"попробуйте ещё раз или завершите процесс",
      L"the process did not pause within 2 seconds, so its handle was left alone; "
      L"try again or end the process" },
    { Str::NoHandleApi, L"в ntdll.dll нет функций для перечисления дескрипторов.",
      L"ntdll.dll has no functions to list handles." },
    { Str::HandleListFailed,
      L"не удалось получить список дескрипторов системы (NtQuerySystemInformation, %1).",
      L"could not get the system handle list (NtQuerySystemInformation, %1)." },
    { Str::DeviceUnknown, L"не удалось определить устройство, на котором лежит объект.",
      L"could not find the device the object is on." },
    { Str::OutOfMemory, L"не хватило памяти.", L"out of memory." },
    { Str::ExplorerNotRunning, L"Проводник не запущен.", L"Explorer is not running." },
    { Str::PipeIntruder, L"к каналу подключился другой процесс.",
      L"another process connected to the pipe." },
    { Str::RegKeyNotCreated, L"раздел реестра не создан: %1",
      L"registry key not created: %1" },
    { Str::RegWriteFailed, L"запись в реестр не удалась: %1", L"registry write failed: %1" },
    { Str::RegKeyNotDeleted, L"раздел реестра не удалён: %1",
      L"registry key not deleted: %1" },
    { Str::ErrorCode, L"Ошибка %1", L"Error %1" },
};

constexpr bool InOrder() {
    for (size_t i = 0; i < std::size(kRows); ++i)
        if ((size_t)kRows[i].id != i)
            return false;
    return std::size(kRows) == (size_t)Str::Count;
}
static_assert(InOrder(), "kRows must have one row per Str, in the order of Str");

Lang& Chosen() {
    static Lang l = Lang::En;
    return l;
}

const wchar_t kKey[] = L"Software\\UnlockerX";
const wchar_t kValue[] = L"Language";

// The "%n" a text uses, as a bit mask (n = 1..9).
unsigned Placeholders(const wchar_t* s) {
    unsigned mask = 0;
    for (; *s; ++s)
        if (s[0] == L'%' && s[1] >= L'1' && s[1] <= L'9')
            mask |= 1u << (s[1] - L'1');
    return mask;
}

} // namespace

const wchar_t* T(Str s) { return lang::Text(s, lang::Current()); }

std::wstring T(Str s, std::initializer_list<std::wstring> args) {
    const wchar_t* text = T(s);
    std::wstring out;
    for (const wchar_t* p = text; *p; ++p) {
        if (p[0] == L'%' && p[1] >= L'1' && p[1] <= L'9') {
            const size_t n = p[1] - L'1';
            if (n < args.size())
                out += *(args.begin() + n);
            ++p;
        } else {
            out += *p;
        }
    }
    return out;
}

namespace lang {

Lang Current() { return Chosen(); }
void Set(Lang l) { Chosen() = l; }

Lang FromWindows() {
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN ? Lang::Ru
                                                                     : Lang::En;
}

bool Parse(const std::wstring& code, Lang* out) {
    if (!lstrcmpiW(code.c_str(), L"ru"))
        *out = Lang::Ru;
    else if (!lstrcmpiW(code.c_str(), L"en"))
        *out = Lang::En;
    else
        return false;
    return true;
}

const wchar_t* Code(Lang l) { return l == Lang::Ru ? L"ru" : L"en"; }

std::wstring Saved() {
    wchar_t buf[16] = L"";
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, kValue, RRF_RT_REG_SZ, nullptr, buf,
                     &size) != ERROR_SUCCESS)
        return L"";
    if (!lstrcmpiW(buf, kAsWindows))
        return kAsWindows;
    Lang l;
    return Parse(buf, &l) ? Code(l) : L"";
}

Lang FromSaved(const std::wstring& saved) {
    if (saved == kAsWindows)
        return FromWindows();
    Lang l = Lang::En;
    Parse(saved, &l);
    return l;
}

long Save(const std::wstring& code) {
    if (code.empty()) {
        const LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, kValue);
        return r == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : r;
    }
    HKEY k = nullptr;
    LSTATUS r = RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE,
                                nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS)
        return r;
    r = RegSetValueExW(k, kValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(code.c_str()),
                       (DWORD)((code.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    return r;
}

void Init(const std::wstring& fromCommandLine) {
    Lang l;
    Set(Parse(fromCommandLine, &l) ? l : FromSaved(Saved()));
}

const wchar_t* Text(Str s, Lang l) {
    const Row& r = kRows[(size_t)s < std::size(kRows) ? (size_t)s : 0];
    return l == Lang::Ru ? r.ru : r.en;
}

std::wstring CheckTable() {
    for (size_t i = 0; i < std::size(kRows); ++i) {
        const Row& r = kRows[i];
        if (!r.ru || !*r.ru || !r.en || !*r.en)
            return L"row " + std::to_wstring(i) + L": empty text";
        if (Placeholders(r.ru) != Placeholders(r.en))
            return L"row " + std::to_wstring(i) + L": %n differ (" + r.en + L")";
    }
    return L"";
}

} // namespace lang
