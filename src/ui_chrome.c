/* The window's chrome: sidebar, content header with the path bar, search bar, empty and error states, status pill. */
#include <windows.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "dfm_cui_internal.h"
#include "ui.h"
#include "ui_motion.h"
#include "fresh.h"
#include "dlgtext.h"
#include "watch.h"
#include "sidebar.h"
#include "folderview.h"
#include "profile.h"
#include "dfm-version.h"

static const char *const PLACE_LABEL[7] = { "Home", "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos" };
static const char *const PLACE_ICON[7] = { CUI_ICON_HOUSE, CUI_ICON_MONITOR, CUI_ICON_FILE_TEXT, CUI_ICON_DOWNLOAD,
                                           CUI_ICON_MUSIC, CUI_ICON_IMAGE, CUI_ICON_VIDEO };

bool app_at_place(int which) { return A.loc == LOC_FOLDER && A.places[which][0] && same_path(A.path, A.places[which]); }

/* ---- removing and adding sidebar rows ---- */

static void drive_key(const fs_drive *d, char out[8]) { snprintf(out, 8, "drive:%c", toupper((unsigned char)d->root[0])); }
static void place_key(int i, char out[8]) { snprintf(out, 8, "place%d", i); }

/* Whether a default row that is showing (not removed) is this folder. */
static bool default_row_has(const char *path) {
    char k[8];
    for (int i = 0; i < 7; i++) { place_key(i, k); if (A.places[i][0] && !sidebar_is_hidden(k) && sidebar_same_path(path, A.places[i])) return true; }
    for (int i = 0; i < A.drive_n; i++) { drive_key(&A.drives[i], k); if (!sidebar_is_hidden(k) && sidebar_same_path(path, A.drives[i].root)) return true; }
    return false;
}

/* A folder whose row was not saved (the file could not be written) takes another Add: that Add saves it. */
bool app_sidebar_has(const char *path) { return (sidebar_has(path) && !sidebar_unsaved()) || default_row_has(path); }

/* Brings the hidden default rows back. A folder added while its default row was hidden would show twice: its added row goes. */
static bool restore_hidden_rows(void) {
    if (!sidebar_show_hidden()) return false;
    bool ok = true;
    for (int i = sidebar_count() - 1; i >= 0; i--) {
        char p[FS_PATH_MAX];
        snprintf(p, sizeof p, "%s", sidebar_path(i));
        if (default_row_has(p) && !sidebar_remove(p)) ok = false;
    }
    return ok;
}

DFM_NOINLINE int ui_toast_s(const char *title, const char *desc, cui_tone tone, float dur) {
    cui_toast_opts o = { .description = desc, .tone = tone, .duration = dur };
    return cui_toast_ex(A.ui, title, &o);
}

void ui_toast_hr(const char *title, uint32_t code, const char *path) {
    wchar_t msg[256] = L"";
    DWORD c = (DWORD)code;
    if ((c >> 16) == 0x8007) c &= 0xFFFF;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, c, 0, msg, 255, NULL);
    while (n && (msg[n - 1] == L'\r' || msg[n - 1] == L'\n' || msg[n - 1] == L' ' || msg[n - 1] == L'.')) msg[--n] = 0;
    char m[512], d[DLG_TOAST_DESC_CAP];
    if (!n || !fs_w_to_u8(msg, m, sizeof m)) snprintf(m, sizeof m, (code & 0x80000000u) ? "Error 0x%08lx" : "Error %lu", (unsigned long)code);
    const char *leaf = path ? strrchr(path, '\\') : NULL;
    leaf = leaf ? leaf + 1 : path;
    if (leaf && leaf[0]) {
        char tail[520];
        snprintf(tail, sizeof tail, ": %s", m);
        dlg_quoted_leaf(leaf, tail, d, sizeof d);
    } else snprintf(d, sizeof d, "%s", m);
    ui_toast_s(title, d, CUI_TONE_DANGER, 7);
}

DFM_NOINLINE void ui_snap_rect(FILE *f, const char *key, cui_rect r) {
    if (key) fprintf(f, ",\"%s\":[%.2f,%.2f,%.2f,%.2f]", key, r.x, r.y, r.w, r.h);
    else fprintf(f, "[%.2f,%.2f,%.2f,%.2f]", r.x, r.y, r.w, r.h);
}

void app_sidebar_add(const char *path) {
    if (app_sidebar_has(path)) { ui_toast_s("Already in the Sidebar", NULL, CUI_TONE_NEUTRAL, 0); return; }
    if (sidebar_add(path)) ui_toast_s("Added to Sidebar", NULL, CUI_TONE_NEUTRAL, 0);
    else ui_toast_s(sidebar_has(path) ? "Could not save the sidebar" : "The sidebar is full", NULL, CUI_TONE_DANGER, 0);
}

/* The right-click menu of a row: what it removes ("" for none), and whether it was opened this frame. */
static struct { bool open_here, hit; char key[FS_PATH_MAX]; bool added; } sbm;

/* Test state: every sidebar row of the last frame by its key, and the rows of the open row menu. */
static struct { char key[260]; cui_rect r; bool dim; } srow[96];
static int srow_n;
static cui_rect smenu_remove, smenu_show;
static cui_rect version_rect;

void ui_sidebar_rows_snapshot(FILE *f) {
    fprintf(f, ",\"build_version\":\"%s\"", DFM_VERSION);
    ui_snap_rect(f, "version_rect", version_rect);
    fprintf(f, ",\"sbrows\":[");
    for (int i = 0; i < srow_n; i++) {
        fprintf(f, "%s{\"key\":\"", i ? "," : "");
        for (const char *p = srow[i].key; *p; p++) { if (*p == '"' || *p == '\\') fputc('\\', f); fputc(*p, f); }
        fprintf(f, "\",\"dim\":%d", srow[i].dim);
        ui_snap_rect(f, "r", srow[i].r);
        fputc('}', f);
    }
    fprintf(f, "],\"sbmenu\":{\"remove\":");
    ui_snap_rect(f, NULL, smenu_remove);
    ui_snap_rect(f, "show", smenu_show);
    fputc('}', f);
}

static bool in_rect(cui_rect r, cui_vec2 m) { return m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

/* `over`: the pointer is on what was clicked. For a row that is cui_last_hovered: CUI's hit test is clipped by the list and its layer, a row's unbounded rectangle is not. */
static bool row_right_click(bool over) {
    return over && cui_mouse_clicked(A.ui, CUI_MOUSE_RIGHT) && !act_modal_open() && !ui_popup_open_any(A.ui);
}

/* After a row: a right click on it opens the menu for it. A row with no key (Other Locations) only offers Show Hidden Places. */
static DFM_NOINLINE bool row_rclick(const char *key, bool added) {
    cui_rect r = cui_last_rect(A.ui);
    if (srow_n < 96) { snprintf(srow[srow_n].key, sizeof srow[0].key, "%s", key[0] ? key : "other"); srow[srow_n].dim = false; srow[srow_n++].r = r; }
    if (!row_right_click(cui_last_hovered(A.ui))) return false;
    sbm.hit = true;
    sbm.added = added;
    snprintf(sbm.key, sizeof sbm.key, "%s", key);
    sbm.open_here = key[0] || sidebar_any_hidden();
    return true;
}

/* ---- the header's width budget ----
 * The three window buttons never leave the window. In a wide window the path bar gives way first (down to PATH_PREF), then search
 * moves into the main menu. The view-options button (the view's icon and a chevron; it holds the grid and list choice) stays in the
 * header (a wide window is at least 443 px wide beside the sidebar). Back and Forward never go into the menu: GNOME Files 47 keeps
 * them in the header, and below its 682 px breakpoint (NARROW_BELOW) moves them, with the view controls, into a bar at the
 * window's bottom (ui_bottom_bar). A narrow header has the sidebar button, the path bar, search and the menu, and keeps search in
 * the header as GNOME does (nautilus-toolbar.ui): when it is tight, the path bar alone shrinks, below PATH_MIN too, to PATH_FLOOR. */
enum { PATH_PREF = 144, PATH_MIN = 116, PATH_FLOOR = 40, DRAG_MIN = 32, ICON_BTN_W = 36, VIEW_BTN_W = 66 };   /* VIEW_BTN_W: the icon, the chevron and the button padding */

/* The "Use as Default File Manager" item lives in the main menu. Its rectangles are kept for real-input checks. */
static struct { bool on, was_open, start_here; cui_rect button, item, kb_item, path_sep; } dfm_menu;

void ui_default_fm_snapshot(FILE *f) {
    fprintf(f, ",\"default_fm\":%d", app_default_fm());
    ui_snap_rect(f, "menu_button", dfm_menu.button);
    ui_snap_rect(f, "dfm_item", dfm_menu.item);
    ui_snap_rect(f, "kb_item", dfm_menu.kb_item);
    ui_snap_rect(f, "path_submenu", dfm_menu.path_sep);
}

/* tier 0: everything in the header; 1: search in the menu (a wide window only: a narrow one is always tier 0). */
typedef struct header_plan { int tier; float path_w; bool menu_here, bottom; } header_plan;

static header_plan plan_header(void) {
    header_plan hp = { 0, 0, false, false };
    float vp = cui_viewport_size(A.ui).x;
    bool narrow = app_is_narrow();
    float avail = vp - A.sidebar_px;   /* the content pane: the whole window once the sidebar is gone */
    bool job = act_jobs_active();
    hp.menu_here = hp.bottom = narrow;
    int steps = narrow ? 1 : 2;
    for (int step = 0; step < steps; step++) {
        int right = narrow || step ? 1 : 2;   /* wide: search and view options, then view options alone; narrow: search */
        float right_w = (float)(narrow ? ICON_BTN_W : step ? VIEW_BTN_W : ICON_BTN_W + VIEW_BTN_W);
        int left = narrow ? 1 : 2;   /* the sidebar button, or Back and Forward */
        /* children of the header row: the left buttons, the path bar, a spacer, the job ring, the actions, the menu (narrow
         * only), a 4 px gap and the window buttons (84 px); every child is 4 px from the next and the row pads 8 px each side. */
        int kids = left + 1 + 1 + (job ? 1 : 0) + right + (narrow ? 1 : 0) + 1 + 1;
        float rest = 16 + 36.0f * left + (job ? 36 : 0) + right_w + (narrow ? 36 : 0) + 4 + 84 + 4.0f * (kids - 1) + 4;
        hp.tier = step;
        hp.path_w = avail - rest;
        if (hp.path_w >= (step < steps - 1 ? PATH_PREF : PATH_MIN)) break;
    }
    if (hp.path_w > DRAG_MIN + PATH_PREF) hp.path_w -= DRAG_MIN;   /* keep some empty header to drag the window by */
    if (hp.path_w < (narrow ? PATH_FLOOR : PATH_MIN)) hp.path_w = narrow ? (float)PATH_FLOOR : (float)PATH_MIN;
    return hp;
}

static DFM_NOINLINE bool mrow(cui_ctx *ui, const char *label, const char *icon, bool checked, const char *shortcut) {
    return menu_row(label, cui_menu_item(ui, label, .icon = icon, .checked = checked, .shortcut = shortcut));
}

static void main_menu(const header_plan *hp) {
    cui_ctx *ui = A.ui;
    int action = 0;
    bool search = hp->tier >= 1;   /* a narrow window is at tier 0: search stays in its header */
    ui_box_s(ui, CUI_STACK, CUI_PX(36), CUI_PX(36), 0) {
        int trigger = ui->node_count;   /* CUI adds the trigger before the popup replaces last_node. */
        bool menu_open = ui_motion_menu_begin(ui, "Main Menu", &(cui_menu_opts){ .icon = CUI_ICON_MENU, .icon_only = true });
        dfm_menu.button = cui_last_rect(ui);
        if (menu_open) {
            ui->nodes[trigger].bg = CUI_C(ui, ACTIVE);
            bool folder = A.loc == LOC_FOLDER && !A.searching;
            if (!dfm_menu.was_open) {   /* Another window may have changed either setting. */
                char start[FS_PATH_MAX];
                dfm_menu.on = app_default_fm();
                dfm_menu.start_here = folder && profile_load_start(start) && same_path(start, A.path);
            }
            /* The menu grows when actions move into it: it scrolls where the window is too short for it, and follows the keyboard. */
            menu_rows_begin("menu-scroll");
            cui_column(ui, .id = "menu-scroll", .width = CUI_FILL, .max_height = cui_viewport_size(ui).y - HEADER_H - 24, .scroll_y = true) {
                if (search) {
                    if (mrow(ui, "Search Current Folder", CUI_ICON_SEARCH, A.search_open, "Ctrl F")) action = 1;
                    cui_menu_separator(ui);
                }
                cui_menu_label(ui, "Theme");
                if (mrow(ui, "System", CUI_ICON_MONITOR, A.theme_pref == 0, NULL)) action = 2;
                if (mrow(ui, "Light", CUI_ICON_SUN, A.theme_pref == 1, NULL)) action = 3;
                if (mrow(ui, "Dark", CUI_ICON_MOON, A.theme_pref == 2, NULL)) action = 4;
                cui_menu_separator(ui);
                if (mrow(ui, "Show Hidden Files", CUI_ICON_EYE, A.show_hidden, "Ctrl H")) action = 5;
                if (mrow(ui, "Show System Files", CUI_ICON_SHIELD, A.show_system, NULL)) action = 12;
                if (mrow(ui, "Show App Icons", CUI_ICON_GRID_3X3, A.show_app_icons, NULL)) action = 10;
                if (mrow(ui, "Match Across Keyboards", CUI_ICON_KEYBOARD, fsearch_cross(), NULL)) action = 6;
                dfm_menu.kb_item = cui_get_rect(ui, cui_make_id(ui, "Match Across Keyboards"));
                cui_menu_separator(ui);
                if (folder && mrow(ui, "Start in This Folder", CUI_ICON_MAP_PIN, dfm_menu.start_here, NULL)) action = 11;
                if (mrow(ui, "Use as Default File Manager", CUI_ICON_FOLDER_OPEN, dfm_menu.on, NULL)) action = 7;
                cui_menu_separator(ui);
                if (ui_crash_available() && mrow(ui, "Crash Report\xE2\x80\xA6", CUI_ICON_FILE_TEXT, false, NULL)) action = 9;
                if (mrow(ui, ui_update_label(), CUI_ICON_DOWNLOAD, false, NULL)) action = 8;
                dfm_menu.item = cui_get_rect(ui, cui_make_id(ui, "Use as Default File Manager"));   /* a menu item does not set the last rect */
            }
            cui_menu_end(ui);
        }
        dfm_menu.was_open = menu_open;
        ui_update_dot();
        chrome_veil();
    }
    switch (action) {
    case 1: app_set_search_open(!A.search_open); break;
    case 2: case 3: case 4: app_set_theme(action - 2); break;
    case 5: case 12: app_toggle_visibility(action == 12); break;
    case 6: fsearch_set_cross(!fsearch_cross()); break;
    case 7: app_toggle_default_fm(); dfm_menu.on = app_default_fm(); break;
    case 8: ui_update_open(); break;
    case 9: ui_crash_open(); break;
    case 10: app_toggle_file_icons(); break;
    case 11:
        if (!profile_save_start(dfm_menu.start_here ? "" : A.path))
            ui_toast_s("Could not save the start folder", NULL, CUI_TONE_DANGER, 0);
        break;
    }
}

/* ---- sidebar ---- */

void ui_sidebar_header(void) {
    cui_ctx *ui = A.ui;
    header_plan hp = plan_header();
    ui_box_p(ui, CUI_ROW, CUI_FILL, CUI_PX(HEADER_H), 4, 8, 0, 0, 0) {
        cui_spacer(ui);
        main_menu(&hp);
    }
}

/* The line between the sidebar and the content: a 6 px strip over it. Drag moves the line, a double click makes the sidebar 240 px again.
 * Called first inside the window's row (so the strip's position is the window's, and its press is taken before the file view's band selection looks at it). */
static cui_id edge_id;   /* the strip's id: the file view's band selection leaves a press the strip holds alone */
bool ui_sidebar_edge_held(void) { return edge_id && A.ui->active == edge_id; }

void ui_sidebar_edge(float window_w, float window_h) {
    cui_ctx *ui = A.ui;
    static float grab, press_x;
    static bool dragging;   /* a press that took the line to move it (a double click resets and moves nothing) */
    static bool moved;      /* the pointer left the press point: only then is the width set, so a click never changes the saved width */
    cui_id id = cui_make_id(ui, "sidebar-edge");
    edge_id = id;
    /* The hit test gives a press to the last control built over the point, and the Details table is built after this strip:
     * below the header the strip takes the press itself, so its content-side half resizes as the sidebar-side half does. */
    cui_vec2 m = cui_mouse_pos(ui);
    if (ui->mouse_inside && !ui->hot_layer && (!ui->active || ui->active == id) && m.y >= HEADER_H && fabsf(m.x - A.sidebar_px) <= 3.0f) ui->hot = id;
    cui_interact r = cui__interact(ui, id, CUI_IF_DRAG);
    if (r.active && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) { grab = cui_mouse_pos(ui).x - A.sidebar_px; press_x = cui_mouse_pos(ui).x; moved = false; dragging = !r.double_clicked; }   /* where on the strip it was taken */
    if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) dragging = false;
    float room = window_w - CONTENT_W_MIN;
    if (dragging && r.active && cui_mouse_pos(ui).x != press_x) moved = true;
    if (dragging && r.active && moved) {
        float w = cui_mouse_pos(ui).x - grab;
        if (w > room) w = room;   /* the line stays under the pointer: the content keeps its minimum */
        app_set_sidebar_w((int)floorf(w + 0.5f));
    }
    if (r.double_clicked) app_set_sidebar_w(SIDEBAR_W_DEFAULT);
    if (r.hovered || r.active) cui__set_cursor(ui, CUI_CURSOR_RESIZE_EW);
    float x = A.sidebar_px - 3.0f;
    int h = cui__absolute(ui, id, x, 0, 6, window_h);
    cui__mark_interactive(ui, h, CUI_IF_DRAG);
    ui->nodes[h].flags |= CUI_NF_ON_TOP;
}

