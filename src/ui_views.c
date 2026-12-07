/* The Starred, Trash and Other Locations parts of the window: stars, the Trash bar and its dialogs, the drive list. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "ui_motion.h"
#include "dlgtext.h"
#include "views.h"
#include "fresh.h"
#include "starred.h"

/* ---- stars ---- */

bool app_is_starred(int vis) {
    char p[FS_PATH_MAX];
    app_path_of(vis, p, sizeof p);
    return starred_is(p);
}

static void after_star_change(void) {
    if (A.loc == LOC_STARRED) app_reload();
}

static void warn_save(bool ok) {
    if (!ok) ui_toast_s("Could not save the starred list", NULL, CUI_TONE_DANGER, 0);
}

void app_star_toggle_row(int vis) {
    if (vis < 0 || vis >= A.vis_n) return;
    char p[FS_PATH_MAX];
    app_path_of(vis, p, sizeof p);
    warn_save(starred_set(p, !starred_is(p)));
    after_star_change();
}

/* Star the selection, or unstar it when every selected item is starred already. */
void app_star_toggle_selection(void) {
    bool all = A.sel_n > 0;
    char p[FS_PATH_MAX];
    for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) { app_path_of(i, p, sizeof p); if (!starred_is(p)) all = false; }
    bool ok = true;
    for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) { app_path_of(i, p, sizeof p); ok &= starred_set(p, !all); }
    warn_save(ok);
    after_star_change();
}

bool app_selection_all_starred(void) {
    if (A.sel_n == 0) return false;
    char p[FS_PATH_MAX];
    for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) { app_path_of(i, p, sizeof p); if (!starred_is(p)) return false; }
    return true;
}

/* The folder an item lives in, for the Location columns: Home is shortened like in the path bar. */
void view_location_text(int vis, char *out, size_t cap) {
    char p[FS_PATH_MAX], d[FS_PATH_MAX];
    app_path_of(vis, p, sizeof p);
    if (!fs_parent(p, d, sizeof d)) snprintf(d, sizeof d, "%s", p);
    size_t hl = A.places[0][0] ? strlen(A.places[0]) : 0;
    if (A.loc != LOC_FRESH && hl && _strnicmp(d, A.places[0], hl) == 0 && (d[hl] == 0 || d[hl] == '\\')) snprintf(out, cap, "Home%s", d + hl);
    else snprintf(out, cap, "%s", d);
}

/* Open Item Location: the folder that holds the item, with the item selected. */
void views_open_location(void) {
    for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) {
        char p[FS_PATH_MAX], d[FS_PATH_MAX];
        app_path_of(i, p, sizeof p);
        if (!fs_parent(p, d, sizeof d)) return;
        const char *leaf = strrchr(p, '\\');
        act_reselect(leaf ? leaf + 1 : p);
        app_navigate(d);
        return;
    }
}

/* ---- the Trash ---- */

static struct { bool delete_open, delete_focus, empty_open; char title[320]; char **ids; size_t n; } V;

static void toast_hr(const char *title, long hr) {
    wchar_t msg[256] = L"";
    DWORD code = (DWORD)hr;
    if ((code >> 16) == 0x8007) code &= 0xFFFF;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0, msg, 255, NULL);
    while (n && (msg[n - 1] == L'\r' || msg[n - 1] == L'\n' || msg[n - 1] == L' ' || msg[n - 1] == L'.')) msg[--n] = 0;
    char m[512];
    if (!n || !fs_w_to_u8(msg, m, sizeof m)) snprintf(m, sizeof m, "Error 0x%08lx", (unsigned long)hr);
    ui_toast_s(title, m, CUI_TONE_DANGER, 7);
}

static char **selected_ids(size_t *n) {
    size_t count = 0;
    for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) count++;
    char **p = calloc(count + 1, sizeof *p);
    size_t k = 0;
    for (int i = 0; p && k < count && i < A.vis_n; i++) if (A.sel[i]) {
        const char *id = fs_extra(A.list, app_item(i)->id_off);
        if (id[0]) { p[k] = _strdup(id); if (!p[k]) break; k++; }
    }
    *n = k;
    return p;
}

static void free_ids(char **p, size_t n) {
    if (!p) return;
    for (size_t i = 0; i < n; i++) free(p[i]);
    free(p);
}

void views_restore_selection(void) {
    if (A.loc != LOC_TRASH || A.sel_n == 0 || views_task_busy()) return;
    size_t n;
    char **ids = selected_ids(&n);
    if (ids && n) views_task_start(TK_RESTORE, ids, n);
    free_ids(ids, n);
}

