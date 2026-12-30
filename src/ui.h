/* Shared state and calls of the window. One app, one window: the state is a single global. */
#ifndef DFM_UI_H
#define DFM_UI_H
#include <cui/cui.h>
#include <cui/cui_app.h>
#include "fs.h"
#include "crash.h"
#include "shellmenu.h"
#include "shell.h"
#include <stdio.h>

#ifdef _MSC_VER
#define DFM_NOINLINE __declspec(noinline)
#else
#define DFM_NOINLINE
#endif

enum { LOC_FOLDER = 0, LOC_RECENT, LOC_STARRED, LOC_TRASH, LOC_OTHER, LOC_FRESH };
enum { VIEW_GRID = 0, VIEW_LIST = 1 };
enum { Z_DETAILS, Z_LIST, Z_SMALL, Z_MEDIUM, Z_LARGE, Z_EXTRA, Z_COUNT };
enum { HIST_MAX = 48 };
#define HEADER_H 46.0f               /* both header rows: they are the top of the window */
#define NARROW_BELOW 683.0f          /* GNOME Files 47 collapses at max-width 682sp: the sidebar leaves, Back, Forward and the view controls drop to a bottom bar */
#define SIDEBAR_W_MIN 180            /* the sidebar's width, by dragging its edge; 240 by default and after a double click on the edge */
#define SIDEBAR_W_MAX 400
#define SIDEBAR_W_DEFAULT 240
#define CONTENT_W_MIN 440.0f         /* the content pane keeps this much: a wider sidebar is drawn narrower */
#define BAR_H 46.0f                 /* that bottom bar, with its top line */

typedef struct app_t {
    cui_ctx *ui;

    /* where we are */
    int loc;                         /* LOC_* */
    char path[FS_PATH_MAX];          /* the folder when loc == LOC_FOLDER */
    char hist[HIST_MAX][FS_PATH_MAX]; /* path, or "@n" for LOC_n */
    int hist_n, hist_pos;

    /* what is in it */
    fs_list *list;                   /* the current listing; may still be loading */
    bool list_seen;                  /* the window has built its view of a finished listing */
    double load_t;                   /* when the current listing was asked for: placeholders show once it has run 200 ms */
    bool skel_shown;                 /* placeholders were drawn for it: the real items fade in */
    int skel_frames;                 /* test state: frames that drew them, so a check sees a fast folder draw none */
    int *vis;                        /* indices into list->items after the filters */
    bool *sel;                       /* parallel to vis */
    int vis_n, vis_cap, sel_n, sel_only_idx;
    int cursor, anchor;              /* vis indices, -1 for none */
    uint64_t sel_bytes;              /* file sizes plus the folder sizes known so far */
    bool sel_pending;                /* a selected folder's size is still being measured */
    bool sel_dirty;                  /* selection changed since app_count_selection() last ran */

    /* view settings */
    int view, zoom, last_icon;       /* zoom: the stop the continuous value rounds to (mode and layout style); view keeps the header shortcuts */
    float zv, last_icon_v;           /* the continuous view size, 0 (Details) to 5 (Extra large); last_icon_v is 2..5 */
    double size_t, fade_t;           /* when the icon size last changed; when the view mode last switched */
    bool thumb_settled;              /* the size has stayed still, so sharper thumbnails may be requested */
    unsigned frame_no;
    void *frame_log;                 /* test mode only: one line per frame */
    int probe_idx;                   /* test mode: the last built item and where it is drawn (document px) */
    float probe_x, probe_y;
    int sort_key;
    bool sort_desc, show_hidden, show_system, show_app_icons, focus_list;
    bool view_own, view_diff_default;          /* this location has its own saved view/sort, or differs from the default */
    bool search_open, searching, search_focus; /* focus again when reopening the cached field */
    char search[256], search_applied[256];
    int theme_pref;                  /* 0 system, 1 light, 2 dark */
    bool dark;

    /* places */
    char places[7][FS_PATH_MAX];
    fs_drive drives[26];
    int drive_n;

    /* layout facts from the last frame */
    float content_w, content_h;
    int cols, first_row, last_row;
    float cell_h;
    int column_rows;                /* List fills each column from top to bottom */
    cui_rect zoom_rect;             /* slider track, for real-input checks */
    int hover;
    double last_click_t;
    int last_click_idx;
    bool sidebar_open;               /* overlay in narrow windows */
    int sidebar_w;                   /* the sidebar's saved width, 180..400 (settings file); the sheet uses it too */
    float sidebar_px;                /* its width drawn now: sliding, or less than sidebar_w when the content would get under 440 px */
    bool sidebar_gone, sidebar_docked;   /* gone: slid out below NARROW_BELOW (narrow chrome); docked: wide and at rest (its edge can be dragged) */
    bool reset_scroll;
    unsigned nav_gen;                /* counts listings the window opened by navigation or reload: a request made on one ends with it */
    int reveal1;                     /* an item to scroll into view, as index + 1 (0: none); the view takes it on its next frame */
    cui_rect first_rect;             /* first built grid row, for the input smoke test */
    bool ctx_item;                   /* the last right click was on an item */
    bool list_keys;                  /* set by global_keys when Details view may consume navigation keys this frame */
    void *hwnd;                      /* the native window, for shell calls */
    int trash_n;                     /* items in the Recycle Bin, for the sidebar */
} app_t;

