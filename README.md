# UnlockerX

A modern file unlocker for Windows — a fresh take on the classic *Unlocker*
utility, written in current Win32/C++ **with no kernel driver**.

It releases files and folders held by a running process, so that you can
delete, rename or move them.

## How it differs from the original

The original Unlocker (2010–2013) used a kernel driver (`UnlockerDriver5.sys`)
and code injection into processes (`UnlockerInject32.exe`) to list and close
handles. Today that is neither needed nor wise:

- a kernel driver needs an EV certificate and Microsoft attestation signing,
  otherwise Windows 10/11 will not load it;
- everything required is available through documented user-mode APIs.

UnlockerX finds the processes that hold a file in two ways and merges the
results:

1. **Restart Manager API** (`RmStartSession` / `RmRegisterResources` /
   `RmGetList`) — Microsoft's official way, with friendly application names.
2. **System handle enumeration** (`NtQuerySystemInformation` +
   `NtQueryObject`), protected against hanging on "bad" handles (the name is
   queried in a separate worker thread with a timeout).

A lock is released by closing the other process's handle with
`DuplicateHandle` and `DUPLICATE_CLOSE_SOURCE`, or by ending the process. File
operations can also be postponed until the next restart
(`MoveFileEx(MOVEFILE_DELAY_UNTIL_REBOOT)`).

## Features

- Lists the processes that hold a file or folder (PID, name, image path, what
  exactly is held).
- Unlock: close the handle or end the process. Locks held by System and by
  critical Windows processes are never released — closing them could stop or
  hang Windows; for those the program offers the action at the next restart
  right away.
