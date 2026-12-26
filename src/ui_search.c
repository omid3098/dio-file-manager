/* Search below the current folder, as in GNOME Files. The results stream in from search.h into a list of
 * their own that replaces the folder's list while the search is open; the folder's list is kept and comes back
 * when the search ends. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "search.h"
#include "keymatch.h"

#define MAX_RESULTS 10000      /* a query such as "a" would otherwise list a whole drive */

static search_job *job;
static search_state st;
static bool running;           /* the worker has not finished */
static fs_list *saved;         /* the folder's list while a search is open */
static bool saved_seen;
static double saved_load_t;
static bool cross = true;      /* also look for the reading on the other keyboard (Match Across Keyboards) */
static bool exact_once;        /* the reading was dismissed for this query */
static int filter_alt;         /* Recent, Starred and Trash: the entries only the other reading found */
#define STRIP_H 40.0f          /* the strip above the results that holds the pill */
static double due;             /* when the typed query starts a search; 0 for none */

static void stop_job(void) {
    if (job) { search_free(job); job = NULL; }
    running = false;
}

bool fsearch_running(void) { return A.searching && running; }

void fsearch_refresh(void) {
    if (!A.searching) return;
    fs_list_release(saved);
    saved = fs_list_start(A.path, A.sort_key, A.sort_desc);
    saved_seen = false;
    saved_load_t = cui_time(A.ui);
    sizes_forget();   /* the folder's listing is made again: its children are measured again when search closes */
    int kept = 0;
    for (int i = 0; i < A.list->count; i++) {
        wchar_t w[FS_WPATH_MAX];
        const char *p = fs_extra(A.list, A.list->items[i].path_off);
        if (fs_u8_to_w_long(p, w, FS_WPATH_MAX) && GetFileAttributesW(w) == INVALID_FILE_ATTRIBUTES) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) continue;
        }
        A.list->items[kept++] = A.list->items[i];
    }
    A.list->count = kept;
    app_rebuild_view();
}

/* Ends the search and puts the folder's list back. The caller rebuilds the view. */
void fsearch_end(void) {
    due = 0;
    stop_job();
    if (!A.searching) return;
    fs_list_release(A.list);
    A.list = saved;
    A.list_seen = saved_seen;
    if (!A.list_seen) {
        A.load_t = saved_load_t;
        A.skel_shown = false;
        A.skel_frames = 0;
    }
    saved = NULL;
    A.searching = false;
    sizes_forget();   /* back in the folder: its children are measured again */
}

static void begin(void) {
    stop_job();
    fs_list *l = calloc(1, sizeof *l);
    if (!l) return;
    l->owner = 1; l->state = FS_DONE; l->mixed = true;
    l->sort_key = A.sort_key; l->sort_desc = A.sort_desc;
    snprintf(l->path, sizeof l->path, "%s", A.path);
    if (A.searching) fs_list_release(A.list);
    else { saved = A.list; saved_seen = A.list_seen; saved_load_t = A.load_t; }
    A.list = l;
    A.list_seen = true;
    A.searching = true;
    A.vis_n = 0;
    if (A.sel && A.vis_cap) memset(A.sel, 0, (size_t)A.vis_cap * sizeof *A.sel);
    A.sel_n = 0; A.sel_bytes = 0; A.cursor = A.anchor = -1;
    A.reveal1 = 0;
    A.reset_scroll = true;
    memset(&st, 0, sizeof st);
    job = search_start_ex(A.path, A.search, A.show_hidden, cross && !exact_once);
    running = job != NULL;
}

/* The query changed (typing, paste, clear). Folders search after a short pause; the other places filter by name. */
void fsearch_changed(void) {
    ui_crash_note(CR_SEARCH, 0, 0);
    cmp_close();
    exact_once = false;
    if (A.loc != LOC_FOLDER) { app_rebuild_view(); return; }
    if (!A.search[0]) { app_clear_search(); return; }
    due = cui_time(A.ui) + 0.25;
}

bool fsearch_cross(void) { return cross; }
bool fsearch_reading_on(void) { return cross && !exact_once; }
void fsearch_filter_alt(int n) { filter_alt = n; }

/* The search starts again now (the other reading was switched off or dismissed). */
static void restart(void) {
    if (A.loc == LOC_FOLDER && A.search[0]) due = cui_time(A.ui) + 0.001;
    else if (A.loc != LOC_FOLDER) app_rebuild_view();
}

void fsearch_set_cross(bool on) {
    if (cross == on) return;
    cross = on;
    exact_once = false;
    restart();
}

/* The pill in a strip above the results, as in the mock: the same letters read on the other keyboard found at least one file
 * (a folder search, or the name filter of Recent, Starred and Trash). The x searches the typed text only. */
static bool chip_shown;
static cui_rect chip_x;   /* the x of the pill, for real-input checks */
bool fsearch_chip_shown(void) { return chip_shown; }
void fsearch_chip_snapshot(FILE *f) {
    fprintf(f, ",\"chip\":%d", chip_shown);
    ui_snap_rect(f, "chip_x", chip_x);
}

static bool chip_wanted(void) {
    if (!cross || exact_once || !A.search[0]) return false;
    return A.loc == LOC_FOLDER ? A.searching && st.alt_hits : filter_alt > 0;
}

/* The height of that strip this frame; 0 when no pill shows. */
float fsearch_strip_h(void) { return chip_wanted() ? STRIP_H : 0.0f; }

