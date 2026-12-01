// ShellIntegration.h — add/remove an Explorer right-click entry.
#pragma once

#include <windows.h>
#include <string>

// Registers "UnlockerX" for all files and folders, for every user of the
// computer: under HKLM, which needs administrator rights. Some Windows builds
// (11, 26300) leave per-user (HKCU) entries out of Explorer's menu, so HKLM
// is the place Explorer always reads. On Windows 11 the entry is in the
// classic menu ("Show more options"). Returns false and fills `err` on
// failure. `root` and `classes` name the key that holds the file classes;
// only the harness passes others, to test without touching the real menu.
bool RegisterShell(std::wstring* err, HKEY root = HKEY_LOCAL_MACHINE,
                   const std::wstring& classes = L"Software\\Classes");
bool UnregisterShell(std::wstring* err, HKEY root = HKEY_LOCAL_MACHINE,
                     const std::wstring& classes = L"Software\\Classes");
bool IsShellRegistered(HKEY root = HKEY_LOCAL_MACHINE,
                       const std::wstring& classes = L"Software\\Classes");
