#include <windows.h>
#include <aclapi.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shobjidl.h>
#include <stddef.h>

static BOOL move_for_test(LPCWSTR, LPCWSTR, DWORD);
static HRESULT WINAPI create_shell(REFCLSID, IUnknown *, DWORD, REFIID, void **);
#define MoveFileExW move_for_test
#define CoCreateInstance create_shell
#include "../src/defaultfm.c"
#undef CoCreateInstance
#undef MoveFileExW
#include "../src/reselect.h"

#define check(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s (Windows error %lu)\n", __FILE__, __LINE__, #c, GetLastError()); exit(1); } } while (0)
static bool resident_alive, other_desktop, reject_replace;
static unsigned stops, starts;
static wchar_t launcher[MAX_PATH], work[MAX_PATH], root[200];
static const wchar_t *probe_app;

static DWORD WINAPI probe_swap(LPVOID path) {
    HANDLE gate = update_lock_install(path, 0);
    update_unlock_install(gate);
    return gate != NULL;
}

static void check_swap(bool available) {
    if (!probe_app) return;
    HANDLE worker = CreateThread(NULL, 0, probe_swap, (LPVOID)probe_app, 0, NULL);
    DWORD code;
    check(worker && WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0 && GetExitCodeThread(worker, &code) && code == (DWORD)available);
    CloseHandle(worker);
}

/* These checks use the real file/registry code without starting a resident window. */
bool resident_running(void) { return resident_alive; }
bool resident_on_desktop(void) { return resident_alive && !other_desktop; }
bool resident_release(void) { check_swap(true); return resident_alive; }
void resident_stop(void) { stops++; resident_alive = false; }
void resident_end_bridge(void) {}
void resident_start(const wchar_t *path, const wchar_t *args) {
    (void)args;
    check(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES);
    starts++;
    resident_alive = true;
}
bool resident_keys_set(const wchar_t *path, const wchar_t *args) { (void)path; (void)args; return true; }
bool resident_keys_restore(void) { check_swap(false); return true; }
bool resident_keys_reset_wine(void) { return true; }
int fs_w_to_u8(const wchar_t *in, char *out, int cap) { return WideCharToMultiByte(CP_UTF8, 0, in, -1, out, cap, NULL, NULL); }
int fs_u8_to_w(const char *in, wchar_t *out, int cap) { return MultiByteToWideChar(CP_UTF8, 0, in, -1, out, cap); }
const char *fs_name(const fs_list *list, int i) { return list->names + list->items[i].name_off; }

static void reselect_names(void) {
    /* No administrator rights or case-sensitive NTFS directory required. */
    fs_entry items[] = {
        {.flags = FS_HIDDEN},
        {.name_off = sizeof "other"},
        {.name_off = sizeof "other\0Report.txt", .flags = FS_HIDDEN},
    };
    fs_list list = {.items = items, .count = 3, .names = "other\0Report.txt\0report.txt"};
    int vis[] = {1};
    check(reselect_index(&list, "report.txt", true, vis, 1) == 2);
    check(reselect_index(&list, "Report.txt", true, vis, 1) == 1);
    check(reselect_index(&list, "REPORT.TXT", true, vis, 1) == -1);
    check(reselect_index(&list, "OTHER", true, vis, 1) == 0);
    check(reselect_index(&list, "report.txt", false, vis, 1) == 0);
    check(reselect_index(&list, "other", false, vis, 1) == -1);
    puts("PASS reveal prefers exact hidden spelling, ignores ambiguous matches and keeps rename visible-only");
}

static BOOL move_for_test(LPCWSTR staged, LPCWSTR path, DWORD flags) {
    if (reject_replace && (flags & MOVEFILE_REPLACE_EXISTING)) {
        check(GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(staged) != INVALID_FILE_ATTRIBUTES);
        SetLastError(ERROR_SHARING_VIOLATION);
        return FALSE;
    }
    return MoveFileExW(staged, path, flags);
}

static void set_string(const wchar_t *path, const wchar_t *name, const wchar_t *value) {
    HKEY k;
    check(!RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL));
    check(dfm_set_string(k, name, value));
    RegCloseKey(k);
}

static bool exists(const wchar_t *path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }

static void request_bounds(void) {
    /* A real 519-character file path is valid. Adding even one character must not select that file. */
    wchar_t arg[DFM_REQ_PATH + 10] = L"/select,", disk[DFM_REQ_PATH + 8];
    wchar_t *path = arg + wcslen(arg);
    wcscpy_s(path, DFM_REQ_PATH, work);
    size_t parent = wcslen(path);
    while (DFM_REQ_PATH - 1 - wcslen(path) > 200) {
        size_t pos = wcslen(path);
        path[pos++] = L'\\';
        wmemset(path + pos, L'd', 100);
        path[pos + 100] = 0;
        check(CreateDirectoryW(disk_path(path, disk), NULL));
    }
    size_t pos = wcslen(path);
    path[pos++] = L'\\';
    wmemset(path + pos, L'f', DFM_REQ_PATH - 1 - pos);
    path[DFM_REQ_PATH - 1] = 0;
    HANDLE file = CreateFileW(disk_path(path, disk), GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    check(file != INVALID_HANDLE_VALUE && CloseHandle(file));
    dfm_request valid, oversized, folder;
    wchar_t *args[] = { arg };
    defaultfm_request(args, 1, &valid);
    path[DFM_REQ_PATH - 1] = L'x';
    defaultfm_request(args, 1, &oversized);
    path[DFM_REQ_PATH - 1] = 0;
    check(DeleteFileW(disk_path(path, disk)));
    check(CreateDirectoryW(disk_path(path, disk), NULL));
    path[DFM_REQ_PATH - 1] = L'x';
    defaultfm_request(&path, 1, &folder);
    path[DFM_REQ_PATH - 1] = 0;
    check(RemoveDirectoryW(disk_path(path, disk)));
    *wcsrchr(path, L'\\') = 0;
    while (wcslen(path) > parent) {
        check(RemoveDirectoryW(disk_path(path, disk)));
        *wcsrchr(path, L'\\') = 0;
    }
    check(valid.kind == REQ_FOLDER && strlen(valid.select) == DFM_REQ_PATH - 1 - pos);
    check(oversized.kind == REQ_FALLBACK);
    check(folder.kind == REQ_FALLBACK);
    puts("PASS /select accepts a complete 519-character path and rejects a longer path with that prefix");
}

/* Drive the shell reader through the same COM interfaces as Explorer, including a second tab on one HWND. */
static SHANDLE_PTR handles[] = {23, 42, 19};
static int current, released, queries;
static HRESULT count_result, display_result;
static const wchar_t *selection;
static IShellWindows shell;
static IDispatch dispatch;
static IWebBrowser2 browser;
static IServiceProvider provider;
static IShellBrowser top_level;
static IShellView view;
static IFolderView2 folder_view;
static IShellItemArray array;
static IShellItem item;

static HRESULT WINAPI create_shell(REFCLSID cls, IUnknown *outer, DWORD flags, REFIID iid, void **p) {
    check(IsEqualIID(cls, &CLSID_ShellWindows) && IsEqualIID(iid, &IID_IShellWindows));
    *p = &shell;
    return S_OK;
}
#define COM_RELEASE(type) static ULONG WINAPI release_##type(type *p) { released++; return 0; }
COM_RELEASE(IShellWindows)
COM_RELEASE(IDispatch)
COM_RELEASE(IWebBrowser2)
COM_RELEASE(IServiceProvider)
COM_RELEASE(IShellBrowser)
COM_RELEASE(IShellView)
COM_RELEASE(IFolderView2)
COM_RELEASE(IShellItemArray)
COM_RELEASE(IShellItem)
#undef COM_RELEASE
static HRESULT WINAPI get_count(IShellWindows *s, long *n) { *n = _countof(handles); return S_OK; }
static HRESULT WINAPI get_window(IShellWindows *s, VARIANT index, IDispatch **d) {
    check(index.vt == VT_I4 && index.lVal >= 0 && index.lVal < _countof(handles));
    current = index.lVal;
    *d = &dispatch;
    return S_OK;
}
static HRESULT WINAPI get_browser(IDispatch *d, REFIID iid, void **p) {
    check(IsEqualIID(iid, &IID_IWebBrowser2)); *p = &browser; return S_OK;
}
static HRESULT WINAPI get_hwnd(IWebBrowser2 *b, SHANDLE_PTR *h) { *h = handles[current]; return S_OK; }
static HRESULT WINAPI get_provider(IWebBrowser2 *b, REFIID iid, void **p) {
    check(IsEqualIID(iid, &IID_IServiceProvider)); *p = &provider; queries++; return S_OK;
}
static HRESULT WINAPI get_top_level(IServiceProvider *sp, REFGUID svc, REFIID iid, void **p) {
    check(IsEqualIID(svc, &SID_STopLevelBrowser) && IsEqualIID(iid, &IID_IShellBrowser));
    *p = &top_level; return S_OK;
}
static HRESULT WINAPI get_view(IShellBrowser *b, IShellView **p) { *p = &view; return S_OK; }
static HRESULT WINAPI get_fv(IShellView *v, REFIID iid, void **p) {
    check(IsEqualIID(iid, &IID_IFolderView2)); *p = &folder_view; return S_OK;
}
static HRESULT WINAPI view_count(IFolderView2 *fv, UINT type, int *n) {
    check(type == SVGIO_ALLVIEW); *n = 101; return count_result;
}
static HRESULT WINAPI get_folder(IFolderView2 *fv, REFIID iid, void **p) { return E_FAIL; }
static HRESULT WINAPI get_selection(IFolderView2 *fv, BOOL none, IShellItemArray **p) { *p = &array; return S_OK; }
static HRESULT WINAPI item_count(IShellItemArray *a, DWORD *n) { *n = 1; return S_OK; }
static HRESULT WINAPI get_item(IShellItemArray *a, DWORD index, IShellItem **p) {
    check(index == 0); *p = &item; return S_OK;
}
static HRESULT WINAPI get_display_name(IShellItem *it, SIGDN type, LPWSTR *p) {
    check(type == SIGDN_FILESYSPATH);
    if (FAILED(display_result)) return display_result;
    size_t bytes = (wcslen(selection) + 1) * sizeof(wchar_t);
    *p = CoTaskMemAlloc(bytes);
    check(*p);
    memcpy(*p, selection, bytes);
    return S_OK;
}

static void read_view(int hwnd, bool safe, bool expect_view, int expected_rows) {
    bool found;
    int rows = -1;
    wchar_t folder[DFM_REQ_PATH], sel[DFM_REQ_PATH];
    released = queries = 0;
    bool ok = shell_window_read((HWND)(UINT_PTR)hwnd, &found, folder, sel, &rows);
    check(found == expect_view && rows == expected_rows && queries == expect_view);
    /* One shell, two interfaces per tab, and six for the single matching view and its selection. */
    check(released == 1 + 2 * _countof(handles) + 6 * expect_view);
    check(ok == safe);
    if (safe && found) check(!wcscmp(sel, selection));
}

static void shell_views(void) {
    static IShellWindowsVtbl a = { .get_Count=get_count, .Item=get_window, .Release=release_IShellWindows };
    static IDispatchVtbl b = { .QueryInterface=get_browser, .Release=release_IDispatch };
    static IWebBrowser2Vtbl c = { .QueryInterface=get_provider, .get_HWND=get_hwnd, .Release=release_IWebBrowser2 };
    static IServiceProviderVtbl d = { .QueryService=get_top_level, .Release=release_IServiceProvider };
    static IShellBrowserVtbl e = { .QueryActiveShellView=get_view, .Release=release_IShellBrowser };
    static IShellViewVtbl f = { .QueryInterface=get_fv, .Release=release_IShellView };
    static IFolderView2Vtbl g = { .ItemCount=view_count, .GetFolder=get_folder, .GetSelection=get_selection, .Release=release_IFolderView2 };
    static IShellItemArrayVtbl h = { .GetCount=item_count, .GetItemAt=get_item, .Release=release_IShellItemArray };
    static IShellItemVtbl i = { .GetDisplayName=get_display_name, .Release=release_IShellItem };
    shell.lpVtbl = &a; dispatch.lpVtbl = &b; browser.lpVtbl = &c; provider.lpVtbl = &d;
    top_level.lpVtbl = &e; view.lpVtbl = &f; folder_view.lpVtbl = &g; array.lpVtbl = &h; item.lpVtbl = &i;
    selection = L"C:\\picked.txt";
    read_view(77, true, false, -1);
    read_view(42, true, true, 101);
    count_result = E_FAIL;
    read_view(42, true, true, -1);
    count_result = S_OK;
    handles[2] = 42;
    read_view(42, false, true, 101);
    handles[2] = 19;
    wchar_t oversized[DFM_REQ_PATH + 1] = {0};
    selection = wmemset(oversized, L'x', DFM_REQ_PATH);
    read_view(42, false, true, 101);
    display_result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    read_view(42, false, true, 101);
    puts("PASS shell tab ownership, row count fallback, balanced releases and oversized selections");
}

static void reveal_wait(const wchar_t *file) {
    ULONGLONG populated = 0;
    check(folder_contents(work) == FOLDER_EMPTY);
    check(!wait_for_selection(FOLDER_EMPTY, -1, 100, 100, &populated));
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN, NULL);
    check(h != INVALID_HANDLE_VALUE && CloseHandle(h));
    check(folder_contents(work) == FOLDER_HIDDEN);
    check(!wait_for_selection(FOLDER_HIDDEN, 0, 100, 500, &populated));
    check(SetFileAttributesW(file, FILE_ATTRIBUTE_NORMAL));
    check(folder_contents(work) == FOLDER_VISIBLE);
    check(DeleteFileW(file));
    check(wait_for_selection(FOLDER_VISIBLE, -1, 100, 499, &populated));
    check(!wait_for_selection(FOLDER_VISIBLE, -1, 100, 500, &populated));
    check(wait_for_selection(FOLDER_VISIBLE, 0, 100, 850, &populated));
    check(wait_for_selection(FOLDER_VISIBLE, 5, 100, 900, &populated));
    check(wait_for_selection(FOLDER_VISIBLE, 6, 100, 1299, &populated));
    check(!wait_for_selection(FOLDER_VISIBLE, 6, 100, 1300, &populated));
    populated = 0;
    check(wait_for_selection(FOLDER_VISIBLE, 0, 100, 1599, &populated));
    check(!wait_for_selection(FOLDER_VISIBLE, 1, 100, 1600, &populated));
    puts("PASS reveal waits for populated rows, bounded by the listing deadline");
}