void fsearch_chip(void) {
    cui_ctx *ui = A.ui;
    chip_shown = false;
    chip_x = (cui_rect){ 0 };
    if (!chip_wanted()) return;
    wchar_t q[KM_CAP], r[KM_CAP];
    char shown[512];
    if (!fs_u8_to_w(A.search, q, KM_CAP) || !km_reading(q, r, KM_CAP)) return;
    if (!WideCharToMultiByte(CP_UTF8, 0, r, -1, shown, (int)sizeof shown, NULL, NULL)) return;
    chip_shown = true;
    ui_box_p(ui, CUI_ROW, CUI_FILL, CUI_PX(STRIP_H), 0, 16, 0, CUI_ALIGN_CENTER, 0) {
        cui_row(ui, .bg = CUI_COLOR_SURFACE_RAISED, .radius = 14, .border = 1, .border_color = CUI_COLOR_BORDER,
                .pad_x = 12, .pad_y = 4, .gap = 8, .align = CUI_ALIGN_CENTER) {
            ui_txt(ui, "Also read as", CUI_FONT_BODY, 0, CUI_COLOR_TEXT_SECONDARY, true);
            ui_txt(ui, shown, CUI_FONT_BODY, 0, (cui_color){0}, true);
            bool dismiss = ui_ibtn(ui, CUI_ICON_X, "Search the typed text only", NULL, false, false, (cui_color){0});
            chip_x = cui_last_rect(ui);
            if (dismiss) { exact_once = true; restart(); }
        }
    }
}

static void add_result(const search_hit *h) {
    const char *leaf = strrchr(h->path, '\\');
    leaf = leaf && leaf[1] ? leaf + 1 : h->path;
    uint32_t flags = 0;
    if (h->attrs & FILE_ATTRIBUTE_DIRECTORY) flags |= FS_DIR;
    if ((h->attrs & FILE_ATTRIBUTE_HIDDEN) || leaf[0] == '.') flags |= FS_HIDDEN;
    if (!fs_list_add(A.list, leaf, flags, (flags & FS_DIR) ? 0 : h->size, h->mtime, h->path, NULL)) return;
    if (A.vis_n >= A.vis_cap) {
        int nc = A.vis_cap * 2 + 256;
        int *nv = realloc(A.vis, (size_t)nc * sizeof *nv);
        if (nv) A.vis = nv;
        bool *ns = realloc(A.sel, (size_t)nc * sizeof *ns);
        if (ns) { memset(ns + A.vis_cap, 0, (size_t)(nc - A.vis_cap) * sizeof *ns); A.sel = ns; }
        if (!nv || !ns) { A.list->count--; return; }
        A.vis_cap = nc;
    }
    A.vis[A.vis_n] = A.list->count - 1;
    A.sel[A.vis_n] = false;
    A.vis_n++;
}

/* Every frame: start a search whose pause is over, and turn what the worker found into entries. */
void fsearch_frame(void) {
    cui_ctx *ui = A.ui;
    if (due) {
        if (cui_time(ui) >= due) { due = 0; if (A.search[0] && A.loc == LOC_FOLDER && A.list) begin(); }
        else cui_request_wakeup(ui, 0.05f);
    }
    if (!A.searching) return;
    size_t n = 0;
    if (job) {
        search_hit *got = search_drain(job, &n, &st);
        for (size_t i = 0; i < n; i++) {
            if (A.list->count < MAX_RESULTS) add_result(&got[i]);
            free(got[i].path);
        }
        free(got);
        if (st.finished || A.list->count >= MAX_RESULTS) stop_job();
    }
    if (running) cui_request_wakeup(ui, n >= SEARCH_QUEUE_CAP / 2 ? 0.0f : 0.03f);
}

/* The empty view of a search: a spinner while it runs, "No Results Found" when it has ended. */
void fsearch_empty_view(void) {
    cui_ctx *ui = A.ui;
    if (fsearch_running()) {
        ui_box_p(ui, CUI_COLUMN, CUI_FILL, CUI_FILL, 14, 0, 0, CUI_ALIGN_CENTER, CUI_JUSTIFY_CENTER) {
            ui_radar_spinner(ui, 32);
            ui_txt_fill(ui, "Searching\xE2\x80\xA6", CUI_FONT_BODY, 0, CUI_COLOR_TEXT_SECONDARY, CUI_TEXT_CENTER, false);
        }
        return;
    }
    ui_state_view(CUI_ICON_SEARCH, "No Results Found", "Try a different search.", NULL);
}

/* The Location column of the results, as in GNOME Files: the folder of the result below the searched folder
 * ("sub\deeper"), or the searched folder's own name when the result sits directly in it. */
void search_location_text(int vis, char *out, size_t cap) {
    char p[FS_PATH_MAX], d[FS_PATH_MAX];
    app_path_of(vis, p, sizeof p);
    if (!fs_parent(p, d, sizeof d)) { snprintf(out, cap, "%s", p); return; }
    size_t rl = strlen(A.path);
    while (rl > 0 && A.path[rl - 1] == '\\') rl--;
    if (rl && _strnicmp(d, A.path, rl) == 0 && d[rl] == '\\') snprintf(out, cap, "%s", d + rl + 1);
    else if (rl && _strnicmp(d, A.path, rl) == 0 && d[rl] == 0) {
        const char *leaf = strrchr(A.path, '\\');
        snprintf(out, cap, "%s", leaf && leaf[1] ? leaf + 1 : A.path);
    } else snprintf(out, cap, "%s", d);
}
