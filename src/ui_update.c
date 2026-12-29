#include "ui.h"
#include "ui_motion.h"
#include "dfm_cui_internal.h"
#include "update.h"
#include "dfm-version.h"
#include "defaultfm.h"
#include "shell.h"
#include <stdio.h>
#include <string.h>

static update_status S;
static bool open;
static int toast = -1;
static char offered[24];
static cui_rect primary, later, skip, notes, footer;
static bool notice;
static bool busy(void) { return S.state == UP_CHECKING || S.state == UP_DOWNLOADING || S.state == UP_APPLYING; }
void ui_update_close(void) { open = false; }
bool ui_update_is_open(void) { return open; }
void ui_update_open(void) { ui_crash_close(); ui_crash_note(CR_UPDATE, 1, 0); update_get(&S); if (!S.attention && S.state != UP_READY && !busy()) update_request(UP_CHECK); open = true; A.sidebar_open = false; ui_popups_close_all(A.ui); }
const char *ui_update_label(void) {
    static char label[64]; update_get(&S);
    if (S.state == UP_READY) return "Restart to Update";
    if (S.attention) { snprintf(label, sizeof label, "Update to %s", S.release.tag); return label; }
    return "Check for Updates";
}
static void paint_dot(cui_ctx *ui, cui_rect r, void *unused) {
    (void)unused;
    cui_draw_circle(ui, (cui_vec2){r.x + r.w - 6, r.y + 6}, 3, CUI_COLOR_ACCENT);
}
void ui_update_dot(void) {
    update_get(&S);
    if ((S.attention || S.state == UP_READY) && app_is_narrow()) {
        cui_canvas(A.ui, "update-dot", CUI_FILL, CUI_FILL, paint_dot, NULL, 0);
        ui_anchor_passthrough(A.ui);
    }
}
static void paint_footer_dot(cui_ctx *ui, cui_rect r, void *user) {
    bool ready = *(const bool *)user;
    cui_color tone = cui_color_of(ui, ready ? CUI_COLOR_SUCCESS : CUI_COLOR_ACCENT);
    cui_vec2 center = { r.x + r.w * 0.5f, r.y + r.h * 0.5f };
    cui_draw_circle(ui, center, 5, cui_alpha(tone, A.dark ? 0.26f : ready ? 0.20f : 0.22f));
    cui_draw_circle(ui, center, 3, tone);
}