static void seed(const wchar_t *app) {
    wchar_t p[520];
    HKEY saved;
    for (int i = 0; i < TARGETS; i++) {
        sub(p, classes_base, TARGET[i].path);
        set_string(p, L"", L"saved Explorer command");
    }
    sub(p, state_base, L"Saved");
    check(!RegCreateKeyExW(HKEY_CURRENT_USER, p, 0, NULL, 0, KEY_WRITE, NULL, &saved, NULL));
    for (int i = 0; i < TARGETS; i++) check(save_target(saved, i));
    RegCloseKey(saved);
    set_string(state_base, L"App", app);
    check(write_commands(launcher, L""));
}

static void check_restored(void) {
    wchar_t p[520], command[1200];
    for (int i = 0; i < TARGETS; i++) {
        sub(p, classes_base, TARGET[i].path);
        check(!read_default(p, command, _countof(command)) && !wcscmp(command, L"saved Explorer command"));
    }
}

static DWORD WINAPI stale_launcher(LPVOID ready) {
    wchar_t app[MAX_PATH];
    check(dfm_get_string(HKEY_CURRENT_USER, state_base, L"App", app, _countof(app)) && !exists(app));
    SetEvent(ready);
    return dfm_recover_registration(5000);
}

static void registration_race(const wchar_t *app) {
    wchar_t missing[MAX_PATH];
    swprintf_s(missing, _countof(missing), L"%s\\missing.exe", work);
    seed(missing);
    HANDLE gate = lock_registration(5000), ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE worker = CreateThread(NULL, 0, stale_launcher, ready, 0, NULL);
    check(gate && ready && worker && WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0);
    /* A different app registers while the stale launcher waits. */
    set_string(state_base, L"App", app);
    check(write_commands(launcher, L""));
    update_unlock_install(gate);
    DWORD code;
    check(WaitForSingleObject(worker, 6000) == WAIT_OBJECT_0 && GetExitCodeThread(worker, &code) && !code);
    CloseHandle(ready); CloseHandle(worker);
    check(defaultfm_enabled() && any_ours());
    check(!dfm_recover_registration(0) && defaultfm_enabled() && any_ours());
    check(defaultfm_disable());
    check_restored();
    puts("PASS folder-open and resident recovery recheck the registered app under the lock");
}