extern app_t A;

/* main.c */
void app_navigate(const char *target);      /* a folder path, or "@1".."@4" for a special place */
void app_back(void);
void app_forward(void);
void app_up(void);
void app_reload(void);
int app_list_state(void);                  /* FS_LOADING until the window has processed the listing */
void app_rebuild_view(void);                /* after sort, filter or search changes */
void app_resort(void);
void app_open_vis(int vis_index);
const fs_entry *app_item(int vis_index);
const char *app_item_name(int vis_index);
void app_select_only(int vis_index);
void app_sel_set(int vis_index, bool on);
void app_select_range(int from, int to);
void app_select_all(void);
void app_clear_selection(void);
void app_count_selection(void);
void app_watch_resume(void);   /* watch the open folder again (a refused eject closed the watch) and list it once */
void app_reload_quiet(void);   /* relist the folder, keeping selection and scroll; used while a copy writes into it */
void app_reload_after_job(void);   /* a copy or move ended: the open folder is listed again quietly, once the running listing is done */
bool app_reload_pending(void);
void app_set_view(int view);
void app_set_zoom(int stop);                /* jump to a stop (no glide) */
void app_set_slider_zoom(float v, bool dragging);
void app_set_sort(int key, bool desc);      /* update sort for the current location and re-sort */
void app_apply_folder_view(const char *loc_key);   /* load the saved/inherited view and sort for a location */
void app_cli_view(int view);                /* --view grid|list startup override (not written to disk) */
void app_cli_zoomv(float v);                /* --zoom N startup override (not written to disk) */
void app_apply_cli_view(void);              /* apply the startup CLI view override onto the initial folder */
void app_set_view_as_default(void);         /* View Options: make this location's view/sort the global default */
void app_reset_folder_view(void);           /* View Options: remove this location's own override */
const char *app_loc_key(void);              /* current location key (path or "@1".."@3"), NULL for non-saved places */
float app_icon_size(void);                 /* the icon edge in px for the current value */
bool app_animations(void);                 /* Windows' client-area animation setting */
float app_view_fade(void);                 /* opacity of the file view while a mode switch fades in */
bool app_zoom_busy(void);
double app_glide_seconds(void);            /* 0.15; a test can slow it down to take a frame strip */
cui_rect ui_grid_item_rect(int i, float width);   /* the item's drawn rectangle in document px, for hit tests */
bool ui_grid_content_at(int i, cui_rect cell, cui_vec2 p);   /* p (document px) is on item i's icon or name text; cell is its rectangle */
bool ui_list_content_at(int row, float x);                   /* Details: x (window px) is on the row's icon or name text, or its star */
float ui_list_row_y(int row);                               /* Details: offset below the header */
bool ui_grid_gliding(void);                  /* a glide is running */
void ui_scroll_get(const char *id, float *y, float *ty, float *view_h);   /* a scroll area's state from the last frame */
void ui_scroll_jump(const char *id, float y);        /* set offset and target at once, no tween */
void ui_reveal_row(const char *id, float top, float bottom, float total, float header);
bool ui_wheel_scrolling(void);                        /* wheel input is scrolling this frame */
void ui_push_alpha(float a);                          /* draw everything until ui_pop_alpha at this opacity */
void ui_pop_alpha(void);
float ui_current_alpha(void);                         /* current effective transform opacity */
void ui_push_abs_alpha(float a);                      /* draw until ui_pop_alpha at exact opacity a */
int ui_snap_y_px(float y, float *out_y);              /* snap logical y to nearest device pixel; writes snapped logical y */
void ui_push_clip_px_y(int y0, int y1);               /* intersect clip stack with device-pixel rows [y0, y1) (pop with cui_pop_clip) */
void ui_draw_corner_spandrel(cui_ctx *ui, float cx, float cy, float rx, float ry, cui_color col, float eff_a);
void ui_node_opacity(float o);                        /* the open container's opacity */
void ui_overlay_set(void (*fn)(cui_ctx *ui, cui_rect view, cui_vec2 scroll));   /* paint over the file view's scroll area, this frame */
void app_load_view(void);
void app_flush_view(void);
void app_set_sidebar_w(int w);              /* clamps to 180..400 and saves with the view */
void ui_zoom_keys(void);
void ui_zoom_tick(void);                   /* once per frame, before the layout */
void ui_zoom_leave(void);                  /* commit any drag before changing the location */
float app_zoom_wheel(void);
bool ui_view_options_open(void);
void ui_popup_tooltips(cui_ctx *ui);
void ui_item_tooltip(cui_ctx *ui, cui_id id, const char *name, cui_rect label);
void ui_location_tooltip(cui_ctx *ui, cui_id id, const char *path, cui_rect label);
void ui_text_clipboard(cui_ctx *ui);        /* text fields copy and paste through clip_open (retries while another program holds the clipboard) */
void ui_popup_snapshot(FILE *f);
bool ui_popup_open_any(cui_ctx *ui);
bool ui_toast_alive(cui_ctx *ui, int id);
void ui_popups_close_all(cui_ctx *ui);
void ui_popups_reap(cui_ctx *ui);
bool app_path_of(int vis_index, char *out, size_t cap);
void app_toggle_file_icons(void);
void app_toggle_visibility(bool system);
bool app_is_narrow(void);
void app_set_theme(int pref);              /* 0 system, 1 light, 2 dark */
void app_set_search_open(bool open);
void app_clear_search(void);               /* restore the folder when the query is cleared or search closes */
bool app_sidebar_has(const char *path);    /* the folder already has a sidebar row (a visible place or drive, or an added folder that is saved) */
void app_sidebar_add(const char *path);    /* Add to Sidebar: adds the folder as a row, or says it is there already */
bool app_at_place(int which);              /* is the sidebar place 0..6 (Home..Videos) the current folder */