/* Where the strip is, for the window's hit test: a press on it never drags the window (called after the headers, so their controls keep their order). */
void ui_sidebar_edge_nodrag(float window_h) { chrome_nodrag((cui_rect){ A.sidebar_px - 3.0f, 0, 6, window_h }); }

void ui_sidebar_slide_begin(float shown, float full, float height) {
    cui_ctx *ui = A.ui;
    int a = cui__absolute(ui, cui_make_id(ui, "sidebar-slide"), shown - full, 0, full, height);
    ui->nodes[a].dir = CUI_COLUMN;
    cui__open(ui, a);
}

void ui_sidebar_slide_end(void) { cui__close(A.ui); }

static DFM_NOINLINE bool nav_row(cui_ctx *ui, const char *label, const char *icon, bool selected, const char *badge) {
    cui_id id = cui_make_id(ui, label) ^ 0x4A570005u;
    cui_interact r = cui__interact(ui, id, CUI_IF_FOCUSABLE);
    struct { float hover, focus; cui_spring press; } *st = cui_state(ui, id, sizeof *st);
    cui__tween(ui, &st->hover, r.hovered ? 1.0f : 0.0f, CUI__T_HOVER);
    cui__tween(ui, &st->focus, r.focus_visible ? 1.0f : 0.0f, CUI__T_FOCUS);
    if (st->press.x == 0 && st->press.v == 0) st->press.x = 1.0f;
    cui__spring(ui, &st->press, r.pressed ? CUI__PRESS_WIDE : 1.0f, CUI_SPRING_SNAPPY);
    int i = cui__node_new(ui, id);
    cui_node *n = &ui->nodes[i];
    n->dir = CUI_ROW; n->align = CUI_ALIGN_CENTER; n->gap = 10;
    n->h = CUI_PX(32); n->pad[1] = n->pad[3] = 10;
    n->w = CUI_FILL; n->self_align = CUI_ALIGN_STRETCH;
    n->radius = CUI_CORNERS(CUI__R_ITEM(ui));
    n->bg = selected ? CUI_C(ui, ACTIVE) : cui_alpha(CUI_C(ui, HOVER), st->hover);
    n->scale = st->press.x;
    cui__mark_interactive(ui, i, CUI_IF_FOCUSABLE);
    if (r.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND);
    cui__open(ui, i);
    cui_color fg = selected ? CUI_C(ui, FOREGROUND) : cui_mix(CUI_C(ui, TEXT_SECONDARY), CUI_C(ui, FOREGROUND), st->hover * 0.6f);
    if (icon) cui__icon_node(ui, icon, 16, selected ? CUI_C(ui, FOREGROUND) : CUI_C(ui, TEXT_SECONDARY));
    int t = cui__text_node(ui, label, cui__display_len(label), selected ? CUI_FONT_MEDIUM : CUI_FONT_BODY, cui__fs(ui, ui->theme.text_body), fg, false);
    ui->nodes[t].line_height = 1.3f; ui->nodes[t].w = CUI_FILL;
    if (badge) {
        int b = cui__text_node(ui, badge, -1, CUI_FONT_MEDIUM, cui__fs(ui, ui->theme.text_xs), CUI_C(ui, TEXT_SECONDARY), false);
        ui->nodes[b].flags |= CUI_NF_TABULAR; ui->nodes[b].line_height = 1.2f;
    }
    cui__close(ui);
    cui__focus_ring(ui, i, st->focus);
    ui->last_id = id;
    return r.clicked;
}

static bool place_row(const char *label, const char *icon, bool selected) {
    return nav_row(A.ui, label, icon, selected, NULL);
}

static struct {
    HANDLE thread;
    volatile LONG done;
    DWORD error;
    char root[4];
    cui_rect buttons[26];
} eject;

static void paint_eject(cui_ctx *ui, cui_rect r, void *unused) {
    (void)unused;
    float x = r.x + r.w / 2, y = r.y + r.h / 2;
    cui_color c = cui_color_of(ui, CUI_COLOR_TEXT_SECONDARY);
    cui_vec2 triangle[3] = { {x, y - 6}, {x + 6, y + 1}, {x - 6, y + 1} };
    cui_draw_polygon(ui, triangle, 3, c);
    cui_draw_line(ui, (cui_vec2){x - 6, y + 5}, (cui_vec2){x + 6, y + 5}, 1.75f, c);
}

static DWORD WINAPI eject_proc(LPVOID unused) {
    crash_thread_init();
    (void)unused;
    eject.error = fs_eject(eject.root);
    InterlockedExchange(&eject.done, 1);
    return 0;
}

static void eject_drive(const char *root) {
    if (eject.thread) return;
    memcpy(eject.root, root, sizeof eject.root);
    preview_close();
    bool watching = A.loc == LOC_FOLDER && !_strnicmp(A.path, root, 3);
    if (watching) watch_close(true);
    eject.thread = CreateThread(NULL, 0, eject_proc, NULL, 0, NULL);
    if (!eject.thread) {
        if (watching) app_watch_resume();
        ui_toast_s("Could not eject drive", NULL, CUI_TONE_DANGER, 0);
    } else cui_request_wakeup(A.ui, .05f);
}

void ui_row_menu(bool sidebar, const fs_drive *drive) {
    cui_ctx *ui = A.ui;
    static char root[4];   /* Snapshot the root, never an index into a changing drive list. */
    bool open_here = sidebar ? sbm.open_here : row_right_click(drive && !A.sidebar_open);
    if (sidebar) smenu_remove = smenu_show = (cui_rect){0};
    if (open_here) {
        root[0] = 0;
        if (drive) {
            memcpy(root, drive->root, sizeof root);
            const char *path = root;
            ctxmenu_shell_start(path, &path, 1, SM_TERMINAL | (drive->type == DRIVE_REMOVABLE ? SM_EJECT : 0));
        }
    }
    if (!ctxmenu_begin(ui, sidebar ? "sbmenu" : "drivemenu", open_here)) return;
    enum ctx_act act = CTX_NONE;
    bool remove = false, show = false;
    if (root[0]) {
        int i = 0;
        while (i < A.drive_n && strcmp(A.drives[i].root, root)) i++;
        if (i == A.drive_n) { ctxmenu_end(ui); ui_popups_close_all(ui); return; }
        if (ui_cmi("Open", CUI_ICON_FOLDER_OPEN, NULL, false)) act = CTX_OPEN;
        if (ui_cmi("Open in Terminal", CUI_ICON_TERMINAL, NULL, false)) act = CTX_TERMINAL;
        if (A.drives[i].type == DRIVE_REMOVABLE && ui_cmi("Eject", NULL, NULL, eject.thread != NULL)) act = CTX_EJECT;
        cui_menu_separator(ui);
        if (ui_cmi("Copy Path", CUI_ICON_LINK, NULL, false)) act = CTX_COPY_PATH;
        ctxmenu_shell_more();
        if (ui_cmi("Properties", CUI_ICON_INFO, NULL, false)) act = CTX_PROPS;
        if (sidebar) cui_menu_separator(ui);
    }
    if (sidebar && sbm.key[0]) {
        remove = ui_cmi("Remove from Sidebar", CUI_ICON_X, NULL, false);
        smenu_remove = ctxmenu_last_rect();
    }
    if (sidebar && sidebar_any_hidden()) {
        show = ui_cmi("Show Hidden Places", CUI_ICON_EYE, NULL, false);
        smenu_show = ctxmenu_last_rect();
    }
    ctxmenu_end(ui);
    if (act == CTX_OPEN) app_navigate(root);
    else if (act == CTX_EJECT) eject_drive(root);
    else if (act) act_path(act, root);
    if (remove && !(sbm.added ? sidebar_remove(sbm.key) : sidebar_hide(sbm.key))) ui_toast_s("Could not save the sidebar", NULL, CUI_TONE_DANGER, 0);
    if (show && !restore_hidden_rows()) ui_toast_s("Could not save the sidebar", NULL, CUI_TONE_DANGER, 0);
}

