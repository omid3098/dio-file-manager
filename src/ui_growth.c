/* What grew: in a fixed drive's sidebar row, a lighter part of the usage bar and a "+18.4 GB" chip; a click opens a popover with the
 * folders that hold the growth, and a click on one of them opens it. Nothing is drawn while a drive has under 100 MB of growth or no
 * snapshot yet (growth.c decides). The numbers come from growth.c once a frame (a lock and a few additions); the rows only while the popover is open. */
#include "ui.h"
#include "ui_motion.h"
#include "growth.h"
#include <windows.h>
#include <process.h>
#include <string.h>
#include <time.h>

#define CHIP_H 20.0f

typedef struct { bool on, net, partial; char text[40]; float w; int64_t bytes; int slot; } chipinfo;
static struct {
    chipinfo c[26];
    cui_rect chip[26], seg[26];   /* drawn last frame, for the test state */
    bool hover[26];
    int pop1;                     /* drive index + 1 whose popover is open, 0 none */
    growth_view v;                /* the open popover's rows */
    cui_rect row[GROWTH_ROWS];    /* their buttons, last frame */
    int rows_n;
    char pop_since[64];
} S;

static FILE *paint_log;
static HANDLE paint_event;
static volatile LONG64 paint_ticks[52];

static unsigned __stdcall write_paints(void *unused) {
    crash_thread_init();
    bool written[52] = { false };
    (void)unused;
    while (WaitForSingleObject(paint_event, INFINITE) == WAIT_OBJECT_0) {
        for (int i = 0; i < 52; i++) {
            LONG64 tick = InterlockedCompareExchange64(&paint_ticks[i], 0, 0);
            if (!tick || written[i]) continue;
            fprintf(paint_log, "%c %llu %s\n", 'A' + i % 26, (unsigned long long)tick, i < 26 ? "first" : "final");
            written[i] = true;
        }
        fflush(paint_log);
    }
    return 0;
}

void ui_growth_test_log(const char *path) {
    if (!path || !(paint_log = fopen(path, "w"))) return;
    paint_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = paint_event ? (HANDLE)_beginthreadex(NULL, 0, write_paints, NULL, 0, NULL) : NULL;
    if (thread) CloseHandle(thread);
    else { if (paint_event) CloseHandle(paint_event); paint_event = NULL; fclose(paint_log); paint_log = NULL; }
}

static int slot(const fs_drive *d) { int k = d->root[0] - 'A'; return k >= 0 && k < 26 ? k : 25; }

static void day_text(int64_t t, char *out, size_t cap) {
    static const char *const M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    time_t tt = (time_t)t; struct tm lt;
    if (localtime_s(&lt, &tt)) { snprintf(out, cap, "?"); return; }
    snprintf(out, cap, "%s %d", M[lt.tm_mon % 12], lt.tm_mday);
}

static void paint_chip(cui_ctx *ui, cui_rect r, void *user) {
    const chipinfo *c = user;
    if (paint_event) {
        LONG64 tick = (LONG64)GetTickCount64();
        bool changed = InterlockedCompareExchange64(&paint_ticks[c->slot], tick, 0) == 0;
        if (!c->partial) changed |= InterlockedCompareExchange64(&paint_ticks[c->slot + 26], tick, 0) == 0;
        if (changed) SetEvent(paint_event);   /* The window thread never writes a diagnostic file. */
    }
    cui_color ink = ui_icon_ink(ui, cui_color_of(ui, CUI_COLOR_ACCENT), 4.5f);
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MEDIUM, 12, c->text, (int)strlen(c->text));
    cui_draw_text(ui, CUI_FONT_MEDIUM, 12, (cui_vec2){ r.x + (r.w - m.width) / 2, r.y + (r.h - m.line_height) / 2 }, ink, c->text, (int)strlen(c->text));
}
static void paint_chip_hover(cui_ctx *ui, cui_rect r, void *user) {
    cui_draw_rect(ui, r, CUI_CORNERS(6), cui_alpha(cui_color_of(ui, CUI_COLOR_ACCENT), 0.16f));
    paint_chip(ui, r, user);
}
typedef struct { cui_color fill; } segpaint;
static void paint_seg(cui_ctx *ui, cui_rect r, void *user) {
    const segpaint *s = user;
    cui_draw_rect(ui, (cui_rect){ r.x, r.y + (r.h - 3) / 2, r.w, 3 }, CUI_CORNERS(1.5f), s->fill);
}