/* Navigation paths are already absolute. Keep the separator of a drive root. */
static inline bool same_path(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    while (la > 3 && a[la - 1] == '\\') la--;
    while (lb > 3 && b[lb - 1] == '\\') lb--;
    return la == lb && _strnicmp(a, b, la) == 0;
}

/* ui_actions.c */
char **act_selected_paths(size_t *n);       /* the selection's real paths (items still copying left out); free with act_free_paths */
void act_free_paths(char **p, size_t n);
bool act_drop_files(char **paths, size_t n, const char *dest, bool move);   /* a job: copy or move into dest; dest NULL: into the Recycle Bin */
bool act_drop_allowed(void);                /* no dialog holds the window */
void act_jobs_snapshot(FILE *f);
bool ui_dialog_begin(cui_ctx *ui, const char *title, bool *open, const char *description, bool persistent, bool no_close_button); /* every dialog: names shortened by dlg_short_name, long words broken to fit */
void app_guard_delete_repeats(cui_ctx *ui);
bool app_delete_focus_moved(void);
void ui_delete_prompt_discard_input(cui_ctx *ui);
void ui_delete_prompt_started(cui_ctx *ui);
bool ui_delete_prompt(cui_ctx *ui, const char *title, bool *open, bool focus_delete, cui_rect buttons[2]);
const char *ui_delete_prompt_title(cui_ctx *ui);
bool act_safe_to_restart(void);
void ui_update_open(void);
bool ui_update_is_open(void);
void ui_update_frame(void);
void ui_update_close(void);
void ui_crash_arm(void);
void ui_crash_open(void);
void ui_crash_close(void);
void ui_crash_frame(void);
bool ui_crash_available(void);
bool ui_crash_is_open(void);
bool ui_crash_notice(void);
void ui_crash_snapshot(FILE *f);
void ui_crash_note(enum crash_ev ev, uint16_t a, uint16_t b);
void ui_update_footer(void);
void ui_update_dot(void);
const char *ui_update_label(void);
void ui_update_snapshot(FILE *f);
const char *app_test_base(void);
void act_shutdown(void);
void ui_sidebar_snapshot(FILE *f);
void ui_sidebar_shutdown(void);
void act_pre_frame(void);
void act_keys(int delete_mods);             /* F2, Ctrl+Shift+N, Ctrl+C/X/V, Delete, Shift+Delete, Alt+Enter */
bool act_jobs_active(void);                 /* a file job is running: the header shows its ring */
void act_dismiss_popups(void);              /* a side-button press closed the popups: the operations popover must not reopen */
void act_job_button(void);                  /* header: running-job ring and its popover */
void act_frame(void);                       /* inside the content stack: popovers, dialogs, job polling */
void act_list_ready(void);
enum ctxmenu_pick { CTXMENU_NONE, CTXMENU_MOUSE, CTXMENU_KEYBOARD };
enum ctxmenu_pick ctxmenu_item_ex(cui_ctx *ui, const char *label, const cui_menu_item_opts *opts);
enum ctxmenu_pick ui_cmi(const char *label, const char *icon, const char *shortcut, bool disabled);
int ui_toast_s(const char *title, const char *desc, cui_tone tone, float dur);
void ui_snap_rect(FILE *f, const char *key, cui_rect r);
cui_rect ctxmenu_last_rect(void);
#define ctxmenu_item(ui, label, ...) ctxmenu_item_ex((ui), (label), &(cui_menu_item_opts){__VA_ARGS__})
void ctxmenu_shell_start(const char *folder, const char *const *paths, size_t count, unsigned flags);
void ctxmenu_shell_items(bool direct);
void ctxmenu_shell_more(void);
void act_rename(void);
void act_new_folder(void);
void act_open_terminal(const char *path, enum shell_kind kind);
#define WM_DFM_TERMINAL (WM_APP + 20)       /* posted by that worker when the start failed (lParam: the job): the window shows the toast */
void act_terminal_failed(void *job);        /* the window's thread, for WM_DFM_TERMINAL: queue the failure; the next frame shows the toast */
bool act_modal_open(void);
bool act_delete_prompt_open(void);
int act_state(void);                        /* bit 0 popover, 1 job, 2 delete dialog, 3 conflict dialog, 4 undo */
void act_test_snapshot(FILE *f);             /* observation only, for real-input checks */

