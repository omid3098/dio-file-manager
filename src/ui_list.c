/* The list view: virtualized Halo Details grid. Columns depend on the place: folders show Name, Size, Modified, Type;
 * Recent and Starred add Location; Trash shows Name, Original Location, Date Deleted, Size. The last column
 * of folders, Recent and Starred is the star toggle. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "dfm_cui_internal.h"

enum { C_NAME, C_LOC, C_SIZE, C_TIME, C_TYPE, C_STAR };
enum { DETAILS_ROW_H = 36 };

typedef struct colset { cui_grid_column cols[6]; int kind[6]; int n; } colset;

static int sort_key_of(int kind) {
    return kind == C_NAME ? FS_SORT_NAME : kind == C_SIZE ? FS_SORT_SIZE : kind == C_TIME ? FS_SORT_MODIFIED : kind == C_TYPE ? FS_SORT_TYPE : -1;
}

static DFM_NOINLINE void add_col(colset *s, int kind, const char *title, float w, cui_text_align al, int prio) {
    s->cols[s->n] = (cui_grid_column){ title, w, al, sort_key_of(kind) >= 0, kind == C_STAR, prio };
    s->kind[s->n++] = kind;
}

static void columns_for(colset *s) {
    memset(s, 0, sizeof *s);
    if (A.loc == LOC_TRASH) {
        add_col(s, C_NAME, "Name", 300, CUI_TEXT_LEFT, 0);
        add_col(s, C_LOC, "Original Location", 260, CUI_TEXT_LEFT, 1);
        add_col(s, C_TIME, "Date Deleted", 160, CUI_TEXT_LEFT, 0);
        add_col(s, C_SIZE, "Size", 100, CUI_TEXT_RIGHT, 2);
    } else if (A.loc == LOC_FRESH) {
        enum { FILES = 64, SIZE = 88, STARTED = 96 };
        float width = A.content_w - 4;
        float folder = fminf(200, fmaxf(96, floorf(width * 0.24f)));
        float spare = width - folder - 248;
        float stats = spare >= FILES + SIZE + STARTED ? FILES + SIZE + STARTED :
                      spare >= FILES + STARTED ? FILES + STARTED : spare >= STARTED ? STARTED : 0;
        add_col(s, C_NAME, "Folder", folder, CUI_TEXT_LEFT, 0);
        add_col(s, C_LOC, "Location", width - folder - stats, CUI_TEXT_LEFT, 0);
        add_col(s, C_TYPE, "Files", FILES, CUI_TEXT_RIGHT, 2);
        add_col(s, C_SIZE, "Size", SIZE, CUI_TEXT_RIGHT, 3);
        add_col(s, C_TIME, "Started", STARTED, CUI_TEXT_LEFT, 1);
    } else if (A.loc == LOC_FOLDER && !A.searching) {
        add_col(s, C_NAME, "Name", 380, CUI_TEXT_LEFT, 0);
        add_col(s, C_SIZE, "Size", 100, CUI_TEXT_RIGHT, 1);
        add_col(s, C_TIME, "Modified", 140, CUI_TEXT_LEFT, 2);
        add_col(s, C_TYPE, "Type", 120, CUI_TEXT_LEFT, 3);
        add_col(s, C_STAR, "", 44, CUI_TEXT_CENTER, 0);
    } else {
        add_col(s, C_NAME, "Name", 300, CUI_TEXT_LEFT, 0);
        add_col(s, C_LOC, "Location", A.searching ? 200.0f : 230.0f, CUI_TEXT_LEFT, 2);
        add_col(s, C_SIZE, "Size", 100, CUI_TEXT_RIGHT, 1);
        add_col(s, C_TIME, A.loc == LOC_RECENT ? "Opened" : "Modified", 140, CUI_TEXT_LEFT, 0);
        add_col(s, C_TYPE, "Type", 110, CUI_TEXT_LEFT, 3);
        add_col(s, C_STAR, "", 44, CUI_TEXT_CENTER, 0);
    }
}

typedef struct star_paint { bool starred, show, hot; } star_paint;

static void paint_star(cui_ctx *ui, cui_rect r, void *user) {
    const star_paint *p = user;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    if (p->starred) ui_draw_star(ui, cx, cy, 8.5f, CUI_COLOR_WARNING);
    else if (p->show) cui_draw_icon(ui, CUI_ICON_STAR, (cui_rect){ cx - 8, cy - 8, 16, 16 }, 16, p->hot ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED);
}

static bool star_hot_now, star_hot_prev;   /* the pointer was over a star button: a click there is not a double click */

/* Where each row's icon and name text sit (window px), as laid out last frame: a press there is an item press,
 * a press elsewhere on the row starts the selection box (ui_band_begin). */
enum { SPAN_N = 128 };
static struct { int row; float x0, x1; } name_span[SPAN_N];

