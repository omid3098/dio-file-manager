/* File art (thumbnails + Windows Shell app icons): asks thumbs.h for visible items, uploads each
 * finished picture once as a GPU texture, and keeps separate O(1) hash-indexed LRU tables. */
#include <windows.h>
#include <shlobj.h>
#undef VIEW_LIST   /* commctrl.h defines VIEW_LIST */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "profile.h"
#include "thumbs.h"

#define UPLOADS_MAX_FRAME 160
#define UPLOADS_MIN_FRAME 4
#define UPLOAD_BUDGET_MS  4.0
#define THUMB_TEXTURE_CAP (48u * 1024u * 1024u)
#define THUMB_ART_CAP     2048
#define THUMB_ART_BUCKETS 4096
#define ICON_ART_CAP      1024
#define ICON_ART_BUCKETS  2048
#define SRC_THUMB 3   /* distinct from thumbs_icon_source (0..2) */

typedef struct art_ent {
    char *key;           /* full path (THUMB/FILE/TRASH) or lowercase ext (ASSOC) */
    uint64_t stamp, used, hash;
    int size_key;        /* bucket px (SRC_THUMB) or thumbs_icon_tier (icons) */
    int w, h, native_px;
    uint8_t source, low_res;
    bool in_use, pending;
    cui_texture tex;     /* 0: cached THUMBS_NONE */
    int hash_next, free_next;
} art_ent;

typedef struct art_table {
    art_ent *entries;
    int *buckets;
    int cap, hash_cap, count, free_head;
    bool init;
} art_table;

static art_ent thumb_entries[THUMB_ART_CAP], icon_entries[ICON_ART_CAP];
static int thumb_buckets[THUMB_ART_BUCKETS], icon_buckets[ICON_ART_BUCKETS];
static art_table thumb_art = { thumb_entries, thumb_buckets, THUMB_ART_CAP, THUMB_ART_BUCKETS, 0, -1, false };
static art_table icon_art  = { icon_entries,  icon_buckets,  ICON_ART_CAP,  ICON_ART_BUCKETS,  0, -1, false };
static size_t thumb_bytes;
static thumbs_cache *cache, *icon_cache;
static void (*icon_notify_fn)(void *ctx);
static void *icon_notify_ctx;
static void (*thumb_notify_fn)(void *ctx);
static void *thumb_notify_ctx;
static uint64_t tick;
static int uploads;
static LARGE_INTEGER upload_qpc_start, upload_qpc_freq;

/* Zero-overhead --test-state thumbnail telemetry (only updated when app_test_base()[0]). */
static struct {
    int wanted, ready, tex_frame, vis_min;
    unsigned up[3], f[3], v[3];
    uint64_t view_sig;
    double view_t0, first_t, all_t;
} tm;

static void trim_slash(wchar_t *s) {
    size_t n = wcslen(s);
    while (n > 3 && (s[n - 1] == L'\\' || s[n - 1] == L'/')) s[--n] = 0;
}

static DFM_NOINLINE bool env_differs_from_known(const wchar_t *var, const KNOWNFOLDERID *fid) {
    wchar_t out[1024];
    DWORD n = GetEnvironmentVariableW(var, out, (DWORD)_countof(out));
    if (!n) return false;
    if (n >= _countof(out)) return true;
    trim_slash(out);
    PWSTR known = NULL;
    bool diff = true;
    if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, NULL, &known)) && known) {
        trim_slash(known);
        diff = _wcsicmp(out, known) != 0;
        CoTaskMemFree(known);
    }
    return diff;
}

/* Keep --test-state sandboxes from touching the real user %LOCALAPPDATA% cache. */
static const char *thumb_disk_dir_arg(char buf[FS_PATH_MAX]) {
    if (!app_test_base()[0]) return NULL;
    const char *ov = getenv("DFM_TEST_THUMBCACHE");
    if (ov) return ov;
    if (env_differs_from_known(L"LOCALAPPDATA", &FOLDERID_LocalAppData)) return NULL;
    wchar_t wdir[FS_PATH_MAX];
    if (env_differs_from_known(L"APPDATA", &FOLDERID_RoamingAppData) &&
        profile_path(wdir, L"thumbcache") && fs_w_to_u8(wdir, buf, FS_PATH_MAX))
        return buf;
    return "";
}