/* ui_views.c */
void ui_draw_star(cui_ctx *ui, float cx, float cy, float r, cui_color c);
bool app_is_starred(int vis_index);
void app_star_toggle_row(int vis_index);
void app_star_toggle_selection(void);
bool app_selection_all_starred(void);
void view_location_text(int vis_index, char *out, size_t cap);
void views_open_location(void);
void views_restore_selection(void);
void views_ask_delete(bool keyboard);
void views_ask_empty(void);
enum ctx_act {
    CTX_NONE, CTX_OPEN, CTX_OPEN_WITH, CTX_COMPARE, CTX_OPEN_FILE_LOC, CTX_OPEN_ITEM_LOC,
    CTX_CUT, CTX_COPY, CTX_RENAME, CTX_TRASH,
    CTX_REMOVE_RECENT, CTX_STAR, CTX_ADD_SIDEBAR, CTX_COPY_PATH, CTX_PROPS,
    CTX_SELECT_ALL, CTX_NEW_FOLDER, CTX_PASTE, CTX_TERMINAL, CTX_FRESH_TRASH,
    CTX_TRASH_RESTORE, CTX_TRASH_DELETE, CTX_TRASH_EMPTY, CTX_PREVIEW, CTX_EJECT
};
void act_path(enum ctx_act act, const char *path);
enum ctx_act views_trash_menu(bool ctx_item, bool *keyboard);
void views_frame(void);
bool views_modal_open(void);
bool views_delete_prompt_open(void);
int views_state(void);
void ui_trash_bar(void);
void ui_fresh_bar(void);                    /* Just Made: the line above the groups */
void act_trash_groups(void);                /* Just Made: the selected groups' new files go to the Recycle Bin */
void ui_other_locations(void);
void act_navigate_reveal(const char *folder, const char *name);