void ui_sidebar_shutdown(void) {
    if (eject.thread) { WaitForSingleObject(eject.thread, INFINITE); CloseHandle(eject.thread); eject.thread = NULL; }
}

void ui_sidebar_snapshot(FILE *f) {
    fprintf(f, ",\"drives\":[");
    for (int i = 0; i < A.drive_n; i++) {
        cui_rect r = eject.buttons[i];
        fprintf(f, "%s{\"root\":\"%c:\\\\\",\"type\":%d,\"eject\":[%.2f,%.2f,%.2f,%.2f]}",
                i ? "," : "", A.drives[i].root[0], A.drives[i].type, r.x, r.y, r.w, r.h);
    }
    fprintf(f, "]");
}

static DFM_NOINLINE bool place_item(const char *key, const char *label, const char *icon, bool sel, const char *badge, const char *dest, int *top) {
    if (sidebar_is_hidden(key)) return false;
    (*top)++;
    if (nav_row(A.ui, label, icon, sel, badge)) app_navigate(dest);
    row_rclick(key, false);
    return true;
}

/* Other Locations also ejects with the narrow sidebar closed. */
void ui_eject_frame(void) {
    cui_ctx *ui = A.ui;
    if (eject.thread) {
        cui_request_wakeup(ui, .05f);
        if (InterlockedCompareExchange(&eject.done, 0, 0)) {
            ui_sidebar_shutdown(); InterlockedExchange(&eject.done, 0);
            if (eject.error) {
                ui_toast_s("Could not eject drive", "The drive may be in use. Close its files and try again.", CUI_TONE_DANGER, 0);
                if (A.loc == LOC_FOLDER && !_strnicmp(A.path, eject.root, 3)) app_watch_resume();   /* the drive stays: follow the folder again */
            } else {
                for (int i = 0; i < A.drive_n; i++) if (!strcmp(A.drives[i].root, eject.root)) {
                    memmove(&A.drives[i], &A.drives[i + 1], (A.drive_n - i - 1) * sizeof A.drives[0]); A.drive_n--; break;
                }
                if (A.loc == LOC_FOLDER && !_strnicmp(A.path, eject.root, 3)) app_navigate(A.places[0]);
                ui_toast_s("Drive ejected", NULL, CUI_TONE_NEUTRAL, 0);
            }
        }
    }
    memset(eject.buttons, 0, sizeof eject.buttons);
}

void ui_sidebar_places(void) {
    cui_ctx *ui = A.ui;
    const fs_drive *clicked_drive = NULL;
    /* The sheet body must reserve the footer's height; only its places list scrolls. */
    if (app_is_narrow()) {
        ui->nodes[cui__current(ui)].flags &= ~CUI_NF_SCROLL_Y;
        ui->nodes[cui__current(ui)].gap = 0;   /* the places list supplies its own inset above the footer */
    }
    cui_rect pane = cui_get_rect(ui, cui_make_id(ui, "places-scroll"));   /* last frame's */
    float name_w = (pane.w > 0 ? pane.w : 240.0f) - 70.0f;   /* the label's room: the pane less its padding, the row's, the icon and the gap */
    char key[8];
    int top = 0;
    sbm.hit = sbm.open_here = false;
    srow_n = 0;
    /* Scroll state must not share the navigation highlight group's "places" id. */
    cui_column(ui, .id = "places-scroll", .width = CUI_FILL, .height = CUI_FILL, .pad_x = 8, .pad_top = app_is_narrow() ? 8.0f : 0.0f, .pad_bottom = 8, .gap = 2, .scroll_y = true) {
        place_item("recent", "Recent", CUI_ICON_CLOCK, A.loc == LOC_RECENT, NULL, "@1", &top);
        {
            char fb[16];
            snprintf(fb, sizeof fb, "%d", fresh_group_total() > 99 ? 99 : fresh_group_total());
            place_item("fresh", "Just Made", CUI_ICON_SPARKLES, A.loc == LOC_FRESH, fresh_group_total() > 0 ? fb : NULL, "@5", &top);
        }
        place_item("starred", "Starred", CUI_ICON_STAR, A.loc == LOC_STARRED, NULL, "@2", &top);
        for (int i = 0; i < 7; i++) {
            place_key(i, key);
            if (A.places[i][0] && place_item(key, PLACE_LABEL[i], PLACE_ICON[i], app_at_place(i), NULL, A.places[i], &top))
                dnd_row(A.places[i]);
        }
        {
            char tb[16];
            snprintf(tb, sizeof tb, "%d", A.trash_n);
            if (place_item("trash", "Trash", CUI_ICON_TRASH_2, A.loc == LOC_TRASH, A.trash_n > 0 ? tb : NULL, "@3", &top))
                dnd_row("@3");
        }
        for (int i = 0; i < sidebar_count(); i++) {   /* the folders the user added, in the order added; a missing one is dimmed but still opens */
            const char *p = sidebar_path(i);
            char leaf[FS_PATH_MAX], label[UI_NAME_BYTES];
            bool gone = sidebar_gone(i);
            top++;
            sidebar_leaf(p, leaf, sizeof leaf);
            ui_fit_name(leaf, name_w, 14.0f, label);
            cui_push_id_int(ui, 1000 + i);
            ui_box_s(ui, CUI_ROW, CUI_FILL, CUI_FIT, 0) {
                if (gone) ui_node_opacity(0.5f);
                if (place_row(label, CUI_ICON_FOLDER, A.loc == LOC_FOLDER && sidebar_same_path(A.path, p))) app_navigate(p);
                cui_tooltip(ui, p);
                row_rclick(p, true);
                if (srow_n) srow[srow_n - 1].dim = gone;
                if (!gone) dnd_row(p);   /* a drop goes into the folder; a missing one takes none */
            }
            cui_pop_id(ui);
        }
        if (top) {
            cui_gap(ui, 6);
            cui_separator(ui);
            cui_gap(ui, 6);
        }
        for (int i = 0; i < A.drive_n; i++) {
            bool here = A.loc == LOC_FOLDER && same_path(A.path, A.drives[i].root);
            drive_key(&A.drives[i], key);
            if (sidebar_is_hidden(key)) continue;
            cui_push_id_int(ui, i);
            ui_box_s(ui, CUI_ROW, CUI_FILL, CUI_FIT, 0) {
                ui_box_s(ui, CUI_STACK, CUI_FILL, CUI_FIT, 0) {
                    float chip_w = ui_growth_prepare(&A.drives[i], name_w - 56);   /* shorten the chip before the drive's identity */
                    char dlabel[UI_NAME_BYTES];
                    if (chip_w > 0) {
                        if (cui_measure_text(ui, CUI_FONT_BODY, 14, A.drives[i].name, (int)strlen(A.drives[i].name)).width > name_w - chip_w - 8)
                            snprintf(dlabel, sizeof dlabel, "%c:", A.drives[i].root[0]);
                        else snprintf(dlabel, sizeof dlabel, "%s", A.drives[i].name);
                    }
                    if (place_row(chip_w > 0 ? dlabel : A.drives[i].name, CUI_ICON_SERVER, here)) app_navigate(A.drives[i].root);
                    if (row_rclick(key, false)) clicked_drive = &A.drives[i];
                    dnd_row(A.drives[i].root);
                    if (A.drives[i].total) {   /* how full the drive is: a thin bar under the label, in the Other Locations colours */
                        char tip[64];
                        drive_usage_text(&A.drives[i], tip, sizeof tip);
                        cui_tooltip(ui, tip);
                        float used = (float)(A.drives[i].total - A.drives[i].free) / (float)A.drives[i].total;
                        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = 36, .pad_right = 10, .pad_top = 26) {
                            ui_progress_bar(ui, used, 3, used > 0.9f);
                        }
                    }
                    ui_growth_draw(&A.drives[i], pane.w > 0 ? pane.w : 240.0f);
                }
                if (A.drives[i].type == DRIVE_REMOVABLE) {
                    ui_box_s(ui, CUI_STACK, CUI_PX(36), CUI_PX(36), 0) {
                        bool clicked = ui_ibtn(ui, "", "Eject Drive", NULL, false, eject.thread != NULL, (cui_color){0});
                        eject.buttons[i] = cui_last_rect(ui);
                        cui_canvas_result icon = cui_canvas(ui, "ejecticon", CUI_FILL, CUI_FILL, paint_eject, NULL, 0);
                        if (clicked || icon.clicked) eject_drive(A.drives[i].root);
                    }

                }
            }
            cui_pop_id(ui);
        }
        if (place_row("Other Locations", CUI_ICON_PLUS, A.loc == LOC_OTHER)) app_navigate("@4");
        row_rclick("", false);
    }
    version_rect = cui_get_rect(ui, cui_make_id(ui, "version-footer"));
    ui_update_footer();
    if (!sbm.hit && sidebar_any_hidden() && row_right_click(in_rect(pane, cui_mouse_pos(ui)))) { sbm.hit = sbm.open_here = true; sbm.key[0] = 0; }   /* empty space in the pane */
    ui_row_menu(true, clicked_drive);
}

/* ---- content header ---- */

static char seg_label[32][128];
static char seg_path[32][FS_PATH_MAX];

static void join_path(char *out, size_t cap, const char *base, const char *name) {
    size_t bl = strlen(base);
    snprintf(out, cap, "%s%s%s", base, (bl && base[bl - 1] == '\\') ? "" : "\\", name);
}

static int build_segments(bool *home_first) {
    int n = 0;
    *home_first = false;
    if (A.loc != LOC_FOLDER) {
        const char *t = A.loc == LOC_RECENT ? "Recent" : A.loc == LOC_STARRED ? "Starred" : A.loc == LOC_TRASH ? "Trash" : A.loc == LOC_FRESH ? "Just Made" : "Other Locations";
        snprintf(seg_label[0], sizeof seg_label[0], "%s", t);
        seg_path[0][0] = 0;
        return 1;
    }
    const char *rest = A.path;
    size_t hl = A.places[0][0] ? strlen(A.places[0]) : 0;
    if (hl && _strnicmp(A.path, A.places[0], hl) == 0 && (A.path[hl] == 0 || A.path[hl] == '\\')) {
        snprintf(seg_label[0], sizeof seg_label[0], "Home");
        snprintf(seg_path[0], sizeof seg_path[0], "%s", A.places[0]);
        *home_first = true;
        n = 1;
        rest = A.path + hl;
    } else {
        const char *e = strchr(A.path, '\\');
        size_t l = e ? (size_t)(e - A.path) : strlen(A.path);
        if (l > 120) l = 120;
        memcpy(seg_label[0], A.path, l);
        seg_label[0][l] = 0;
        snprintf(seg_path[0], sizeof seg_path[0], "%s\\", seg_label[0]);
        n = 1;
        rest = e ? e : A.path + strlen(A.path);
    }
    while (*rest == '\\') rest++;
    while (*rest && n < 31) {
        const char *e = strchr(rest, '\\');
        size_t l = e ? (size_t)(e - rest) : strlen(rest);
        if (l > 127) l = 127;
        memcpy(seg_label[n], rest, l);
        seg_label[n][l] = 0;
        join_path(seg_path[n], sizeof seg_path[n], seg_path[n - 1], seg_label[n]);
        n++;
        rest = e ? e + 1 : rest + strlen(rest);
        while (*rest == '\\') rest++;
    }
    return n;
}

bool ui_view_options_open(void) { return cui_popover_is_open(A.ui, "view-options"); }

static void paint_zoom_ticks(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    for (int i = 0; i < Z_COUNT; i++) {
        float x = r.x + 9 + (r.w - 18) * i / (Z_COUNT - 1);
        cui_draw_rect(ui, (cui_rect){ x - 1, r.y, 2, 4 }, CUI_CORNERS(1), CUI_COLOR_TEXT_MUTED);
    }
}