bool ui_list_content_at(int row, float x) {   /* x: window px */
    if (star_hot_prev) return true;
    if (row < 0) return false;
    int s = row % SPAN_N;
    return name_span[s].row == row + 1 && x >= name_span[s].x0 && x < name_span[s].x1;
}

static void fit_location(const char *path, float width, float size, char *fit, size_t cap) {
    const char *leaf = strrchr(path, '\\');
    if (!leaf) { ui_fit_name(path, width, size, fit); return; }
    const char *head = strchr(path, '\\');
    for (int i = 0; i < 2 && head < leaf; i++) head = strchr(head + 1, '\\');
    const char *gap = head == leaf ? "\\" : "\\\xE2\x80\xA6\\";
    snprintf(fit, cap, "%.*s%s%s", (int)(head - path), path, gap, leaf + 1);
    if (ui_body_text_w(fit) <= width) return;

    gap = "\\\xE2\x80\xA6\\";
    char start[FS_PATH_MAX], end[FS_PATH_MAX + 3];
    float room = width - ui_body_text_w(gap);
    float leaf_w = ui_body_text_w(leaf + 1);
    float start_min = fminf(80, room * .5f);
    float start_room = room - fminf(leaf_w, room - start_min);
    int kept = 0;
    while (path + kept < head) {
        int next = kept + 1;
        while (((unsigned char)path[next] & 0xC0) == 0x80) next++;
        memcpy(start + kept, path + kept, (size_t)(next - kept));
        start[next] = 0;
        if (ui_body_text_w(start) > start_room) break;
        kept = next;
    }
    start[kept] = 0;
    float leaf_room = room - ui_body_text_w(start);
    const char *last = leaf + 1;
    if (leaf_w > leaf_room) { ui_fit_name(last, leaf_room, size, end); last = end; }
    snprintf(fit, cap, "%s%s%s", start, gap, last);
}

typedef struct {
    float widths[32];   /* first member: matches ui_list_column_width() and LOC_FRESH reset */
    bool init;
    int resizing;
    float press_x, start_w;
    int cursor, anchor;
} dfm_grid_state;

float ui_list_column_width(int column) {
    dfm_grid_state *st = cui_state(A.ui, cui_make_id(A.ui, ui_list_id()), sizeof *st);
    return st->widths[column];
}

typedef struct {
    cui_id id, sid;
    const colset *cs;
    dfm_grid_state *st;
    int nrows, first, last, last_col, col;
    float total_w, extra;
    bool hidden[6], in_row, focused;
} dfm_grid;

enum { DFM_GRID_HEAD = 40 };

static void paint_grid_line(cui_ctx *ui, cui_node *n, void *data) {
    cui_draw_rect(ui, (cui_rect){ n->rect.x, n->rect.y + n->rect.h - 1, n->rect.w, 1 }, CUI_CORNERS(0),
                  data ? CUI_C(ui, BORDER) : CUI_C(ui, BORDER_SUBTLE));
}

static void dfm_grid_close_row(cui_ctx *ui, dfm_grid *g) {
    if (!g->in_row) return;
    if (g->col > 0) cui__close(ui);
    for (; g->col < g->cs->n; g->col++)
        if (!g->hidden[g->col]) cui__leaf(ui, 0, CUI_PX(g->st->widths[g->col] + (g->col == g->last_col ? g->extra : 0)), CUI_FILL);
    cui_pop_id(ui);
    cui__close(ui);
    g->in_row = false;
}

static DFM_NOINLINE void dfm_grid_cell(cui_ctx *ui, dfm_grid *g) {
    if (!g->in_row) return;
    if (g->col > 0) cui__close(ui);
    int c = g->col++;
    int cell = cui__node_new(ui, 0);
    cui_node *cn = &ui->nodes[cell];
    cn->flags |= CUI_NF_CLIP;
    if (c >= g->cs->n || g->hidden[c]) {
        cn->w = cn->h = CUI_PX(0);
    } else {
        cn->dir = CUI_ROW; cn->align = CUI_ALIGN_CENTER; cn->gap = 8;
        cn->w = CUI_PX(g->st->widths[c] + (c == g->last_col ? g->extra : 0)); cn->h = CUI_FILL;
        cn->pad[1] = cn->pad[3] = 12;
        cn->text_align = (uint8_t)g->cs->cols[c].align;
    }
    cui__open(ui, cell);
}

static DFM_NOINLINE void grid_text(cui_ctx *ui, const char *text, cui_color col, bool right, bool fill, cui_direction dir) {
    cui_text_opts o = { .nowrap = true, .tabular = right, .line_height = 1.3f,
                        .align = right ? CUI_TEXT_RIGHT : CUI_TEXT_LEFT,
                        .width = (right || fill) ? CUI_FILL : CUI_FIT, .color = col, .direction = dir };
    cui_text_ex(ui, text ? text : "", &o);
}