/* ui_ctxmenu.c */
void ui_anchor_passthrough(cui_ctx *ui);
void ui_window_callback(cui_app *app, void (*frame)(cui_ctx *, void *), void *user);
bool ui_window_screenshot(cui_app *app, const char *path, bool raw);
cui_rect ctxmenu_row_rect(cui_ctx *ui);
bool ctxmenu_row_hovered(cui_ctx *ui);       /* call immediately after cui_data_grid_row */
bool ctxmenu_begin(cui_ctx *ui, const char *id, bool open_here);
void ctxmenu_end(cui_ctx *ui);
bool ctxmenu_is_open(cui_ctx *ui);
void ui_search_focus(void);
void ui_menu_eat_activation(void);   /* Enter and Space belong to the control that took them: the menu's highlighted row must not take them too */
void ui_view_options_surface(void);
void ui_columns_begin(int *rows, int *first, int *last);
void ui_columns_end(void);
void ui_columns_reveal(int column);
const char *ui_list_id(void);
float ui_list_column_width(int column);            /* the details grid's width for a column, for the test state */
void ui_list_scroll_to(const char *id, float y);   /* the details grid keeps its scroll under its own id xor a CUI constant, not under the id it is given */
void ui_band_begin(void);                  /* inside the file view's scroll container, before its rows */
void ui_band_cancel(void);
void ui_live_frame(void);                  /* build and draw a frame now, from inside a modal loop (a drag over the window) */
void ui_press_release(void);               /* the press that began a drag was taken by it: nothing is active, the button reads as up */
float ui_scroll_pos(const char *id);       /* a view's scroll target: "grid", "list" (Details) or "columns" (List) */
void ui_scroll_by(const char *id, float dx, float dy);   /* move a scroll area's target, clamped to its content */
bool ui_band_dragging(void);
void ui_draw_text_ltr(cui_ctx *ui, cui_font font, float size, cui_vec2 pos, cui_color color, const char *text, int len);
cui_text_metrics ui_measure_text_ltr(cui_ctx *ui, cui_font font, float size, const char *text, int len);
float ui_body_text_w(const char *s);       /* the width cui_text gives s at the theme's body size */

/* ui_dnd.c: files dragged out of the window and dropped into it (OLE) */
#define WM_DFM_DRAG (WM_APP + 9)                 /* posted by the frame: start the drag of the selection (never inside the frame) */
void dnd_init(void *hwnd, bool test_mode);       /* OLE is up: the window becomes a drop target */
void dnd_shutdown(void);
void dnd_frame_begin(void);                      /* start of every frame */
void dnd_frame_end(void);                        /* end of the frame: a press that moved far enough asks for a drag; the drop target's hover fill */
void dnd_content(cui_rect r);                    /* the pane the open folder's items are in (points), for the drop target */
void dnd_row(const char *target);                /* after a sidebar row: where a drop on it goes (a folder path, or "@3" for the Recycle Bin) */
void dnd_press(int vis_index);                   /* the left button went down on an item's icon or name: a move away from it drags the selection */
bool dnd_active(void);                           /* a drag is over the window */
void dnd_run(void);                              /* WM_DFM_DRAG: the drag itself (DoDragDrop) */
bool dnd_test_message(void *copydata);           /* test mode: WM_COPYDATA commands (see tests/README.md); true when handled */
void dnd_snapshot(FILE *f);

/* ui_search.c: the Location column text of a search result */
void search_location_text(int vis, char *out, size_t cap);

/* ui_search.c */
void fsearch_changed(void);                 /* the query text changed */
void fsearch_frame(void);
void fsearch_restart(void);
void fsearch_end(void);                     /* back to the folder's own list; the caller rebuilds the view */
void fsearch_refresh(void);                 /* drop missing results and refresh the saved folder */
bool fsearch_running(void);
void fsearch_empty_view(void);
bool fsearch_reading_on(void);               /* the other reading is looked for now: the menu row is on and the pill was not dismissed */
bool fsearch_cross(void);                   /* match the other keyboard too (menu: Match Across Keyboards) */
void fsearch_set_cross(bool on);
void fsearch_chip_snapshot(FILE *f);        /* test mode: whether the pill was drawn in the last frame, and where its x is */
float fsearch_strip_h(void);                /* height of the strip that holds the pill this frame, 0 for none */
void fsearch_filter_alt(int n);             /* Recent, Starred, Trash: how many entries only the other reading found */
void fsearch_chip(void);                    /* the "Also read as" pill over the results */