static cui_rect view_mode_rect, view_default_rect, view_reset_rect;   /* View Options controls while open (test state) */

void ui_view_mode_snapshot(FILE *f) {
    ui_snap_rect(f, "view_mode", view_mode_rect);
    ui_snap_rect(f, "view_default_btn", view_default_rect);
    ui_snap_rect(f, "view_reset_btn", view_reset_rect);
}

typedef struct { float t, hover, active, focus; } zslider_paint;

static void paint_zslider(cui_ctx *ui, cui_node *n, void *data) {
    const zslider_paint *p = data;
    cui_rect r = n->rect;
    float pad = 9.0f, x0 = r.x + pad, x1 = r.x + r.w - pad, cy = r.y + r.h * 0.5f;
    cui_rect track = { r.x, cy - 2.0f, r.w, 4.0f };
    cui_draw_rect(ui, track, CUI_CORNERS(2.0f), cui_mix(CUI_C(ui, CONTROL_TRACK), CUI_C(ui, CONTROL_TRACK_HOVER), p->hover));
    float tpos = x0 + (x1 - x0) * cui__clampf(p->t, 0, 1);
    cui_draw_rect(ui, (cui_rect){ r.x, track.y, CUI_MAX(0.0f, tpos - r.x), 4.0f }, CUI_CORNERS(2.0f), CUI_C(ui, CONTROL_ON));
    float ts = 18.0f * (1.0f + 0.08f * p->hover - 0.06f * p->active);
    cui_rect tr = { tpos - ts * 0.5f, cy - ts * 0.5f, ts, ts };
    cui_draw_shadow(ui, tr, CUI_CORNERS(ts * 0.5f), 2, 0, (cui_vec2){ 0, 1 }, cui__rgba(0, 0, 0, ui->mode == CUI_THEME_DARK ? 90 : 38));
    cui_draw_shadow(ui, tr, CUI_CORNERS(ts * 0.5f), 6, 0, (cui_vec2){ 0, 2 }, cui__rgba(0, 0, 0, ui->mode == CUI_THEME_DARK ? 50 : 16));
    cui_draw_rect_border(ui, tr, CUI_CORNERS(ts * 0.5f), CUI_C(ui, CONTROL_THUMB), cui__rgba(0, 0, 0, 22), 0.5f);
    cui__draw_focus_ring(ui, tr, CUI_CORNERS(ts * 0.5f), p->focus);
}

static void zoom_slider(cui_ctx *ui, const char *label, float value, float min, float max) {
    cui_id id = cui_make_id(ui, label), track_id = id ^ 0x51u;
    cui_interact r = cui__interact(ui, track_id, CUI_IF_FOCUSABLE | CUI_IF_DRAG);
    struct { cui_spring thumb; float hover, focus, active, drag_x0, drag_span; bool init; } *st = cui_state(ui, id, sizeof *st);
    float t = (value - min) / (max - min);
    if (!st->init) { st->thumb.x = t; st->init = true; }
    cui_rect pr = cui__prev_rect(ui, track_id);
    bool jumped = false;
    bool dragging = r.active && ui->mdown[0];
    if (dragging && ui->mpressed[0]) {
        st->drag_x0 = pr.x + 9.0f;
        st->drag_span = pr.w - 18.0f;
    }
    if (dragging && (st->drag_span > 0.0f || pr.w > 18.0f)) {
        float mt = st->drag_span > 0.0f ? (ui->mx - st->drag_x0) / st->drag_span : (ui->mx - (pr.x + 9.0f)) / (pr.w - 18.0f);
        jumped = ui->mpressed[0] && fabsf(mt - t) > 0.02f;
        t = cui__clampf(mt, 0, 1);
    } else if (r.focused) {
        float step = (ui->mods & CUI_MOD_SHIFT) ? 0.1f : 0.01f;
        if (cui_key_pressed(ui, CUI_KEY_LEFT) || cui_key_pressed(ui, CUI_KEY_DOWN)) t -= step;
        if (cui_key_pressed(ui, CUI_KEY_RIGHT) || cui_key_pressed(ui, CUI_KEY_UP)) t += step;
        if (cui_key_pressed(ui, CUI_KEY_HOME)) t = 0;
        if (cui_key_pressed(ui, CUI_KEY_END)) t = 1;
        t = cui__clampf(t, 0, 1);
    }
    float next = min + t * (max - min);
    if (next != value) app_set_slider_zoom(next, dragging);
    if (jumped || !dragging) cui__spring(ui, &st->thumb, t, 0.3f, 0.0f);
    else { st->thumb.x = t; st->thumb.v = 0; }
    cui__tween(ui, &st->hover, (r.hovered || r.active) ? 1.0f : 0.0f, CUI__T_HOVER);
    cui__tween(ui, &st->active, r.active ? 1.0f : 0.0f, CUI__T_STATE);
    cui__tween(ui, &st->focus, r.focus_visible ? 1.0f : 0.0f, CUI__T_FOCUS);
    if (r.hovered || r.active) cui__set_cursor(ui, CUI_CURSOR_HAND);
    int col = cui__node_new(ui, id);
    ui->nodes[col].gap = 6; ui->nodes[col].w = CUI_FILL;
    cui__open(ui, col);
    cui__label_text(ui, label, CUI_FONT_MEDIUM, cui__fs(ui, ui->theme.text_body), CUI_C(ui, FOREGROUND));
    int tr = cui__leaf(ui, track_id, CUI_FILL, CUI_PX(22));
    ui->nodes[tr].self_align = CUI_ALIGN_STRETCH;
    cui__mark_interactive(ui, tr, CUI_IF_FOCUSABLE);
    zslider_paint *p = cui__frame_alloc(ui, sizeof *p);
    p->t = st->thumb.x; p->hover = st->hover; p->active = st->active; p->focus = st->focus;
    ui->nodes[tr].paint = paint_zslider; ui->nodes[tr].paint_data = p;
    cui__close(ui);
    ui->last_id = track_id;
}

static void view_options_menu(cui_placement where) {
    cui_ctx *ui = A.ui;
    static const char *const KEYS[4] = { "Name", "Size", "Modified", "Type" };
    static const char *const names[Z_COUNT] = { "Details", "List", "Small icons", "Medium icons", "Large icons", "Extra large icons" };
    view_default_rect = (cui_rect){ 0 };
    view_reset_rect = (cui_rect){ 0 };
    /* GNOME Files 43's view menu button: the current view's icon and a down chevron (the sliders icon looked like the main menu's settings). */
    bool open = ui_view_options_open();   /* the popover's id is outside the button's scope below */
    cui_push_id(ui, "view-options-button");
    bool clicked = cui_button(ui, "", .variant = CUI_BUTTON_GHOST, .icon = A.zoom <= Z_LIST ? CUI_ICON_LIST : CUI_ICON_GRID_3X3, .icon_right = CUI_ICON_CHEVRON_DOWN,
                              .tooltip = "View options", .selected = open, .color = chrome_icon_color());
    cui_pop_id(ui);
    if (clicked) {
        cui_popover_toggle(ui, "view-options");
        if (!open) ui->nodes[ui->last_node].bg = CUI_C(ui, ACTIVE);
    }
    chrome_nodrag_last();
    /* A menu popup, so the arrow keys move a highlight through its rows; the rows scroll in a window too short for all of them. */
    if (!popover_menu_begin(ui, "view-options", where, 300, 12, 4)) return;
    ui_view_options_surface();
    cui_column(ui, .id = "view-scroll", .width = CUI_FILL, .gap = 4, .max_height = cui_viewport_size(ui).y - 80, .scroll_y = true) {
    /* Grid or list: three linked icon toggles, the current one lit. A click switches the view at once and the menu stays open. */
    ui_box_p(ui, CUI_ROW, CUI_FILL, CUI_FIT, 0, 0, 0, 0, CUI_JUSTIFY_CENTER) {
        static const char *const modes[3] = { "Grid view", "List view", "Disk Tree (Ctrl 3)" };
        static const char *const mode_icons[3] = { CUI_ICON_GRID_3X3, CUI_ICON_LIST, CUI_ICON_LAYOUT_DASHBOARD };
        bool was_tree = app_tree_on();
        bool on[3] = { A.zoom >= Z_SMALL && !was_tree, A.zoom <= Z_LIST && !was_tree, was_tree };   /* the tree is a view of its own; no extra row, the popup holds 420 px */
        cui_id gid = cui_make_id(ui, "viewmode");
        struct { float t[3], hover[3]; bool init; } *st = cui_state(ui, gid, sizeof *st);
        bool changed = false;
        cui_id move_from = 0, next_focus = 0;
        float h = cui__control_height(ui, 0), inner = h - 6;
        int row = cui__node_new(ui, gid);
        cui_node *rn = &ui->nodes[row];
        rn->dir = CUI_ROW; rn->align = CUI_ALIGN_CENTER; rn->gap = 2;
        rn->pad[0] = rn->pad[1] = rn->pad[2] = rn->pad[3] = 3;
        rn->radius = CUI_CORNERS(CUI_MIN(ui->theme.radius_control, h * 0.5f));
        rn->border = 1; rn->border_color = CUI_C(ui, BORDER);
        rn->bg = CUI_C(ui, SURFACE);
        rn->self_align = CUI__ALIGN_NOSTRETCH;
        cui__open(ui, row);
        for (int k = 0; k < 3; k++) {
            cui_id iid = cui__hash(&k, sizeof k, gid);
            cui_interact r = cui__interact(ui, iid, CUI_IF_FOCUSABLE);
            if (r.clicked) { for (int j = 0; j < 3; j++) on[j] = j == k; changed = true; }
            if (r.focus_visible) {
                int to = cui_key_pressed(ui, CUI_KEY_RIGHT) && k < 2 ? k + 1 : cui_key_pressed(ui, CUI_KEY_LEFT) && k > 0 ? k - 1 : -1;
                if (to >= 0) { move_from = iid; next_focus = cui__hash(&to, sizeof to, gid); }
            }
            if (!st->init) st->t[k] = on[k] ? 1.0f : 0.0f;
            cui__tween(ui, &st->t[k], on[k] ? 1.0f : 0.0f, CUI__T_STATE);
            cui__tween(ui, &st->hover[k], r.hovered ? 1.0f : 0.0f, CUI__T_HOVER);
            int it = cui__node_new(ui, iid);
            cui_node *in = &ui->nodes[it];
            in->dir = CUI_ROW; in->align = CUI_ALIGN_CENTER; in->justify = CUI_JUSTIFY_CENTER;
            in->w = in->h = CUI_PX(inner);
            in->radius = CUI_CORNERS(CUI_MIN(ui->theme.radius_control - 3, inner * 0.5f));
            in->bg = cui_mix(cui_alpha(CUI_C(ui, HOVER), st->hover[k]), CUI_C(ui, ACTIVE), st->t[k]);
            cui__mark_interactive(ui, it, CUI_IF_FOCUSABLE);
            if (r.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND);
            cui__open(ui, it);
            cui_color fg = cui_mix(cui_mix(CUI_C(ui, TEXT_SECONDARY), CUI_C(ui, FOREGROUND), st->hover[k] * 0.6f), CUI_C(ui, FOREGROUND), st->t[k]);
            cui__icon_node(ui, mode_icons[k], 16, fg);
            cui__close(ui);
            cui__focus_ring(ui, it, r.focus_visible ? 1.0f : 0.0f);
            ui->last_id = iid;
            cui_tooltip(ui, modes[k]);
        }
        if (next_focus && ui->focus == move_from) { ui->focus = next_focus; ui->animating = true; }
        st->init = true;
        cui__close(ui);
        if (changed) {
            if (on[2] && !was_tree) { if (A.loc == LOC_FOLDER && !A.searching) app_set_tree(true); }
            else if (!on[2]) app_set_view(on[0] ? VIEW_GRID : VIEW_LIST);   /* also leaves the disk tree */
            ui_menu_eat_activation();   /* a key that pressed a toggle must not also pick the sort row the arrow keys highlight */
        }
        view_mode_rect = cui_get_rect(ui, gid);
    }
    if (!ui_tree_shown()) {   /* the icon size means nothing for the tree */
        zoom_slider(ui, "View size", A.zv, 0, Z_COUNT - 1);   /* the ticks only mark the six stops */
        A.zoom_rect = cui_last_rect(ui);
        cui_canvas(ui, "zoom-ticks", CUI_FILL, CUI_PX(4), paint_zoom_ticks, NULL, 0);
        ui_txt_fill(ui, names[A.zoom], CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, CUI_TEXT_CENTER, false);
    } else A.zoom_rect = (cui_rect){ 0 };
    cui_menu_separator(ui);
    menu_rows_begin("view-scroll");
    cui_menu_label(ui, "Sort by");
    for (int i = 0; i < 4; i++)
        if (mrow(ui, KEYS[i], NULL, A.sort_key == i, NULL)) app_set_sort(i, A.sort_desc);
    cui_menu_separator(ui);
    if (mrow(ui, "Reversed Order", NULL, A.sort_desc, NULL)) app_set_sort(A.sort_key, !A.sort_desc);
    if (mrow(ui, "Show Hidden Files", NULL, A.show_hidden, "Ctrl H")) app_toggle_visibility(false);
    if (!ui_tree_shown() && app_loc_key() && (A.view_own || A.view_diff_default)) {
        cui_menu_separator(ui);
        ui_box_s(ui, CUI_ROW, CUI_FILL, CUI_FIT, 8) {
            if (A.view_diff_default) {
                if (ui_btn_i(ui, "Set as Default", NULL, NULL, NULL, CUI_BUTTON_SECONDARY, 0, CUI_FILL, false)) {
                    app_set_view_as_default();
                    ui_menu_eat_activation();
                }
                view_default_rect = cui_last_rect(ui);
            }
            if (A.view_own) {
                if (ui_btn_i(ui, "Reset", NULL, NULL, NULL, CUI_BUTTON_SECONDARY, 0, A.view_diff_default ? CUI_FIT : CUI_FILL, false)) {
                    app_reset_folder_view();
                    ui_menu_eat_activation();
                }
                view_reset_rect = cui_last_rect(ui);
            }
        }
    }
    }
    cui_popover_end(ui);
}

