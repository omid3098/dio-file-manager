#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include "profile.h"
#include "ui.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void) {
    wchar_t root[FS_PATH_MAX], path[FS_PATH_MAX];
    swprintf_s(root, FS_PATH_MAX, L"%s\\start-%lu", DFM_TEST_WORK, GetCurrentProcessId());
    CHECK(CreateDirectoryW(root, NULL) && SetEnvironmentVariableW(L"APPDATA", root));
    CHECK(profile_path(path, L"start.txt"));
    char got[FS_PATH_MAX];
    CHECK(!profile_load_start(got));
    const char *folder = "C:\\Projects\\گزارش فارسی ۱۲۳\\資料";
    CHECK(profile_save_start(folder) && profile_load_start(got) && !strcmp(got, folder));
    CHECK(same_path(got, "c:\\PROJECTS\\گزارش فارسی ۱۲۳\\資料\\"));
    CHECK(!same_path(got, "C:\\Projects\\گزارش فارسی ۱۲۳\\資料2"));
    CHECK(same_path("C:\\", "c:\\") && !same_path("C:\\", "C:"));

    /* A reader that denies replacement must leave the entire old setting intact. */
    HANDLE reader = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(reader != INVALID_HANDLE_VALUE);
    CHECK(!profile_save_start("D:\\") && !profile_save_start(""));
    CloseHandle(reader);
    CHECK(profile_load_start(got) && !strcmp(got, folder));
    CHECK(profile_save_start("\\\\server\\share") && profile_load_start(got) && !strcmp(got, "\\\\server\\share"));
    CHECK(profile_save_start("") && !profile_load_start(got));

    char large[FS_PATH_MAX + 1];
    memset(large, 'x', sizeof large);
    memcpy(large, "C:\\", 3);
    large[FS_PATH_MAX - 1] = 0;
    CHECK(profile_save_start(large) && profile_load_start(got) && !strcmp(large, got));
    large[FS_PATH_MAX - 1] = 'x';
    large[FS_PATH_MAX] = 0;
    CHECK(!profile_save_start(large));
    const char *bad[] = { "", "garbage", "..\\relative", "C:", "C:no", "\\\\host", "\\\\host\\",
                          "C:\\a\nD:\\b", "C:\\bad\xff", large };
    for (size_t i = 0; i < _countof(bad); i++)
        CHECK(profile_write(L"start.txt", bad[i], strlen(bad[i])) && !profile_load_start(got));
    const char nul[] = "C:\\foo\0junk";
    CHECK(profile_write(L"start.txt", nul, sizeof nul - 1) && !profile_load_start(got));
    CHECK(DeleteFileW(path));
    *wcsrchr(path, L'\\') = 0;
    CHECK(RemoveDirectoryW(path) && RemoveDirectoryW(root));
    puts("PASS atomic save, clear, UTF-8, path comparison, bounds and corrupt settings");
    return 0;
}
