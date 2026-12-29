#pragma once
#include "fs.h"
#include <windows.h>
#include <objidl.h>

/* Allocate before dispatch. Open on the worker. Cancellation closes the backing
 * handle for every clone, even when the decoder still owns a reference. */
IStream *preview_stream(void);
bool preview_read_open(IStream *s, const char *path, HWND notify);
void preview_cancel(IStream *s);
bool preview_at(IStream *s, uint64_t pos, void *data, ULONG bytes);
uint64_t preview_bytes(IStream *s);

enum { PREVIEW_LIMIT = 256 * 1024, ZIP_ROWS = 500 };
typedef struct { int start, end, number; bool rtl; } visual_row;
typedef struct {
    char *text;
    const char *encoding;
    visual_row *rows;
    int count, lines;
    bool truncated;
} preview_text;
bool preview_read_text(IStream *s, preview_text *t);
bool preview_wrap(preview_text *t, float width, float (*advance)(const char *, int));
typedef struct { char *name; uint64_t size; bool folder; } zip_row;
typedef struct {
    uint64_t count, folders, bytes;
    zip_row rows[ZIP_ROWS];
} preview_zip;
bool preview_read_zip(IStream *s, preview_zip *z);
void preview_free_zip(preview_zip *z);