/* Back and Forward, in the header of a wide window and in the bottom bar of a narrow one. */
static void history_buttons(cui_color dim) {
    cui_ctx *ui = A.ui;
    if (ui_ibtn(ui, CUI_ICON_CHEVRON_LEFT, "Back", "Alt Left", false, A.hist_pos <= 0, dim)) app_back();
    chrome_nodrag_last();
    if (ui_ibtn(ui, CUI_ICON_CHEVRON_RIGHT, "Forward", "Alt Right", false, A.hist_pos >= A.hist_n - 1, dim)) app_forward();
    chrome_nodrag_last();
}

/* GNOME Files' action bar: below the narrow breakpoint, history on the left and the view options on the right. */
void ui_bottom_bar(void) {
    cui_ctx *ui = A.ui;
    cui_color dim = chrome_icon_color();
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = CUI_COLOR_BORDER_SUBTLE) {}
    ui_box_p(ui, CUI_ROW, CUI_FILL, CUI_PX(BAR_H - 1), 4, 8, 0, CUI_ALIGN_CENTER, 0) {
        history_buttons(dim);
        cui_spacer(ui);
        view_options_menu(CUI_PLACE_TOP_END);
    }
}

/* Self-contained Halo breadcrumb path bar (replaces cui_path_bar_ex so cui_treetable.obj is not linked). */
typedef struct {
    bool editing, start_edit, init;
    int menu_seg;
    cui_id menu_anchor, prev_focus;
    float hover;
    /* CUI clips at a UTF-8 boundary. Keep one extra code point so a clipped paste
     * still exceeds FS_PATH_MAX and cannot submit an existing prefix. */
    char buf[FS_PATH_MAX + 4];
} path_bar_state;

static DFM_NOINLINE cui_id pb_item_id(cui_ctx *ui, int k, const char *what) {
    cui_push_id(ui, "pathbar");
    if (k >= 0) cui_push_id_int(ui, k);
    cui_id id = cui_make_id(ui, what);
    if (k >= 0) cui_pop_id(ui);
    cui_pop_id(ui);
    return id;
}

static DFM_NOINLINE int pb_pill(cui_ctx *ui, cui_id id, float h, cui_interact *out, float *hv_out) {
    cui_interact r = cui__interact(ui, id, CUI_IF_FOCUSABLE);
    float *hv = cui_state(ui, id, sizeof *hv);
    cui__tween(ui, hv, r.hovered ? 1.0f : 0.0f, CUI__T_HOVER);
    int p = cui__node_new(ui, id);
    cui_node *pn = &ui->nodes[p];
    pn->dir = CUI_ROW; pn->align = CUI_ALIGN_CENTER; pn->justify = CUI_JUSTIFY_CENTER;
    pn->h = CUI_PX(h);
    pn->radius = CUI_CORNERS(CUI_MAX(CUI__R_SMALL, ui->theme.radius_control - 4));
    pn->bg = cui_alpha(CUI_C(ui, HOVER), (*hv) * (r.pressed ? 1.6f : 1.0f));
    cui__mark_interactive(ui, p, CUI_IF_FOCUSABLE);
    if (r.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND);
    cui__open(ui, p);
    *out = r;
    if (hv_out) *hv_out = *hv;
    return p;
}

static DFM_NOINLINE void pb_end(cui_ctx *ui, int p, bool fv) {
    cui__close(ui);
    cui__focus_ring(ui, p, fv ? 1.0f : 0.0f);
}

static cui_path_bar_result dfm_path_bar(cui_ctx *ui, const char *const *segs, int count,
                                        const char *icon, float width) {
    cui_path_bar_result res = { .clicked = -1 };
    cui_id id = cui_make_id(ui, "pathbar");
    path_bar_state *st = cui_state(ui, id ^ 0x9A7B0u, sizeof *st);
    if (!st->init) { st->menu_seg = -1; st->init = true; }
    float h = cui__control_height(ui, CUI_SIZE_MD);
    if (!st->editing && !ui->edit && !ui->edit_prev && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_L)) {
        ui->kpressed[CUI_KEY_L] = 0;
        snprintf(st->buf, sizeof st->buf, "%s", A.path);
        st->editing = st->start_edit = true;
        st->prev_focus = ui->focus;
    }
    if (st->editing) {
        cui_id fid = id ^ 0xED17u;
        bool first = st->start_edit;
        if (first) { ui->focus = fid; ui->tf_select_all = fid; ui->focus_visible = false; st->start_edit = false; }
        if (ui->focus == fid && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
            ui->kpressed[CUI_KEY_ESCAPE] = 0;
            st->editing = false;
            ui->focus = st->prev_focus;
        } else {
            cui_input_opts io = { .width = CUI_FILL, .icon = icon, .placeholder = "Type a path" };
            int wrap = cui__node_new(ui, id);
            ui->nodes[wrap].w = CUI_PX(width); ui->nodes[wrap].h = CUI_PX(h);
            cui__open(ui, wrap);
            int f = cui__text_field(ui, fid, st->buf, sizeof st->buf, &io, false, 0, NULL);
            cui__close(ui);
            if (f & CUI_SUBMITTED) {
                res.submitted = cui__frame_strdup(ui, st->buf, -1);
                st->editing = false;
                ui->focus = st->prev_focus;
            } else if (!first && ui->focus != fid) {
                st->editing = false;
            }
            res.editing = st->editing;
            ui->last_id = id;
            return res;
        }
    }
    enum { PB_GAP = 2, PB_PAD = 8 };
    float fs = cui__fs(ui, ui->theme.text_body), sep_w = 20.0f, more_w = 30.0f;
    float pad_l = icon ? 10.0f : 4.0f, pad_r = 4.0f;
    float avail = cui__has_prev_rect(ui, id) ? cui__prev_rect(ui, id).w - pad_l - pad_r - 2 - (icon ? 22.0f : 0.0f) : 1e9f;
    float seg_w[32];
    float total = 0;
    for (int k = 0; k < count; k++) {
        const char *s = segs[k] ? segs[k] : "";
        seg_w[k] = 2 * PB_PAD + cui__text_width(ui, k == count - 1 ? CUI_FONT_MEDIUM : CUI_FONT_BODY, fs, s, (int)strlen(s), false);
        total += seg_w[k] + (k ? sep_w + 2 * PB_GAP : 0);
    }
    int hide_from = count, hide_to = count;
    if (count > 2 && total > avail) {
        hide_from = hide_to = 1;
        float t = total + more_w + sep_w + 2 * PB_GAP;
        while (hide_to < count - 1 && t > avail) { t -= seg_w[hide_to] + sep_w + 2 * PB_GAP; hide_to++; }
        if (t > avail) hide_from = 0;
    } else if (count == 2 && total > avail) { hide_from = 0; hide_to = 1; }

    cui_id more_id = pb_item_id(ui, -1, "more"), more_pid = id ^ 0x3011Eu, menu_pid = id ^ 0x5E9A0u;
    cui_interact br = cui__interact(ui, id, 0);
    cui__tween(ui, &st->hover, br.hovered ? 1.0f : 0.0f, CUI__T_HOVER);
    int bar = cui__node_new(ui, id);
    cui_node *bn = &ui->nodes[bar];
    bn->dir = CUI_ROW; bn->align = CUI_ALIGN_CENTER; bn->gap = PB_GAP;
    bn->h = CUI_PX(h); bn->w = CUI_PX(width); bn->min_w = 0;
    bn->pad[3] = pad_l; bn->pad[1] = pad_r;
    bn->radius = CUI_CORNERS(CUI__R_CONTROL(ui, h));
    bn->bg = CUI_C(ui, SURFACE);
    bn->border = 1; bn->border_color = cui__quiet_edge(ui, st->hover);
    bn->flags |= CUI_NF_CLIP;
    cui__mark_interactive(ui, bar, 0);
    if (br.hovered) cui__set_cursor(ui, CUI_CURSOR_TEXT);
    bool start = br.clicked;
    cui__open(ui, bar);
    if (icon) { cui__icon_node(ui, icon, 16, CUI_C(ui, TEXT_SECONDARY)); cui__leaf(ui, 0, CUI_PX(4), CUI_PX(1)); }

    float ph = h - 8;
    cui_popup *mp = cui__popup_get(ui, menu_pid, false);
    int items[33], ni = 0;
    for (int k = 0; k < count; k++) {
        if (k >= hide_from && k < hide_to) { if (k == hide_from) items[ni++] = -1; continue; }
        items[ni++] = k;
    }
    bool menu_shown = false;
    for (int i = 0; i < ni; i++) {
        int k = items[i];
        if (i > 0) {
            int parent = items[i - 1] >= 0 ? items[i - 1] : hide_to - 1;
            cui_id sep_id = pb_item_id(ui, parent, "sep");
            bool showing = mp && mp->open && st->menu_seg == parent;
            if (showing) menu_shown = true;
            cui_interact r; float hv = 0;
            int p = pb_pill(ui, sep_id, ph, &r, &hv);
            ui->nodes[p].w = CUI_PX(sep_w); ui->nodes[p].flags |= CUI_NF_KEEP_W;
            if (showing) ui->nodes[p].bg = CUI_C(ui, ACTIVE);
            cui__icon_node(ui, showing ? CUI_ICON_CHEVRON_DOWN : CUI_ICON_CHEVRON_RIGHT, 14,
                           cui_mix(CUI_C(ui, TEXT_MUTED), CUI_C(ui, FOREGROUND), showing ? 1.0f : hv));
            pb_end(ui, p, r.focus_visible);
            if (r.clicked) {
                if (showing) cui__popup_set(ui, menu_pid, false);
                else {
                    st->menu_seg = parent; st->menu_anchor = sep_id;
                    cui__popup_set(ui, menu_pid, true);
                    mp = cui__popup_get(ui, menu_pid, false);
                    if (mp) mp->at_mouse = false;
                    menu_shown = true;
                }
            }
        }
        cui_interact r; float hv = 0;
        if (k < 0) {
            int p = pb_pill(ui, more_id, ph, &r, NULL);
            ui->nodes[p].w = CUI_PX(more_w); ui->nodes[p].flags |= CUI_NF_KEEP_W;
            cui__icon_node(ui, CUI_ICON_ELLIPSIS, 16, CUI_C(ui, TEXT_SECONDARY));
            pb_end(ui, p, r.focus_visible);
            if (r.clicked) {
                cui_popup *pp = cui__popup_get(ui, more_pid, true);
                bool key_act = ui->focus == more_id && ui->focus_visible && (cui_key_pressed(ui, CUI_KEY_ENTER) || cui_key_pressed(ui, CUI_KEY_SPACE));
                if (pp && !(pp->open && key_act)) { cui__popup_set(ui, more_pid, !pp->open); pp->at_mouse = false; }
            }
            continue;
        }
        bool last = k == count - 1;
        cui_id sid = pb_item_id(ui, k, "seg");
        int p = pb_pill(ui, sid, ph, &r, &hv);
        ui->nodes[p].pad[1] = ui->nodes[p].pad[3] = PB_PAD;
        if (!last) ui->nodes[p].flags |= CUI_NF_KEEP_W;
        cui_text_opts to = { .nowrap = true, .line_height = 1.3f,
                             .font = last ? CUI_FONT_MEDIUM : CUI_FONT_BODY,
                             .color = last ? CUI_C(ui, FOREGROUND) : cui_mix(CUI_C(ui, TEXT_SECONDARY), CUI_C(ui, FOREGROUND), hv) };
        cui_text_ex(ui, segs[k] ? segs[k] : "", &to);
        pb_end(ui, p, r.focus_visible);
        if (r.clicked) {
            if (!last) res.clicked = k;
            else start = true;
        }
    }
    cui__close(ui);
    if (mp && mp->open && !menu_shown) cui__popup_set(ui, menu_pid, false);
    if (hide_to > hide_from && ui_motion_popup_begin(ui, more_pid, more_id, CUI_PLACE_BOTTOM_START,
                                                     0, 6, 0, true, UI_MOTION_CTX_S, 0.0f, UI_MOTION_POP_DY, UI_MOTION_PANEL_A0)) {
        for (int k = hide_from; k < hide_to; k++) {
            cui_push_id_int(ui, k);
            if (cui_menu_item(ui, segs[k] ? segs[k] : "", .icon = (icon && k == 0) ? icon : NULL)) res.clicked = k;
            cui_pop_id(ui);
        }
        cui__popup_end(ui);
    }
    if (start) {
        cui__close_all_popups(ui);
        snprintf(st->buf, sizeof st->buf, "%s", A.path);
        st->editing = st->start_edit = true;
        st->prev_focus = ui->focus;
        ui->animating = true;
    }
    ui->last_id = id;
    return res;
}