void views_ask_delete(bool keyboard) {
    if (A.loc != LOC_TRASH || A.sel_n == 0 || views_task_busy()) return;
    free_ids(V.ids, V.n);
    V.ids = selected_ids(&V.n);
    if (V.n == 1) {
        int i = -1;
        for (int k = 0; k < A.vis_n; k++) if (A.sel[k]) { i = k; break; }
        char nm[260];
        dlg_short_name(i >= 0 ? app_item_name(i) : "", nm, sizeof nm);
        snprintf(V.title, sizeof V.title, "Delete \xE2\x80\x9C%s\xE2\x80\x9D Permanently?", nm);
    } else snprintf(V.title, sizeof V.title, "Delete %d Items Permanently?", (int)V.n);
    V.delete_open = true;
    V.delete_focus = keyboard;
    ui_delete_prompt_started(A.ui);
}

void views_ask_empty(void) {
    if (A.loc == LOC_TRASH && !views_task_busy()) V.empty_open = true;
}

void ui_trash_bar(void) {
    cui_ctx *ui = A.ui;
    bool busy = views_task_busy();
    bool loaded = A.list && fs_list_state(A.list) == FS_DONE;
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {
        char t[64] = "";
        if (loaded) snprintf(t, sizeof t, A.vis_n == 1 ? "1 item" : "%d items", A.vis_n);
        cui_text(ui, t, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
        if (ui_btn(ui, "Restore", CUI_BUTTON_SECONDARY, CUI_SIZE_SM, A.sel_n == 0 || busy)) views_restore_selection();
        if (ui_btn(ui, "Empty Trash\xE2\x80\xA6", CUI_BUTTON_DANGER, CUI_SIZE_SM, !loaded || A.list->count == 0 || busy)) views_ask_empty();
    }
    cui_separator(ui);
}

void ui_fresh_bar(void) {
    cui_ctx *ui = A.ui;
    bool loaded = A.list && fs_list_state(A.list) == FS_DONE;
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 8, .gap = 8, .align = CUI_ALIGN_CENTER) {
        char t[160] = "";
        if (loaded) snprintf(t, sizeof t, A.vis_n == 1 ? "1 group, last 24 hours" : "%d groups, last 24 hours", A.vis_n);
        if (fresh_missed()) snprintf(t + strlen(t), sizeof t - strlen(t), loaded ? ". Some changes were missed." : "Some changes were missed.");
        cui_text(ui, t, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
        if (cui_button(ui, "Move to Trash", .icon = CUI_ICON_TRASH_2, .size = CUI_SIZE_SM, .variant = CUI_BUTTON_DANGER, .disabled = A.sel_n == 0)) act_trash_groups();
    }
    cui_separator(ui);
}

enum ctx_act views_trash_menu(bool ctx_item, bool *keyboard) {
    enum ctx_act act = CTX_NONE;
    cui_ctx *ui = A.ui;
    bool busy = views_task_busy();
    if (ctx_item && A.sel_n > 0) {
        if (ui_cmi("Restore", CUI_ICON_UNDO_2, NULL, busy)) act = CTX_TRASH_RESTORE;
        cui_menu_separator(ui);
        enum ctxmenu_pick pick = ui_cmi("Delete Permanently", CUI_ICON_TRASH_2, "Delete", busy);
        if (pick) { *keyboard = pick == CTXMENU_KEYBOARD; act = CTX_TRASH_DELETE; }
    } else {
        if (ui_cmi("Select All", CUI_ICON_CHECK_CHECK, "Ctrl A", A.vis_n == 0)) act = CTX_SELECT_ALL;
        if (ui_cmi("Empty Trash\xE2\x80\xA6", CUI_ICON_TRASH_2, NULL, A.vis_n == 0 || busy)) act = CTX_TRASH_EMPTY;
    }
    return act;
}

/* Inside the content stack, every frame: the finished task, the dialogs, the sidebar icon. */
void views_frame(void) {
    cui_ctx *ui = A.ui;
    int kind;
    long hr;
    if (views_task_take(&kind, &hr)) {
        if (FAILED(hr)) toast_hr(kind == TK_RESTORE ? "Could not restore" : kind == TK_EMPTY ? "Could not empty the Trash" : "Could not delete", hr);
        views_refresh_trash_count(A.hwnd);
        if (A.loc == LOC_TRASH) app_reload();
    }
    if (views_task_busy()) cui_request_wakeup(ui, 0.05f);
    if (V.delete_open) {
        bool open = true;
        if (ui_delete_prompt(ui, V.title, &open, V.delete_focus, NULL))
            views_task_start(TK_DELETE, V.ids, V.n);
        V.delete_focus = false;
        if (!open) { V.delete_open = false; free_ids(V.ids, V.n); V.ids = NULL; V.n = 0; }
    }
    if (V.empty_open) {
        bool open = true;
        if (ui_dialog_begin(ui, "Empty All Items from Trash?", &open, "All items in the Trash will be permanently deleted.", false, false)) {
            cui_dialog_footer_begin(ui);
            if (ui_btn(ui, "Cancel", CUI_BUTTON_SECONDARY, CUI_SIZE_MD, false)) open = false;
            if (ui_btn(ui, "Empty", CUI_BUTTON_DANGER, CUI_SIZE_MD, false)) { views_task_start(TK_EMPTY, NULL, 0); open = false; }
            cui_dialog_footer_end(ui);
            ui_motion_dialog_end(ui, open);
        }
        if (!open) V.empty_open = false;
    }
}

bool views_modal_open(void) { return V.delete_open || V.empty_open; }
bool views_delete_prompt_open(void) { return V.delete_open; }
int views_state(void) { return (V.delete_open ? 1 : 0) | (V.empty_open ? 2 : 0) | (views_task_busy() ? 4 : 0); }

/* ---- Other Locations ---- */

static int hover_drive = -1;

#define DRIVE_H 64   /* name and bar only; the rows with a second line of text stay 76 */
#define DRIVE_BAR_MAX 420     /* the widest meter */

/* The unit of a drive's sizes in the meter, picked from its total so the numbers stay short: TB with one decimal from
   1 TB, GB with one decimal from 1 GB, else MB. Decimal like fs_format_size. */
static void drive_unit(const fs_drive *d, double *div, const char **unit, const char **fmt) {
    if (d->total >= 1000000000000ull) { *div = 1e12; *unit = "TB"; *fmt = "%.1f"; }
    else if (d->total >= 1000000000ull) { *div = 1e9; *unit = "GB"; *fmt = "%.1f"; }
    else { *div = 1e6; *unit = "MB"; *fmt = "%.0f"; }
}

/* "199.5 GB of 238.2 GB used (84%)", the sidebar's tooltip for a drive: the unit by size as in the meter below. */
void drive_usage_text(const fs_drive *d, char *out, size_t cap) {
    double div; const char *unit, *fmt;
    char used[32], total[32];
    drive_unit(d, &div, &unit, &fmt);
    snprintf(used, sizeof used, fmt, (double)(d->total - d->free) / div);
    snprintf(total, sizeof total, fmt, (double)d->total / div);
    snprintf(out, cap, "%s %s of %s %s used (%d%%)", used, unit, total, unit, (int)((double)(d->total - d->free) * 100.0 / (double)d->total + 0.5));
}

typedef struct { float frac; bool danger; } meter_data;
static void paint_drive_bar(cui_ctx *ui, cui_rect r, void *user) {
    const meter_data *m = user;
    float rad = r.h * 0.5f;
    cui_draw_rect(ui, r, CUI_CORNERS(rad), CUI_TOKEN_COLOR(CUI_TOKEN_CONTROL_TRACK));
    float fw = r.w * (m->frac < 0 ? 0 : m->frac > 1 ? 1 : m->frac);
    if (fw > 0.5f) cui_draw_rect(ui, (cui_rect){ r.x, r.y, fw, r.h }, CUI_CORNERS(rad), m->danger ? CUI_COLOR_DANGER : CUI_COLOR_ACCENT);
}

/* The used space of a drive: accent bar, danger above 90% used; hover readout matches the meter format. */
static bool drive_meter(cui_ctx *ui, const fs_drive *d) {
    double div; const char *unit, *fmt;
    char used_s[32], total_s[32], readout[64];
    drive_unit(d, &div, &unit, &fmt);
    double used_v = (double)(d->total - d->free) / div, total_v = (double)d->total / div;
    float frac = d->total ? (float)((double)(d->total - d->free) / (double)d->total) : 0;
    snprintf(used_s, sizeof used_s, fmt, used_v);
    snprintf(total_s, sizeof total_s, fmt, total_v);
    cui_id bid = cui_make_id(ui, "used");
    cui_rect prev = cui_get_rect(ui, bid);
    cui_vec2 mp = cui_mouse_pos(ui);
    bool bar_hot = prev.w > 0 && mp.x >= prev.x && mp.x < prev.x + prev.w && mp.y >= prev.y && mp.y < prev.y + prev.h;
    if (bar_hot) snprintf(readout, sizeof readout, "Used \xC2\xB7 %s %s \xC2\xB7 %d%%", used_s, unit, (int)(frac * 100.0f + 0.5f));
    else snprintf(readout, sizeof readout, "%s / %s %s", used_s, total_s, unit);
    bool hovered = false;
    meter_data md = { frac, frac > 0.9f };
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 68, .pad_right = 20, .pad_top = 11) {
        cui_column(ui, .width = CUI_FILL, .max_width = DRIVE_BAR_MAX, .gap = 10) {
            cui_row(ui, .width = CUI_FILL) {
                cui_spacer(ui);
                cui_text(ui, readout, .color = CUI_COLOR_TEXT_SECONDARY);
            }
            cui_canvas_result cr = cui_canvas(ui, "used", CUI_FILL, CUI_PX(8), paint_drive_bar, &md, sizeof md);
            hovered = cr.hovered;
        }
    }
    return hovered;
}