/* Before the drive's label: the chip's width (0: nothing is drawn for this drive), so the label can leave it room. */
float ui_growth_prepare(const fs_drive *d, float max_w) {
    chipinfo *c = &S.c[slot(d)];
    growth_view v; char sz[24];
    memset(c, 0, sizeof *c);
    if (d->type != 3 /* DRIVE_FIXED */ || !d->total || d->root[0] < 'A' || d->root[0] > 'Z' || !growth_total(d->root[0], growth_now(), &v)) return 0;
    fs_format_size(sz, sizeof sz, (uint64_t)v.bytes);
    snprintf(c->text, sizeof c->text, "+%s%s", sz, v.partial ? " so far" : "");
    c->on = true; c->net = v.net; c->partial = v.partial; c->bytes = v.bytes;
    c->slot = slot(d);
    c->w = cui_measure_text(A.ui, CUI_FONT_MEDIUM, 12, c->text, (int)strlen(c->text)).width + 12;
    if (v.partial && c->w > max_w) {
        snprintf(c->text, sizeof c->text, "+%s\xE2\x80\xA6", sz);
        c->w = cui_measure_text(A.ui, CUI_FONT_MEDIUM, 12, c->text, (int)strlen(c->text)).width + 12;
    }
    return c->w;
}

static void left_trim(const char *p, char *out, size_t cap) {   /* a long path keeps its end: "…\Local\Temp\pip" */
    size_t n = strlen(p);
    if (n <= 34) { snprintf(out, cap, "%s", p); return; }
    const char *q = p + n - 32;
    while ((*q & 0xC0) == 0x80) q++;
    const char *bs = strchr(q, '\\');
    if (bs && bs - q < 12) q = bs + 1;
    snprintf(out, cap, "\xE2\x80\xA6\\%s", q);
}

static void popover(const fs_drive *d, int L) {
    cui_ctx *ui = A.ui;
    growth_view *v = &S.v;
    if (!growth_rows(d->root[0], growth_now(), v)) { S.pop1 = 0; cui_popover_close(ui, "growth"); return; }
    char big[32], sz[24], base[24];
    fs_format_size(sz, sizeof sz, (uint64_t)v->bytes);
    snprintf(big, sizeof big, "+%s", sz);
    day_text(v->base, base, sizeof base);
    if (v->net) snprintf(S.pop_since, sizeof S.pop_since, "since %s", base);
    else snprintf(S.pop_since, sizeof S.pop_since, "new files, last 7 days%s", v->partial ? " \xE2\x80\x94 scan in progress" : "");
    S.rows_n = 0;
    int pick = -1;   /* a click closes the popover after its scopes have ended */
    cui_popover_open(ui, "growth");
    if (ui_motion_popover_begin(ui, "growth", &(cui_popover_opts){ .placement = CUI_PLACE_RIGHT_START, .width = 360, .pad = 16 },
                                UI_MOTION_CTX_S, UI_MOTION_POP_DY)) {
        ui_box_s(ui, CUI_COLUMN, CUI_FILL, CUI_FIT, 16) {
            ui_box_s(ui, CUI_COLUMN, CUI_FILL, CUI_FIT, 4) {
                ui_txt(ui, big, CUI_FONT_MEDIUM, 28, (cui_color){0}, false);
                ui_txt(ui, S.pop_since, CUI_FONT_BODY, 0, CUI_COLOR_TEXT_SECONDARY, false);
            }
            ui_box_s(ui, CUI_COLUMN, CUI_FILL, CUI_FIT, 8) {
                int64_t top = v->n ? v->rows[0].bytes : 1;
                for (int i = 0; i < v->n; i++) {
                    char label[420], amt[32], full[420];
                    if (v->rows[i].path[0]) left_trim(v->rows[i].path, label, sizeof label);
                    else snprintf(label, sizeof label, "Other folders on %c:", d->root[0]);
                    snprintf(full, sizeof full, "%s%s", d->root, v->rows[i].path);
                    fs_format_size(sz, sizeof sz, (uint64_t)v->rows[i].bytes);
                    snprintf(amt, sizeof amt, "+%s", sz);
                    cui_push_id_int(ui, i);
                    ui_box_s(ui, CUI_COLUMN, CUI_FILL, CUI_FIT, 4) {
                        ui_box_s(ui, CUI_ROW, CUI_FILL, CUI_FIT, 8) {
                            if (cui_button(ui, label, .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM, .tooltip = full)) pick = i;
                            S.row[S.rows_n++] = cui_last_rect(ui);
                            cui_spacer(ui);
                            ui_txt(ui, amt, CUI_FONT_MEDIUM, 0, (cui_color){0}, true);
                        }
                        ui_progress_bar(ui, (float)v->rows[i].bytes / (float)top, 3, false);
                    }
                    cui_pop_id(ui);
                }
            }
            if (v->has_shrunk) {
                char label[420], loss[24];
                left_trim(v->shrunk.path, label, sizeof label);
                fs_format_size(sz, sizeof sz, (uint64_t)-v->shrunk.bytes);
                snprintf(loss, sizeof loss, "%s", sz);
                char line[480];
                snprintf(line, sizeof line, "Also shrank: %s \xE2\x88\x92%s", label, loss);
                ui_txt(ui, line, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_MUTED, false);
            }
        }
        cui_popover_end(ui);
    }
    if (pick >= 0) {
        if (v->rows[pick].path[0]) { char full[420]; snprintf(full, sizeof full, "%s%s", d->root, v->rows[pick].path); app_navigate(full); } else app_navigate(d->root);
        S.pop1 = 0; cui_popover_close(ui, "growth");
    }
    if (!cui_popover_is_open(ui, "growth")) S.pop1 = 0;
    (void)L;
}

