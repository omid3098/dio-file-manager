#pragma once
#include "preview_load.h"

#define WM_DFM_DECODER (WM_APP + 29)
enum { FRAME_W=1920, FRAME_H=1200 };
typedef enum { PV_OK, PV_LOCKED, PV_BROKEN, PV_UNSUPPORTED, PV_NO_AUDIO, PV_CRASH } preview_error;

/* Complete desired state. The decoder can skip any number of intermediate
 * commands, including during a slow open, without losing a seek or pause. */
typedef struct {
    uint32_t page, seek;
    int w,h;
    float zoom,x,y,position,volume;
    bool paused, muted, hidden, reserved;
} preview_control;
typedef struct {
    uint32_t gen, page, pages;
    int slot, w,h, src_w,src_h;
    float duration, position;
    bool ended, silent, cached;
    preview_error error;
} preview_reply;
typedef struct { char title[256],artist[256],album[256]; DWORD bitrate,rate; } preview_tags;

bool preview_helper_main(int *result);
bool helper_send(HWND hwnd, preview_kind kind, const char *path, const char *name, preview_control control);
int helper_next(preview_reply *reply, const void **pixels, preview_tags *tags);
void helper_consumed(int slot);
void helper_release(bool sync);
LONGLONG helper_silence(void);
void helper_stop(void);
void preview_timeout(void);
void preview_minimize(bool hidden);
void preview_test_mute(void);

/* Child-only decoder entry points. */
typedef struct {
    uint32_t gen,item;
    preview_kind kind;
    preview_control control;
    HWND hwnd;
    bool force_mute;
    char path[FS_PATH_MAX],ext[16];
} preview_request;
typedef struct {
    volatile LONG queued, busy[2], released, wanted;
    volatile LONGLONG silenced;
    preview_tags tags;
    DWORD pixels[2][FRAME_W*FRAME_H];
} preview_shared;
void decoder_run(preview_shared *shared, HANDLE wake);
bool decoder_command(preview_request *request);
void decoder_reply(preview_reply *reply);