static thumbs_cache *ensure_thumb_cache(void) {
    if (!cache) {
        char buf[FS_PATH_MAX];
        cache = thumbs_create_ex(thumb_notify_fn, thumb_notify_ctx, thumb_disk_dir_arg(buf));
    }
    return cache;
}

static void table_init(art_table *t) {
    if (t->init) return;
    t->init = true;
    for (int i = 0; i < t->hash_cap; i++) t->buckets[i] = -1;
    for (int i = 0; i < t->cap; i++) {
        t->entries[i].hash_next = -1;
        t->entries[i].free_next = (i + 1 < t->cap) ? i + 1 : -1;
    }
    t->free_head = 0;
}

static uint64_t art_hash(uint8_t source, const char *key, uint64_t stamp) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++)
        h = (h ^ *p) * 0x100000001B3ull;
    return ((h ^ stamp) * 0x100000001B3ull ^ source) * 0x100000001B3ull;
}

static DFM_NOINLINE void drop_ent(art_table *t, int idx) {
    art_ent *e = &t->entries[idx];
    if (!e->in_use) return;
    if (e->tex) {
        if (t == &thumb_art) {
            size_t bytes = (size_t)e->w * (size_t)e->h * 4;
            assert(thumb_bytes >= bytes);
            thumb_bytes -= bytes;
        }
        if (A.ui) cui_image_destroy(A.ui, e->tex);
    }
    int b = (int)(e->hash & (uint64_t)(t->hash_cap - 1));
    int *pp = &t->buckets[b];
    while (*pp >= 0) {
        if (*pp == idx) { *pp = e->hash_next; break; }
        pp = &t->entries[*pp].hash_next;
    }
    free(e->key);
    memset(e, 0, sizeof *e);
    e->hash_next = -1;
    e->free_next = t->free_head;
    t->free_head = idx;
    t->count--;
}

bool ui_thumb_wanted(const fs_entry *e, const char *name) {
    if (e->flags & (FS_DIR | FS_INCOMING)) return false;
    const char *ext = fs_ext_of(name);
    if (_stricmp(ext, "ico") == 0) return false;
    if (e->kind == FS_KIND_IMAGE || e->kind == FS_KIND_VIDEO) return true;
    return _stricmp(ext, "pdf") == 0;
}

/* Bucket displayed edge so nearby slider/DPI values share cached thumbnails cleanly. */
static int thumb_bucket_px(int px) {
    if (px <= 48) return 64;
    if (px <= 128) return 128;
    if (px <= 256) return 256;
    return 384;
}

int ui_thumb_px(float icon) { return thumb_bucket_px((int)(icon * cui_dpi_scale(A.ui) + 0.5f)); }

void ui_thumb_begin(void) {
    table_init(&thumb_art);
    table_init(&icon_art);
    if (A.zoom >= Z_LIST) ensure_thumb_cache();
    tick++;
    uploads = 0;
    if (app_test_base()[0]) { tm.wanted = 0; tm.ready = 0; tm.tex_frame = 0; memset(tm.f, 0, sizeof tm.f); tm.vis_min = 0x7fffffff; }
    if (!upload_qpc_freq.QuadPart) QueryPerformanceFrequency(&upload_qpc_freq);
    QueryPerformanceCounter(&upload_qpc_start);
}

void ui_file_icons_set_notify(void (*notify)(void *ctx), void *ctx) {
    icon_notify_fn = notify;
    icon_notify_ctx = ctx;
}

void ui_thumbs_set_notify(void (*notify)(void *ctx), void *ctx) {
    thumb_notify_fn = notify;
    thumb_notify_ctx = ctx;
}

static void clear_table(art_table *t) {
    if (!t->init) return;
    for (int i = 0; i < t->cap; i++) if (t->entries[i].in_use) drop_ent(t, i);
}

void ui_file_icons_invalidate(void) {
    clear_table(&icon_art);
    if (icon_cache) thumbs_icons_reset(icon_cache);
}

void ui_file_icons_shutdown(void) {
    clear_table(&thumb_art);
    assert(thumb_bytes == 0);
    clear_table(&icon_art);
    if (cache) { thumbs_destroy(cache); cache = NULL; }
    if (icon_cache) { thumbs_icons_close(icon_cache); icon_cache = NULL; }
}