static void paint_drive(cui_ctx *ui, cui_rect r, void *user) {
    int i = *(int *)user;
    const fs_drive *d = &A.drives[i];
    cui_draw_rect_border(ui, r, CUI_CORNERS(14), CUI_COLOR_SURFACE_RAISED, CUI_COLOR_BORDER_SUBTLE, 1);
    if (hover_drive == i) cui_draw_rect(ui, r, CUI_CORNERS(14), CUI_COLOR_HOVER);
    cui_draw_icon(ui, CUI_ICON_SERVER, (cui_rect){ r.x + 18, r.y + (r.h - 32) * 0.5f, 32, 32 }, 32, CUI_COLOR_ACCENT);
    float tx = r.x + 68;
    char name[sizeof d->name + 4];
    snprintf(name, sizeof name, "%s", d->name);
    if (d->total) {   /* the meter's readout shares this line: the name gives way, whole characters then an ellipsis */
        char idle[64], hover[64];   /* the widest things the meter writes over the bar */
        double div; const char *unit, *fmt;
        char used[32], total[32];
        drive_unit(d, &div, &unit, &fmt);
        snprintf(used, sizeof used, fmt, (double)(d->total - d->free) / div);
        snprintf(total, sizeof total, fmt, (double)d->total / div);
        snprintf(idle, sizeof idle, "%s / %s %s", used, total, unit);
        snprintf(hover, sizeof hover, "Used \xC2\xB7 %s %s \xC2\xB7 100%%", used, unit);
        float w = cui_measure_text(ui, CUI_FONT_BODY, 15, idle, (int)strlen(idle)).width, w2 = cui_measure_text(ui, CUI_FONT_BODY, 15, hover, (int)strlen(hover)).width;
        float room = (r.w - 68 - 20 > DRIVE_BAR_MAX ? DRIVE_BAR_MAX : r.w - 68 - 20) - (w > w2 ? w : w2) - 16;
        size_t n = strlen(name);
        while (n && cui_measure_text(ui, CUI_FONT_MEDIUM, 14, name, (int)strlen(name)).width > room) {
            do n--; while (n && ((unsigned char)name[n] & 0xC0) == 0x80);
            memcpy(name + n, "\xE2\x80\xA6", 4);
        }
    }
    cui_draw_text(ui, CUI_FONT_MEDIUM, 14, (cui_vec2){ tx, r.y + 12 }, CUI_COLOR_FOREGROUND, name, -1);
    if (!d->total) {
        const char *kind = d->type == DRIVE_CDROM ? "Optical drive" : d->type == DRIVE_REMOTE ? "Network location" : "Not available";
        cui_draw_text(ui, CUI_FONT_BODY, 12, (cui_vec2){ tx, r.y + 36 }, CUI_COLOR_TEXT_SECONDARY, kind, -1);
    }
}

