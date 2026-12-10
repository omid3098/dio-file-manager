#include <windows.h>
#include <wchar.h>
#include "winplace.h"

static const wchar_t KEY[] = L"Software\\Dio File Manager", VALUE[] = L"WindowPlacement";
typedef struct { DWORD version; RECT normal; DWORD maximized; } saved_place;

void winplace_save(void *hwnd) {
    WINDOWPLACEMENT wp = { sizeof wp };
    if (!GetWindowPlacement(hwnd, &wp)) return;
    RECT r = wp.rcNormalPosition;
    if (r.right - r.left < 100 || r.bottom - r.top < 100) return;
    saved_place s = { 1, r, wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED)) };
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, VALUE, REG_BINARY, &s, sizeof s);
}

/* A window that is still open where the last one closed would hide under the new one, so the new one steps down and
 * to the right, as Explorer's do. */
typedef struct { HWND self; RECT r; bool taken; wchar_t cls[64]; } probe;

static BOOL CALLBACK find_same(HWND w, LPARAM l) {
    probe *p = (probe *)l;
    wchar_t c[64];
    if (w == p->self || !IsWindowVisible(w) || IsIconic(w) || !GetClassNameW(w, c, 64) || wcscmp(c, p->cls)) return TRUE;
    WINDOWPLACEMENT wp = { sizeof wp };
    if (GetWindowPlacement(w, &wp) && wp.rcNormalPosition.left == p->r.left && wp.rcNormalPosition.top == p->r.top) { p->taken = true; return FALSE; }
    return TRUE;
}

bool winplace_restore(void *hwnd) {
    saved_place s;
    DWORD n = sizeof s;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, VALUE, RRF_RT_REG_BINARY, NULL, &s, &n) != ERROR_SUCCESS || n != sizeof s || s.version != 1) return false;
    probe p = { hwnd, s.normal, false, L"" };
    if (!s.maximized && GetClassNameW(hwnd, p.cls, 64))
        for (int i = 0; i < 12; i++) { p.taken = false; EnumWindows(find_same, (LPARAM)&p); if (!p.taken) break; OffsetRect(&p.r, 32, 32); }
    if (!MonitorFromRect(&p.r, MONITOR_DEFAULTTONULL)) return false;   /* that screen is gone: Windows places it */
    WINDOWPLACEMENT wp = { sizeof wp };
    if (!GetWindowPlacement(hwnd, &wp)) return false;
    wp.rcNormalPosition = p.r;
    wp.showCmd = SW_HIDE;
    wp.flags = 0;
    SetWindowPlacement(hwnd, &wp);
    return s.maximized != 0;
}