/* ui_growth.c: what grew (the drive's chip, the lighter bar part and the popover) */
float ui_growth_prepare(const fs_drive *d, float max_w);   /* before the drive's label: the chip's width, 0 for none */
void ui_growth_draw(const fs_drive *d, float pane_w);   /* in the drive's stack box, after the label and the bar */
void ui_growth_close(void);
bool ui_growth_open(void);                         /* the popover is open: it has Enter, Tab and Esc */
void ui_growth_snapshot(FILE *f);
void ui_growth_test_log(const char *path);

/* ui_thumbs.c */
#define WM_APP_ICON_READY (WM_APP + 23)
#define WM_DFM_THUMBS     (WM_APP + 30)
typedef struct ui_thumb { cui_texture tex; int w, h; } ui_thumb;
typedef enum ui_art_kind {
    UI_ART_DRAWN = 0,   /* Draw Dio built-in file icon (ui_draw_file / ui_kind_icon) */
    UI_ART_THUMB = 1,   /* Real photo/video/PDF thumbnail (rounded corners + shadow in Grid) */
    UI_ART_ICON  = 2,   /* Windows Shell file icon (0.88*icon in Grid >=32, 16px in Details/List, CUI_CORNERS(0), no shadow) */
} ui_art_kind;
typedef struct ui_art {
    cui_texture tex;
    int w, h;
    int native_px;
    bool low_res;
} ui_art;
bool ui_thumb_wanted(const fs_entry *e, const char *name);
int ui_thumb_px(float icon);
void ui_thumb_begin(void);
bool ui_thumb_lookup(const char *path, uint64_t mtime, int px, ui_thumb *out);
void ui_thumb_end(void);
bool ui_warm_thumb(const char *path, uint64_t stamp, ui_art *out);
void ui_file_icons_set_notify(void (*notify)(void *ctx), void *ctx);
void ui_thumbs_set_notify(void (*notify)(void *ctx), void *ctx);
void ui_file_icons_invalidate(void);
void ui_file_icons_shutdown(void);
void ui_preview_icon(int vis_index, ui_art *out);
ui_art_kind ui_file_art_lookup(int vis_index, float logical_px, bool allow_thumbnail, ui_art *out);
ui_art_kind ui_file_art_lookup_prio(int vis_index, float logical_px, bool allow_thumbnail, int priority, ui_art *out);
void ui_thumb_prefetch(int vis_index, float logical_px, int priority);
void ui_thumbs_snapshot(FILE *f);
void ui_draw_art_fit(cui_ctx *ui, const ui_art *art, float cx, float cy, float fit, float rad, float alpha, bool shadow);

/* Lightweight preview occupies the whole client area. */
bool preview_open(void);
bool preview_image(void);
void preview_show(void);
void preview_close(void);
void preview_rebind(void);
void preview_keys(int delete_mods);
void preview_background(bool begin);
void preview_view(void);
void preview_snapshot(FILE *f);
void preview_frame_log(FILE *f, cui_app *app);
void json_text(FILE *f, const char *s);
void act_preview_delete(bool forever);
void act_undo(void);
void theme_mono(cui_ctx *ui);

/* ui_compare.c: Blink Compare, two selected pictures over each other */
bool cmp_open(void);
bool cmp_can_open(void);                    /* exactly two pictures are selected and no comparison is open */
void cmp_open_selection(void);
void cmp_close(void);
void cmp_keys(void);                        /* before the frame: Esc, Space (held shows B), arrows move the divider */
void cmp_view(void);                        /* the content pane while it is open */
void cmp_frame_end(void);
void cmp_snapshot(FILE *f);
bool cmp_test_message(void *copydata);

/* theme.c */
unsigned theme_accent(bool dark, unsigned *on_accent);
void theme_apply(cui_ctx *ui, bool dark);
unsigned theme_hairline(bool dark);        /* 0xRRGGBB of the pane hairline, also the window border */

/* chrome_win.c: the header is the window's title bar */
void chrome_init(void *hwnd);
bool chrome_message(void *hwnd, unsigned msg, uintptr_t w, intptr_t l, intptr_t *result);   /* true: handled, *result is the answer */
void chrome_begin_frame(void);
void chrome_nodrag(cui_rect r);             /* a header control: it takes clicks, the empty space around it drags the window */
void chrome_nodrag_last(void);              /* the component just built */
void chrome_window_buttons(void);           /* minimize, maximize and close at the end of the content header */
void chrome_veil(void);                     /* inside a 36 px stack: dims an icon without a colour option when the window is inactive */
cui_color chrome_icon_color(void);          /* .color of a header icon button: none when active, muted when not */
void chrome_set_active(bool active);
bool chrome_is_active(void);
void chrome_set_theme(bool dark);           /* the window border and the system menu follow the theme */
void chrome_snapshot(FILE *f);
void theme_load_fonts(cui_ctx *ui);