static bool path_bar_menu_begin(cui_ctx *ui, int *segment) {
    cui_id id = cui_make_id(ui, "pathbar");
    path_bar_state *st = cui_state(ui, id ^ 0x9A7B0u, sizeof *st);
    if (!st->init || st->menu_seg < 0 || st->editing) return false;
    if (!ui_motion_popup_begin(ui, id ^ 0x5E9A0u, st->menu_anchor, CUI_PLACE_BOTTOM_START,
                               0, 6, 0, true, UI_MOTION_CTX_S, 0.0f, UI_MOTION_POP_DY, UI_MOTION_PANEL_A0))
        return false;
    if (segment) *segment = st->menu_seg;
    return true;
}

void ui_content_header(void) {
    cui_ctx *ui = A.ui;
    header_plan hp = plan_header();
    static struct { bool init, was_open; uint64_t gen; ui_motion motion; } search_hdr;
    if (!search_hdr.init) { search_hdr.init = true; search_hdr.was_open = A.search_open; }
    else if (search_hdr.was_open != A.search_open) { search_hdr.was_open = A.search_open; search_hdr.gen++; }
    ui_box_p(ui, CUI_ROW, CUI_FILL, CUI_PX(HEADER_H), 4, 8, 0, 0, 0) {
        cui_color dim = chrome_icon_color();
        if (app_is_narrow()) {
            if (ui_ibtn(ui, CUI_ICON_PANEL_LEFT, "Sidebar", NULL, false, false, dim)) A.sidebar_open = true;
            chrome_nodrag_last();
        }
        if (!hp.bottom) history_buttons(dim);
        bool home_first;
        int n = build_segments(&home_first);
        /* The path bar and the search field take the width between Forward and the actions, less some empty header to drag the
         * window by, and shrink first when the header is tight (plan_header keeps the window buttons inside the window). */
        ui_box_s(ui, CUI_ROW, CUI_PX(hp.path_w), CUI_FIT, 4) {
        if (search_hdr.gen)
            ui_motion_inline_begin(ui, &search_hdr.motion, search_hdr.gen, UI_MOTION_SEARCH_S, UI_MOTION_SEARCH_A0, 0);
        if (A.search_open) {   /* the search field takes the place of the path bar */
            if (A.search_focus) { ui_search_focus(); A.search_focus = false; }
            int f = cui_search(ui, "searchfield", A.search, sizeof A.search, .placeholder = "Search Current Folder", .width = CUI_FILL, .autofocus = true, .clearable = true);
            chrome_nodrag_last();
            if (f & CUI_CHANGED) fsearch_changed();
            if (fsearch_running()) cui__spinner_node(ui, 18, CUI_C(ui, TEXT_SECONDARY));
        } else {
        const char *segs[32];
        for (int i = 0; i < n; i++) segs[i] = seg_label[i];
        cui_path_bar_result pr = dfm_path_bar(ui, segs, n, home_first ? CUI_ICON_HOUSE : NULL, hp.path_w);
        if (n >= 2) dfm_menu.path_sep = cui_get_rect(ui, pb_item_id(ui, n - 2, "sep"));
        cui_rect bar = cui_last_rect(ui);   /* CUI reports the bar's full width, also the part its row cuts off */
        if (bar.w > hp.path_w) bar.w = hp.path_w;
        chrome_nodrag(bar);
        if (pr.submitted) {
            ui_menu_eat_activation();   /* Enter belonged to the path bar, not the restored focus. */
            if (pr.submitted[0]) {
                char folder[FS_PATH_MAX], select[FS_PATH_MAX];
                enum shell_kind kind = A.loc == LOC_FOLDER && strlen(pr.submitted) < FS_PATH_MAX
                    ? shell_shortcut(pr.submitted) : SHELL_NONE;
                if (kind != SHELL_NONE) act_open_terminal(A.path, kind);
                else if (fs_resolve_input(pr.submitted, A.path, folder, select)) act_navigate_reveal(folder, select);
                else {
                    char d[DLG_TOAST_DESC_CAP];
                    dlg_path_fit(pr.submitted, d, sizeof d);
                    ui_toast_s("Cannot open this path", d, CUI_TONE_WARNING, 0);
                }
            }
        } else if (A.loc == LOC_FOLDER) {
            if (pr.clicked >= 0 && pr.clicked < n - 1) app_navigate(seg_path[pr.clicked]);
            else if (pr.clicked == n - 1) app_reload();
            int seg;
            if (path_bar_menu_begin(ui, &seg)) {
                static fs_subdir dirs[24];
                char picked[FS_PATH_MAX] = "";
                int m = (seg >= 0 && seg < n) ? fs_subdirs(seg_path[seg], dirs, 24, A.show_hidden, A.show_system) : 0;
                if (m == 0) cui_menu_label(ui, "No folders");
                for (int i = 0; i < m; i++) {
                    cui_push_id_int(ui, i);
                    if (cui_menu_item(ui, dirs[i].name, .icon = dirs[i].protected_dir ? CUI_ICON_SHIELD : CUI_ICON_FOLDER)) {
                        join_path(picked, sizeof picked, seg_path[seg], dirs[i].name);
                    }
                    cui_pop_id(ui);
                }
                cui__popup_end(ui);
                if (picked[0]) app_navigate(picked);
            }
        }
        }
        }   /* the capped row */
        cui_spacer(ui);
        act_job_button();
        if (hp.tier < 1) {
            if (ui_ibtn(ui, CUI_ICON_SEARCH, "Search", "Ctrl F", A.search_open, false, dim)) app_set_search_open(!A.search_open);
            chrome_nodrag_last();
        }
        if (!hp.bottom) view_options_menu(CUI_PLACE_BOTTOM_END);
        if (hp.menu_here) main_menu(&hp);
        if (!preview_open()) chrome_window_buttons();
    }
}

/* ---- states and the status pill ---- */

/* A whole view with nothing to show. Only an unreadable folder passes an action ("Try Again"): a normal button under the reason. */
bool ui_state_view(const char *icon, const char *title, const char *detail, const char *action) {
    cui_ctx *ui = A.ui;
    bool tight = A.content_h < 260;   /* a short window (360x280 leaves 188 px): a smaller picture, so the text still fits */
    bool clicked = false;
    float pad = tight ? 8.0f : 24.0f;
    ui_box_p(ui, CUI_COLUMN, CUI_FILL, CUI_FILL, 10, pad, pad, CUI_ALIGN_CENTER, CUI_JUSTIFY_CENTER) {
        if (!(tight && action)) cui_icon(ui, icon, tight ? 56.0f : 96.0f, cui_alpha(CUI_COLOR_TEXT_MUTED, 0.7f));   /* a short window: the button needs the room */
        cui_gap(ui, tight ? 0.0f : 6.0f);
        ui_txt_fill(ui, title, CUI_FONT_MEDIUM, 22, (cui_color){0}, CUI_TEXT_CENTER, false);
        if (detail && detail[0]) ui_txt_fill(ui, detail, CUI_FONT_BODY, 0, CUI_COLOR_TEXT_SECONDARY, CUI_TEXT_CENTER, false);
        if (action) clicked = ui_btn_i(ui, action, CUI_ICON_REFRESH_CW, NULL, NULL, 0, 0, CUI_FIT, false);
    }
    return clicked;
}

/* ---- loading placeholders ----
 * A listing that has run for 200 ms shows shapes in the form of the view that will replace them; a quicker one never flashes.
 * Windows' "Animation effects" off (or DFM_TEST_ANIMATIONS=off) leaves the shapes still: CUI's reduced motion holds the shine
 * while animations are off, and the next frame restores !app_animations() without clobbering global reduced motion. */
#define LOAD_SHOW_S 0.2
static bool skel_still;

void ui_loading_frame_begin(void) {
    if (skel_still) { cui_set_reduced_motion(A.ui, !app_animations()); skel_still = false; }
}

/* ---- dithered search radar and job-end mark (replaces CUI's 16-style cui_loading.c) ---- */

typedef struct {
    int kind;              /* 0 radar, 1 check, 2 cross */
    float t, wake, cell, fin;
    bool mark_on;
    cui_color track, ink, alt;
} dspin_paint;

static float dspin_tail(float a, float head) {
    float v = fmodf(head - a, 2.0f * CUI_PI);
    return (v < 0 ? v + 2.0f * CUI_PI : v) / (2.0f * CUI_PI);
}

static float dspin_seg(float x, float y, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float k = cui__clampf(((x - ax) * vx + (y - ay) * vy) / (vx * vx + vy * vy), 0, 1);
    float ex = x - ax - vx * k, ey = y - ay - vy * k;
    return sqrtf(ex * ex + ey * ey);
}

static void paint_dspin(cui_ctx *ui, cui_node *n, void *data) {
    const dspin_paint *p = data;
    cui_rect r = n->rect;
    int w = CUI_MAX(1, (int)roundf(r.w / p->cell)), h = CUI_MAX(1, (int)roundf(r.h / p->cell));
    size_t cells = (size_t)w * (size_t)h;
    float *buf = cui__frame_alloc(ui, sizeof(float) * cells * 3);
    memset(buf, 0, sizeof(float) * cells * 3);
    float *v0 = buf, *v1 = buf + cells, *v2 = buf + cells * 2;
    float c = (w - 1) * 0.5f, R = w * 0.5f - 0.5f;
    if (p->kind == 0) {
        static const float blips[4][2] = { { 0.6f, 0.55f }, { 2.3f, 0.8f }, { 3.9f, 0.35f }, { 5.1f, 0.7f } };
        float head = p->t * 2.6f, br = 1.8f * CUI_MAX(0.7f, w / 32.0f);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float dx = x - c, dy = y - c, rad = sqrtf(dx * dx + dy * dy);
                if (rad > R) continue;
                float d = CUI_MAX(0.0f, 1.0f - dspin_tail(atan2f(dy, dx), head) * 2.6f) * 0.8f;
                for (int k = 0; k < 4; k++) {
                    float bx = c + cosf(blips[k][0]) * blips[k][1] * R - x;
                    float by = c + sinf(blips[k][0]) * blips[k][1] * R - y;
                    if (bx * bx + by * by < br * br) d = CUI_MAX(d, 1.0f - dspin_tail(blips[k][0], head) * 1.2f);
                }
                if (R - rad < 0.9f || fabsf(rad - R * 0.5f) < 0.5f) v0[y * w + x] = 1.0f;
                v1[y * w + x] = d;
            }
    } else {
        static const float check[2][4] = { { -6, 0.5f, -1.5f, 5 }, { -1.5f, 5, 6.5f, -4.5f } };
        static const float cross[2][4] = { { -4.5f, -4.5f, 4.5f, 4.5f }, { 4.5f, -4.5f, -4.5f, 4.5f } };
        const float (*seg)[4] = p->kind == 1 ? check : cross;
        float s = w / 28.0f, wide = 1.7f * s;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                if ((x - c) * (x - c) + (y - c) * (y - c) > R * R) continue;
                bool on = false;
                for (int k = 0; k < 2 && p->mark_on; k++)
                    on |= dspin_seg((float)x, (float)y, c + seg[k][0] * s, c + seg[k][1] * s, c + seg[k][2] * s, c + seg[k][3] * s) < wide;
                (on ? v2 : v1)[y * w + x] = p->fin;
            }
    }
    cui__dither d;
    memset(&d, 0, sizeof d);
    d.cell = p->cell;
    d.origin = (cui_vec2){ r.x + (r.w - w * p->cell) * 0.5f, r.y + (r.h - h * p->cell) * 0.5f };
    cui_color cols[3] = { p->track, p->ink, p->alt };
    float *vs[3] = { v0, v1, v2 };
    for (int k = 0; k < 3; k++) { d.color = cols[k]; cui__draw_dither_cells(ui, &d, 0, 0, w, h, vs[k]); }
    if (p->wake > 0) cui__wakeup_after(ui, p->wake);
}