static int oldest_unpinned(const art_table *t, bool texture_only) {
    int best = -1;
    uint64_t best_u = UINT64_MAX;
    for (int i = 0; i < t->cap; i++) {
        const art_ent *e = &t->entries[i];
        if (e->in_use && e->used < tick && (!texture_only || e->tex) && e->used < best_u) {
            best = i; best_u = e->used;
        }
    }
    return best;
}

static void fill_art(const art_ent *e, ui_art *out) {
    if (out) *out = (ui_art){ e->tex, e->w, e->h, e->native_px, e->low_res != 0 };
}

static DFM_NOINLINE art_ent *find_art(art_table *t, uint8_t source, const char *key, uint64_t stamp,
                         int size_key, bool exact, bool *saw_none) {
    table_init(t);
    uint64_t h = art_hash(source, key, stamp);
    art_ent *best = NULL;
    int best_d = 0x7fffffff;
    for (int idx = t->buckets[(int)(h & (uint64_t)(t->hash_cap - 1))]; idx >= 0; idx = t->entries[idx].hash_next) {
        art_ent *e = &t->entries[idx];
        if (e->hash != h || e->source != source || e->stamp != stamp || strcmp(e->key, key)) continue;
        if (exact) {
            if (e->size_key != size_key) continue;
            e->used = tick;
            return e;
        }
        if (e->pending) continue;
        if (!e->tex) { e->used = tick; if (saw_none) *saw_none = true; continue; }
        int d = abs(e->size_key - size_key);
        if (!best || d < best_d || (d == best_d && e->size_key > best->size_key)) {
            best = e; best_d = d;
        }
    }
    if (best) best->used = tick;
    return best;
}

static DFM_NOINLINE art_ent *reserve_art(art_table *t, uint8_t source, const char *key, uint64_t stamp, int size_key) {
    table_init(t);
    if (t->free_head < 0) {
        int ev = oldest_unpinned(t, false);
        if (ev < 0) return NULL;
        drop_ent(t, ev);
    }
    char *copy = _strdup(key);
    if (!copy) return NULL;
    int idx = t->free_head;
    t->free_head = t->entries[idx].free_next;
    art_ent *e = &t->entries[idx];
    uint64_t h = art_hash(source, key, stamp);
    *e = (art_ent){
        .key = copy, .stamp = stamp, .used = tick, .hash = h, .size_key = size_key,
        .source = source, .in_use = true, .pending = true,
        .hash_next = -1, .free_next = -1
    };
    int b = (int)(h & (uint64_t)(t->hash_cap - 1));
    e->hash_next = t->buckets[b];
    t->buckets[b] = idx;
    t->count++;
    return e;
}

static bool upload_budget_exhausted(void) {
    if (uploads >= UPLOADS_MAX_FRAME) return true;
    if (uploads < UPLOADS_MIN_FRAME) return false;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double ms = (double)(now.QuadPart - upload_qpc_start.QuadPart) * 1000.0 / (double)upload_qpc_freq.QuadPart;
    return ms >= UPLOAD_BUDGET_MS;
}

static DFM_NOINLINE bool store_art(art_ent *e, const unsigned char *rgba, int w, int h, int native_px, bool low_res, ui_art *out) {
    if (!rgba || w <= 0 || h <= 0) {
        e->pending = false;
        return false;
    }
    if (upload_budget_exhausted()) { cui_request_redraw(A.ui); return false; }
    size_t bytes = 0;
    if (e->source == SRC_THUMB) {
        bytes = (size_t)w * (size_t)h * 4;
        if (bytes > THUMB_TEXTURE_CAP) return false;
        /* Entries touched this pass can already be referenced by queued draw calls. */
        while (thumb_bytes > THUMB_TEXTURE_CAP - bytes) {
            int evict = oldest_unpinned(&thumb_art, true);
            if (evict < 0) return false;
            drop_ent(&thumb_art, evict);
        }
    }
    cui_texture t = cui_image_create(A.ui, w, h, rgba);
    if (!t) return false;
    e->pending = false;
    uploads++;
    thumb_bytes += bytes;
    assert(thumb_bytes <= THUMB_TEXTURE_CAP);
    e->tex = t;
    e->w = w; e->h = h; e->native_px = native_px; e->low_res = low_res;
    fill_art(e, out);
    return true;
}

