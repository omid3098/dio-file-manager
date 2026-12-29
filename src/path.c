/* Paths supplied by the user. Stored paths and file names stay literal. */
#include <windows.h>
#include <shlobj.h>
#include <wchar.h>
#include "fs.h"

bool fs_expand_env(const wchar_t *input, wchar_t *out, unsigned cap) {
    DWORD n = ExpandEnvironmentStringsW(input, out, cap);
    return n && n <= cap;   /* includes the terminator */
}

/* Keep the ordinary path for navigation, even when Win32 needs the extended form. */
const wchar_t *fs_disk_path(const wchar_t *p, wchar_t *buf, unsigned cap) {
    if (wcslen(p) < 248 || (p[0] == L'\\' && (p[2] == L'?' || p[2] == L'.'))) return p;
    bool unc = p[0] == L'\\';
    return _snwprintf_s(buf, cap, _TRUNCATE, unc ? L"\\\\?\\UNC\\%s" : L"\\\\?\\%s", p + (unc ? 2 : 0)) < 0 ? NULL : buf;
}

bool fs_full_path(const wchar_t *in, wchar_t *out, unsigned cap) {
    wchar_t root[] = { in[0], L':', L'\\', 0 };
    if (in[0] && in[1] == L':' && !in[2]) in = root;
    DWORD n = GetFullPathNameW(in, cap, out, NULL);
    if (!n || n >= cap) return false;
    while (n > 3 && out[n - 1] == L'\\') out[--n] = 0;
    return true;
}

static bool known_place_path(const wchar_t *s, wchar_t *out, unsigned cap) {
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);   /* also used before GUI startup */
    bool ok = false;
    if (SUCCEEDED(SHParseDisplayName(s, NULL, &pidl, 0, NULL)) && pidl) {
        ok = SHGetPathFromIDListEx(pidl, out, cap, GPFIDL_DEFAULT) != FALSE;
        CoTaskMemFree(pidl);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

static bool rooted(const wchar_t *s) {
    bool drive = (s[0] >= L'A' && s[0] <= L'Z') || (s[0] >= L'a' && s[0] <= L'z');
    return (s[0] == L'\\' && s[1] == L'\\') || (drive && s[1] == L':' && (!s[2] || s[2] == L'\\'));
}

static void slashes(wchar_t *s) {
    for (; *s; s++) if (*s == L'/') *s = L'\\';
}

fs_target fs_resolve_path(const wchar_t *input, const wchar_t *base, wchar_t *out, unsigned cap) {
    static const wchar_t space[] = L" \t\r\n";
    wchar_t literal[FS_PATH_MAX], expanded[FS_PATH_MAX], joined[2 * FS_PATH_MAX], disk[FS_WPATH_MAX];
    if (!cap || cap > FS_PATH_MAX || wcslen(input) >= cap) return FS_TARGET_NONE;
    input += wcsspn(input, space);
    size_t n = wcslen(input);
    while (n && wcschr(space, input[n - 1])) n--;
    if (n >= 2 && input[0] == L'"' && input[n - 1] == L'"') { input++; n -= 2; }
    if (!n) return FS_TARGET_NONE;
    wmemcpy(literal, input, n);
    literal[n] = 0;
    slashes(literal);
    if (!fs_expand_env(literal, expanded, cap) || !expanded[0]) return FS_TARGET_NONE;
    slashes(expanded);
    const wchar_t *path = expanded;
    for (;;) {
        if (!_wcsnicmp(path, L"shell:", 6) || !wcsncmp(path, L"::{", 3)) {
            if (!known_place_path(path, joined, cap)) return FS_TARGET_NONE;
            path = joined;
        } else if (base && !rooted(path)) {
            /* Never let a relative address consult the process or per-drive current directory. */
            if (!rooted(base) || path[1] == L':') return FS_TARGET_NONE;
            if (path[0] == L'\\') {
                if (base[1] != L':') return FS_TARGET_NONE;
                swprintf_s(joined, _countof(joined), L"%.2s%s", base, path);
            } else if (_snwprintf_s(joined, _countof(joined), _TRUNCATE, L"%s\\%s", base, path) < 0)
                return FS_TARGET_NONE;
            path = joined;
        }
        if (!fs_full_path(path, out, cap)) return FS_TARGET_NONE;
        const wchar_t *p = fs_disk_path(out, disk, _countof(disk));
        if (!p) return FS_TARGET_NONE;
        DWORD attr = GetFileAttributesW(p);
        if (attr != INVALID_FILE_ATTRIBUTES)
            return attr & FILE_ATTRIBUTE_DIRECTORY ? FS_TARGET_FOLDER : FS_TARGET_FILE;
        /* A real absolute path may contain a directory named %TEMP%. Never retry relative to CWD. */
        if (path == literal || !rooted(literal) || !wcscmp(literal, expanded)) return FS_TARGET_NONE;
        path = literal;
    }
}
