// util.h — small helpers: privileges, path normalization, string conversions.
#pragma once

#include <windows.h>
#include <string>

namespace util {

// Enable (or, with `enable` false, disable again) a named privilege, e.g.
// SE_DEBUG_NAME, on the current process token.
bool EnablePrivilege(const wchar_t* privilegeName, bool enable = true);

// Case-insensitive wide-string equality / prefix test.
bool IEquals(const std::wstring& a, const std::wstring& b);
bool IStartsWith(const std::wstring& s, const std::wstring& prefix);

// Convert an NT object path ("\Device\HarddiskVolume3\dir\file") into a DOS
// path ("C:\dir\file"); network files ("\Device\Mup\server\share\file")
// become UNC paths ("\\server\share\file"). Returns false if nothing matches.
bool NtPathToDosPath(const std::wstring& ntPath, std::wstring& dosPath);

// Convert a DOS path to its canonical NT device path. Returns empty on failure.
std::wstring DosPathToNtPath(const std::wstring& dosPath);

// Final NT path ("\Device\HarddiskVolumeN\...") of an existing file or folder,
// with 8.3 short names, SUBST drives and mount points resolved. Works even when
// the file is locked with no sharing. With `ofLink`, a link at `path` is not
// followed: the result names the link itself. Returns empty on failure.
std::wstring FinalNtPath(const std::wstring& path, bool ofLink = false);

// The NT path handles report for a network `path` ("\\server\share\...",
// "\\?\UNC\...", or a drive letter mapped to a share), worked out from the
// string alone: "\Device\Mup\server\share\...". Nothing is sent to the server,
// so a slow network does not slow it down. False if `path` is not on the
// network, or has an 8.3 short name in it (only the server knows the long one).
bool NetworkNtPath(const std::wstring& path, std::wstring& ntPath);

// The share a network path is on ("\\server\share"), or empty for a local
// path. Like NetworkNtPath, from the string alone.
std::wstring NetworkShare(const std::wstring& path);

// A network path as "\\server\share\...", also one through a mapped drive
// letter (to whatever folder of the share it is mapped), or empty for a
// local path. From the string and the drive mapping alone.
std::wstring NetworkPath(const std::wstring& path);

// Attributes and reparse tag (0 if none) of `path` from a single query: its
// directory entry, or the attributes of a root, which has none.
bool EntryAttributes(const std::wstring& path, DWORD& attrs, DWORD& tag);

// Is `path` itself a link: a junction, a symbolic link or another reparse
// point that stands for a name elsewhere (a "name surrogate")? Cloud-file
// placeholders and other reparse points that hold their own data are not.
bool IsLink(const std::wstring& path);

// Process creation time as a 64-bit FILETIME value, used to tell a process
// apart from a later one that reuses its PID. Returns 0 on failure.
ULONGLONG ProcessStartTime(HANDLE process);

// Full, long-path-safe absolute path (does not require the file to exist).
// Unlike GetFullPathNameW it keeps a trailing dot or space of a name ("x.",
// "x "), so such an object is never mistaken for its neighbour "x"; a path
// with the "\\?\" prefix is returned as it is.
std::wstring GetFullPath(const std::wstring& path);

// The form of `path` for file APIs that works past MAX_PATH whatever the
// system's long-path setting: the full path with the "\\?\" prefix
// ("\\?\UNC\server\share\..." for network paths). Device paths ("\\.\") and
// paths that already have the prefix are returned as they are.
std::wstring LongPath(const std::wstring& path);

// `path` for the user: without the "\\?\" prefix LongPath adds.
std::wstring DisplayPath(const std::wstring& path);

// `path` without trailing separators, except the one of a root ("C:\").
std::wstring TrimSeparators(std::wstring path);

// Can `path` be reached, and if not, why: it does not exist, its network
// server or share is unreachable, or something else (no rights...). `code`
// gets the Win32 error. On a dead network this blocks until the redirector
// gives up (about 10 s); CancelSynchronousIo on the calling thread ends it.
enum class PathState { Exists, Missing, Unreachable, Inaccessible };
PathState CheckPath(const std::wstring& path, DWORD* code = nullptr);

// Does the path refer to a directory that exists? (Long paths too.)
bool IsDirectory(const std::wstring& path);
bool PathExists(const std::wstring& path);

// Format the last Win32 error as text.
std::wstring FormatError(DWORD err);

} // namespace util