static DFM_NOINLINE void dfm_grid_cell_text(cui_ctx *ui, dfm_grid *g, const char *text) {
    dfm_grid_cell(ui, g);
    bool right = g->col >= 1 && g->col - 1 < g->cs->n && g->cs->cols[g->col - 1].align == CUI_TEXT_RIGHT;
    grid_text(ui, text, (cui_color){0}, right, false, CUI_DIRECTION_AUTO);
}

static DFM_NOINLINE float hide_cols(const colset *cs, const float *widths, float avail, bool hide[6]) {
    float total = 0;
    for (int k = 0; k < cs->n; k++) { hide[k] = false; total += widths[k]; }
    for (int shown = cs->n; avail > 0 && total > avail && shown > 1; shown--) {
        int h = -1;
        for (int k = 0; k < cs->n; k++)
            if (!hide[k] && cs->cols[k].priority > 0 && (h < 0 || cs->cols[k].priority >= cs->cols[h].priority)) h = k;
        if (h < 0) break;
        hide[h] = true;
        total -= widths[h];
    }
    return total;
}

static DFM_NOINLINE int grid_open_frame(cui_ctx *ui, cui_id id, float min_h) {
    int outer = cui__node_new(ui, id);
    cui_node *on = &ui->nodes[outer];
    on->w = CUI_FILL; on->h = CUI_FILL; on->min_h = min_h;
    on->radius = CUI_CORNERS(ui->theme.radius_control);
    on->border = 1; on->border_color = CUI_C(ui, BORDER); on->bg = CUI_C(ui, SURFACE);
    on->flags |= CUI_NF_CLIP;
    if (id) cui__mark_interactive(ui, outer, CUI_IF_FOCUSABLE);
    cui__open(ui, outer);
    return outer;
}

static DFM_NOINLINE cui_node *grid_open_head(cui_ctx *ui, cui_id id, cui_size w) {
    int head = cui__node_new(ui, id);
    cui_node *hn = &ui->nodes[head];
    hn->dir = CUI_ROW; hn->align = CUI_ALIGN_CENTER;
    hn->h = CUI_PX(DFM_GRID_HEAD); hn->w = w;
    hn->bg = CUI_C(ui, SURFACE_MUTED);
    hn->paint = paint_grid_line; hn->paint_data = (void *)1; hn->flags |= CUI_NF_PAINT_AFTER;
    cui__open(ui, head);
    return hn;
}

