#include "theme.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")

namespace theme {
namespace {

// Dark palette of Windows 11 (File Explorer in dark mode).
constexpr COLORREF kDarkBack = RGB(32, 32, 32);   // dialog background
constexpr COLORREF kDarkField = RGB(43, 43, 43);  // edit boxes, drop-down lists
constexpr COLORREF kDarkList = RGB(25, 25, 25);   // list view
constexpr COLORREF kDarkText = RGB(255, 255, 255);

bool g_dark = false;
HBRUSH g_backBrush = nullptr;
HBRUSH g_fieldBrush = nullptr;
// No undocumented uxtheme functions: scroll bars and lists darken with the
// "DarkMode_*" themes alone (checked: the same pixels as with the old
// AllowDarkModeForWindow), and the window menu is drawn here (DarkMenu).

bool SystemWantsDark() {
    HIGHCONTRASTW hc{ sizeof(hc) };
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
        (hc.dwFlags & HCF_HIGHCONTRASTON))
        return false; // high contrast brings its own colours
#if defined(UNLOCKERX_PREVIEW) || defined(UNLOCKERX_TEST_HOOKS)
    wchar_t forced[8];
    if (GetEnvironmentVariableW(L"UNLOCKERX_THEME", forced, _countof(forced))) {
        if (!lstrcmpiW(forced, L"dark"))
            return true;
        if (!lstrcmpiW(forced, L"light"))
            return false;
    }
#endif
    // "Choose your app mode" in Settings > Personalization > Colors.
    DWORD light = 1, size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\"
                     L"Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light,
                     &size) != ERROR_SUCCESS)
        return false;
    return light == 0;
}

void Refresh() {
    g_dark = SystemWantsDark();
}

// The dark header theme draws its labels almost black; the header reports its
// drawing to the list view, so recolour the text from there.
LRESULT CALLBACK ListViewSubclass(HWND list, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR, DWORD_PTR) {
    if (msg == WM_NOTIFY && g_dark) {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm->code == NM_CUSTOMDRAW && nm->hwndFrom == ListView_GetHeader(list)) {
            auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(lp);
            if (cd->dwDrawStage == CDDS_PREPAINT)
                return CDRF_NOTIFYITEMDRAW;
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
                SetTextColor(cd->hdc, kDarkText);
                return CDRF_DODEFAULT;
            }
        }
    }
    return DefSubclassProc(list, msg, wp, lp);
}