/* ui_icons.c */
cui_color ui_blend_rgb(cui_color bg, cui_color fg, float a);       /* opaque per-channel RGB source-over matching renderer alpha blending */
void ui_draw_folder(cui_ctx *ui, float cx, float cy, float s, cui_color bg, fs_visual vis);
void ui_draw_file(cui_ctx *ui, float cx, float cy, float s, const char *name, int kind, cui_color bg, uint32_t flags);
void ui_system_badge(cui_ctx *ui, float cx, float cy, float s, fs_visual vis);
cui_color ui_shield_ink(cui_ctx *ui, fs_visual vis, bool selected);
const char *ui_kind_icon(int kind);
cui_color ui_small_ink(cui_ctx *ui, const fs_entry *e);
cui_color ui_kind_color(int kind);
float ui_contrast(cui_color a, cui_color b);   /* WCAG ratio of two opaque colours */
cui_color ui_icon_ink(cui_ctx *ui, cui_color c, float min);   /* c, mixed toward the text colour until it reaches `min`:1 on every row background */
float ui_icon_alpha(uint32_t flags);                             /* dimmed icons/folders/thumbnails for hidden and incoming items */
float ui_text_alpha(uint32_t flags, bool selected);              /* dimmed labels for hidden and incoming items */

/* ui_ctxmenu.c: keyboard in a scrolling menu */
void menu_frame_begin(void);                   /* start of each frame: no highlighted row yet */
bool popover_menu_begin(cui_ctx *ui, const char *id, int placement, float width, float pad, float gap);   /* cui_popover_begin as a menu popup: the arrow keys highlight its cui_menu_items */
void menu_rows_begin(const char *scroll_id);   /* before the scrolling column of a menu: its id and the first row */
bool menu_row(const char *label, bool chosen); /* around each cui_menu_item (same label): scrolls the column to the row the keyboard highlights */
void menu_snapshot(FILE *f);                   /* test state: the highlighted menu row and the rows' view */                    /* around each cui_menu_item: scrolls the column to the row the keyboard highlights */

/* ui_chrome.c */
int ui_toast_s(const char *title, const char *desc, cui_tone tone, float dur);
void ui_toast_hr(const char *title, uint32_t code, const char *path);
void ui_sidebar_header(void);
void ui_sidebar_places(void);
void ui_row_menu(bool sidebar, const fs_drive *drive);
void ui_eject_frame(void);
void drive_usage_text(const fs_drive *d, char *out, size_t cap);   /* ui_views.c: the sidebar tooltip of a drive */