static void dfm_grid_begin(cui_ctx *ui, dfm_grid *g, const char *id_str, const colset *cs, int nrows, cui_table_sort *sort) {
    memset(g, 0, sizeof *g);
    g->id = cui_make_id(ui, id_str);
    g->sid = g->id ^ 0x5C011u;
    g->cs = cs; g->nrows = nrows;
    dfm_grid_state *st = cui_state(ui, g->id, sizeof *st);
    g->st = st;
    if (!st->init) {
        for (int k = 0; k < cs->n; k++) st->widths[k] = cs->cols[k].width > 0 ? cs->cols[k].width : 150;
        st->resizing = st->cursor = st->anchor = -1;
        st->init = true;
    }
    bool cursor_set = A.cursor >= 0 && A.cursor < nrows && st->cursor >= 0 && A.cursor != st->cursor;
    st->cursor = A.cursor;
    st->anchor = A.anchor;
    cui_scroll_state *ss = cui_state(ui, g->sid, sizeof *ss);
    float total = hide_cols(cs, st->widths, ss->view_w > 0 ? ss->view_w + 0.5f : 0, g->hidden);
    g->last_col = -1;
    for (int k = 0; k < cs->n; k++) if (!g->hidden[k]) g->last_col = k;
    g->extra = ss->view_w > total ? ss->view_w - total : 0;
    total += g->extra;
    g->total_w = total;
    float view_h = ss->view_h > 0 ? ss->view_h : 400;
    ss->content_h = DFM_GRID_HEAD + nrows * DETAILS_ROW_H;
    float max_y = CUI_MAX(0, ss->content_h - ss->view_h);
    if (ss->y > max_y) ss->y = max_y;
    if (ss->ty > max_y) ss->ty = max_y;
    bool reveal = cursor_set;
    (void)cui__interact(ui, g->id, CUI_IF_FOCUSABLE);
    if (A.focus_list) { ui->focus = g->id; A.focus_list = false; }
    g->focused = ui->focus == g->id;
    if (g->focused && A.list_keys && !ui_popup_open_any(ui) && !(ui->mods & CUI_MOD_ALT) && nrows > 0) {
        int c = st->cursor;
        int page = CUI_MAX(1, (int)(view_h / DETAILS_ROW_H) - 1);
        bool nav = false;
        if (cui_key_pressed(ui, CUI_KEY_DOWN) || (c < 0 && cui_key_pressed(ui, CUI_KEY_RIGHT))) { c = c < 0 ? 0 : c + 1; nav = true; }
        else if (cui_key_pressed(ui, CUI_KEY_UP)) { c = c < 0 ? 0 : c - 1; nav = true; }
        else if (cui_key_pressed(ui, CUI_KEY_PAGE_DOWN)) { c = c < 0 ? 0 : c + page; nav = true; }
        else if (cui_key_pressed(ui, CUI_KEY_PAGE_UP)) { c = c < 0 ? 0 : c - page; nav = true; }
        else if (cui_key_pressed(ui, CUI_KEY_HOME)) { c = 0; nav = true; }
        else if (cui_key_pressed(ui, CUI_KEY_END)) { c = nrows - 1; nav = true; }
        if (nav) {
            c = CUI_CLAMP(c, 0, nrows - 1);
            if (ui->mods & CUI_MOD_SHIFT) {
                if (st->anchor < 0) st->anchor = st->cursor < 0 ? c : st->cursor;
                app_select_range(st->anchor, c);
            } else if (!(ui->mods & CUI_MOD_PRIMARY)) {
                app_select_only(c);
                st->anchor = c;
            }
            st->cursor = c;
            reveal = true;
        }
        if (cui_shortcut(ui, CUI_MOD_CTRL, CUI_KEY_SPACE) && st->cursor >= 0) {
            A.sel[st->cursor] = !A.sel[st->cursor];
            st->anchor = st->cursor;
            app_count_selection();
        }
    }
    if (reveal && st->cursor >= 0) {
        float top = st->cursor * DETAILS_ROW_H, bottom = top + DFM_GRID_HEAD + DETAILS_ROW_H;
        if (top < ss->ty) ss->ty = top;
        if (bottom > ss->ty + view_h) ss->ty = bottom - view_h;
        ui->animating = true;
    }
    A.cursor = st->cursor;
    A.anchor = st->anchor;

    int outer = grid_open_frame(ui, g->id, 120);
    cui_box sb = { .width = CUI_FILL, .height = CUI_FILL };
    cui__scroll_begin_ex(ui, g->sid, &sb, true);

    int f = (int)floorf((ss->y - DFM_GRID_HEAD) / DETAILS_ROW_H) - 2;
    if (f < 0) f = 0;
    int l = f + (int)ceilf(view_h / DETAILS_ROW_H) + 5;
    if (l > nrows) l = nrows;
    if (f > l) f = l;
    g->first = f; g->last = l;

    int content = cui__node_new(ui, 0);
    ui->nodes[content].w = CUI_PX(total);
    cui__open(ui, content);

    int hold = cui__node_new(ui, 0);
    ui->nodes[hold].w = CUI_PX(total); ui->nodes[hold].h = CUI_PX(0);
    ui->nodes[hold].ty = ss->y; ui->nodes[hold].flags |= CUI_NF_ON_TOP;
    cui__open(ui, hold);
    cui_node *hn = grid_open_head(ui, g->id ^ 0x4EADu, CUI_PX(total));
    { float ir = CUI_MAX(0.0f, ui->theme.radius_control - 1); hn->radius = (cui_corners){ ss->x > 0.5f ? 0 : ir, ir, 0, 0 }; }
    cui_push_id(ui, id_str);
    for (int k = 0; k < cs->n; k++) {
        if (g->hidden[k]) continue;
        const cui_grid_column *c = &cs->cols[k];
        cui_id hid = cui__hash(&k, sizeof k, g->id ^ 0x4E1u);
        cui_interact hr = cui__interact(ui, hid, c->sortable ? CUI_IF_FOCUSABLE : 0);
        float hv = cui__hover_fade(ui, hid, (hr.hovered && c->sortable), CUI__T_HOVER);
        if (hr.clicked && c->sortable) {
            if (sort->column == k) sort->descending = !sort->descending;
            else { sort->column = k; sort->descending = c->descending_first; }
        }
        int cell = cui__node_new(ui, hid);
        cui_node *cn = &ui->nodes[cell];
        cn->dir = CUI_ROW; cn->align = CUI_ALIGN_CENTER; cn->gap = 4;
        cn->w = CUI_PX(st->widths[k] + (k == g->last_col ? g->extra : 0)); cn->h = CUI_FILL;
        cn->pad[1] = cn->pad[3] = 12; cn->text_align = (uint8_t)c->align;
        cn->bg = cui_alpha(CUI_C(ui, HOVER), hv); cn->flags |= CUI_NF_CLIP;
        if (c->sortable) { cui__mark_interactive(ui, cell, CUI_IF_FOCUSABLE); if (hr.hovered) cui__set_cursor(ui, CUI_CURSOR_HAND); }
        cui__open(ui, cell);
        bool sorted = sort->column == k;
        int t = cui__text_node(ui, c->title ? c->title : "", -1, CUI_FONT_MEDIUM, cui__fs(ui, ui->theme.text_sm),
                               sorted ? CUI_C(ui, FOREGROUND) : CUI_C(ui, TEXT_SECONDARY), false);
        ui->nodes[t].line_height = 1.3f;
        if (c->sortable) {
            const char *icon = sorted ? (sort->descending ? CUI_ICON_ARROW_DOWN : CUI_ICON_ARROW_UP) : CUI_ICON_CHEVRONS_UP_DOWN;
            cui__icon_node(ui, icon, 12, sorted ? CUI_C(ui, FOREGROUND) : cui_alpha(CUI_C(ui, TEXT_MUTED), 0.4f + 0.6f * hv));
        }
        if (!c->fixed) {
            cui_id rid = cui__hash(&k, sizeof k, g->id ^ 0x7E5u);
            cui_interact rr = cui__interact(ui, rid, CUI_IF_DRAG);
            if (rr.hovered && ui->mpressed[0]) { st->resizing = k; st->press_x = ui->mx; st->start_w = st->widths[k]; }
            bool active = st->resizing == k;
            if (active) {
                if (ui->mdown[0]) { st->widths[k] = cui__clampf(st->start_w + ui->mx - st->press_x, 60, 900); ui->active = rid; }
                else st->resizing = -1;
            }
            int h = cui__absolute(ui, rid, st->widths[k] - 6, 0, 12, DFM_GRID_HEAD);
            cui__mark_interactive(ui, h, CUI_IF_DRAG);
            if (rr.hovered || active) {
                cui__set_cursor(ui, CUI_CURSOR_RESIZE_EW);
                int bar = cui__absolute(ui, 0, 5, 9, 2, DFM_GRID_HEAD - 18);
                ui->nodes[bar].bg = active ? cui__emphasis(ui) : CUI_C(ui, BORDER_STRONG);
                ui->nodes[bar].radius = CUI_CORNERS(1);
            }
        }
        cui__close(ui);
        cui__focus_ring(ui, cell, hr.focus_visible ? 1.0f : 0.0f);
    }
    cui_pop_id(ui);
    cui__close(ui);
    cui__close(ui);
    cui__leaf(ui, 0, CUI_PX(total), CUI_PX(DFM_GRID_HEAD));
    if (f > 0) cui__leaf(ui, 0, CUI_PX(total), CUI_PX(f * DETAILS_ROW_H));
    if (g->focused) cui__focus_ring(ui, outer, ui->focus_visible ? 1.0f : 0.0f);
}