void ApplyToListView(HWND list) {
    SetWindowSubclass(list, ListViewSubclass, 1, 0); // no-op if already set
    SetWindowTheme(list, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    COLORREF back = g_dark ? kDarkList : GetSysColor(COLOR_WINDOW);
    ListView_SetBkColor(list, back);
    ListView_SetTextBkColor(list, back);
    ListView_SetTextColor(list, g_dark ? kDarkText : GetSysColor(COLOR_WINDOWTEXT));
    if (HWND header = ListView_GetHeader(list)) {
        SetWindowTheme(header, g_dark ? L"DarkMode_ItemsView" : nullptr, nullptr);
        SendMessageW(header, WM_THEMECHANGED, 0, 0);
    }
}

BOOL CALLBACK ApplyToChild(HWND child, LPARAM) {
    wchar_t cls[64];
    GetClassNameW(child, cls, _countof(cls));
    if (!lstrcmpiW(cls, WC_LISTVIEWW))
        ApplyToListView(child);
    else if (!lstrcmpiW(cls, WC_TREEVIEWW)) {
        SetWindowTheme(child, g_dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        TreeView_SetBkColor(child, g_dark ? kDarkList : (COLORREF)-1);
        TreeView_SetTextColor(child, g_dark ? kDarkText : (COLORREF)-1);
    }
    else if (!lstrcmpiW(cls, WC_BUTTONW))
        SetWindowTheme(child, g_dark ? L"DarkMode_Explorer" : nullptr, nullptr);
    else if (!lstrcmpiW(cls, WC_COMBOBOXW) || !lstrcmpiW(cls, WC_EDITW))
        SetWindowTheme(child, g_dark ? L"DarkMode_CFD" : nullptr, nullptr);
    else if (!lstrcmpiW(cls, PROGRESS_CLASSW))
        SetWindowTheme(child, g_dark ? L"DarkMode_CopyEngine" : nullptr, nullptr);
    SendMessageW(child, WM_THEMECHANGED, 0, 0);
    return TRUE;
}

// --- The window menu (system menu) in dark mode -----------------------------
// Windows draws menus light unless the program opts in through undocumented
// uxtheme functions. Instead, while the dark theme is on, the items of the
// window menu are owner-drawn (documented): DarkMenu marks them, and
// MeasureMenuItem / DrawMenuItem do the work. In the light theme they are
// given back to Windows. Submenus are done the same way; for an item that
// opens one, Windows would still paint its own (dark) arrow over ours, so its
// area is clipped away once ours is drawn.

constexpr COLORREF kMenuBack = RGB(44, 44, 44);      // as Windows' dark menus
constexpr COLORREF kMenuHot = RGB(61, 61, 61);       // item under the mouse
constexpr COLORREF kMenuGrayed = RGB(120, 120, 120); // disabled item
constexpr COLORREF kMenuLine = RGB(70, 70, 70);      // separator
constexpr ULONG_PTR kMenuMark = 0x554E4D58;          // "UXMN": an item of ours

HBRUSH g_menuBrush = nullptr;

struct MenuItem {
    ULONG_PTR mark = kMenuMark;
    std::wstring text;     // "&Label\tAccelerator"; empty for a separator
    HBITMAP bitmap = nullptr; // Windows' own bitmap on the item, given back later
    wchar_t glyph = 0;     // Segoe icon drawn for that bitmap, or 0
    bool submenu = false;  // opens a submenu: an arrow on the right
};

constexpr wchar_t kGlyphCheck = 0xE73E;   // CheckMark, for the checked item
constexpr wchar_t kGlyphSubmenu = 0xE76C; // ChevronRight
std::map<HMENU, std::vector<std::unique_ptr<MenuItem>>> g_menuItems;

// The Segoe icon standing for one of the bitmaps Windows puts on its
// window-menu items (restore, minimize, maximize, close).
wchar_t GlyphFor(HBITMAP bmp) {
    if (bmp == HBMMENU_POPUP_CLOSE) return 0xE8BB;
    if (bmp == HBMMENU_POPUP_RESTORE) return 0xE923;
    if (bmp == HBMMENU_POPUP_MAXIMIZE) return 0xE922;
    if (bmp == HBMMENU_POPUP_MINIMIZE) return 0xE921;
    return 0;
}

void DarkMenu(HMENU menu, bool dark) {
    if (!menu)
        return;
    MENUINFO mi{ sizeof(mi) };
    mi.fMask = MIM_BACKGROUND;
    mi.hbrBack = dark ? g_menuBrush : nullptr;
    SetMenuInfo(menu, &mi);
    auto& items = g_menuItems[menu];
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        wchar_t text[256] = L"";
        MENUITEMINFOW it{ sizeof(it) };
        it.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_STRING | MIIM_BITMAP | MIIM_SUBMENU;
        it.dwTypeData = text;
        it.cch = _countof(text);
        if (!GetMenuItemInfoW(menu, i, TRUE, &it))
            continue;
        DarkMenu(it.hSubMenu, dark);
        auto* ours = reinterpret_cast<MenuItem*>(it.dwItemData);
        const bool marked = (it.fType & MFT_OWNERDRAW) && ours &&
                            ours->mark == kMenuMark;
        if (dark == marked)
            continue;
        // An item with a bitmap is measured by Windows, not by WM_MEASUREITEM:
        // the bitmap comes off while the item is ours.
        MENUITEMINFOW set{ sizeof(set) };
        set.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_BITMAP;
        if (dark) {
            auto item = std::make_unique<MenuItem>();
            if (!(it.fType & MFT_SEPARATOR))
                item->text = text;
            item->bitmap = it.hbmpItem;
            item->glyph = GlyphFor(it.hbmpItem);
            item->submenu = it.hSubMenu != nullptr;
            set.fType = it.fType | MFT_OWNERDRAW;
            set.dwItemData = reinterpret_cast<ULONG_PTR>(item.get());
            set.hbmpItem = nullptr;
            items.push_back(std::move(item));
        } else {
            set.fType = it.fType & ~MFT_OWNERDRAW;
            set.dwItemData = 0;
            set.hbmpItem = ours->bitmap;
            if (!(it.fType & MFT_SEPARATOR)) {
                set.fMask |= MIIM_STRING;
                set.dwTypeData = const_cast<wchar_t*>(ours->text.c_str());
            }
        }
        SetMenuItemInfoW(menu, i, TRUE, &set);
    }
    if (!dark)
        g_menuItems.erase(menu); // the items no longer point at them
}

// The window menu `menu` goes with its window: drop the items kept for it and
// its submenus (finding 13 of the release audit: they were kept to the end).
void ForgetMenu(HMENU menu) {
    if (!menu)
        return;
    for (int i = GetMenuItemCount(menu) - 1; i >= 0; --i)
        ForgetMenu(GetSubMenu(menu, i));
    g_menuItems.erase(menu);
}

// The menu font at `dpi` (bold for the default item), and the icon font.
HFONT MenuFont(UINT dpi, bool bold) {
    NONCLIENTMETRICSW ncm{ sizeof(ncm) };
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi))
        return nullptr;
    if (bold)
        ncm.lfMenuFont.lfWeight = FW_BOLD;
    return CreateFontIndirectW(&ncm.lfMenuFont);
}