static bool thumb_lookup_ex(const char *path, uint64_t mtime, uint64_t file_size, int px,
                            bool settled, int priority, ui_art *out, bool *is_none) {
    bool track = app_test_base()[0] != 0 && priority == THUMBS_PRIO_VISIBLE;
    if (track) tm.wanted++;
    bool saw_none = false;
    art_ent *hit = find_art(&thumb_art, SRC_THUMB, path, mtime, px, settled, &saw_none);
    if (hit && !hit->pending) {
        if (!hit->tex) { if (is_none) *is_none = true; return false; }
        fill_art(hit, out);
        if (track) { tm.ready++; tm.tex_frame++; }
        return true;
    }
    if (!settled || priority < 0) { if (saw_none && is_none) *is_none = true; return false; }
    if (!hit) hit = reserve_art(&thumb_art, SRC_THUMB, path, mtime, px);
    if (!hit) return false;
    if (!ensure_thumb_cache()) return false;
    int accepted = thumbs_request_ex(cache, path, px, mtime, file_size, priority);
    if (!accepted) cui_request_redraw(A.ui);
    thumbs_image im = { 0 };
    thumbs_result r = thumbs_get(cache, path, px, mtime, &im);
    if (r == THUMBS_MISSING) {
        cui_request_redraw(A.ui);
        return false;
    }
    if (r == THUMBS_PENDING) return false; /* worker posts coalesced WM_DFM_THUMBS */
    if (r == THUMBS_NONE || !im.rgba || im.width <= 0 || im.height <= 0) {
        thumbs_consumed(cache, NULL, 0, 0);
        hit->pending = false;
        if (is_none) *is_none = true;
        return false;
    }
    bool ok = store_art(hit, im.rgba, im.width, im.height, 0, false, out);
    if (ok && app_test_base()[0]) {
        unsigned src = im.source <= 2 ? im.source : 0;
        tm.up[src]++;
        if (track) { tm.f[src]++; tm.ready++; }
    }
    thumbs_consumed(cache, ok ? path : NULL, px, mtime);
    return ok;
}

/* True when the file has a picture; fills out. Otherwise the caller draws the page icon. */
bool ui_thumb_lookup(const char *path, uint64_t mtime, int px, ui_thumb *out) {
    ui_art a = { 0 };
    if (!thumb_lookup_ex(path, mtime, 0, thumb_bucket_px(px), A.thumb_settled, THUMBS_PRIO_VISIBLE, &a, NULL)) return false;
    out->tex = a.tex; out->w = a.w; out->h = a.h;
    return true;
}

bool ui_warm_thumb(const char *path, uint64_t stamp, ui_art *out) {
    art_ent *e = find_art(&thumb_art, SRC_THUMB, path, stamp, 256, false, NULL);
    if (!e) return false;
    fill_art(e, out);
    return true;
}

static bool is_per_file_ext(const char *ext) {
    for (const char *p = "exe\0lnk\0ico\0scr\0cur\0ani\0url\0"; *p; p += 4)
        if (_stricmp(ext, p) == 0) return true;
    return false;
}

static const char *thumb_path_of(int vis_index, const fs_entry *e, char path[FS_PATH_MAX]) {
    if (A.loc == LOC_TRASH) {
        const char *id = fs_extra(A.list, e->id_off);
        return (id && id[0]) ? id : NULL;
    }
    return (app_path_of(vis_index, path, FS_PATH_MAX) && path[0]) ? path : NULL;
}