void ui_radar_spinner(cui_ctx *ui, float size) {
    dspin_paint *p = cui__frame_alloc(ui, sizeof *p);
    memset(p, 0, sizeof *p);
    p->cell = size < 32.0f ? 1.0f : 2.0f;
    p->ink = CUI_C(ui, ACCENT);
    p->track = cui_alpha(p->ink, 0.12f);
    if (ui->theme.motion > 0) {
        double steps = floor(ui->time * 24.0);
        p->wake = (float)((steps + 1.0) / 24.0 - ui->time);
        p->t = (float)fmod(steps / 24.0, 3600.0);
    } else p->t = 1.1f;
    int i = cui__leaf(ui, 0, CUI_PX(size), CUI_PX(size));
    ui->nodes[i].paint = paint_dspin;
    ui->nodes[i].paint_data = p;
    ui->nodes[i].self_align = CUI_ALIGN_CENTER;
}

bool ui_job_end_mark(cui_ctx *ui, const char *id_str, cui_status status) {
    struct { cui_status status; double since; bool init; } *st = cui_state(ui, cui_make_id(ui, id_str), sizeof *st);
    if (!st->init || st->status != status) { st->status = status; st->since = ui->time; st->init = true; }
    dspin_paint *p = cui__frame_alloc(ui, sizeof *p);
    memset(p, 0, sizeof *p);
    p->cell = 1.0f;
    bool shown = status == CUI_STATUS_SUCCESS || status == CUI_STATUS_ERROR;
    if (shown) {
        float e = (float)(ui->time - st->since), end = 2.4f;
        p->kind = status == CUI_STATUS_SUCCESS ? 1 : 2;
        p->ink = status == CUI_STATUS_SUCCESS ? CUI_C(ui, SUCCESS) : CUI_C(ui, DANGER);
        p->alt = CUI_C(ui, BACKGROUND);
        if (ui->theme.motion <= 0) {
            p->fin = 1.0f; p->mark_on = true;
            shown = e < end;
            p->wake = shown ? end - e : 0;
        } else {
            float t = floorf(e * 30.0f) / 30.0f, wake = t + (1.0f / 30.0f) - e;
            p->mark_on = t >= 0.2f;
            if (t < 0.35f) { p->fin = t / 0.35f; p->wake = wake; }
            else if (t < 1.8f) { p->fin = 1.0f; p->wake = 1.8f - e; }
            else if (t < end) { p->fin = 1.0f - (t - 1.8f) / 0.6f; p->wake = wake; }
            else shown = false;
        }
    }
    int i = cui__leaf(ui, 0, CUI_PX(20), CUI_PX(20));
    ui->nodes[i].paint = shown ? paint_dspin : NULL;
    ui->nodes[i].paint_data = p;
    ui->nodes[i].self_align = CUI_ALIGN_CENTER;
    return shown;
}

typedef struct { float v, focus; bool danger; } pbar_paint;

static float pbar_fill_w(cui_rect r, float v) {
    float fw = r.w * cui__clampf(v, 0.0f, 1.0f);
    return fw > 0.5f ? CUI_MAX(fw, r.h) : 0.0f;
}

static void paint_pbar(cui_ctx *ui, cui_node *n, void *data) {
    const pbar_paint *p = data;
    cui_rect r = n->rect;
    float rad = r.h * 0.5f, fw = pbar_fill_w(r, p->v);
    cui_draw_rect(ui, r, CUI_CORNERS(rad), CUI_C(ui, CONTROL_TRACK));
    if (fw > 0.0f) cui_draw_rect(ui, (cui_rect){ r.x, r.y, fw, r.h }, CUI_CORNERS(rad), p->danger ? CUI_C(ui, DANGER) : CUI_C(ui, ACCENT));
    if (p->focus > 0.01f) cui__draw_focus_ring(ui, r, CUI_CORNERS(rad), p->focus);
}

void ui_progress_bar(cui_ctx *ui, float value, float height, bool danger) {
    int i = cui__leaf(ui, 0, CUI_FILL, CUI_PX(height > 0 ? height : 6.0f));
    ui->nodes[i].self_align = CUI_ALIGN_STRETCH;
    pbar_paint *p = cui__frame_alloc(ui, sizeof *p);
    p->v = value; p->focus = 0; p->danger = danger;
    ui->nodes[i].paint = paint_pbar; ui->nodes[i].paint_data = p;
}

bool ui_drive_meter_bar(cui_ctx *ui, const char *id_str, float frac, bool danger, bool *show_pct) {
    cui_id id = cui_make_id(ui, id_str);
    cui_interact r = cui__interact(ui, id, CUI_IF_FOCUSABLE);
    struct { bool key_show; float focus; } *st = cui_state(ui, id, sizeof *st);
    if (!r.focused) st->key_show = false;
    else if (r.keyboard_focused) {
        if (cui_key_pressed(ui, CUI_KEY_RIGHT) || cui_key_pressed(ui, CUI_KEY_LEFT) ||
            cui_key_pressed(ui, CUI_KEY_HOME) || cui_key_pressed(ui, CUI_KEY_END)) st->key_show = true;
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) st->key_show = false;
    }
    cui__tween(ui, &st->focus, r.focus_visible ? 1.0f : 0.0f, CUI__T_FOCUS);
    cui_rect pr = cui__prev_rect(ui, id);
    float fill_w = pbar_fill_w(pr, frac);
    bool over_fill = r.hovered && pr.w > 0 && fill_w > 0 && ui->mx >= pr.x && ui->mx < pr.x + fill_w;
    int i = cui__leaf(ui, id, CUI_FILL, CUI_PX(8));
    ui->nodes[i].self_align = CUI_ALIGN_STRETCH;
    cui__mark_interactive(ui, i, CUI_IF_FOCUSABLE);
    pbar_paint *p = cui__frame_alloc(ui, sizeof *p);
    p->v = frac; p->focus = st->focus; p->danger = danger;
    ui->nodes[i].paint = paint_pbar; ui->nodes[i].paint_data = p;
    if (show_pct) *show_pct = over_fill || st->key_show;
    return r.hovered;
}

typedef struct { float t, hover, press, focus; } chk_paint;

static void paint_chk(cui_ctx *ui, cui_node *n, void *data) {
    const chk_paint *p = data;
    cui_rect r = n->rect;
    cui_color on = CUI_C(ui, CONTROL_ON), glyph = CUI_C(ui, CONTROL_GLYPH);
    float t = cui__clampf(p->t, 0, 1);
    float k = (1.0f - 0.06f * p->press) * (1.0f + 0.35f * CUI_MAX(0.0f, p->t - 1.0f));
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    r = (cui_rect){ cx - r.w * 0.5f * k, cy - r.h * 0.5f * k, r.w * k, r.h * k };
    cui_corners rad = CUI_CORNERS(5);
    cui_draw_rect_border(ui, r, rad, cui_mix(CUI_C(ui, SURFACE), on, t), cui_mix(cui__control_edge(ui, p->hover), on, t), 1);
    cui__draw_sheen(ui, r, rad, 0.55f * t);
    cui__draw_check(ui, r, t, 1.9f, glyph);
    cui__draw_focus_ring(ui, r, rad, p->focus);
}

bool ui_checkbox(cui_ctx *ui, const char *label, bool *value) {
    cui_id id = cui_make_id(ui, label) ^ 0xC0EC0001u;
    cui_interact r = cui__interact(ui, id, CUI_IF_FOCUSABLE);
    struct { float hover, focus; cui_spring on, press; bool init; } *st = cui_state(ui, id, sizeof *st);
    float target = *value ? 1.0f : 0.0f;
    if (!st->init) { st->on.x = target; st->init = true; }
    if (r.clicked) target = 1.0f - target;
    cui__tween(ui, &st->hover, r.hovered ? 1.0f : 0.0f, CUI__T_HOVER);
    cui__tween(ui, &st->focus, r.focus_visible ? 1.0f : 0.0f, CUI__T_FOCUS);
    cui__spring(ui, &st->on, target, 0.24f, target > 0.5f ? 0.2f : 0.0f);
    cui__spring(ui, &st->press, r.pressed ? 1.0f : 0.0f, CUI_SPRING_SNAPPY);
    int row = cui__node_new(ui, id);
    cui_node *rn = &ui->nodes[row];
    rn->dir = CUI_ROW; rn->gap = 10; rn->align = CUI_ALIGN_CENTER; rn->self_align = CUI__ALIGN_NOSTRETCH;
    cui__mark_interactive(ui, row, CUI_IF_FOCUSABLE);
    if (r.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND);
    cui__open(ui, row);
    int ctl = cui__leaf(ui, 0, CUI_PX(18), CUI_PX(18));
    chk_paint *p = cui__frame_alloc(ui, sizeof *p);
    p->t = st->on.x; p->hover = st->hover; p->press = st->press.x; p->focus = st->focus;
    ui->nodes[ctl].paint = paint_chk; ui->nodes[ctl].paint_data = p;
    int lt = cui__text_node(ui, label, cui__display_len(label), CUI_FONT_BODY, cui__fs(ui, ui->theme.text_body), CUI_C(ui, FOREGROUND), true);
    ui->nodes[lt].line_height = 1.3f;
    cui__close(ui);
    ui->last_id = id;
    if (r.clicked) { *value = !*value; return true; }
    return false;
}

void ui_vlist_begin(cui_ctx *ui, const char *id_str, int count, float row_h, int *first, int *last) {
    cui_id id = cui_make_id(ui, id_str);
    cui_scroll_state *st = cui_state(ui, id, sizeof *st);
    cui_box b = { .width = CUI_FILL, .height = CUI_FILL };
    if (row_h <= 0) row_h = 36;
    count = CUI_MAX(0, count);
    float view_h = st->view_h > 0 ? st->view_h : 400;
    st->content_h = count * row_h;
    float max_y = CUI_MAX(0.0f, st->content_h - st->view_h);
    st->y = CUI_MIN(st->y, max_y); st->ty = CUI_MIN(st->ty, max_y);
    cui__scroll_begin_ex(ui, id, &b, false);
    float y = ui->nodes[cui__current(ui)].scroll_y;
    int f = CUI_MAX(0, (int)floorf(y / row_h) - 2), l = CUI_MIN(count, (int)ceilf((y + view_h) / row_h) + 2);
    if (f > l) f = l;
    *first = f; *last = l;
    if (f > 0) cui__leaf(ui, 0, CUI_FILL, CUI_PX(f * row_h));
    cui__vlist_build *vb = &ui->vl_stack[ui->vl_depth < 8 ? ui->vl_depth : 7];
    if (ui->vl_depth < 8) ui->vl_depth++;
    vb->count = count; vb->row_h = row_h; vb->first = f;
    int rows = cui__node_new(ui, 0);
    ui->nodes[rows].w = CUI_FILL; ui->nodes[rows].h = CUI_PX((l - f) * row_h);
    cui__open(ui, rows);
}

DFM_NOINLINE bool ui_btn(cui_ctx *ui, const char *label, cui_button_variant var, cui_control_size sz, bool disabled) {
    return ui_btn_i(ui, label, NULL, NULL, NULL, var, sz, CUI_FIT, disabled);
}

DFM_NOINLINE bool ui_btn_i(cui_ctx *ui, const char *label, const char *icon, const char *tip, const char *shortcut, cui_button_variant var, cui_control_size sz, cui_size w, bool disabled) {
    return cui_button(ui, label, .icon = icon, .tooltip = tip, .shortcut = shortcut, .variant = var, .size = sz, .width = w, .disabled = disabled);
}

DFM_NOINLINE bool ui_ibtn(cui_ctx *ui, const char *icon, const char *tip, const char *shortcut, bool selected, bool disabled, cui_color color) {
    return cui_icon_button(ui, icon, .tooltip = tip, .shortcut = shortcut, .selected = selected, .disabled = disabled, .color = color);
}