static bool dfm_grid_row(cui_ctx *ui, dfm_grid *g, int row) {
    dfm_grid_close_row(ui, g);
    dfm_grid_state *st = g->st;
    cui_id rid = cui__hash(&row, sizeof row, g->id ^ 0x20Bu);
    cui_interact r = cui__interact(ui, rid, 0);
    bool sel = A.sel[row];
    if (r.clicked) {
        ui->focus = g->id;
        if (ui->mods & CUI_MOD_SHIFT) {
            if (st->anchor < 0) st->anchor = row;
            app_select_range(st->anchor, row);
        } else if (ui->mods & CUI_MOD_PRIMARY) {
            A.sel[row] = !A.sel[row];
            st->anchor = row;
            app_count_selection();
        } else {
            app_select_only(row);
            st->anchor = row;
        }
        sel = A.sel[row];
        st->cursor = A.cursor = row;
        A.anchor = st->anchor;
    }
    float hv = cui__hover_fade(ui, rid, r.hovered, CUI__T_HIGHLIGHT);
    int n = cui__node_new(ui, rid);
    cui_node *rn = &ui->nodes[n];
    rn->dir = CUI_ROW; rn->align = CUI_ALIGN_CENTER;
    rn->h = CUI_PX(DETAILS_ROW_H); rn->w = CUI_PX(g->total_w);
    cui_color bg = cui_mix(cui__rgba(0, 0, 0, 0), CUI_C(ui, HOVER), hv);
    if (sel) bg = ui->accent == CUI_ACCENT_NEUTRAL ? CUI_C(ui, ACTIVE) : cui_mix(CUI_C(ui, SURFACE), CUI_C(ui, ACCENT), ui->mode == CUI_THEME_DARK ? 0.16f : 0.09f);
    rn->bg = bg;
    if (row < g->nrows - 1) { rn->paint = paint_grid_line; rn->flags |= CUI_NF_PAINT_AFTER; }
    cui__mark_interactive(ui, n, 0);
    cui__open(ui, n);
    if (g->focused && st->cursor == row && ui->focus_visible) {
        int bar = cui__absolute(ui, 0, 0, 0, 2, DETAILS_ROW_H);
        ui->nodes[bar].bg = cui__emphasis(ui);
    }
    cui_push_id_int(ui, row);
    g->col = 0; g->in_row = true;
    return r.clicked;
}

