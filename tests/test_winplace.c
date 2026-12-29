/* Exercise file and monitor policy without creating a window. */
#include <wchar.h>
#include "../src/winplace.c"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void) {
    wchar_t root[FS_PATH_MAX], path[FS_PATH_MAX];
    swprintf_s(root, FS_PATH_MAX, L"%hs\\placement-%lu", DFM_TEST_WORK, GetCurrentProcessId());
    CHECK(CreateDirectoryW(root, NULL));
    CHECK(SetEnvironmentVariableW(L"APPDATA", root));
    CHECK(profile_path(path, file_name));
    cui_window_placement p = { -1200, 40, 360, 280, CUI_WINDOW_NORMAL, true }, got;
    CHECK(!load(&got));
    CHECK(winplace_save(&p) && load(&got));
    CHECK(got.x == -1200 && got.y == 40 && got.width == 360 && got.height == 280 &&
          got.state == CUI_WINDOW_NORMAL && got.has_position);
    /* A reader that denies delete must keep the original file intact even if the save fails. */
    HANDLE reader = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(reader != INVALID_HANDLE_VALUE);
    p.state = CUI_WINDOW_MAXIMIZED;
    CHECK(!winplace_save(&p));
    CloseHandle(reader);
    CHECK(load(&got) && got.state == CUI_WINDOW_NORMAL);
    CHECK(winplace_save(&p) && load(&got) && got.state == CUI_WINDOW_MAXIMIZED);
    const char *bad[] = {
        "", "window-v1 12 0 360 280", "window-v1 1 2 359 280 0\n", "window-v1 0 0 360 279 1\n",
        "window-v1 -20 1 640 480 2\n", "window-v1 0 0 -500 320 0\n", "window-v1 1 0 360 280 0\njunk",
        "window-v1 42949672960 0 640 480 0\n", "window-v1 0 0 65536 480 1\n",
        "window-v1 1 2 640 480 0\nwindow-v1 1 2 640 480 1\n"
    };
    for (size_t i = 0; i < _countof(bad); i++) {
        CHECK(profile_write(file_name, bad[i], strlen(bad[i])) && !load(&got));
    }
    const char nul[] = "window-v1 0 0 360 280 1\n\0junk";
    char large[128] = "window-v1 0 0 360 280 0\n";
    CHECK(profile_write(file_name, nul, sizeof nul) && !load(&got));
    CHECK(profile_write(file_name, large, sizeof large) && !load(&got));
    puts("PASS isolated profile, atomic replacement, minimum size, corrupt records");

    RECT work = { -1280, 40, 0, 960 };
    CHECK(choose(&p, &work, 96, 7) && p.x == -1200 && p.y == 40); /* maximized */
    p.state = CUI_WINDOW_NORMAL;
    CHECK(choose(&p, &work, 96, 0) && p.x == -1200 && p.y == 40);
    CHECK(choose(&p, &work, 96, 11) && p.x == -1136 && p.y == 104); /* first gap */
    CHECK(!choose(&p, &work, 96, (1u << 13) - 1)); /* all slots occupied, still room on screen */
    CHECK(choose(&p, &work, 96, (1u << 12) - 1) && p.x == -752 && p.y == 488);
    p.x = -360;
    CHECK(choose(&p, &work, 96, 0));
    CHECK(!choose(&p, &work, 96, 1)); /* would cross right edge */
    CHECK(!choose(&p, &work, 144, 0)); /* same logical size, higher DPI */
    p.x = -800; p.y = 680;
    CHECK(choose(&p, &work, 96, 0) && !choose(&p, &work, 96, 1));
    p.y = 39;
    CHECK(!choose(&p, &work, 96, 0)); /* behind top taskbar */
    p.x = 1000000; p.y = 1000000;
    CHECK(winplace_save(&p) && !winplace_restore(&got, L"DfmTestWindow"));
    puts("PASS negative coordinates, occupied slots, step limit, work area, DPI, disconnected display");
    CHECK(DeleteFileW(path));
    *wcsrchr(path, L'\\') = 0;
    CHECK(RemoveDirectoryW(path) && RemoveDirectoryW(root)); /* no temp file leaked */
    return 0;
}