void ui_sidebar_slide_begin(float shown, float full, float height);   /* inside a clipped row `shown` wide: the sidebar's own `full` width, moved left so only `shown` of it shows */
void ui_sidebar_slide_end(void);
void ui_sidebar_edge_nodrag(float window_h);
bool ui_sidebar_edge_held(void);                         /* the strip holds the press now (the file view's band must not start) */
void ui_sidebar_edge(float window_w, float window_h);   /* the 6 px strip on the line between the sidebar and the content: drag to resize, double click to reset */
void ui_sidebar_rows_snapshot(FILE *f);   /* test state: the sidebar rows by key and the row menu */
void ui_default_fm_snapshot(FILE *f);       /* the main menu button and its switch, for real-input checks */
void ui_view_mode_snapshot(FILE *f);       /* the grid/list toggles of the open view-options menu, for real-input checks */
void app_toggle_default_fm(void);           /* main.c: the "Use as Default File Manager" switch */
bool app_default_fm(void);
void ui_content_header(void);
void ui_bottom_bar(void);          /* narrow windows: Back, Forward and the view controls */
bool ui_state_view(const char *icon, const char *title, const char *detail, const char *action);   /* a whole view's message; true when its action button (NULL: none) was clicked */
void ui_loading_shapes(float alpha);        /* the placeholder shapes of the current view, at an opacity */
void ui_loading_view(void);                 /* a listing running 200 ms or more: placeholder shapes in the current view's form */
void ui_loading_frame_begin(void);          /* start of every frame */
void ui_radar_spinner(cui_ctx *ui, float size);
bool ui_job_end_mark(cui_ctx *ui, const char *id_str, cui_status status);
void ui_progress_bar(cui_ctx *ui, float value, float height, bool danger);
bool ui_drive_meter_bar(cui_ctx *ui, const char *id_str, float frac, bool danger, bool *show_pct);
bool ui_checkbox(cui_ctx *ui, const char *label, bool *value);
bool ui_btn(cui_ctx *ui, const char *label, cui_button_variant var, cui_control_size sz, bool disabled);
bool ui_btn_i(cui_ctx *ui, const char *label, const char *icon, const char *tip, const char *shortcut, cui_button_variant var, cui_control_size sz, cui_size w, bool disabled);
bool ui_ibtn(cui_ctx *ui, const char *icon, const char *tip, const char *shortcut, bool selected, bool disabled, cui_color color);
void ui_txt(cui_ctx *ui, const char *s, cui_font font, float size, cui_color col, bool nowrap);
void ui_txt_fill(cui_ctx *ui, const char *s, cui_font font, float size, cui_color col, cui_text_align al, bool nowrap);
void ui_box_begin(cui_ctx *ui, cui_dir dir, cui_size w, cui_size h, float gap);
void ui_box_pad(cui_ctx *ui, cui_dir dir, cui_size w, cui_size h, float gap, float px, float py, cui_align al, cui_justify ju);
#define ui_box_s(ui, dir, w, h, gap) CUI__SCOPE(ui_box_begin((ui), (dir), (w), (h), (gap)), cui_box_end(ui))
#define ui_box_p(ui, dir, w, h, gap, px, py, al, ju) CUI__SCOPE(ui_box_pad((ui), (dir), (w), (h), (gap), (px), (py), (al), (ju)), cui_box_end(ui))
void ui_skel(cui_ctx *ui, float w, float h);
void ui_vlist_begin(cui_ctx *ui, const char *id_str, int count, float row_h, int *first, int *last);
void ui_vlist_end(cui_ctx *ui);
void ui_status_pill(void);
void ui_toast_snapshot(FILE *f);         /* test state: "toast_rect" (all toasts together), "pill_rect" and the window size, as JSON members */
const char *ui_pill_text(void);             /* test state: the pill's text of the last frame */

/* ui_sizes.c: folder sizes (engine: foldersize.c) */
bool sizes_preview_folder(const char *path);
void sizes_forget(void);                                      /* the listing was dropped: the next one is asked about again */
void sizes_frame(void);                                      /* once per frame: ask for the shown folders, one re-sort when all are in */
void sizes_fill(void);                                        /* before a size sort: the known folder sizes into the entries */
int sizes_cell(const fs_entry *e, const char *name, char *buf, size_t cap);   /* 0 nothing to show, 1 text in buf, 2 still measuring */
void sizes_selection(uint64_t *bytes, bool *pending);         /* the selected folders' total */
bool sizes_settled(void);
int sizes_open(void);
unsigned sizes_version(void);
void app_resort_keep(void);                                   /* main.c: sort again, keeping the selection and the scroll anchored */

/* ui_tree.c: the disk tree (the open folder as a treemap) */
bool ui_tree_shown(void);                  /* the tree is what the pane shows now: a folder, no search */
bool app_tree_on(void);
void app_set_tree(bool on);
void ui_tree_view(void);
void ui_tree_keys(void);
bool ui_tree_anchor(int vis, cui_rect *r);  /* the rectangle of a list item in the content area, for the rename popover */
void ui_tree_after_frame(void);
void ui_tree_snapshot(FILE *f);

/* ui_grid.c, ui_list.c */
void ui_grid_view(void);
#define UI_NAME_BYTES (FS_NAME_BYTES + 4)   /* room for an ellipsis */
void ui_fit_name(const char *name, float maxw, float size, char out[UI_NAME_BYTES]);   /* a name cut in the middle to one line of maxw points */
int ui_grid_label_lines(int idx, char out[][UI_NAME_BYTES]);   /* the lines of an item's grid label as they are drawn (test probe) */
void ui_column_view(void);
void ui_grid_skeleton(void);               /* loading placeholders in the form of ui_grid_view and ui_column_view */
void ui_columns_skeleton(void);
void ui_grid_keys(void);
void ui_list_view(void);
void ui_list_skeleton(void);               /* Details: the header and rows of placeholder bars */
void ui_handle_open_keys(void);

#endif