static PSECURITY_DESCRIPTOR deny_access(HANDLE handle, SE_OBJECT_TYPE type, DWORD access) {
    PACL original, denied;
    PSECURITY_DESCRIPTOR sd;
    check(!GetSecurityInfo(handle, type, DACL_SECURITY_INFORMATION, NULL, NULL, &original, NULL, &sd));
    BYTE sid[SECURITY_MAX_SID_SIZE]; DWORD size = sizeof sid;
    check(CreateWellKnownSid(WinWorldSid, NULL, sid, &size));
    EXPLICIT_ACCESSW entry = { access, DENY_ACCESS, NO_INHERITANCE };
    BuildTrusteeWithSidW(&entry.Trustee, sid);
    check(!SetEntriesInAclW(1, &entry, original, &denied));
    check(!SetSecurityInfo(handle, type, DACL_SECURITY_INFORMATION, NULL, NULL, denied, NULL));
    LocalFree(denied);
    return sd;
}

static DWORD restore_access(HANDLE handle, SE_OBJECT_TYPE type, PSECURITY_DESCRIPTOR sd) {
    PACL original;
    BOOL present, defaulted;
    check(GetSecurityDescriptorDacl(sd, &present, &original, &defaulted));
    DWORD result = SetSecurityInfo(handle, type, DACL_SECURITY_INFORMATION, NULL, NULL, original, NULL);
    LocalFree(sd);
    return result;
}

