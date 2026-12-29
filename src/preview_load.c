#define COBJMACROS
#include "preview_load.h"
#include "imgdec.h"
#include "crash.h"
#include <process.h>
#include <shlobj.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <stdlib.h>

preview_kind preview_type(const fs_entry *e, const char *name) {
    const char *ext = fs_ext_of(name);
    if (e->flags & FS_DIR) return PV_FOLDER;
    if (!_stricmp(ext, "lnk")) return PV_LINK;
    if (!_stricmp(ext, "pdf")) return PV_PDF;
    if (!_stricmp(ext, "svg")) return PV_SVG;
    if (e->kind == FS_KIND_VIDEO) return PV_VIDEO;
    if (e->kind == FS_KIND_AUDIO) return PV_AUDIO;
    if (e->kind == FS_KIND_IMAGE) return PV_IMAGE;
    if (!_stricmp(ext, "zip") || !_stricmp(ext, "jar") || !_stricmp(ext, "apk") || !_stricmp(ext, "whl")) return PV_ZIP;
    if (!*ext || e->kind == FS_KIND_TEXT || e->kind == FS_KIND_CODE || !_stricmp(ext, "csv") ||
        !_stricmp(ext,"bat") || !_stricmp(ext,"cmd") || !_stricmp(ext,"ps1")) return PV_TEXT;
    return PV_INFO;
}

static void count_items(preview_load *j, wchar_t *path) {
    WIN32_FIND_DATAW f;
    if (wcscat_s(path, FS_WPATH_MAX + 2, L"\\*")) return;
    HANDLE h = FindFirstFileExW(path, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) { j->items = -1; return; }
    do {
        if (wcscmp(f.cFileName, L".") && wcscmp(f.cFileName, L"..")) ++j->items;
    } while (j->items <= 1000 && !j->stop && FindNextFileW(h, &f));
    FindClose(h);
}

static void properties(preview_load *j, const wchar_t *path) {
    const PROPERTYKEY *keys[] = {&PKEY_ItemTypeText, &PKEY_Author, &PKEY_Document_PageCount,
                                 &PKEY_Document_WordCount, &PKEY_Software_ProductName, &PKEY_FileVersion};
    IPropertyStore *store;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr) && SUCCEEDED(SHGetPropertyStoreFromParsingName(path, NULL, GPS_BESTEFFORT,
                                                                     &IID_IPropertyStore, (void **)&store))) {
        for (int i=0; i<_countof(keys) && !j->stop; ++i) {
            PROPVARIANT v = {0};
            wchar_t value[256];
            if (SUCCEEDED(IPropertyStore_GetValue(store, keys[i], &v)) &&
                SUCCEEDED(PropVariantToString(&v, value, 256))) fs_w_to_u8(value, j->props[i], sizeof j->props[i]);
            PropVariantClear(&v);
        }
        IPropertyStore_Release(store);
    }
    if (SUCCEEDED(hr)) CoUninitialize();
}
static void unref(preview_load *j) {
    if (InterlockedDecrement(&j->refs)) return;
    free(j->text.rows);
    free(j->text.text);
    preview_free_zip(&j->zip);
    if (j->stream) IStream_Release(j->stream);
    free(j);
}

static unsigned __stdcall worker(void *arg) {
    crash_thread_init();
    preview_load *j = arg;
    wchar_t path[FS_WPATH_MAX + 2];
    if (j->stream) {
        if (!preview_read_open(j->stream, j->path, j->hwnd)) j->reason = "Could not read file";
        else if (j->kind == PV_ZIP) {
            if (!preview_read_zip(j->stream, &j->zip)) j->reason = "Couldn't read archive directory";
        } else if (!preview_read_text(j->stream, &j->text)) j->reason = "Binary file \xe2\x80\x94 no text preview";
        preview_cancel(j->stream);
        if (j->reason) j->kind = PV_INFO;
    } else if (!j->stop && fs_u8_to_w_long(j->path, path, FS_WPATH_MAX)) {
        if (j->kind == PV_FOLDER) count_items(j, path);
        else properties(j, path);
    }
    InterlockedExchange(&j->done, 1);
    if (!j->stop) PostMessageW(j->hwnd, WM_DFM_PREVIEW, 0, 0);
    unref(j);
    return 0;
}
preview_load *preview_load_start(preview_kind kind, const char *path, HWND hwnd) {
    preview_load *j = calloc(1,sizeof *j);
    if (!j) return NULL;
    j->hwnd = hwnd; j->kind = kind; j->refs = 2;
    strcpy_s(j->path, sizeof j->path, path);
    if (kind == PV_ZIP || kind == PV_TEXT) {
        j->stream = preview_stream();
        if (!j->stream) { free(j); return NULL; }
    }
    uintptr_t thread = _beginthreadex(NULL,0,worker,j,0,NULL);
    if (!thread) { unref(j); unref(j); return NULL; }
    CloseHandle((HANDLE)thread);
    return j;
}
void preview_load_drop(preview_load *j) {
    if (!j) return;
    InterlockedExchange(&j->stop, 1);
    preview_cancel(j->stream);
    unref(j);
}