static void dfm_grid_end(cui_ctx *ui, dfm_grid *g) {
    dfm_grid_close_row(ui, g);
    if (g->last < g->nrows) cui__leaf(ui, 0, CUI_PX(g->total_w), CUI_PX((g->nrows - g->last) * DETAILS_ROW_H));
    cui__close(ui);
    cui__scroll_end_ex(ui);
    cui__close(ui);
    ui->last_id = g->id;
}

static void fresh_location(cui_ctx *ui, dfm_grid *g, int row, bool hovered, const char *path) {
    dfm_grid_cell(ui, g);
    cui_id id = cui_box_begin(ui, &(cui_box){ .id = "location", .dir = CUI_ROW, .align = CUI_ALIGN_CENTER,
                                            .width = CUI_FILL, .height = CUI_FILL });
    cui_rect cell = cui_get_rect(ui, id);
    char fit[FS_PATH_MAX + 9];
    if (cell.w <= 0) cui_request_redraw(ui);   /* the first layout gives this row its text width */
    bool cut = cell.w > 0 && ui_body_text_w(path) > cell.w;
    if (cut) fit_location(path, cell.w, cui_theme_get(ui)->text_body, fit, sizeof fit);
    grid_text(ui, cut ? fit : path, (cui_color){0}, false, false, CUI_DIRECTION_LTR);
    cui_box_end(ui);
    cui_vec2 m = cui_mouse_pos(ui);
    bool hot = hovered && m.x >= cell.x && m.x < cell.x + cell.w && !cui_mouse_down(ui, CUI_MOUSE_LEFT);
    ui_location_tooltip(ui, 0x7C300000u + (cui_id)row, cut && hot ? path : NULL, cell);
}

static void list_cell_text(cui_ctx *ui, dfm_grid *g, const char *text, bool right, float alpha) {
    if (alpha >= 0.999f) { dfm_grid_cell_text(ui, g, text); return; }
    dfm_grid_cell(ui, g);
    grid_text(ui, text, cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), alpha), right, false, CUI_DIRECTION_AUTO);
}

float ui_list_row_y(int row) { return DETAILS_ROW_H * (float)row; }

typedef struct { ui_art art; float alpha; } list_icon_paint;
static void paint_list_icon(cui_ctx *ui, cui_node *n, void *data) {
    const list_icon_paint *p = data;
    ui_draw_art_fit(ui, &p->art, n->rect.x + n->rect.w * 0.5f, n->rect.y + n->rect.h * 0.5f, 16.0f, 0, p->alpha, false);
}
/* Non-interactive 16x16 leaf matching cui_icon layout so it never steals hover, clicks or drag from the row. */
static void draw_list_icon(cui_ctx *ui, const ui_art *art, float alpha) {
    int i = cui__leaf(ui, 0, CUI_PX(16), CUI_PX(16));
    cui_node *n = &ui->nodes[i];
    n->self_align = CUI_ALIGN_CENTER;
    list_icon_paint *p = cui__frame_alloc(ui, sizeof *p);
    if (!p) return;
    *p = (list_icon_paint){ *art, alpha };
    n->paint = paint_list_icon;
    n->paint_data = p;
}

