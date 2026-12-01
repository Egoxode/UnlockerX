// resource.h — dialog and control identifiers.
#pragma once

// Version: shown in the file's properties (VERSIONINFO in app.rc).
#define UNLOCKERX_VERSION      1,0,0,0
#define UNLOCKERX_VERSION_STR  "1.0.0"

// The application icon (src/app.ico, built by tools/make_icon.py). The lowest
// icon ID becomes the icon of the exe.
#define IDI_APP            1

// Dialogs (layouts follow the original Unlocker 1.9.2 dialogs).
#define IDD_MAIN           101  // list of locks + action + Kill/Unlock/Unlock all/Quit
#define IDD_NOLOCK         102  // nothing locks the object: offer the action anyway
#define IDD_RENAME         103  // new name for the object
#define IDD_MESSAGE        104  // themed replacement for MessageBox
#define IDD_PROGRESS       105  // scan progress (original #110)

// Controls.
#define IDC_LIST           1001
#define IDC_ACTION         1002  // action picker; item order matches ActionType
#define IDC_KILL           1003
#define IDC_UNLOCK         1004
#define IDC_UNLOCK_ALL     1005
#define IDC_MESSAGE        1006
#define IDC_NAME           1007
#define IDC_MSG_ICON       1008
#define IDC_MSG_TEXT       1009
#define IDC_PROGRESS       1010
