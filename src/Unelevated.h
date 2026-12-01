// Unelevated.h — run a part of the work as the person at the desktop, without
// administrator rights. The shell's file and folder pickers load third-party
// extensions (the folder tree, icons, overlays) into the process that shows
// them; in the elevated process those would run with full rights. So the
// elevated process starts a copy of itself with Explorer's token, which shows
// the picker and sends the chosen path back.
#pragma once

#include <windows.h>
#include <string>

// Is this process elevated (running with a full administrator token)?
bool IsElevated();

enum class UnelevatedResult {
    Ok,          // `out` holds what the helper sent
    Cancelled,   // the helper sent nothing (the picker was cancelled)
    Unavailable, // no helper could be started (no Explorer, no rights...)
};

// Start this exe with `args` and a pipe name appended, as the user of the
// desktop's Explorer, not elevated, and wait for what it sends back through
// that pipe (WriteToElevated). Only the started process can connect: the pipe
// is checked to be its, by process ID. While waiting, `owner` (if any) is
// disabled and its messages are processed. `err` explains Unavailable.
UnelevatedResult RunUnelevated(const std::wstring& args, HWND owner,
                               std::wstring& out, std::wstring* err = nullptr);

// In the helper: send `text` back through `pipe`, the name RunUnelevated put
// last on the command line.
bool WriteToElevated(const std::wstring& pipe, const std::wstring& text);
