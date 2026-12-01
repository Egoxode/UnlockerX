// theme.h — make our dialogs follow the Windows light/dark app theme.
#pragma once

#include <windows.h>

namespace theme {

// Call once at startup, before any window is created.
void Init();

// Colour a dialog and its controls for the current theme. Call from
// WM_INITDIALOG once the controls are set up.
void Apply(HWND dlg);

// Handle theme-related dialog messages (control colours, live theme switch).
// Call first in a dialog procedure; if it returns true, return `result`.
bool HandleMessage(HWND dlg, UINT msg, WPARAM wp, LPARAM lp, INT_PTR& result);

// Theme a dialog Windows owns, such as the folder browser: colours its
// controls and answers its colour messages through a subclass.
void ApplyForeign(HWND dlg);

#ifdef UNLOCKERX_TEST_HOOKS
// Test harness only: how many menus the dark window-menu items are kept for
// (one per themed window menu or submenu still open).
size_t MenusKeptForTest();
#endif

} // namespace theme
