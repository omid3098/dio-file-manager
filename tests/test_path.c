#include <windows.h>
#include <shlobj.h>
#include <stdlib.h>
#include <wchar.h>
#include "fs.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static void expect(const wchar_t *text, const wchar_t *base, fs_target kind, const wchar_t *want) {
    wchar_t result[FS_PATH_MAX];
    fs_target got = fs_resolve_path(text, base, result, FS_PATH_MAX);
    if (got != kind || (want && _wcsicmp(result, want))) {
        fwprintf(stderr, L"%ls -> %d %ls, wanted %d %ls\n", text, got, got ? result : L"", kind, want ? want : L"");
        exit(1);
    }
}

int main(void) {
    /* Query the shell before replacing LOCALAPPDATA so its caches stay out of the fixture. */
    PWSTR windows;
    CHECK(SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Windows, 0, NULL, &windows)));
    expect(L"shell:Windows", L"", FS_TARGET_FOLDER, windows);
    CoTaskMemFree(windows);

    wchar_t root[MAX_PATH], sub[MAX_PATH], literal[MAX_PATH], percent[MAX_PATH], file[MAX_PATH], cwd[FS_PATH_MAX];
    CHECK(GetCurrentDirectoryW(FS_PATH_MAX, cwd) < FS_PATH_MAX);
    swprintf_s(root, MAX_PATH, L"%ls\\paths-%lu", DFM_TEST_WORK, GetCurrentProcessId());
    swprintf_s(sub, MAX_PATH, L"%ls\\sub", root);
    swprintf_s(literal, MAX_PATH, L"%ls\\%%TEMP%%", root);
    swprintf_s(percent, MAX_PATH, L"%ls\\100%% final", root);
    swprintf_s(file, MAX_PATH, L"%ls\\file.txt", sub);
    CHECK(CreateDirectoryW(root, NULL) && CreateDirectoryW(sub, NULL));
    CHECK(CreateDirectoryW(literal, NULL) && CreateDirectoryW(percent, NULL));
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    CHECK(h != INVALID_HANDLE_VALUE && CloseHandle(h));
    CHECK(SetCurrentDirectoryW(root));  /* a real %TEMP% in the process CWD */
    CHECK(SetEnvironmentVariableW(L"TEMP", sub) && SetEnvironmentVariableW(L"APPDATA", root));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", root) && SetEnvironmentVariableW(L"USERPROFILE", root));
    wchar_t drive[] = { root[0], L':', 0 }, top[] = { root[0], L':', L'\\', 0 };
    CHECK(SetEnvironmentVariableW(L"SystemDrive", drive) && SetEnvironmentVariableW(L"HOMEDRIVE", drive));
    CHECK(SetEnvironmentVariableW(L"HOMEPATH", root + 2));
    SetEnvironmentVariableW(L"NO_SUCH_VAR", NULL);

    expect(L"%Temp%", NULL, FS_TARGET_FOLDER, sub);
    expect(L"%AppData%", L"", FS_TARGET_FOLDER, root);
    expect(L" \t\"%LocalAppData%/sub/.././sub/\"\r\n", NULL, FS_TARGET_FOLDER, sub);
    expect(L"%SystemDrive%", root, FS_TARGET_FOLDER, top);
    expect(L"%HOMEDRIVE%%HOMEPATH%", L"", FS_TARGET_FOLDER, root);
    expect(L"%NO_SUCH_VAR%", root, FS_TARGET_NONE, NULL);
    expect(literal, L"", FS_TARGET_FOLDER, literal);
    expect(percent, root, FS_TARGET_FOLDER, percent);
    expect(L"%UserProfile%\\sub\\file.txt", L"", FS_TARGET_FILE, file);
    expect(L"file.txt", sub, FS_TARGET_FILE, file);
    expect(L"..", sub, FS_TARGET_FOLDER, root);
    expect(L"sub", root, FS_TARGET_FOLDER, sub);
    expect(L".\\sub", root, FS_TARGET_FOLDER, sub);
    expect(L"sub", L"", FS_TARGET_NONE, NULL);  /* no relative navigation from a special place */
    expect(L"sub", sub, FS_TARGET_NONE, NULL);
    expect(L"  \"\"  ", root, FS_TARGET_NONE, NULL);

    wchar_t result[FS_PATH_MAX], large[FS_PATH_MAX + 1];
    wmemset(large, L'x', FS_PATH_MAX);
    large[FS_PATH_MAX] = 0;
    CHECK(SetEnvironmentVariableW(L"DFM_LARGE", large));
    expect(L"%DFM_LARGE%", root, FS_TARGET_NONE, NULL);
    expect(large, root, FS_TARGET_NONE, NULL);
    unsigned cap = (unsigned)wcslen(root) + 1;
    CHECK(fs_resolve_path(L"%APPDATA%", NULL, result, cap) == FS_TARGET_FOLDER);
    CHECK(fs_resolve_path(L"%TEMP%", NULL, result, cap) == FS_TARGET_NONE);
    CHECK(fs_resolve_path(L"sub", root, result, cap) == FS_TARGET_NONE);

    CHECK(SetCurrentDirectoryW(cwd) && DeleteFileW(file));
    CHECK(RemoveDirectoryW(sub) && RemoveDirectoryW(literal) && RemoveDirectoryW(percent) && RemoveDirectoryW(root));
    puts("PASS environment, literals, quoting, roots, relative paths, file targets, bounds and shell folders");
    return 0;
}