/* Inside the drive's stack box, after its label and bar. pane_w: the sidebar pane's width. */
void ui_growth_draw(const fs_drive *d, float pane_w) {
    cui_ctx *ui = A.ui;
    int L = slot(d);
    chipinfo *c = &S.c[L];
    if (!c->on) { S.chip[L] = S.seg[L] = (cui_rect){ 0 }; if (S.pop1 == L + 1) { S.pop1 = 0; cui_popover_close(ui, "growth"); } return; }
    bool clicked = false;
    float used = (float)(d->total - d->free) / (float)d->total, g = (float)c->bytes / (float)d->total, bar_w = pane_w - 62;
    if (g > used) g = used;
    if (bar_w > 8 && g > 0) {
        float segw = bar_w * g; if (segw < 4) segw = 4;
        float x0 = bar_w * used - segw; if (x0 < 0) x0 = 0;
        cui_color base = cui_color_of(ui, used > 0.9f ? CUI_COLOR_DANGER : CUI_COLOR_ACCENT);
        segpaint sp = { cui_mix(base, A.dark ? cui_color_of(ui, CUI_COLOR_FOREGROUND) : cui_color_of(ui, CUI_COLOR_SURFACE), 0.55f) };
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 36 + x0, .pad_top = 22) {
            cui_canvas_result r = cui_canvas(ui, "gseg", CUI_PX(segw), CUI_PX(11), paint_seg, &sp, sizeof sp);
            S.seg[L] = r.rect; clicked |= r.clicked;
            char tip[96], sz[24], day[24];
            fs_format_size(sz, sizeof sz, (uint64_t)c->bytes);
            if (c->net) { growth_view v; growth_total(d->root[0], growth_now(), &v); day_text(v.base, day, sizeof day); snprintf(tip, sizeof tip, "%s more than on %s", sz, day); }
            else snprintf(tip, sizeof tip, "%s of new files in the last 7 days%s", sz, c->partial ? " so far; scan in progress" : "");
            cui_tooltip(ui, tip);
        }
    }
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_right = 8, .pad_top = 7) {
        cui_spacer(ui);
        cui_canvas_result r = cui_canvas(ui, "gchip", CUI_PX(c->w), CUI_PX(CHIP_H), S.hover[L] ? paint_chip_hover : paint_chip, c, sizeof *c);
        S.chip[L] = r.rect; S.hover[L] = r.hovered; clicked |= r.clicked;
        if (r.hovered) {
            char tip[96], sz[24], day[24];
            fs_format_size(sz, sizeof sz, (uint64_t)c->bytes);
            if (c->net) { growth_view v; growth_total(d->root[0], growth_now(), &v); day_text(v.base, day, sizeof day); snprintf(tip, sizeof tip, "%s more than on %s", sz, day); }
            else snprintf(tip, sizeof tip, "%s of new files in the last 7 days%s", sz, c->partial ? " so far; scan in progress" : "");
            cui_tooltip(ui, tip);
        }
    }
    if (clicked) {
        cui_popover_close(ui, "growth");
        S.pop1 = S.pop1 == L + 1 ? 0 : L + 1;
    }
    if (S.pop1 == L + 1) popover(d, L);
}

bool ui_growth_open(void) { return S.pop1 > 0; }
void ui_growth_close(void) { S.pop1 = 0; if (A.ui) cui_popover_close(A.ui, "growth"); }

static void json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', f); if ((unsigned char)*s >= 32) fputc(*s, f); }
    fputc('"', f);
}

void ui_growth_snapshot(FILE *f) {
    fprintf(f, ",\"growth\":{\"pop\":%d,\"since\":", S.pop1 - 1);
    json_str(f, S.pop1 > 0 ? S.pop_since : "");
    fprintf(f, ",\"drives\":[");
    bool comma = false;
    for (int i = 0; i < 26; i++) if (S.c[i].on) {
        fprintf(f, "%s{\"root\":\"%c\",\"text\":", comma ? "," : "", 'A' + i); comma = true;
        json_str(f, S.c[i].text);
        fprintf(f, ",\"partial\":%d", S.c[i].partial);
        fprintf(f, ",\"net\":%d,\"bytes\":%lld", S.c[i].net, (long long)S.c[i].bytes);
        ui_snap_rect(f, "chip", S.chip[i]); ui_snap_rect(f, "seg", S.seg[i]); fputc('}', f);
    }
    fprintf(f, "],\"rows\":[");
    for (int i = 0; S.pop1 > 0 && i < S.v.n && i < S.rows_n; i++) {
        fprintf(f, "%s{\"path\":", i ? "," : "");
        json_str(f, S.v.rows[i].path);
        fprintf(f, ",\"bytes\":%lld", (long long)S.v.rows[i].bytes);
        ui_snap_rect(f, "rect", S.row[i]); fputc('}', f);
    }
    fprintf(f, "]}");
}