- Delete / rename / move, also at the next restart.
- An item in the Explorer context menu (on Windows 11 — under "Show more
  options").
- Windows follow the Windows theme (light/dark, switched on the fly) and size
  themselves to their content.
- English (default) and Russian interface: choose it in the window menu.

## Requirements

- Windows 10 or 11, 64-bit.
- Administrator rights: the program asks for them itself (UAC prompt).
- Installing is optional: `UnlockerX.exe` runs from any folder. For the
  Explorer menu item there is `install.bat` (see "Installation").
- The exe is not code-signed, so on first start SmartScreen may show "Windows
  protected your PC". If you downloaded the file from the project page, click
  "More info" → "Run anyway". Windows may ask the same about `install.bat` and
  `uninstall.bat` from the downloaded archive.

## Building

You need **Visual Studio Build Tools 2022** with the "Desktop development with
C++" workload.

```bat
build.bat
```

Result: `build\UnlockerX.exe` — self-contained (static CRT, `/MT`). The program
asks for administrator rights itself (UAC prompt): from the Explorer menu at
once, with no object — after the file picker. The file and folder pickers
always run without administrator rights, in a separate copy of the program.

Or with CMake (the one that comes with Build Tools will do) — with the same
options as `build.bat`:

```bat
cmake -B build\cmake -S . && cmake --build build\cmake --config Release
```

Result: `build\cmake\Release\UnlockerX.exe` and the debug build
`build\cmake\preview\Release\UnlockerX.exe`.

The `build\` folder is rebuilt from scratch and can be deleted: it only holds
the finished exe files and intermediate files (`build\obj\`).

For work on the windows there is a debug build that does not ask for
administrator rights: `build.bat preview` → `build\preview\UnlockerX.exe`. Its
theme can be forced with the environment variable `UNLOCKERX_THEME=dark` or
`light`. The debug build is not meant for distribution.

Release archive: `build.bat dist` → `build\dist\UnlockerX-<version>-x64.zip`
(the exe, the documents, `install.bat` and `uninstall.bat` from `package\`).

## Installation

1. Extract the whole `UnlockerX-1.0.0-x64.zip` archive.
2. Run `install.bat` and confirm the UAC prompt. It copies the program to
   `C:\Program Files\UnlockerX` and adds the item to the Explorer menu for all
   users of the computer. Running it again updates the installed version;
   close the program first.

You can also skip installing and run `UnlockerX.exe` right from the extracted
folder. The menu item is then added from the program itself: window menu →
"Add to Explorer menu", or `UnlockerX.exe --register`. The item points to the
exe where it lies.

## Usage

The window follows the original Unlocker.

- Start `UnlockerX.exe` and choose a file or folder, or open the object from
  the Explorer context menu, or pass the path: `UnlockerX.exe "C:\path"`.
- If the object is locked, the list of locks opens. Choose an action ("No
  action", "Delete", "Rename", "Move") and click "Unlock all" (or select rows
  and click "Unlock" / "End process"). The action runs right after the locks
  are released; if it fails, the program offers to run it at the next Windows
  start.
- If nothing holds the object, the program offers to choose an action right
  away.
- Explorer menu item: `install.bat`, or the window menu (click the icon in the
  title bar) → "Add to Explorer menu", or `UnlockerX.exe --register`.
- Language: English by default. Window menu → "Language (Язык)" → "Русский",
  "English" or "Same as Windows"; it applies from the next start. For one run
  — `UnlockerX.exe --lang ru "C:\path"`.

## Uninstalling

If you installed it with `install.bat`: run `uninstall.bat` from
`C:\Program Files\UnlockerX` or from the archive and confirm UAC. It removes
the Explorer menu item and the program files, and deletes the folder if no
other files are left in it. It also asks whether to delete the chosen language
(`HKCU\Software\UnlockerX`).

Without installing, the program may leave only:

- the Explorer menu item, if it was added. Remove it **before deleting the
  exe**: window menu → "Remove from Explorer menu" or
  `UnlockerX.exe --unregister`. The item lives in the keys
  `HKLM\Software\Classes\*\shell\UnlockerX` and
  `HKLM\Software\Classes\Directory\shell\UnlockerX`;
- the chosen language — `HKCU\Software\UnlockerX` (value `Language`). It
  appears only if a language was chosen in the menu; to delete it:
  `reg delete HKCU\Software\UnlockerX /f`.

Then delete `UnlockerX.exe`. Actions postponed until a restart run at the next
Windows start and leave nothing behind.

## Layout

| File | Purpose |
|------|---------|
| `src/main.cpp` | windows (as in the original) and wiring |
| `src/ActionFlow.*` | window decisions without windows (checked by the test harness) |
| `src/theme.*` | Windows light/dark theme |
| `src/LockFinder.*` | finding lock holders (Restart Manager + handles) |
| `src/Unlocker.*` | ending a process (closing a handle is in `LockFinder`) |
| `src/FileActions.*` | delete / rename / move |
| `src/ShellIntegration.*` | the context menu item |
| `src/strings.*` | all interface texts in Russian and English, language choice |
| `src/ntapi.*` | NT API declarations |
| `src/util.*` | privileges, paths, strings |
| `src/Unelevated.*` | file and folder pickers in a copy without administrator rights |
| `src/app.rc`, `src/*.manifest`, `src/app.ico` | resources: windows, version, manifests, icon |
| `package/` | `install.bat` and `uninstall.bat` for the archive |
| `build.bat`, `CMakeLists.txt` | building |

## Origins

UnlockerX is modelled on the **Unlocker 1.9.2** utility (Cedrick Collomb,
2013): it follows the layout of its windows and the way it works. The code and
the interface texts are written from scratch; no files of the original program
are included or used.

## AI disclaimer

UnlockerX was written with an AI assistant (Claude by Anthropic): it wrote the
code, tests and documents under the author's direction, and the author made the
decisions. The program passed automated tests and checks on Windows 10 and 11,
but it may still have bugs. Read the code before you rely on it. The program
closes other programs' handles, ends processes and deletes files — keep backups
of anything important.

## License

[MIT](LICENSE), © 2026 Egoxode. The name UnlockerX is its own: the program is
not affiliated with the author of the original Unlocker.

## Warning

Forcibly closing another process's handle or ending a process may lose unsaved
data and make the owning application unstable. This is inherent in the
operation itself. Use it with care.
