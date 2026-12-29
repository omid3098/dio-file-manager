#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include "profile.h"

bool profile_path(wchar_t path[FS_PATH_MAX], const wchar_t *name) {
    wchar_t root[FS_PATH_MAX];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", root, FS_PATH_MAX);
    if (!n || n >= FS_PATH_MAX || n + wcslen(L"\\dio-file-manager\\") + wcslen(name) >= FS_PATH_MAX) return false;
    swprintf_s(path, FS_PATH_MAX, L"%s\\dio-file-manager", root);
    CreateDirectoryW(path, NULL);
    swprintf_s(path, FS_PATH_MAX, L"%s\\dio-file-manager\\%s", root, name);
    return true;
}

bool profile_write(const wchar_t *name, const char *buf, size_t len) {
    wchar_t path[FS_PATH_MAX], tmp[FS_PATH_MAX + 32];
    if (!profile_path(path, name)) return false;
    swprintf_s(tmp, _countof(tmp), L"%s.%lu.tmp", path, GetCurrentProcessId());
    FILE *f = _wfopen(tmp, L"wb");
    if (!f) return false;
    bool ok = (len == 0 || fwrite(buf, 1, len, f) == len);
    if (fclose(f)) ok = false;
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) DeleteFileW(tmp);
    return ok;
}

static bool valid_folder(const char *s, size_t n) {
    if (n < 3 || n >= FS_PATH_MAX) return false;
    bool drive = ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' && s[2] == '\\';
    if (!drive) {
        if (s[0] != '\\' || s[1] != '\\' || s[2] == '\\') return false;
        const char *share = memchr(s + 2, '\\', n - 2);
        if (!share || share + 1 == s + n || share[1] == '\\') return false;
    }
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 32) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, (int)n, NULL, 0) != 0;
}

bool profile_load_start(char folder[FS_PATH_MAX]) {
    wchar_t path[FS_PATH_MAX];
    if (!profile_path(path, L"start.txt")) return false;
    /* A menu opening in one process must not block atomic replacement in another. */
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n;
    bool ok = ReadFile(f, folder, FS_PATH_MAX, &n, NULL) && valid_folder(folder, n);
    CloseHandle(f);
    if (ok) folder[n] = 0;
    return ok;
}

bool profile_save_start(const char *folder) {
    size_t n = strlen(folder);
    return (!n || valid_folder(folder, n)) && profile_write(L"start.txt", folder, n);
}