HFONT GlyphFont(UINT dpi) {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(10, dpi, 96);
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpyW(lf.lfFaceName, L"Segoe Fluent Icons");
    HFONT f = CreateFontIndirectW(&lf);
    // Windows 10 has the older set under its own name.
    wchar_t face[LF_FACESIZE] = L"";
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f);
    GetTextFaceW(dc, LF_FACESIZE, face);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    if (lstrcmpiW(face, L"Segoe Fluent Icons")) {
        DeleteObject(f);
        lstrcpyW(lf.lfFaceName, L"Segoe MDL2 Assets");
        f = CreateFontIndirectW(&lf);
    }
    return f;
}

// Layout at `dpi`: room for the icon on the left, padding on the right.
int MenuScale(int px, UINT dpi) { return MulDiv(px, dpi, 96); }

bool MeasureMenuItem(HWND dlg, MEASUREITEMSTRUCT* m) {
    auto* item = reinterpret_cast<MenuItem*>(m->itemData);
    if (m->CtlType != ODT_MENU || !item || item->mark != kMenuMark)
        return false;
    const UINT dpi = GetDpiForWindow(dlg);
    if (item->text.empty()) { // separator
        m->itemWidth = 0;
        m->itemHeight = MenuScale(9, dpi);
        return true;
    }
    HFONT font = MenuFont(dpi, true); // the widest case: bold
    HDC dc = GetDC(dlg);
    HGDIOBJ old = SelectObject(dc, font);
    const size_t tab = item->text.find(L'\t');
    RECT label{}, accel{};
    DrawTextW(dc, item->text.substr(0, tab).c_str(), -1, &label,
              DT_SINGLELINE | DT_CALCRECT);
    if (tab != std::wstring::npos)
        DrawTextW(dc, item->text.substr(tab + 1).c_str(), -1, &accel,
                  DT_SINGLELINE | DT_CALCRECT);
    SelectObject(dc, old);
    ReleaseDC(dlg, dc);
    DeleteObject(font);
    m->itemWidth = MenuScale(36, dpi) + label.right +
                   (accel.right ? MenuScale(40, dpi) + accel.right : 0) +
                   MenuScale(item->submenu ? 36 : 16, dpi);
    m->itemHeight = label.bottom + MenuScale(10, dpi);
    return true;
}

