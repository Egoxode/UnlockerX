# Changelog

## 1.0.0 — 2026-12-01

First release.

- Finds the processes that hold a file or folder: Restart Manager and handle
  enumeration, with no driver and no code injection.
- Releases a lock: closes the other process's handle or ends the process
  (selected rows only, after confirmation). Locks held by System and by
  critical Windows processes are never released — the program explains why
  and offers the action at the next restart.
- Deletes, renames and moves the object; if that fails right away — at the
  next Windows start.
- Safeguards:
  - system folders and user profiles, also over the network through `X$`,
    are deleted only after a separate question;
  - a drive root is never deleted;
  - if the object or a folder above it was swapped after the scan, the
    action is cancelled;
  - deleting does not go inside junctions and symbolic links.
- Handles names ending in a dot or a space, paths longer than 260
  characters and network paths.
- An Explorer menu item for all users. Light and dark theme, any display
  scaling, English and Russian interface.
- An archive with `install.bat` (copy to Program Files and the menu item)
  and `uninstall.bat`.

Limitations:

- The exe is not code-signed.
- Without `install.bat`, the menu item points to the exe where it lies. If
  other users can change that folder, the program warns about it when it
  adds the item.
- On Windows 11 the menu item is under "Show more options".
- The program does not move a folder to another drive and says so.
- On Windows 10 the progress bar is light in the dark theme: Windows 10 has
  no dark style for it.