void ui_other_locations(void) {
    cui_ctx *ui = A.ui;
    hover_drive = -1;
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 24, .scroll_y = true, .align = CUI_ALIGN_CENTER) {
        cui_column(ui, .width = CUI_FILL, .max_width = 720, .gap = 8) {
            cui_text(ui, "Devices", .font = CUI_FONT_MEDIUM, .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_gap(ui, 2);
            for (int i = 0; i < A.drive_n; i++) {
                cui_push_id_int(ui, i);
                cui_canvas_result c;
                bool bar_hovered = false;   /* the meter sits over the row: it takes the pointer from the canvas */
                if (A.drives[i].total) {
                    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(DRIVE_H)) {
                        c = cui_canvas(ui, "drive", CUI_FILL, CUI_PX(DRIVE_H), paint_drive, &i, sizeof i);
                        bar_hovered = drive_meter(ui, &A.drives[i]);
                    }
                } else c = cui_canvas(ui, "drive", CUI_FILL, CUI_PX(76), paint_drive, &i, sizeof i);
                if (c.hovered || bar_hovered) hover_drive = i;
                if (c.clicked || (bar_hovered && cui_mouse_clicked(ui, CUI_MOUSE_LEFT))) app_navigate(A.drives[i].root);
                cui_pop_id(ui);
            }
        }
    }
}