DFM_NOINLINE void ui_txt(cui_ctx *ui, const char *s, cui_font font, float size, cui_color col, bool nowrap) {
    cui_text(ui, s, .font = font, .size = size, .color = col, .nowrap = nowrap);
}

DFM_NOINLINE void ui_txt_fill(cui_ctx *ui, const char *s, cui_font font, float size, cui_color col, cui_text_align al, bool nowrap) {
    cui_text(ui, s, .font = font, .size = size, .color = col, .align = al, .width = CUI_FILL, .nowrap = nowrap);
}

DFM_NOINLINE void ui_box_begin(cui_ctx *ui, cui_dir dir, cui_size w, cui_size h, float gap) {
    ui_box_pad(ui, dir, w, h, gap, 0, 0, 0, 0);
}

DFM_NOINLINE void ui_box_pad(cui_ctx *ui, cui_dir dir, cui_size w, cui_size h, float gap, float px, float py, cui_align al, cui_justify ju) {
    cui_box b = { .dir = dir, .width = w, .height = h, .gap = gap, .pad_x = px, .pad_y = py, .align = al, .justify = ju };
    cui_box_begin(ui, &b);
}

static void paint_skel(cui_ctx *ui, cui_node *n, void *data) {
    (void)data;
    cui_rect r = n->rect;
    cui_draw_rect(ui, r, n->radius, CUI_C(ui, ACTIVE));
    if (ui->theme.motion > 0) {
        cui_color shine = cui_alpha(CUI_C(ui, FOREGROUND), ui->mode == CUI_THEME_DARK ? 0.06f : 0.05f);
        cui_color clear = shine; clear.a = 0;
        float w = CUI_MAX(80.0f, A.content_w * 0.4f);
        float x = A.sidebar_px - w + (A.content_w + 2 * w) * (float)fmod(ui->time / 1.6, 1.0);
        cui_push_clip(ui, r);
        cui_cvert v[6];
        float xs[3] = { x, x + w * 0.5f, x + w };
        cui_color cs[3] = { clear, shine, clear };
        for (int k = 0; k < 3; k++) { v[k * 2] = (cui_cvert){ xs[k], r.y, cs[k] }; v[k * 2 + 1] = (cui_cvert){ xs[k], r.y + r.h, cs[k] }; }
        static const uint32_t idx[12] = { 0, 2, 3, 0, 3, 1, 2, 4, 5, 2, 5, 3 };
        cui__draw_triangles(ui, v, 6, idx, 12);
        cui_pop_clip(ui);
        ui->animating = true;
    }
}

DFM_NOINLINE void ui_skel(cui_ctx *ui, float w, float h) {
    int i = cui__leaf(ui, 0, CUI_PX(w), CUI_PX(h));
    cui_node *n = &ui->nodes[i];
    n->radius = CUI_CORNERS(CUI_MIN(8.0f, h * 0.5f));
    n->self_align = CUI__ALIGN_NOSTRETCH;
    n->paint = paint_skel;
}

void ui_vlist_end(cui_ctx *ui) {
    cui__close(ui);
    if (ui->vl_depth > 0) {
        cui__vlist_build *vb = &ui->vl_stack[--ui->vl_depth];
        int rows = ui->nodes[cui__current(ui)].last;
        float shown = rows >= 0 ? ui->nodes[rows].h.value : 0;
        float rest = vb->count * vb->row_h - vb->first * vb->row_h - shown;
        if (rest > 0) cui__leaf(ui, 0, CUI_FILL, CUI_PX(rest));
    }
    cui__scroll_end_ex(ui);
}

void ui_loading_view(void) {
    cui_ctx *ui = A.ui;
    if (cui_time(ui) - A.load_t < LOAD_SHOW_S) return;   /* main.c's frame already wakes every 20 ms while a listing runs */
    A.skel_shown = true; A.skel_frames++;
    if (!app_animations()) { cui_set_reduced_motion(ui, true); skel_still = true; }
    ui_loading_shapes(1);
}

/* The shapes in the form of the current view, at the given opacity (below 1: fading out under the items that replace them). */
void ui_loading_shapes(float alpha) {
    ui_box_s(A.ui, CUI_STACK, CUI_FILL, CUI_FILL, 0) {
        if (alpha < 1) ui_node_opacity(alpha);
        if (A.zoom == Z_LIST) ui_columns_skeleton();
        else if (A.view == VIEW_GRID) ui_grid_skeleton();
        else ui_list_skeleton();
    }
}

static char pill_buf[400];
const char *ui_pill_text(void) { return preview_open() ? "" : pill_buf; }

/* ---- the notice and the selection label never meet ----
 * CUI keeps its toasts in the window's bottom-right corner, 16 px from the edges, and the status pill sits in the same corner.
 * GNOME Files keeps its toast (bottom centre) and its floating status label apart, so a notice never cuts the label; here the
 * toast cannot move, so the pill rises above the whole stack, including the stack opened by hovering it. This one place covers
 * every cui_toast of the app. */
#define TOAST_MARGIN 16.0f   /* CUI's own gap between a toast and the window edge */
#define TOAST_GAP 8.0f       /* CUI's gap between stacked toasts, and what the pill keeps above them */
#define PILL_PAD 14.0f

static float toast_lift;       /* the pill's rise above its resting place, eased */
static float pill_r[4], toast_r[4];

/* The height of the stack of toasts, as CUI lays it out opened. A toast on its way out still counts until CUI removes it, so the
 * pill never slides under one that is still fading. */
static float toast_stack_h(void) {
    cui_ctx *ui = A.ui;
    float h = 0; int n = 0;
    for (int i = 0; i < ui->toast_count; i++) {
        h += ui->toasts[i].height + (n ? TOAST_GAP : 0.0f);
        n++;
    }
    return h;
}

static void measure_toasts(void);

/* For the checks: where the toasts really are (x, y, w, h of all of them; zeros with none) and where the pill is. */
void ui_toast_snapshot(FILE *f) {
    measure_toasts();
    if (preview_open()) memset(pill_r, 0, sizeof pill_r);
    fprintf(f, ",\"toast_rect\":[%.1f,%.1f,%.1f,%.1f],\"pill_rect\":[%.1f,%.1f,%.1f,%.1f],\"vw\":%.1f,\"vh\":%.1f",
            toast_r[0], toast_r[1], toast_r[2], toast_r[3], pill_r[0], pill_r[1], pill_r[2], pill_r[3], A.ui->vw, A.ui->vh);
}

static void measure_toasts(void) {
    cui_ctx *ui = A.ui;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    bool any = false;
    float W = ui->vw - 32 < 360.0f ? ui->vw - 32 : 360.0f;
    /* CUI positions each toast relative to the bottom of the stack. */
    float top = ui->vh - TOAST_MARGIN;
    for (int i = 0; i < ui->toast_count; i++) {
        float y = top + ui->toasts[i].y.x, h = ui->toasts[i].height, x = ui->vw - W - TOAST_MARGIN;
        any = true;
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + W > x1) x1 = x + W;
        if (y + h > y1) y1 = y + h;
    }
    toast_r[0] = any ? x0 : 0; toast_r[1] = any ? y0 : 0; toast_r[2] = any ? x1 - x0 : 0; toast_r[3] = any ? y1 - y0 : 0;
}

static float pill_text_w(const char *s) {
    cui_theme *th = cui_theme_get(A.ui);
    return cui_measure_text(A.ui, CUI_FONT_BODY, th->text_body * th->font_scale, s, (int)strlen(s)).width;
}

/* The label is one line and never wider than the pane: a long name gives way at whole characters until the whole label fits, the words
 * after the name never. (A narrow window used to push a long name's label past the window edge, its ending cut off.) */
static float pill_room(void) { return fminf(A.content_w - 2 * PILL_PAD, 520.0f) - 30.0f; }   /* the pane less its margins, at most the row's 520; 30: its padding and border */

static void pill_fit_leaf(const char *path, const char *tail, char *out, size_t cap) {
    dlg_quoted_leaf(path, tail, out, cap);
    if (pill_text_w(out) <= pill_room()) return;
    size_t lo = strlen(tail) + 6 + 1 + 4, hi = cap;   /* lo: the quotes, the tail and a name of one character; hi: too wide */
    if (lo >= hi) lo = hi - 1;
    while (hi - lo > 1) {   /* the widest cap that still fits */
        size_t mid = (lo + hi) / 2;
        dlg_quoted_leaf(path, tail, out, mid);
        if (pill_text_w(out) <= pill_room()) lo = mid; else hi = mid;
    }
    dlg_quoted_leaf(path, tail, out, lo);
}

void ui_status_pill(void) {
    cui_ctx *ui = A.ui;
    char buf[400] = "";
    bool loading = app_list_state() == FS_LOADING;
    if (A.sel_n == 1) {
        int idx = A.sel_only_idx;
        if (idx < 0 || idx >= A.vis_n || !A.sel[idx]) {
            idx = -1;
            for (int i = 0; i < A.vis_n; i++) if (A.sel[i]) { idx = i; break; }
            A.sel_only_idx = idx;
        }
        if (idx >= 0) {
            const fs_entry *e = app_item(idx);
            char tail[64] = " selected";   /* the name gives way at whole characters, never these words */
            if (!(e->flags & FS_DIR)) {
                char sz[48];
                fs_format_size(sz, sizeof sz, e->size);
                snprintf(tail, sizeof tail, " selected (%s)", sz);
            } else if (A.sel_pending) {
                snprintf(tail, sizeof tail, " selected (\xE2\x80\xA6)");   /* the folder is still being measured */
            } else if (A.sel_bytes) {
                char sz[48];
                fs_format_size(sz, sizeof sz, A.sel_bytes);
                snprintf(tail, sizeof tail, " selected (%s)", sz);
            }
            pill_fit_leaf(app_item_name(idx), tail, buf, sizeof buf);
        }
    } else if (A.sel_n > 1) {
        char sz[48];
        fs_format_size(sz, sizeof sz, A.sel_bytes);
        if (A.sel_pending) snprintf(buf, sizeof buf, A.sel_bytes ? "%d items selected (%s\xE2\x80\xA6)" : "%d items selected (\xE2\x80\xA6)", A.sel_n, sz);
        else if (A.sel_bytes) snprintf(buf, sizeof buf, "%d items selected (%s)", A.sel_n, sz);
        else snprintf(buf, sizeof buf, "%d items selected", A.sel_n);
    } else if (loading) {
        snprintf(buf, sizeof buf, "Loading\xE2\x80\xA6");
    }
    snprintf(pill_buf, sizeof pill_buf, "%s", buf);
    /* The pill rests PILL_PAD above the content's bottom edge, which is the window's, or the bottom bar's top line when narrow. */
    float below = app_is_narrow() ? BAR_H : 0.0f, stack = toast_stack_h();
    float want = stack > 0 ? TOAST_MARGIN + stack + TOAST_GAP - below - PILL_PAD : 0.0f;
    cui__tween(ui, &toast_lift, want > 0 ? want : 0.0f, CUI__T_STATE);
    cui_theme *th = cui_theme_get(ui);
    float line = cui_measure_text(ui, CUI_FONT_BODY, th->text_body * th->font_scale, buf, (int)strlen(buf)).height, h = line + 18.0f;
    /* Many toasts in a short window can fill the pane: the label then waits (it never sits under a toast) and returns when they go. */
    if (!buf[0] || 2 * PILL_PAD + want + h > A.content_h) { pill_r[0] = pill_r[1] = pill_r[2] = pill_r[3] = 0; return; }
    ui_box_p(ui, CUI_COLUMN, CUI_FILL, CUI_FILL, 0, PILL_PAD, PILL_PAD, CUI_ALIGN_END, CUI_JUSTIFY_END) {
        cui_row(ui, .bg = CUI_COLOR_SURFACE_RAISED, .radius = 14, .border = 1, .border_color = CUI_COLOR_BORDER,
                .elevation = CUI_ELEVATION_FLOATING, .pad_x = 14, .pad_y = 8, .max_width = pill_room() + 30.0f) {
            ui_txt(ui, buf, CUI_FONT_BODY, 0, (cui_color){0}, true);
        }
        if (toast_lift > 0.5f) cui_gap(ui, toast_lift);
        /* Where the pill is drawn, from its own parts (the row's rect is not kept): the text and 14 + 1 px / 8 + 1 px around it, in the
         * content pane's bottom-right corner, PILL_PAD in and the lift up. */
        float w = fminf(pill_text_w(buf) + 30.0f, pill_room() + 30.0f);
        pill_r[0] = ui->vw - PILL_PAD - w; pill_r[2] = w; pill_r[3] = h;
        pill_r[1] = ui->vh - below - PILL_PAD - (toast_lift > 0.5f ? toast_lift : 0.0f) - h;
    }
}