void ui_update_footer(void) {
    cui_ctx *ui = A.ui; update_get(&S);
    cui_id id = cui_make_id(ui, "version-footer");
    footer = cui_get_rect(ui, id);
    bool ready = S.state == UP_READY, cue = S.attention || ready;
    bool hover = ui->hot == id && !act_modal_open() && !ui_popup_open_any(ui);
    if (hover) cui__set_cursor(ui, CUI_CURSOR_HAND);
    cui_row(ui, .id = "version-footer", .width = CUI_FILL, .height = CUI_PX(32),
            .pad_x = cue ? 8 : 16, .pad_bottom = cue ? 4 : 0, .align = CUI_ALIGN_CENTER, .gap = 8,
            .bg = !cue && hover ? CUI_COLOR_HOVER : CUI_TRANSPARENT) {
        /* Let CUI hit-test the full slot, including inside the sidebar sheet. */
        cui__mark_interactive(ui, cui__current(ui), 0);
        if (!cue) {
            ui_txt(ui, DFM_VERSION, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_MUTED, true);
        } else {
            cui_color tone = cui_color_of(ui, ready ? CUI_COLOR_SUCCESS : CUI_COLOR_ACCENT);
            float bg = ready ? (A.dark ? (hover ? 0.22f : 0.14f) : (hover ? 0.15f : 0.08f))
                             : (A.dark ? (hover ? 0.24f : 0.16f) : (hover ? 0.18f : 0.12f));
            float border = ready ? (A.dark ? (hover ? 0.58f : 0.38f) : (hover ? 0.56f : 0.36f))
                                 : (A.dark ? (hover ? 0.56f : 0.36f) : (hover ? 0.54f : 0.34f));
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(28), .pad_left = 12, .pad_right = ready ? 12 : 4,
                    .align = CUI_ALIGN_CENTER, .gap = 8, .radius = 8, .bg = cui_alpha(tone, bg),
                    .border = 1, .border_color = cui_alpha(tone, border)) {
                cui_canvas(ui, "update-footer-dot", CUI_PX(12), CUI_PX(12), paint_footer_dot, &ready, sizeof ready);
                ui_anchor_passthrough(ui);
                ui_txt(ui, ready ? "Restart to update" : "Update", CUI_FONT_MEDIUM, 13, CUI_COLOR_FOREGROUND, true);
                if (!ready) {
                    cui_spacer(ui);
                    cui_row(ui, .height = CUI_PX(20), .pad_x = 8, .radius = 999, .align = CUI_ALIGN_CENTER,
                            .bg = hover ? CUI_COLOR_ACCENT_STRONG : CUI_COLOR_ACCENT)
                        ui_txt(ui, S.release.tag, CUI_FONT_MEDIUM, 12, CUI_COLOR_ACCENT_FOREGROUND, true);
                }
            }
        }
    }
    if (hover && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) ui_update_open();
}
void ui_update_frame(void) {
    cui_ctx *ui = A.ui; update_get(&S);
    static int last_state = -1;
    if ((int)S.state != last_state) { last_state = (int)S.state; ui_crash_note(CR_UPDATE, (uint16_t)S.state, 0); }
    if (!ui_crash_notice() && S.attention && S.state == UP_AVAILABLE && strcmp(offered, S.release.tag)) {
        strcpy_s(offered, sizeof offered, S.release.tag);
        if (S.notice) {
            char text[64]; snprintf(text, sizeof text, "Update %s available", S.release.tag);
            toast = cui_toast(ui, text, .action = "Update", .duration = 8);
            update_notified();
        }
    }
    if (toast >= 0 && cui_toast_action_clicked(ui, toast)) { toast = -1; ui_update_open(); }
    if (toast >= 0 && (open || A.sidebar_open || ui_popup_open_any(ui))) { cui_toast_dismiss(ui, toast); toast = -1; }
    primary = later = skip = notes = (cui_rect){0};
    if (!open) return;
    char title[80], caption[160];
    if (S.state == UP_AVAILABLE) snprintf(title, sizeof title, "Update to %s", S.release.tag);
    else if (S.state == UP_READY) snprintf(title, sizeof title, "%s ready to install", S.release.tag);
    else snprintf(title, sizeof title, "%s", S.state == UP_DOWNLOADING ? "Downloading update" : S.state == UP_APPLYING ? "Installing update" : S.state == UP_ERROR ? "Update needs attention" : S.state == UP_CHECKING ? "Checking for updates" : "Dio File Manager");
    if (S.error[0]) snprintf(caption, sizeof caption, "%s", S.error);
    else if (S.state == UP_IDLE) snprintf(caption, sizeof caption, "%s%s", DFM_VERSION, notice ? " — You're up to date" : "");
    else if (S.release.size) snprintf(caption, sizeof caption, "%s \xC2\xB7 %lu KB", DFM_VERSION, S.release.size / 1024);
    else snprintf(caption, sizeof caption, "%s", DFM_VERSION);
    if (ui_motion_dialog_begin(ui, title, &open, &(cui_dialog_opts){.width = 280, .description = caption, .persistent = S.state == UP_APPLYING, .no_close_button = S.state == UP_APPLYING})) {
        ui_box_s(ui, CUI_COLUMN, CUI_FILL, CUI_FIT, 8) {
        if (S.preview) ui_txt(ui, "Local update preview", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_MUTED, false);
        if (S.state == UP_DOWNLOADING) {
            char percent[64]; snprintf(percent, sizeof percent, "%lu%% downloaded", S.release.size ? S.done * 100 / S.release.size : 0);
            ui_txt(ui, percent, 0, 0, (cui_color){0}, false); ui_progress_bar(ui, S.release.size ? (float)S.done / S.release.size : 0, 6, false);
        }
        ui_box_s(ui, CUI_ROW, CUI_FIT, CUI_FIT, 8) {
        if (!busy()) {
            const char *label = S.state == UP_AVAILABLE ? "Download Update" : S.state == UP_READY ? "Restart to Update" : S.state == UP_ERROR ? (S.read_only ? "Open Releases" : "Try Again") : "Check for Updates";
            bool hit = ui_btn(ui, label, CUI_BUTTON_PRIMARY, CUI_SIZE_SM, false); primary = cui_last_rect(ui);
            if (hit) {
                if (S.state == UP_READY) {
                    if (!act_safe_to_restart()) { ui_toast_s("Finish file work before updating", NULL, CUI_TONE_NEUTRAL, 6); }
                    else {
                        wchar_t arg[8192], path[FS_PATH_MAX], test[FS_PATH_MAX], quoted[FS_PATH_MAX * 2 + 3];
                        fs_u8_to_w(A.path, path, FS_PATH_MAX); fs_u8_to_w(app_test_base(), test, FS_PATH_MAX);
                        const wchar_t *loc = A.loc == LOC_RECENT ? L"recent" : A.loc == LOC_STARRED ? L"starred" : A.loc == LOC_TRASH ? L"trash" : A.loc == LOC_OTHER ? L"other" : A.loc == LOC_FRESH ? L"fresh" : L"folder";
                        swprintf_s(arg, 8192, L"--loc %s", loc);
                        bool ok = true;
                        if (A.loc == LOC_FOLDER && *path) {
                            ok = update_quote(path, quoted, sizeof quoted / sizeof *quoted);
                            if (ok) wcscat_s(arg, 8192, L" --path "); if (ok) wcscat_s(arg, 8192, quoted);
                        }
                        if (*test) {
                            ok = ok && update_quote(test, quoted, sizeof quoted / sizeof *quoted);
                            if (ok) wcscat_s(arg, 8192, L" --test-state "); if (ok) wcscat_s(arg, 8192, quoted);
                        }
                        if (A.theme_pref || *test) { wcscat_s(arg, 8192, L" --theme "); wcscat_s(arg, 8192, A.dark ? L"dark" : L"light"); }
                        if (ok) defaultfm_quiesce();
                        if (ok && act_safe_to_restart()) update_apply(arg);
                    }
                } else if (S.state == UP_AVAILABLE || (S.state == UP_ERROR && S.release.size && !S.read_only)) update_request(UP_DOWNLOAD);
                else if (S.read_only) shell_open((HWND)A.hwnd, "https://github.com/omid3098/dio-file-manager/releases/latest");
                else { notice = true; update_request(UP_CHECK); }
            }
        }
        if (S.state == UP_DOWNLOADING) { if (ui_btn(ui, "Cancel", CUI_BUTTON_SECONDARY, CUI_SIZE_SM, false)) update_cancel(); primary = cui_last_rect(ui); }
        if (S.state != UP_APPLYING) { if (ui_btn(ui, "Later", CUI_BUTTON_GHOST, CUI_SIZE_SM, false)) open = false; later = cui_last_rect(ui); }
        }
        if (S.state == UP_AVAILABLE) {
            ui_box_s(ui, CUI_ROW, CUI_FIT, CUI_FIT, 8) {
                if (ui_btn(ui, "Skip Version", CUI_BUTTON_GHOST, CUI_SIZE_SM, false)) { update_request(UP_SKIP); open = false; } skip = cui_last_rect(ui);
                if (S.release.notes[0]) { if (ui_btn(ui, "Release Notes", CUI_BUTTON_GHOST, CUI_SIZE_SM, false)) shell_open((HWND)A.hwnd, S.release.notes); notes = cui_last_rect(ui); }
            }
        }
        }
        ui_motion_dialog_end(ui, open);
    }
}
void ui_update_snapshot(FILE *f) {
    update_status s; update_get(&s);
    char error[256]; size_t n = 0;
    for (const char *p = s.error; *p && n + 2 < sizeof error; p++) { if (*p == '"' || *p == '\\') error[n++] = '\\'; error[n++] = *p; }
    error[n] = 0;
    fprintf(f, ",\"update_toast\":%d,\"update_offered\":\"%s\",\"update_notice\":%d", toast >= 0, offered, s.notice);
    fprintf(f, ",\"update\":{\"state\":%d,\"open\":%d,\"attention\":%d,\"tag\":\"%s\",\"version\":\"%s\",\"error\":\"%s\",\"done\":%lu", s.state, open, s.attention, s.release.tag, DFM_VERSION, error, s.done);
    ui_snap_rect(f, "footer", footer);
    const cui_rect rects[] = {primary, later, skip, notes}; const char *names[] = {"primary", "later", "skip", "notes"};
    for (int i = 0; i < 4; i++) ui_snap_rect(f, names[i], rects[i]);
    fprintf(f, "}");
}
