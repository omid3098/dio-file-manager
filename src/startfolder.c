#include <windows.h>
#include <string.h>
#include "fs.h"
#include "startfolder.h"

static const wchar_t KEY[] = L"Software\\Dio File Manager", VALUE[] = L"StartFolder";
static char folder[FS_PATH_MAX];
static bool loaded;

const char *start_folder(void) {
    if (loaded) return folder;
    loaded = true;
    wchar_t w[FS_WPATH_MAX];
    DWORD n = sizeof w;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, VALUE, RRF_RT_REG_SZ, NULL, w, &n) != ERROR_SUCCESS || !fs_w_to_u8(w, folder, sizeof folder))
        folder[0] = 0;
    return folder;
}

void start_folder_set(const char *path) {
    wchar_t w[FS_WPATH_MAX];
    loaded = true;
    if (!path || !path[0] || !fs_u8_to_w(path, w, FS_WPATH_MAX)) {
        folder[0] = 0;
        RegDeleteKeyValueW(HKEY_CURRENT_USER, KEY, VALUE);
        return;
    }
    strncpy_s(folder, sizeof folder, path, _TRUNCATE);
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, VALUE, REG_SZ, w, (DWORD)((wcslen(w) + 1) * sizeof *w));
}