static void read_only_record(const wchar_t *app) {
    seed(app);
    HKEY key, mark;
    check(!RegOpenKeyExW(HKEY_CURRENT_USER, state_base, 0, READ_CONTROL | WRITE_DAC, &key));
    PSECURITY_DESCRIPTOR sd = deny_access(key, SE_REGISTRY_KEY, KEY_SET_VALUE);
    LONG access = RegOpenKeyExW(HKEY_CURRENT_USER, state_base, 0, KEY_SET_VALUE, &mark);
    if (!access) RegCloseKey(mark);
    bool restored = defaultfm_disable();
    DWORD reset = restore_access(key, SE_REGISTRY_KEY, sd);
    RegCloseKey(key);
    check(!reset || reset == ERROR_KEY_DELETED);
    check(access == ERROR_ACCESS_DENIED && restored);
    check_restored();
    check(!defaultfm_enabled());
    puts("PASS saved folder verbs restored with KEY_SET_VALUE denied on the recovery record");
}

static void mapped_replacement(const wchar_t *app, const wchar_t *changed) {
    check(CreateDirectoryW(local_dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
    check(CopyFileW(app, launcher, TRUE));
    HANDLE dir = CreateFileW(local_dir, READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    check(dir != INVALID_HANDLE_VALUE);
    PSECURITY_DESCRIPTOR sd = deny_access(dir, SE_FILE_OBJECT, FILE_ADD_FILE);
    resident_alive = true;
    unsigned before = stops;
    bool staged = copy_launcher(changed, launcher, L"", true);
    check(!restore_access(dir, SE_FILE_OBJECT, sd));
    CloseHandle(dir);
    check(!staged && stops == before && resident_alive && same_content(app, launcher));
    reject_replace = true;
    unsigned was_started = starts;
    check(!copy_launcher(changed, launcher, L"", true) && stops == before + 1 && starts == was_started + 1 &&
          resident_alive && same_content(app, launcher));
    reject_replace = false;
    resident_alive = false;
    puts("PASS staging failure preserves the resident and replacement failure restarts it");

    HANDLE file = CreateFileW(launcher, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    check(file != INVALID_HANDLE_VALUE);
    HANDLE image = CreateFileMappingW(file, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
    check(image);
    void *view = MapViewOfFile(image, FILE_MAP_READ, 0, 0, 0);
    check(view);
    CloseHandle(file);
    check(copy_launcher(app, launcher, L"", true));             /* identical mapped bytes skip replacement */
    check(!copy_launcher(changed, launcher, L"", true) && same_content(app, launcher));
    resident_alive = other_desktop = true;
    check(!copy_launcher(changed, launcher, L"", true) && same_content(app, launcher) && stops == before + 1);
    resident_alive = other_desktop = false;
    check(*(const WORD *)view == IMAGE_DOS_SIGNATURE);
    UnmapViewOfFile(view); CloseHandle(image);
    check(copy_launcher(changed, launcher, L"", true) && same_content(changed, launcher));
    wchar_t backup[MAX_PATH + 48];
    retired_launcher_name(launcher, backup, _countof(backup));
    check(MoveFileExW(launcher, backup, MOVEFILE_WRITE_THROUGH));
    check(copy_launcher(app, launcher, L"", true) && same_content(app, launcher) && !exists(backup));
    puts("PASS identical, mapped, failed and interrupted launcher replacement");
}

static void bridge_cleanup(const wchar_t *app, const wchar_t *installed) {
    seed(installed);
    resident_alive = true;
    probe_app = installed;
    check(DeleteFileW(installed) && dfm_recover_registration(0));
    probe_app = NULL;
    check_restored();
    wchar_t cmd[1200], retired[MAX_PATH + 48], want[1200];
    check(exists(launcher) && dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)));
    swprintf_s(want, _countof(want), L"\"%s\" --cleanup-launcher --test-state \"%s\"", launcher, test_arg);
    check(!wcscmp(cmd, want));
    resident_alive = false;
    defaultfm_bridge_ended();
    check(!exists(launcher) && !dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)));
    puts("PASS folder recovery defers deletion until the Win+E bridge ends");

    check(CreateDirectoryW(local_dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
    check(CopyFileW(app, installed, TRUE) && CopyFileW(app, launcher, TRUE));
    seed(installed);
    resident_alive = true;
    check(restore_registration() && finish_disable(app) && DeleteFileW(installed) && exists(launcher));
    check(dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)) && !wcscmp(cmd, want));
    retired_launcher_name(launcher, retired, _countof(retired));
    check(CopyFileW(app, retired, TRUE));
    resident_alive = false; /* Windows terminated the bridge at sign-out without its usual exit handler. */
    clear_cleanup_entry();
    STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi;
    check(CreateProcessW(launcher, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, work, &si, &pi));
    DWORD code, waited = WaitForSingleObject(pi.hProcess, 10000);
    if (waited != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    check(waited == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code) && !code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    check(!exists(launcher) && !exists(retired) && !dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)));
    puts("PASS the real GUI-subsystem launcher ran RunOnce without the main app and deleted itself");

    check(CreateDirectoryW(local_dir, NULL));
    check(CopyFileW(app, launcher, TRUE) && CopyFileW(app, installed, TRUE));
    seed(installed);
    resident_alive = true;
    HKEY key;
    check(!RegCreateKeyExW(HKEY_CURRENT_USER, runonce_base, 0, NULL, 0, READ_CONTROL | WRITE_DAC, NULL, &key, NULL));
    PSECURITY_DESCRIPTOR sd = deny_access(key, SE_REGISTRY_KEY, KEY_SET_VALUE);
    bool ok = defaultfm_disable();
    check(!restore_access(key, SE_REGISTRY_KEY, sd));
    RegCloseKey(key);
    check(!ok && resident_alive && !defaultfm_enabled() && !dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)));
    check(defaultfm_disable());
    wchar_t self[MAX_PATH];
    check(GetModuleFileNameW(NULL, self, MAX_PATH));
    swprintf_s(want, _countof(want), L"\"%s\" --cleanup-launcher --test-state \"%s\"", self, test_arg);
    check(dfm_get_string(HKEY_CURRENT_USER, runonce_base, CLEANUP_VALUE, cmd, _countof(cmd)) && !wcscmp(cmd, want));
    resident_alive = false;
    defaultfm_bridge_ended();
    check(!exists(launcher) && DeleteFileW(installed));
    puts("PASS denied RunOnce reports failure and a retry selects the new executable for an older launcher");
}