void ui_list_view(void) {
    cui_ctx *ui = A.ui;
    unsigned nav = A.nav_gen;
    A.cols = 1; A.cell_h = DETAILS_ROW_H;
    colset cs;
    columns_for(&cs);
    const char *id = ui_list_id();
    static float fresh_width;
    if (A.loc == LOC_FRESH && fresh_width != A.content_w) {
        /* Keep manual divider changes until the pane itself changes size. */
        fresh_width = A.content_w;
        dfm_grid_state *state = cui_state(ui, cui_make_id(ui, id), sizeof *state);
        float *widths = state->widths;
        for (int c = 0; c < cs.n; c++) widths[c] = cs.cols[c].width;
    }
    int cur = 0;
    for (int i = 0; i < cs.n; i++) if (sort_key_of(cs.kind[i]) == A.sort_key) cur = i;
    cui_table_sort sort = { cur, A.sort_desc };
    int star_click = -1;
    star_hot_prev = star_hot_now; star_hot_now = false;
    if (A.reveal1) {
        int idx = A.reveal1 - 1;
        ui_reveal_row("list", ui_list_row_y(idx), ui_list_row_y(idx + 1), ui_list_row_y(A.vis_n), DFM_GRID_HEAD);
    } else if (A.reset_scroll) ui_list_scroll_to("list", 0);
    A.reset_scroll = false;
    dfm_grid g;
    dfm_grid_begin(ui, &g, id, &cs, A.vis_n, &sort);
    {
        int first = g.first, last = g.last;
        A.first_row = first; A.last_row = last;
        A.hover = -1;   /* this frame's rows set it; a hover left from an earlier frame would send a background drop into that folder */
        ui_band_begin();
        ui_thumb_begin();
        for (int r = first; r < last; r++) {
            const fs_entry *e = app_item(r);
            if (dfm_grid_row(ui, &g, r)) {
                double now = cui_time(ui);
                if (r == A.last_click_idx && now - A.last_click_t < 0.45 && !star_hot_prev && !(cui_key_mods(ui) & (CUI_MOD_SHIFT | CUI_MOD_CTRL))) {
                    A.last_click_idx = -1;
                    app_open_vis(r);
                    break;
                }
                A.last_click_idx = r;
                A.last_click_t = now;
            }
            bool row_hot = ctxmenu_row_hovered(ui);
            if (row_hot) A.hover = r;
            cui_rect row_r = ctxmenu_row_rect(ui);
            if (r == first) A.first_rect = row_r;
            if (row_hot && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) { if (!A.sel[r]) app_select_only(r); A.cursor = r; A.ctx_item = true; }
            const char *name = app_item_name(r);
            float ia = ui_icon_alpha(e->flags), ta = ui_text_alpha(e->flags, A.sel[r]);
            cui_color name_c = cui_color_of(ui, CUI_COLOR_FOREGROUND);
            if (ta < 0.999f) name_c = cui_alpha(name_c, ta);
            fs_visual vis = fs_visual_class(e->flags);
            bool system = vis >= VIS_SYSTEM_HIDDEN;
            for (int c = 0; c < cs.n; c++) {
                char buf[FS_PATH_MAX];
                switch (cs.kind[c]) {
                case C_NAME: {
                    dfm_grid_cell(ui, &g);
                    /* The scrollable Name column can be wider than a narrow window. Keep
                       the trailing shield inside the visible width, including cell padding. */
                    cui_id name_id = cui_box_begin(ui, &(cui_box){ .id = "name", .dir = CUI_ROW, .width = CUI_FILL,
                        .max_width = system ? A.content_w - 24 : 0, .height = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER });
                    ui_art art;
                    if (!(e->flags & FS_DIR) && ui_file_art_lookup(r, 16.0f, false, &art) == UI_ART_ICON && art.tex)
                        draw_list_icon(ui, &art, ia);
                    else
                        cui_icon(ui, ui_kind_icon(e->kind), 16, ui_small_ink(ui, e));
                    grid_text(ui, name, name_c, false, true, CUI_DIRECTION_LTR);
                    if (system) cui_icon(ui, CUI_ICON_SHIELD, 12, ui_shield_ink(ui, vis, A.sel[r]));
                    cui_box_end(ui);
                    {   /* last frame's layout: the icon and the name text are the part of the row that is not blank */
                        cui_rect nr = cui_get_rect(ui, name_id);
                        float full = 16 + 8 + ui_body_text_w(name);
                        if (system) nr.w -= 20;
                        if (nr.w > 0) {
                            int s = r % SPAN_N;
                            name_span[s].row = r + 1; name_span[s].x0 = nr.x; name_span[s].x1 = nr.x + (full < nr.w ? full : nr.w);
                        }
                        /* a press on the icon or the name drags the selection; the rest of the row is the selection box */
                        if (row_hot && cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && !star_hot_prev && ui_list_content_at(r, cui_mouse_pos(ui).x)) dnd_press(r);
                    }
                    break;
                }
                case C_LOC:
                    if (A.searching) search_location_text(r, buf, sizeof buf); else view_location_text(r, buf, sizeof buf);
                    if (A.loc == LOC_FRESH) fresh_location(ui, &g, r, row_hot, buf);
                    else list_cell_text(ui, &g, buf, false, ta);
                    break;
                case C_SIZE:
                    if (A.loc == LOC_FRESH) { fs_format_size(buf, sizeof buf, e->size); dfm_grid_cell_text(ui, &g, buf); }   /* the group's own new bytes, not the folder's size */
                    else if (e->flags & FS_DIR) {
                        int sk = sizes_cell(e, app_item_name(r), buf, sizeof buf);
                        if (sk == 1) list_cell_text(ui, &g, buf, true, ta);
                        else if (sk == 2) { dfm_grid_cell(ui, &g); grid_text(ui, "\xE2\x80\xA6", CUI_COLOR_TEXT_MUTED, true, true, CUI_DIRECTION_AUTO); }
                        else dfm_grid_cell_text(ui, &g, "");
                    } else if (e->flags & FS_INCOMING) list_cell_text(ui, &g, "Copying...", true, ta);
                    else { fs_format_size(buf, sizeof buf, e->size); list_cell_text(ui, &g, buf, true, ta); }
                    break;
                case C_TIME:
                    fs_format_time(buf, sizeof buf, e->mtime);
                    list_cell_text(ui, &g, buf, false, ta);
                    break;
                case C_TYPE:
                    if (A.loc == LOC_FRESH) { snprintf(buf, sizeof buf, "%s", fs_extra(A.list, e->id_off)); dfm_grid_cell_text(ui, &g, buf); }
                    else list_cell_text(ui, &g, fs_kind_name(e->kind), false, ta);
                    break;
                case C_STAR: {
                    dfm_grid_cell(ui, &g);
                    cui_push_id_int(ui, r);
                    star_paint sp = { app_is_starred(r), row_hot || A.sel[r], false };
                    cui_canvas_result sc = cui_canvas(ui, "star", CUI_PX(30), CUI_PX(30), paint_star, &sp, sizeof sp);
                    if (sc.hovered) star_hot_now = true;
                    if (sc.clicked) star_click = r;
                    cui_pop_id(ui);
                    break;
                }
                }
            }
        }
        ui_thumb_end();
        dfm_grid_end(ui, &g);
    }
    if (star_click >= 0) app_star_toggle_row(star_click);
    int nk = sort_key_of(cs.kind[sort.column < cs.n ? sort.column : 0]);
    if (A.nav_gen == nav && nk >= 0 && (nk != A.sort_key || sort.descending != A.sort_desc)) app_set_sort(nk, sort.descending);
}

