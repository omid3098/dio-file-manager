#pragma once
#include "preview_core.h"

typedef enum { PV_INFO, PV_FOLDER, PV_LINK, PV_IMAGE, PV_TEXT, PV_ZIP, PV_PDF, PV_SVG, PV_VIDEO, PV_AUDIO } preview_kind;
typedef struct preview_load {
    LONG refs;
    volatile LONG done, stop;
    HWND hwnd;
    IStream *stream;
    char path[FS_PATH_MAX];
    preview_kind kind;
    preview_text text;
    preview_zip zip;
    int items;
    const char *reason;
    char props[6][256];
} preview_load;

preview_kind preview_type(const fs_entry *entry, const char *name);
preview_load *preview_load_start(preview_kind kind, const char *path, HWND hwnd);
void preview_load_drop(preview_load *load);