int wmain(int argc, wchar_t **argv) {
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    check(argc == 2);
    DWORD pid = GetCurrentProcessId();
    ULONGLONG tick = GetTickCount64();
    wchar_t local[MAX_PATH], arg[MAX_PATH], installed[MAX_PATH];
    swprintf_s(work, _countof(work), L"%hs\\dfm-reg-%lu-%llu", DFM_TEST_WORK, pid, tick);
    swprintf_s(root, _countof(root), L"Software\\DioFileManagerRound3Tests_%lu_%llu", pid, tick);
    swprintf_s(arg, _countof(arg), L"%s\\test-state", work);
    swprintf_s(local, _countof(local), L"%s\\launcher", work);
    swprintf_s(installed, _countof(installed), L"%s\\installed.exe", work);
    check(CreateDirectoryW(work, NULL));
    reveal_wait(installed);
    reselect_names();
    request_bounds();
    shell_views();
    SetEnvironmentVariableW(L"DFM_TEST_REGROOT", root);
    SetEnvironmentVariableW(L"DFM_TEST_LOCAL", local);
    defaultfm_test_mode(arg);
    check(dfm_launcher_path(launcher, _countof(launcher)));
    registration_race(argv[1]);
    read_only_record(argv[1]);
    check(CopyFileW(argv[1], installed, TRUE));
    HANDLE file = CreateFileW(installed, FILE_APPEND_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
    DWORD size;
    check(file != INVALID_HANDLE_VALUE && WriteFile(file, "X", 1, &size, NULL) && size == 1);
    CloseHandle(file);
    mapped_replacement(argv[1], installed);
    bridge_cleanup(argv[1], installed);
    RegDeleteTreeW(HKEY_CURRENT_USER, root);
    check(!key_exists(root));
    DeleteFileW(test_log);
    check(RemoveDirectoryW(work));
    return 0;
}