/* Loading placeholders for Details: the frame and header of the real grid, then rows of 36 px with a square and a bar in the
 * Name column and a bar in each other column. The columns are those of ui_list_view, and drop by priority as its grid does. */
void ui_list_skeleton(void) {
    cui_ctx *ui = A.ui;
    colset cs;
    columns_for(&cs);
    bool hide[6];
    float ws[6];
    for (int i = 0; i < cs.n; i++) ws[i] = cs.cols[i].width;
    hide_cols(&cs, ws, A.content_w - 2, hide);
    int rows = (int)ceilf((A.content_h - 40) / 36.0f);
    if (rows > 40) rows = 40;
    float sm = cui__fs(ui, ui->theme.text_sm);
    grid_open_frame(ui, 0, 0);
    grid_open_head(ui, 0, CUI_FILL);
    for (int c = 0; c < cs.n; c++) {
        if (hide[c]) continue;
        int cell = cui__node_new(ui, 0);
        cui_node *cn = &ui->nodes[cell];
        cn->dir = CUI_ROW; cn->w = cs.kind[c] == C_STAR ? CUI_FILL : CUI_PX(cs.cols[c].width);
        cn->h = CUI_FILL; cn->align = CUI_ALIGN_CENTER; cn->pad[1] = cn->pad[3] = 12;
        cui__open(ui, cell);
        if (cs.cols[c].title[0]) {
            int t = cui__text_node(ui, cs.cols[c].title, -1, CUI_FONT_MEDIUM, sm, CUI_C(ui, TEXT_SECONDARY), false);
            ui->nodes[t].text_align = (uint8_t)cs.cols[c].align; ui->nodes[t].w = CUI_FILL;
        }
        cui__close(ui);
    }
    cui__close(ui);
    for (int r = 0; r < rows; r++) {
        int row = cui__node_new(ui, 0);
        ui->nodes[row].dir = CUI_ROW; ui->nodes[row].w = CUI_FILL; ui->nodes[row].h = CUI_PX(36); ui->nodes[row].align = CUI_ALIGN_CENTER;
        cui__open(ui, row);
        for (int c = 0; c < cs.n; c++) {
            if (hide[c] || cs.kind[c] == C_STAR) continue;
            float w = cs.cols[c].width, pct = 0.5f + 0.01f * (float)((r * 7) % 21);
            int cell = cui__node_new(ui, 0);
            cui_node *cn = &ui->nodes[cell];
            cn->dir = CUI_ROW; cn->w = CUI_PX(w); cn->h = CUI_FILL; cn->align = CUI_ALIGN_CENTER; cn->gap = 8; cn->pad[1] = cn->pad[3] = 12;
            cn->justify = cs.cols[c].align == CUI_TEXT_RIGHT ? CUI_JUSTIFY_END : CUI_JUSTIFY_START;
            cui__open(ui, cell);
            if (cs.kind[c] == C_NAME) {
                ui_skel(ui, 16, 16);
                ui_skel(ui, (w - 48) * pct, 10);
            } else {
                float bar = cs.kind[c] == C_SIZE ? 40 : (w - 24) * (0.4f + 0.01f * (float)((r * 5) % 31));
                ui_skel(ui, bar, 10);
            }
            cui__close(ui);
        }
        cui__close(ui);
    }
    cui__close(ui);
}
