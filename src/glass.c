#include <windows.h>
#include <dwmapi.h>
#include <cui/cui.h>
#include "glass.h"

static const wchar_t KEY[] = L"Software\\Dio File Manager", VALUE[] = L"Glass";
static int chosen = -1;
static bool possible;
static HWND win;

bool glass_chosen(void) {
    if (chosen < 0) {
        DWORD v = 0, n = sizeof v;
        if (RegGetValueW(HKEY_CURRENT_USER, KEY, VALUE, RRF_RT_REG_DWORD, NULL, &v, &n) != ERROR_SUCCESS) v = 0;
        chosen = v ? 1 : 0;
    }
    return chosen > 0;
}

bool glass_on(void) { return possible && glass_chosen(); }

/* DWM uses the window's alpha per pixel (blur behind with an empty region, as GLFW does for a transparent OpenGL window), and
 * DWMWA_SYSTEMBACKDROP_TYPE puts Acrylic behind it. The frame is not extended into the client: that would make DWM draw its
 * own caption buttons under the see-through header, beside the app's. */
static void apply(void) {
    if (!win) return;
    bool on = glass_on();
    HRGN none = on ? CreateRectRgn(0, 0, -1, -1) : NULL;
    DWM_BLURBEHIND bb = { DWM_BB_ENABLE | (on ? DWM_BB_BLURREGION : 0), on, none, FALSE };
    DwmEnableBlurBehindWindow(win, &bb);
    if (none) DeleteObject(none);
    int backdrop = on ? 3 /* DWMSBT_TRANSIENTWINDOW, Acrylic */ : 1 /* DWMSBT_NONE */;
    DwmSetWindowAttribute(win, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &backdrop, sizeof backdrop);
}

void glass_init(void *hwnd, bool can) {
    win = hwnd;
    possible = can;
    if (glass_on()) apply();
}

void glass_set(bool on) {
    chosen = on ? 1 : 0;
    DWORD v = on ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, VALUE, REG_DWORD, &v, sizeof v);
    apply();
}

/* The sidebar is the bare backdrop; the file list and the surfaces over it keep enough of their colour to read on any
 * wallpaper. Menus and dialogs (the raised surface) stay solid: they lie over the list, not over the desktop. */
void glass_tint(void *theme, bool dark) {
    if (!glass_on()) return;
    cui_theme *t = theme;
    t->colors[CUI_TOKEN_BACKGROUND] = cui_alpha(t->colors[CUI_TOKEN_BACKGROUND], dark ? 0.18f : 0.22f);
    t->colors[CUI_TOKEN_SURFACE] = cui_alpha(t->colors[CUI_TOKEN_SURFACE], dark ? 0.62f : 0.68f);
    t->colors[CUI_TOKEN_SURFACE_MUTED] = cui_alpha(t->colors[CUI_TOKEN_SURFACE_MUTED], dark ? 0.5f : 0.55f);
}
