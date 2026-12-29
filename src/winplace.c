/* CUI records the normal client origin in desktop pixels and its size in logical points.
 * The Win32 backend also resolves minimized windows' WPF_RESTORETOMAXIMIZED. */
#include <windows.h>
#include <shellscalingapi.h>
#include <errno.h>
#include <stdlib.h>
#include "profile.h"
#include "winplace.h"

#pragma comment(lib, "shcore.lib")

static const wchar_t file_name[] = L"window.txt";
enum { STEP = 32, LAST_STEP = 12 };

static bool valid(const cui_window_placement *p) {
    return p->has_position && p->width >= WINPLACE_MIN_WIDTH && p->height >= WINPLACE_MIN_HEIGHT &&
           p->width <= 65535 && p->height <= 65535 &&
           (p->state == CUI_WINDOW_NORMAL || p->state == CUI_WINDOW_MAXIMIZED);
}

bool winplace_save(const cui_window_placement *p) {
    if (!valid(p)) return false;
    char buf[96];
    int n = snprintf(buf, sizeof buf, "window-v1 %d %d %d %d %d\n",
                     p->x, p->y, p->width, p->height, p->state == CUI_WINDOW_MAXIMIZED);
    return n > 0 && profile_write(file_name, buf, (size_t)n);
}

static bool load(cui_window_placement *p) {
    wchar_t path[FS_PATH_MAX];
    if (!profile_path(path, file_name)) return false;
    FILE *f = _wfopen(path, L"rb");
    if (!f) return false;
    char buf[96];
    size_t n = fread(buf, 1, sizeof buf, f);
    bool ok = !ferror(f) && n < sizeof buf;
    fclose(f);
    if (!ok || n < 10 || memcmp(buf, "window-v1 ", 10)) return false;
    buf[n] = 0;
    char *s = buf + 10;
    int v[5];
    for (int i = 0; i < 5; i++) {
        char *end;
        errno = 0;
        v[i] = strtol(s, &end, 10);
        if (errno || s == end || *end != (i == 4 ? '\n' : ' ')) return false;
        s = end + 1;
    }
    if (s != buf + n || (v[4] != 0 && v[4] != 1)) return false;
    *p = (cui_window_placement){ v[0], v[1], v[2], v[3], v[4] ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL, true };
    return valid(p);
}

/* Collect the occupied diagonal slots in one pass, without querying other processes for titles. */
typedef struct slots {
    const wchar_t *property;
    POINT origin;
    unsigned occupied;
} slots;

static BOOL CALLBACK collect(HWND hwnd, LPARAM data) {
    slots *s = (slots *)data;
    POINT pt = {0};
    if (GetPropW(hwnd, s->property) && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
        !IsZoomed(hwnd) && ClientToScreen(hwnd, &pt)) {
        int dx = pt.x - s->origin.x;
        if (dx >= 0 && dx <= LAST_STEP * STEP && dx % STEP == 0 && pt.y - s->origin.y == dx)
            s->occupied |= 1u << (dx / STEP);
    }
    return TRUE;
}

static bool choose(cui_window_placement *p, const RECT *work, int dpi, unsigned occupied) {
    int offset = 0;
    if (p->state == CUI_WINDOW_NORMAL) {
        while (occupied & 1) { offset += STEP; occupied >>= 1; }
        if (offset > LAST_STEP * STEP) return false;
    }
    /* Check the whole client including the custom caption, after shifting. */
    int width = MulDiv(p->width, dpi, 96), height = MulDiv(p->height, dpi, 96);
    if (width <= 0 || height <= 0 || p->x < work->left || p->y < work->top ||
        (int64_t)p->x + offset + width > work->right || (int64_t)p->y + offset + height > work->bottom) return false;
    p->x += offset;
    p->y += offset;
    return true;
}

bool winplace_restore(cui_window_placement *p, const wchar_t *window_property) {
    if (!load(p)) return false;
    /* CUI sets process DPI awareness later, during creation. Query in physical pixels here too. */
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    slots s = { window_property, { p->x, p->y }, 0 };
    HMONITOR mon = MonitorFromPoint(s.origin, MONITOR_DEFAULTTONULL);
    MONITORINFO info = { .cbSize = sizeof info };
    UINT dx = 0, dy = 0;
    bool ok = mon && GetMonitorInfoW(mon, &info) && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy));
    if (ok) {
        if (p->state == CUI_WINDOW_NORMAL) EnumWindows(collect, (LPARAM)&s);
        ok = choose(p, &info.rcWork, (int)dx, s.occupied);
    }
    if (old) SetThreadDpiAwarenessContext(old);
    return ok;
}