bool DrawMenuItem(HWND dlg, const DRAWITEMSTRUCT* d) {
    auto* item = reinterpret_cast<MenuItem*>(d->itemData);
    if (d->CtlType != ODT_MENU || !item || item->mark != kMenuMark)
        return false;
    const UINT dpi = GetDpiForWindow(dlg);
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    FillRect(dc, &r, g_menuBrush);
    if (item->text.empty()) {
        RECT line{ r.left + MenuScale(12, dpi), (r.top + r.bottom) / 2,
                   r.right - MenuScale(12, dpi), (r.top + r.bottom) / 2 + 1 };
        HBRUSH b = CreateSolidBrush(kMenuLine);
        FillRect(dc, &line, b);
        DeleteObject(b);
        return true;
    }
    const bool grayed = (d->itemState & (ODS_GRAYED | ODS_DISABLED)) != 0;
    if ((d->itemState & ODS_SELECTED) && !grayed) {
        RECT hot{ r.left + MenuScale(4, dpi), r.top, r.right - MenuScale(4, dpi),
                  r.bottom };
        HBRUSH b = CreateSolidBrush(kMenuHot);
        HGDIOBJ oldBrush = SelectObject(dc, b);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        const int round = MenuScale(8, dpi);
        RoundRect(dc, hot.left, hot.top, hot.right + 1, hot.bottom + 1, round, round);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(b);
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, grayed ? kMenuGrayed : kDarkText);
    const wchar_t mark = item->glyph ? item->glyph
                         : (d->itemState & ODS_CHECKED) ? kGlyphCheck
                                                        : 0;
    if (mark || item->submenu) {
        HFONT g = GlyphFont(dpi);
        HGDIOBJ old = SelectObject(dc, g);
        RECT icon{ r.left, r.top, r.left + MenuScale(36, dpi), r.bottom };
        if (mark)
            DrawTextW(dc, &mark, 1, &icon, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        RECT arrow{ r.right - MenuScale(32, dpi), r.top, r.right - MenuScale(8, dpi),
                    r.bottom };
        if (item->submenu)
            DrawTextW(dc, &kGlyphSubmenu, 1, &arrow,
                      DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(dc, old);
        DeleteObject(g);
    }
    HFONT font = MenuFont(dpi, (d->itemState & ODS_DEFAULT) != 0);
    HGDIOBJ old = SelectObject(dc, font);
    const UINT prefix = (d->itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0;
    const size_t tab = item->text.find(L'\t');
    RECT text{ r.left + MenuScale(36, dpi), r.top, r.right - MenuScale(16, dpi),
               r.bottom };
    DrawTextW(dc, item->text.substr(0, tab).c_str(), -1, &text,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | prefix);
    if (tab != std::wstring::npos)
        DrawTextW(dc, item->text.substr(tab + 1).c_str(), -1, &text,
                  DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(font);
    if (item->submenu) // Windows draws its arrow into this DC next
        ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
    return true;
}

BOOL CALLBACK ForwardSysColorChange(HWND child, LPARAM) {
    SendMessageW(child, WM_SYSCOLORCHANGE, 0, 0);
    return TRUE;
}

LRESULT CALLBACK ForeignDialogSubclass(HWND dlg, UINT msg, WPARAM wp, LPARAM lp,
                                       UINT_PTR, DWORD_PTR) {
    INT_PTR result;
    if (HandleMessage(dlg, msg, wp, lp, result))
        return result;
    return DefSubclassProc(dlg, msg, wp, lp);
}

} // namespace

#ifdef UNLOCKERX_TEST_HOOKS
size_t MenusKeptForTest() {
    return g_menuItems.size();
}
#endif

void ApplyForeign(HWND dlg) {
    SetWindowSubclass(dlg, ForeignDialogSubclass, 1, 0);
    Apply(dlg);
}

void Init() {
    g_backBrush = CreateSolidBrush(kDarkBack);
    g_fieldBrush = CreateSolidBrush(kDarkField);
    g_menuBrush = CreateSolidBrush(kMenuBack);
    Refresh();
}

void Apply(HWND dlg) {
    BOOL dark = g_dark;
    DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    EnumChildWindows(dlg, ApplyToChild, 0);
    DarkMenu(GetSystemMenu(dlg, FALSE), g_dark);
    RedrawWindow(dlg, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
}

bool HandleMessage(HWND dlg, UINT msg, WPARAM wp, LPARAM lp, INT_PTR& result) {
    switch (msg) {
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (!g_dark)
                return false;
            SetTextColor((HDC)wp, kDarkText);
            SetBkColor((HDC)wp, kDarkBack);
            result = (INT_PTR)g_backBrush;
            return true;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (!g_dark)
                return false;
            SetTextColor((HDC)wp, kDarkText);
            SetBkColor((HDC)wp, kDarkField);
            result = (INT_PTR)g_fieldBrush;
            return true;
        case WM_SETTINGCHANGE:
            // Sent to every top-level window when the user switches the theme
            // or turns high contrast on or off (no dark mode then).
            if (wp == SPI_SETHIGHCONTRAST ||
                (lp && !lstrcmpiW(reinterpret_cast<LPCWSTR>(lp),
                                  L"ImmersiveColorSet"))) {
                Refresh();
                Apply(dlg);
            }
            return false; // let the dialog see it too
        case WM_MEASUREITEM:
            if (!MeasureMenuItem(dlg, reinterpret_cast<MEASUREITEMSTRUCT*>(lp)))
                return false;
            result = TRUE;
            return true;
        case WM_DRAWITEM:
            if (!DrawMenuItem(dlg, reinterpret_cast<const DRAWITEMSTRUCT*>(lp)))
                return false;
            result = TRUE;
            return true;
        case WM_DESTROY:
            // No menu is open now; it is destroyed with the window.
            if (!g_menuItems.empty())
                ForgetMenu(GetSystemMenu(dlg, FALSE));
            return false;
        case WM_SYSCOLORCHANGE:
            // System colours changed (a high contrast theme, for one): common
            // controls only learn it from their parent, and the list colours
            // set from them in Apply are taken again.
            EnumChildWindows(dlg, ForwardSysColorChange, 0);
            Refresh();
            Apply(dlg);
            return false;
    }
    return false;
}

} // namespace theme