static ui_art_kind file_art(int vis_index, float logical_px, bool allow_thumbnail,
                            bool icons, int thumb_prio, ui_art *out) {
    if (out) memset(out, 0, sizeof *out);
    if (vis_index < 0 || vis_index >= A.vis_n || !A.list) return UI_ART_DRAWN;
    const fs_entry *e = app_item(vis_index);
    if (e->flags & FS_DIR) return UI_ART_DRAWN;
    const char *name = app_item_name(vis_index);
    char path[FS_PATH_MAX];
    bool settled = A.zoom <= Z_LIST || A.thumb_settled;

    if (allow_thumbnail && ui_thumb_wanted(e, name)) {
        const char *tpath = thumb_path_of(vis_index, e, path);
        if (tpath) {
            if (app_test_base()[0] && thumb_prio == THUMBS_PRIO_VISIBLE && vis_index < tm.vis_min)
                tm.vis_min = vis_index;
            bool is_none = false;
            if (thumb_lookup_ex(tpath, e->mtime, e->size, ui_thumb_px(logical_px),
                                settled && !preview_open(), thumb_prio, out, &is_none))
                return UI_ART_THUMB;
            if (!is_none) return UI_ART_DRAWN;
        }
    }

    if (!icons) return UI_ART_DRAWN;
    const char *ext = fs_ext_of(name);
    if (!ext[0]) return UI_ART_DRAWN;

    int phys_px = (int)(logical_px * cui_dpi_scale(A.ui) + 0.5f);
    if (phys_px < 16) phys_px = 16;
    if (phys_px > 256) phys_px = 256;
    thumbs_icon_tier tier = phys_px <= 20 ? THUMBS_ICON_SMALL :
                            phys_px <= 40 ? THUMBS_ICON_LARGE :
                            phys_px <= 56 ? THUMBS_ICON_EXTRALARGE : THUMBS_ICON_JUMBO;

    thumbs_icon_source source = THUMBS_ICON_ASSOC;
    const char *kpath = NULL, *lru_key = NULL;
    uint64_t stamp = 0;
    char lext[260];
    bool pf = is_per_file_ext(ext);
    if (!(e->flags & FS_INCOMING) && pf) {
        if (A.loc == LOC_TRASH) {
            const char *id = fs_extra(A.list, e->id_off);
            if (id && id[0]) { source = THUMBS_ICON_TRASH; kpath = lru_key = id; stamp = e->mtime; }
        } else if (app_path_of(vis_index, path, sizeof path) && path[0]) {
            source = THUMBS_ICON_FILE; kpath = lru_key = path; stamp = e->mtime;
        }
    }
    if (source == THUMBS_ICON_ASSOC) {
        size_t i = 0;
        for (; ext[i] && i + 1 < sizeof lext; i++) {
            unsigned char c = (unsigned char)ext[i];
            lext[i] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        if (ext[i]) return UI_ART_DRAWN;
        lext[i] = 0;
        lru_key = lext;
    }

    art_ent *hit = find_art(&icon_art, (uint8_t)source, lru_key, stamp, (int)tier, settled, NULL);
    if (hit && !hit->pending) {
        if (!hit->tex) return UI_ART_DRAWN;
        fill_art(hit, out);
        return UI_ART_ICON;
    }
    if (!settled || thumb_prio < 0) return UI_ART_DRAWN;
    if (!hit) hit = reserve_art(&icon_art, (uint8_t)source, lru_key, stamp, (int)tier);
    if (!hit) return UI_ART_DRAWN;
    if (!icon_cache) icon_cache = thumbs_icons_create(icon_notify_fn, icon_notify_ctx);
    if (!icon_cache) return UI_ART_DRAWN;
    thumbs_icon_key k = { kpath, ext, stamp, source, tier, phys_px };
    thumbs_icon_image im = { 0 };
    thumbs_result r = thumbs_icon_lookup(icon_cache, &k, &im);
    if (r == THUMBS_MISSING) { cui_request_redraw(A.ui); return UI_ART_DRAWN; }
    if (r == THUMBS_PENDING) return UI_ART_DRAWN;   /* worker posts WM_APP_ICON_READY */
    if (r == THUMBS_NONE) im.rgba = NULL;
    bool ok = store_art(hit, im.rgba, im.width, im.height, im.native_px, im.low_res != 0, out);
    thumbs_consumed(icon_cache, NULL, 0, 0);
    return ok ? UI_ART_ICON : UI_ART_DRAWN;
}

ui_art_kind ui_file_art_lookup(int i, float px, bool thumbnails, ui_art *out) {
    return file_art(i, px, thumbnails, A.show_app_icons, THUMBS_PRIO_VISIBLE, out);
}

ui_art_kind ui_file_art_lookup_prio(int i, float px, bool thumbnails, int priority, ui_art *out) {
    return file_art(i, px, thumbnails, A.show_app_icons, priority, out);
}

void ui_thumb_prefetch(int vis_index, float logical_px, int priority) {
    if (vis_index < 0 || vis_index >= A.vis_n || !A.list || preview_open()) return;
    if (A.zoom > Z_LIST && !A.thumb_settled) return;
    const fs_entry *e = app_item(vis_index);
    if (!ui_thumb_wanted(e, app_item_name(vis_index))) return;
    char path[FS_PATH_MAX];
    const char *tpath = thumb_path_of(vis_index, e, path);
    if (!tpath) return;
    int px = ui_thumb_px(logical_px);
    if (find_art(&thumb_art, SRC_THUMB, tpath, e->mtime, px, true, NULL)) return;
    if (!ensure_thumb_cache()) return;
    thumbs_request_ex(cache, tpath, px, e->mtime, e->size, priority);
}

void ui_preview_icon(int i, ui_art *out) {
    file_art(i, 64, false, true, THUMBS_PRIO_VISIBLE, out);
}

void ui_draw_art_fit(cui_ctx *ui, const ui_art *art, float cx, float cy, float fit, float rad, float alpha, bool shadow) {
    if (!art->tex || art->w <= 0 || art->h <= 0) return;
    float k = fit / (float)(art->w > art->h ? art->w : art->h);
    float w = (float)art->w * k, h = (float)art->h * k;
    cui_rect r = { cx - w * 0.5f, cy - h * 0.5f, w, h };
    if (alpha < 0.999f) ui_push_alpha(alpha);
    else if (shadow)
        cui_draw_shadow(ui, (cui_rect){ r.x, r.y + 1, w, h }, CUI_CORNERS(rad), fit * 0.05f, 0,
                        (cui_vec2){ 0, 1 }, cui_alpha(cui_color_of(ui, CUI_COLOR_FOREGROUND), 0.18f * ui_current_alpha()));
    cui_draw_image(ui, art->tex, r,
                   (cui_rect){ 0, 0, 1, 1 }, CUI_CORNERS(rad), (cui_color){ 0 });
    if (alpha < 0.999f) ui_pop_alpha();
}

/* Cells that scrolled away are no longer requested: the caches drop them. */
void ui_thumb_end(void) {
    if (app_test_base()[0] && A.ui && A.list && A.list_seen && app_list_state() == FS_DONE && tm.wanted > 0) {
        /* Anchor view_t0 on the first grid frame of a listing/zoom/scroll position (not layout settle). */
        uint64_t sig = (uint64_t)(uintptr_t)A.list ^ ((uint64_t)(unsigned)tm.vis_min << 16) ^
                       ((uint64_t)(unsigned)(A.zoom + A.nav_gen * 16) << 48);
        double now = cui_time(A.ui);
        if (sig != tm.view_sig) {
            tm.view_sig = sig;
            tm.view_t0 = now;
            tm.first_t = 0.0;
            tm.all_t = 0.0;
            memcpy(tm.v, tm.f, sizeof tm.v);
        } else {
            for (int k = 0; k < 3; k++) tm.v[k] += tm.f[k];
        }
        if (tm.ready > 0 && tm.first_t == 0.0) tm.first_t = now;
        if (tm.ready >= tm.wanted) { if (tm.all_t == 0.0) tm.all_t = now; }
        else tm.all_t = 0.0;
    }
    if (cache) thumbs_drop_unrequested(cache);
    if (icon_cache) thumbs_drop_unrequested(icon_cache);
}

void ui_thumbs_snapshot(FILE *f) {
    fprintf(f, ",\"thumbs\":{\"wanted\":%d,\"ready\":%d,\"tex_frame\":%d,\"vis_min\":%d,\"up_cold\":%u,\"up_ram\":%u,\"up_disk\":%u,\"v_cold\":%u,\"v_ram\":%u,\"v_disk\":%u,\"view_t0\":%.6f,\"first_t\":%.6f,\"all_t\":%.6f}",
            tm.wanted, tm.ready, tm.tex_frame, tm.wanted > 0 ? tm.vis_min : -1,
            tm.up[0], tm.up[1], tm.up[2], tm.v[0], tm.v[1], tm.v[2],
            tm.view_t0, tm.first_t, tm.all_t);
}
