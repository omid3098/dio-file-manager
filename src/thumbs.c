#include "crash.h"
#define COBJMACROS
#include "thumbs.h"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <commoncontrols.h>
#include <commctrl.h>
#include <wincodec.h>
#include <process.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "comctl32.lib")

#define THUMB_ENTRY_CAP 8192
#define THUMB_HASH_CAP  16384
#define ICON_ENTRY_CAP  1024
#define ICON_HASH_CAP   2048
#define PATH_BYTES_LIMIT 131069
#define ICON_INDEX_MASK 0x00FFFFFFu
#define MAX_WIC_WORKERS 8
#define FILE_MEM_CAP    (16u * 1024u * 1024u)
#define MAX_BLOB_BYTES  (256u * 1024u)

/* Persistent local disk cache: ~505 MiB max (2 x 250 MB generational data + 5,242,944 B index). */
#define DISK_MAGIC_IDX  0x494D4644u /* 'DFMI' */
#define DISK_MAGIC_REC  0x314D4644u /* 'DFM1' */
#define DISK_VERSION    1u
#define DISK_SLOTS      131072u     /* power of 2; 131072 * 40 B + 64 B hdr = 5,242,944 B (~5.00 MiB) */
#define DISK_PROBE_LEN  8u
#define DISK_HALF_CAP   (250u * 1024u * 1024u)
#define DISK_HDR_BYTES  64u
#define DISK_IDX_BYTES  (DISK_HDR_BYTES + (uint64_t)DISK_SLOTS * sizeof(disk_slot))

#ifdef _MSC_VER
#define TH_NOINLINE __declspec(noinline)
#else
#define TH_NOINLINE
#endif

static void rel_arr(void *const *arr, int n) {
    for (int i = 0; i < n; ++i)
        if (arr[i]) IUnknown_Release((IUnknown *)arr[i]);
}
#define REL(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

/* Raw WIC GUIDs: no extra import library needed in the shipping executable. */
static const GUID K_CLSID_WIC = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID K_IID_WIC   = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID K_IID_XFORM = { 0x3b16811b, 0x6a43, 0x4ec9, { 0xb7, 0x13, 0x3d, 0x5a, 0x0c, 0x13, 0xb9, 0x40 } };
static const GUID K_FMT_PBGRA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } };
static const GUID K_FMT_RGBA  = { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } };
static const GUID K_FMT_BGR24 = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0c } };
static const GUID K_CNT_JPEG  = { 0x19e4a5aa, 0x5662, 0x4fc5, { 0xa0, 0xc0, 0x17, 0x58, 0x02, 0x8e, 0x10, 0x57 } };
static const GUID K_CNT_PNG   = { 0x1b7cfaf4, 0x713f, 0x473c, { 0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf } };

enum { EMPTY = 0, QUEUED = 1, RUNNING = 2, SHELL_QUEUED = 3, NONE = 4, READY = 5, COMPRESSED = 6 };

typedef struct disk_hdr {
    uint32_t magic, version, active_gen, prev_gen;
    uint32_t active_pos, lru_seq, half_cap, reserved[9];
} disk_hdr; /* 64 bytes */

typedef struct disk_slot {
    uint64_t h1, h2;
    uint32_t offset, length, lru_seq;
    uint16_t width, height;
    uint8_t gen_id, flags; /* flags: bit 0 = alpha (PNG), bit 1 = valid */
    uint16_t csum;
} disk_slot; /* 40 bytes (8-byte aligned) */

typedef struct disk_rec_hdr {
    uint32_t magic, crc32;
    uint64_t h1, h2;
} disk_rec_hdr; /* 24 bytes */

typedef struct disk_cache {
    SRWLOCK io_lock;
    HANDLE mutex;
    HANDLE fh[3]; /* 0=index.bin, 1=data0.bin, 2=data1.bin */
    uint32_t half_cap;
    int enabled, opened, failed;
    wchar_t dir[1024];
} disk_cache;

typedef struct thumb_entry {
    char *path;
    const wchar_t *ext; /* Lowercase, with leading dot for SHGFI_USEFILEATTRIBUTES. */
    uint64_t mtime, file_size, used, frame, hash;
    size_t bytes, path_bytes;
    thumbs_icon_image image;
    unsigned char *blob;
    uint32_t blob_len;
    thumbs_icon_source source;
    thumbs_icon_tier tier;
    unsigned generation;
    int size, state, prio;
    volatile LONG cancel;
    uint8_t blob_alpha, reinflate, hit_src;
    int hash_next, link[2][2], free_next; /* link[0]=lru {prev,next}, link[1]=queue {prev,next} */
} thumb_entry;

typedef struct idx_queue { int head, tail; } idx_queue;

struct thumbs_cache {
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE cv_wic, cv_shell;
    HANDLE wic_threads[MAX_WIC_WORKERS];
    HANDLE shell_thread; /* Icon worker when c->icons, lazy Shell fallback worker otherwise. */
    void (*notify)(void *ctx);
    void *notify_ctx;
    int stop, n_wic;
    bool icons;
    int unassociated;
    unsigned queued, running, generation;
    uint64_t clock, frame;
    size_t bytes;
    int entry_cap, hash_cap, free_head, borrowed_idx; /* borrowed_idx: READY entry pinned under c->lock while UI holds out->rgba */
    idx_queue lru, q[4]; /* q[0..2]=WIC prios, q[3]=STA Shell/icon queue */
    thumb_entry *entries;
    int *buckets;
    disk_cache disk;
};

/* ---- Hashing & CRC32 ---- */

static uint64_t fnv64_bytes(uint64_t h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 0x100000001B3ull; }
    return h;
}

static uint64_t entry_hash(const char *path, int size, uint64_t mtime,
                           thumbs_icon_source src, thumbs_icon_tier tier, const wchar_t *ext) {
    uint64_t h = 0xCBF29CE484222325ull;
    h = fnv64_bytes(h, path, strlen(path));
    h ^= (uint64_t)(unsigned)size; h *= 0x100000001B3ull;
    h ^= mtime; h *= 0x100000001B3ull;
    h ^= ((uint64_t)src << 8) | (uint64_t)tier; h *= 0x100000001B3ull;
    if (ext && src != THUMBS_ICON_FILE) h = fnv64_bytes(h, ext, wcslen(ext) * sizeof(*ext));
    return h;
}

static uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static TH_NOINLINE void disk_key128(const wchar_t *path, uint64_t file_size, uint64_t mtime, int size,
                        uint64_t *h1, uint64_t *h2) {
    if (!wcsncmp(path, L"\\\\?\\", 4)) path += 4;
    uint64_t a = 0xCBF29CE484222325ull, b = 0x84222325CBF29CE4ull;
    for (; *path; ++path) {
        uint16_t ch = (uint16_t)(*path >= L'A' && *path <= L'Z' ? *path + 32 : *path);
        a = (a ^ ch) * 0x100000001B3ull;
        b = (b ^ (uint64_t)(ch + 0x9E37u)) * 0x100000001B3ull;
    }
    a = (a ^ file_size ^ mtime) * 0x100000001B3ull ^ (uint64_t)(unsigned)size;
    b = (b ^ mtime ^ ((uint64_t)(unsigned)size << 32)) * 0x100000001B3ull ^ file_size;
    *h1 = splitmix64(a);
    *h2 = splitmix64(b ^ 0xD1B54A32D192ED03ull);
    if (!*h1 && !*h2) *h1 = 1;
}

static TH_NOINLINE uint32_t crc32_calc(const unsigned char *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static uint16_t slot_csum(const disk_slot *s) {
    return (uint16_t)crc32_calc((const unsigned char *)s, offsetof(disk_slot, csum));
}

/* ---- Bounded Persistent Disk Cache ---- */

static bool pos_io(HANDLE h, uint64_t off, void *buf, DWORD len, bool wr) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)off;
    ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD done = 0;
    return (wr ? WriteFile(h, buf, len, &done, &ov) : ReadFile(h, buf, len, &done, &ov)) && done == len;
}
#define pos_read(h, off, buf, len)  pos_io((h), (off), (buf), (len), false)
#define pos_write(h, off, buf, len) pos_io((h), (off), (void *)(buf), (len), true)

static bool trunc_file(HANDLE h, uint64_t size) {
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)size;
    return SetFilePointerEx(h, li, NULL, FILE_BEGIN) && SetEndOfFile(h);
}

static void mkdir_recursive(wchar_t *dir) {
    size_t n = wcslen(dir);
    size_t start = (!wcsncmp(dir, L"\\\\?\\", 4)) ? 7 : 3;
    for (size_t i = start; i < n; ++i) {
        if (dir[i] == L'\\' || dir[i] == L'/') {
            wchar_t save = dir[i];
            dir[i] = 0;
            CreateDirectoryW(dir, NULL);
            dir[i] = save;
        }
    }
    CreateDirectoryW(dir, NULL);
}

static void disk_init_path(disk_cache *d, const char *dir_override) {
    d->half_cap = DISK_HALF_CAP;
    if (dir_override) {
        if (!dir_override[0]) return;
        d->enabled = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir_override, -1, d->dir, (int)_countof(d->dir) - 24) > 1;
        return;
    }
    wchar_t base[960];
    PWSTR known = NULL;
    const wchar_t *src = base;
    SetLastError(0);
    DWORD got = GetEnvironmentVariableW(L"LOCALAPPDATA", base, (DWORD)_countof(base));
    if (got == 0) {
        if (GetLastError() != ERROR_ENVVAR_NOT_FOUND ||
            FAILED(SHGetKnownFolderPath(&FOLDERID_LocalAppData, 0, NULL, &known)) || !known) return;
        src = known;
    } else if (got >= _countof(base) - 40) {
        return;
    }
    size_t sl = wcslen(src);
    if (sl > 0 && sl < _countof(base) - 40) {
        const wchar_t *pfx = (sl >= 200 && wcsncmp(src, L"\\\\?\\", 4) &&
                              src[0] && src[1] == L':' && (src[2] == L'\\' || src[2] == L'/')) ? L"\\\\?\\" : L"";
        if (_snwprintf_s(d->dir, _countof(d->dir), _TRUNCATE, L"%s%s\\dio-file-manager\\thumbcache", pfx, src) > 0)
            d->enabled = 1;
    }
    if (known) CoTaskMemFree(known);
}

static bool disk_hdr_valid(const disk_hdr *hdr, uint32_t half_cap) {
    return hdr->magic == DISK_MAGIC_IDX && hdr->version == DISK_VERSION &&
           hdr->active_gen >= 1 && hdr->active_gen <= 254 && hdr->prev_gen <= 254 &&
           hdr->active_pos <= half_cap;
}

static bool disk_slot_ok(const disk_slot *s, const disk_hdr *hdr) {
    return (s->flags & 2) && s->csum == slot_csum(s) &&
           (s->gen_id == hdr->active_gen || (hdr->prev_gen && s->gen_id == hdr->prev_gen));
}

static void disk_close_handles(disk_cache *d) {
    for (int i = 0; i < 3; ++i) {
        if (d->fh[i] && d->fh[i] != INVALID_HANDLE_VALUE) CloseHandle(d->fh[i]);
        d->fh[i] = NULL;
    }
    if (d->mutex) { CloseHandle(d->mutex); d->mutex = NULL; }
}

static TH_NOINLINE void disk_reset_locked(disk_cache *d, disk_hdr *hdr) {
    for (int i = 0; i < 3; ++i) trunc_file(d->fh[i], 0);
    trunc_file(d->fh[0], DISK_IDX_BYTES);
    memset(hdr, 0, sizeof *hdr);
    hdr->magic = DISK_MAGIC_IDX;
    hdr->version = DISK_VERSION;
    hdr->active_gen = 1;
    hdr->lru_seq = 1;
    hdr->half_cap = d->half_cap;
    pos_write(d->fh[0], 0, hdr, sizeof *hdr);
}

static TH_NOINLINE bool disk_ensure_open(disk_cache *d) {
    if (!d->enabled || d->failed) return false;
    if (d->opened) return true;
    AcquireSRWLockExclusive(&d->io_lock);
    if (d->opened || d->failed) { ReleaseSRWLockExclusive(&d->io_lock); return d->opened != 0; }
    mkdir_recursive(d->dir);
    uint64_t h1 = 0, h2 = 0;
    disk_key128(d->dir, 0, 0, 0, &h1, &h2);
    wchar_t p[1088];
    _snwprintf_s(p, _countof(p), _TRUNCATE, L"Local\\DfmTc_%016llx", (unsigned long long)h1);
    d->mutex = CreateMutexW(NULL, FALSE, p);
    const wchar_t *fn = L"index.bin\0data0.bin\0data1.bin\0";
    bool hard_fail = !d->mutex;
    for (int i = 0; i < 3; ++i, fn += wcslen(fn) + 1) {
        _snwprintf_s(p, _countof(p), _TRUNCATE, L"%s\\%s", d->dir, fn);
        d->fh[i] = CreateFileW(p, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (d->fh[i] == INVALID_HANDLE_VALUE) hard_fail = true;
    }
    DWORD wr = hard_fail ? WAIT_FAILED : WaitForSingleObject(d->mutex, 1500);
    if (hard_fail || (wr != WAIT_OBJECT_0 && wr != WAIT_ABANDONED)) {
        disk_close_handles(d);
        if (hard_fail) d->failed = 1;
        ReleaseSRWLockExclusive(&d->io_lock);
        return false;
    }
    LARGE_INTEGER fsz = {0};
    disk_hdr hdr = {0};
    if (!GetFileSizeEx(d->fh[0], &fsz) || (uint64_t)fsz.QuadPart != DISK_IDX_BYTES ||
        !pos_read(d->fh[0], 0, &hdr, sizeof hdr) || !disk_hdr_valid(&hdr, d->half_cap)) {
        disk_reset_locked(d, &hdr);
    }
    ReleaseMutex(d->mutex);
    d->opened = 1;
    ReleaseSRWLockExclusive(&d->io_lock);
    return true;
}

static bool disk_read_probe(disk_cache *d, uint64_t h1, disk_slot probe[DISK_PROBE_LEN], uint32_t *base_out) {
    uint32_t base = (uint32_t)(h1 & (DISK_SLOTS - DISK_PROBE_LEN));
    *base_out = base;
    return pos_read(d->fh[0], DISK_HDR_BYTES + (uint64_t)base * sizeof(disk_slot), probe, sizeof(disk_slot) * DISK_PROBE_LEN);
}

static TH_NOINLINE bool disk_put(disk_cache *d, uint64_t h1, uint64_t h2, int w, int h,
                     const unsigned char *blob, uint32_t len, uint8_t alpha) {
    if (!blob || !len || len > MAX_BLOB_BYTES || !disk_ensure_open(d)) return false;
    AcquireSRWLockExclusive(&d->io_lock);
    DWORD wr = WaitForSingleObject(d->mutex, 150);
    if (wr != WAIT_OBJECT_0 && wr != WAIT_ABANDONED) { ReleaseSRWLockExclusive(&d->io_lock); return false; }
    bool ok = false;
    disk_hdr hdr = {0};
    if (!pos_read(d->fh[0], 0, &hdr, sizeof hdr) || !disk_hdr_valid(&hdr, d->half_cap))
        disk_reset_locked(d, &hdr);
    uint32_t rec_bytes = (uint32_t)sizeof(disk_rec_hdr) + len;
    if (rec_bytes > d->half_cap) goto out;
    if (hdr.active_pos > d->half_cap || rec_bytes > d->half_cap - hdr.active_pos) {
        hdr.prev_gen = hdr.active_gen;
        hdr.active_gen = hdr.active_gen >= 254 ? 1 : hdr.active_gen + 1;
        hdr.active_pos = 0;
        if (!trunc_file(d->fh[1 + (hdr.active_gen & 1)], 0)) goto out;
    }
    disk_rec_hdr rh = { DISK_MAGIC_REC, crc32_calc(blob, len), h1, h2 };
    uint32_t off = hdr.active_pos;
    HANDLE dh = d->fh[1 + (hdr.active_gen & 1)];
    if (!pos_write(dh, off, &rh, (DWORD)sizeof rh) || !pos_write(dh, (uint64_t)off + sizeof rh, blob, len))
        goto out;
    hdr.active_pos = off + rec_bytes;
    uint32_t seq = ++hdr.lru_seq;
    if (!pos_write(d->fh[0], 0, &hdr, sizeof hdr)) goto out;

    uint32_t base = 0;
    disk_slot probe[DISK_PROBE_LEN];
    uint32_t pick = (uint32_t)(h1 & (DISK_SLOTS - DISK_PROBE_LEN)), best_lru = 0xFFFFFFFFu;
    if (disk_read_probe(d, h1, probe, &base)) {
        for (uint32_t p = 0; p < DISK_PROBE_LEN; ++p) {
            const disk_slot *s = &probe[p];
            if (!disk_slot_ok(s, &hdr) || (s->h1 == h1 && s->h2 == h2)) { pick = base + p; break; }
            if (s->lru_seq < best_lru) { best_lru = s->lru_seq; pick = base + p; }
        }
    }
    disk_slot ns = { h1, h2, off, len, seq, (uint16_t)w, (uint16_t)h,
                     (uint8_t)hdr.active_gen, (uint8_t)(2u | (alpha ? 1u : 0u)), 0 };
    ns.csum = slot_csum(&ns);
    ok = pos_write(d->fh[0], DISK_HDR_BYTES + (uint64_t)pick * sizeof ns, &ns, sizeof ns);
out:
    ReleaseMutex(d->mutex);
    ReleaseSRWLockExclusive(&d->io_lock);
    return ok;
}

static unsigned char *disk_get(disk_cache *d, uint64_t h1, uint64_t h2,
                               uint32_t *len_out, uint8_t *alpha_out) {
    if (!disk_ensure_open(d)) return NULL;
    unsigned char *buf = NULL;
    bool promote = false;
    int gw = 0, gh = 0;
    uint32_t glen = 0;
    uint8_t galpha = 0;

    AcquireSRWLockShared(&d->io_lock);
    disk_hdr hdr = {0};
    if (!pos_read(d->fh[0], 0, &hdr, sizeof hdr) || !disk_hdr_valid(&hdr, d->half_cap) ||
        (!hdr.active_pos && !hdr.prev_gen)) {
        ReleaseSRWLockShared(&d->io_lock);
        return NULL;
    }
    uint32_t base = 0;
    disk_slot probe[DISK_PROBE_LEN];
    if (disk_read_probe(d, h1, probe, &base)) {
        for (uint32_t p = 0; p < DISK_PROBE_LEN; ++p) {
            const disk_slot *s = &probe[p];
            if (s->h1 == h1 && s->h2 == h2 && disk_slot_ok(s, &hdr) &&
                s->length > 0 && s->length <= MAX_BLOB_BYTES && s->width > 0 && s->height > 0) {
                HANDLE dh = d->fh[1 + (s->gen_id & 1)];
                disk_rec_hdr rh = {0};
                buf = (unsigned char *)malloc(s->length);
                if (buf && pos_read(dh, s->offset, &rh, (DWORD)sizeof rh) &&
                    rh.magic == DISK_MAGIC_REC && rh.h1 == h1 && rh.h2 == h2 &&
                    pos_read(dh, (uint64_t)s->offset + sizeof rh, buf, s->length) &&
                    crc32_calc(buf, s->length) == rh.crc32) {
                    glen = s->length; galpha = (uint8_t)(s->flags & 1u);
                    gw = s->width; gh = s->height;
                    promote = (s->gen_id != hdr.active_gen);
                } else {
                    free(buf); buf = NULL;
                }
                break;
            }
        }
    }
    ReleaseSRWLockShared(&d->io_lock);

    if (buf) {
        if (promote) disk_put(d, h1, h2, gw, gh, buf, glen, galpha);
        *len_out = glen;
        *alpha_out = galpha;
    }
    return buf;
}

/* ---- Direct WIC Fast Decoder + Compressed Blob Codec ---- */

static IWICImagingFactory *wic_fac(IWICImagingFactory **pfac) {
    if (!*pfac) CoCreateInstance(&K_CLSID_WIC, NULL, CLSCTX_INPROC_SERVER, &K_IID_WIC, (void **)pfac);
    return *pfac;
}

static TH_NOINLINE IWICFormatConverter *wic_conv(IWICImagingFactory *fac, IWICBitmapSource *src, const GUID *fmt) {
    IWICFormatConverter *conv = NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateFormatConverter(fac, &conv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(conv, src, fmt, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom)))
        return conv;
    REL(conv);
    return NULL;
}

static bool wic_fmt_opaque(const GUID *pf) {
    if (memcmp(pf, &K_FMT_PBGRA, 15) != 0) return false;
    unsigned char b = pf->Data4[7];
    return b == 0x08 || (b >= 0x0c && b <= 0x0e);
}

static TH_NOINLINE unsigned char *wic_to_rgba(IWICImagingFactory *fac, IWICBitmapSource *src, UINT w, UINT h) {
    size_t pbytes = (size_t)w * (size_t)h * 4;
    unsigned char *pixels = (unsigned char *)malloc(pbytes);
    if (!pixels) return NULL;
    IWICFormatConverter *conv = wic_conv(fac, src, &K_FMT_RGBA);
    if (!conv || FAILED(IWICFormatConverter_CopyPixels(conv, NULL, w * 4, (UINT)pbytes, pixels))) {
        free(pixels);
        pixels = NULL;
    }
    REL(conv);
    return pixels;
}

static TH_NOINLINE bool wic_open_frame(IWICImagingFactory *fac, const unsigned char *mem, DWORD mem_len,
                           HANDLE fh, IWICBitmapDecoder **dec_out, IWICBitmapFrameDecode **frame_out,
                           UINT *w_out, UINT *h_out, UINT max_dim) {
    IWICStream *ws = NULL;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    UINT w = 0, h = 0;
    HRESULT hr = E_FAIL;
    if (mem) {
        if (SUCCEEDED(IWICImagingFactory_CreateStream(fac, &ws)) &&
            SUCCEEDED(IWICStream_InitializeFromMemory(ws, (WICInProcPointer)mem, mem_len)))
            hr = IWICImagingFactory_CreateDecoderFromStream(fac, (IStream *)ws, NULL, WICDecodeMetadataCacheOnDemand, &dec);
    } else {
        hr = IWICImagingFactory_CreateDecoderFromFileHandle(fac, (ULONG_PTR)fh, NULL, WICDecodeMetadataCacheOnDemand, &dec);
    }
    REL(ws);
    if (SUCCEEDED(hr) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) &&
        SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &w, &h)) && w && h && w <= max_dim && h <= max_dim) {
        *dec_out = dec; *frame_out = frame; *w_out = w; *h_out = h;
        return true;
    }
    void *const refs[] = { frame, dec };
    rel_arr(refs, 2);
    return false;
}

static UINT wic_exif_orient(IWICBitmapFrameDecode *frame) {
    IWICMetadataQueryReader *q = NULL;
    UINT orient = 0;
    if (SUCCEEDED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &q)) && q) {
        static const wchar_t k[] = L"/app1/ifd/{ushort=274}";
        for (int pass = 0; pass < 2 && !orient; ++pass) {
            PROPVARIANT v = {0};
            if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q, pass ? k + 5 : k, &v))) {
                orient = v.vt == VT_UI1 ? v.bVal : v.vt == VT_UI2 ? v.uiVal : v.vt == VT_UI4 ? v.ulVal : 0;
                PropVariantClear(&v);
            }
        }
        REL(q);
    }
    return (orient >= 2 && orient <= 8) ? orient : 0;
}

/* Returns: 1 decoded, 0 unsupported (try Shell fallback), -1 cancelled, -2 file missing. */
static int wic_decode_file(IWICImagingFactory *fac, const wchar_t *wpath, int target,
                           volatile LONG *cancel, thumbs_icon_image *out,
                           uint8_t *alpha_out, uint64_t *fsize_out) {
    if (!fac) return 0;
    if (InterlockedCompareExchange(cancel, 0, 0)) return -1;
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? -2 : 0;
    }
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapSource *thumb_src = NULL, *src = NULL;
    IWICBitmapSourceTransform *xform = NULL;
    IWICBitmap *xform_bmp = NULL, *rot_bmp = NULL;
    IWICFormatConverter *pm = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICBitmapFlipRotator *rot = NULL;
    unsigned char *fbuf = NULL, *xbuf = NULL, *pixels = NULL;
    int rc = 0;
    UINT sw = 0, sh = 0;

    LARGE_INTEGER fsz = {0};
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart <= 0) goto done;
    uint64_t bytes = (uint64_t)fsz.QuadPart;
    *fsize_out = bytes;

    if (bytes <= FILE_MEM_CAP) {
        fbuf = (unsigned char *)malloc((size_t)bytes);
        if (!fbuf) goto done;
        uint64_t got_tot = 0;
        while (got_tot < bytes) {
            if (InterlockedCompareExchange(cancel, 0, 0)) { rc = -1; goto done; }
            DWORD want = bytes - got_tot > 1048576u ? 1048576u : (DWORD)(bytes - got_tot);
            DWORD rd = 0;
            if (!ReadFile(h, fbuf + got_tot, want, &rd, NULL) || !rd) goto done;
            got_tot += rd;
        }
        CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    if (InterlockedCompareExchange(cancel, 0, 0)) { rc = -1; goto done; }

    /* <= 16 MiB: decode from RAM buffer (handle already closed); > 16 MiB: stream via share-delete handle. */
    if (!wic_open_frame(fac, fbuf, (DWORD)bytes, h, &dec, &frame, &sw, &sh, 65536)) goto done;

    UINT orient = wic_exif_orient(frame);
    UINT eff_w = orient >= 5 ? sh : sw, eff_h = orient >= 5 ? sw : sh;
    UINT max_e = eff_w > eff_h ? eff_w : eff_h;
    UINT dw = eff_w, dh = eff_h;
    if ((UINT)target < max_e) {
        dw = (UINT)(((uint64_t)eff_w * (uint64_t)target + max_e / 2) / max_e);
        dh = (UINT)(((uint64_t)eff_h * (uint64_t)target + max_e / 2) / max_e);
        if (!dw) dw = 1;
        if (!dh) dh = 1;
    }
    UINT tw = orient >= 5 ? dh : dw, th = orient >= 5 ? dw : dh;
    UINT cur_w = sw, cur_h = sh;
    src = (IWICBitmapSource *)frame;

    /* Fast path 1: embedded thumbnail when large enough and matching aspect ratio. */
    if (max_e > (UINT)target * 2 && SUCCEEDED(IWICBitmapFrameDecode_GetThumbnail(frame, &thumb_src)) && thumb_src) {
        UINT tnw = 0, tnh = 0;
        if (SUCCEEDED(IWICBitmapSource_GetSize(thumb_src, &tnw, &tnh)) &&
            (tnw >= tw || tnh >= th) && tnw > 0 && tnh > 0) {
            uint64_t lhs = (uint64_t)tnw * sh, rhs = (uint64_t)tnh * sw;
            uint64_t diff = lhs > rhs ? lhs - rhs : rhs - lhs;
            if (diff * 20 <= (lhs > rhs ? lhs : rhs)) {
                src = thumb_src;
                cur_w = tnw; cur_h = tnh;
            }
        }
    }

    /* Fast path 2: native codec scaled decode (JPEG 1/2, 1/4, 1/8 IDCT) BEFORE format conversion. */
    WICPixelFormatGUID pf = {0};
    bool opaque_src = SUCCEEDED(IWICBitmapSource_GetPixelFormat(src, &pf)) && wic_fmt_opaque(&pf);
    if ((tw < cur_w || th < cur_h) &&
        SUCCEEDED(IWICBitmapSource_QueryInterface(src, &K_IID_XFORM, (void **)&xform)) && xform) {
        UINT cw = tw, ch = th;
        if (SUCCEEDED(IWICBitmapSourceTransform_GetClosestSize(xform, &cw, &ch)) &&
            cw >= tw && ch >= th && (cw < cur_w || ch < cur_h) && cw <= 4096 && ch <= 4096) {
            WICPixelFormatGUID xf = opaque_src ? K_FMT_BGR24 : K_FMT_PBGRA;
            UINT bpp = (SUCCEEDED(IWICBitmapSourceTransform_GetClosestPixelFormat(xform, &xf)) &&
                        IsEqualGUID(&xf, opaque_src ? &K_FMT_BGR24 : &K_FMT_PBGRA))
                       ? (opaque_src ? 3u : 4u) : 0u;
            if (bpp) {
                UINT stride = (cw * bpp + 3u) & ~3u;
                size_t xbytes = (size_t)stride * ch;
                xbuf = (unsigned char *)malloc(xbytes);
                if (xbuf &&
                    SUCCEEDED(IWICBitmapSourceTransform_CopyPixels(xform, NULL, cw, ch, &xf,
                                WICBitmapTransformRotate0, stride, (UINT)xbytes, xbuf)) &&
                    SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(fac, cw, ch, &xf,
                                stride, (UINT)xbytes, xbuf, &xform_bmp))) {
                    src = (IWICBitmapSource *)xform_bmp;
                    cur_w = cw; cur_h = ch;
                    opaque_src = wic_fmt_opaque(&xf);
                }
            }
        }
    }

    if (InterlockedCompareExchange(cancel, 0, 0)) { rc = -1; goto done; }

    /* Fast path 3: Fant downscale; skip PBGRA premultiply when source format has no alpha. */
    if (tw != cur_w || th != cur_h) {
        IWICBitmapSource *scale_in = src;
        if (!opaque_src) {
            pm = wic_conv(fac, src, &K_FMT_PBGRA);
            if (!pm) goto done;
            scale_in = (IWICBitmapSource *)pm;
        }
        if (FAILED(IWICImagingFactory_CreateBitmapScaler(fac, &scaler)) ||
            FAILED(IWICBitmapScaler_Initialize(scaler, scale_in, tw, th, WICBitmapInterpolationModeFant)))
            goto done;
        src = (IWICBitmapSource *)scaler;
    }

    if (orient > 1) {
        static const BYTE xtab[] = { 0, 0, 8, 2, 16, 9, 1, 17, 3 };
        if (FAILED(IWICImagingFactory_CreateBitmapFromSource(fac, src, WICBitmapCacheOnLoad, &rot_bmp)) ||
            FAILED(IWICImagingFactory_CreateBitmapFlipRotator(fac, &rot)) ||
            FAILED(IWICBitmapFlipRotator_Initialize(rot, (IWICBitmapSource *)rot_bmp, xtab[orient])))
            goto done;
        src = (IWICBitmapSource *)rot;
    }

    size_t pbytes = (size_t)dw * (size_t)dh * 4;
    pixels = wic_to_rgba(fac, src, dw, dh);
    if (!pixels) goto done;

    if (InterlockedCompareExchange(cancel, 0, 0)) { rc = -1; goto done; }

    uint8_t has_alpha = 0;
    if (!opaque_src) {
        for (size_t i = 3; i < pbytes; i += 4)
            if (pixels[i] != 255) { has_alpha = 1; break; }
    }
    out->rgba = pixels;
    out->width = (int)dw;
    out->height = (int)dh;
    *alpha_out = has_alpha;
    pixels = NULL;
    rc = 1;

done:
    if (rc == 0 && InterlockedCompareExchange(cancel, 0, 0)) rc = -1;
    free(pixels);
    void *const refs[] = { rot, rot_bmp, scaler, pm, xform_bmp, xform, thumb_src, frame, dec };
    rel_arr(refs, (int)_countof(refs));
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    free(xbuf);
    free(fbuf);
    return rc;
}

static unsigned char *wic_encode_blob(IWICImagingFactory *fac, const unsigned char *rgba,
                                      int w, int h, uint8_t alpha, uint32_t *len_out) {
    if (!fac || !rgba || w <= 0 || h <= 0) return NULL;
    IStream *mem = NULL;
    IWICBitmap *bmp = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *fe = NULL;
    unsigned char *out = NULL;
    UINT stride = (UINT)w * 4u;
    if (SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &mem)) &&
        SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(fac, (UINT)w, (UINT)h, &K_FMT_RGBA,
                                                            stride, stride * (UINT)h, (BYTE *)rgba, &bmp)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(fac, alpha ? &K_CNT_PNG : &K_CNT_JPEG, NULL, &enc)) &&
        SUCCEEDED(IWICBitmapEncoder_Initialize(enc, mem, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &fe, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Initialize(fe, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_WriteSource(fe, (IWICBitmapSource *)bmp, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Commit(fe)) &&
        SUCCEEDED(IWICBitmapEncoder_Commit(enc))) {
        HGLOBAL hg = NULL;
        STATSTG st = {0};
        if (SUCCEEDED(IStream_Stat(mem, &st, STATFLAG_NONAME)) &&
            st.cbSize.QuadPart > 0 && st.cbSize.QuadPart <= MAX_BLOB_BYTES &&
            SUCCEEDED(GetHGlobalFromStream(mem, &hg)) && hg) {
            void *src = GlobalLock(hg);
            if (src) {
                uint32_t sz = (uint32_t)st.cbSize.QuadPart;
                out = (unsigned char *)malloc(sz);
                if (out) { memcpy(out, src, sz); *len_out = sz; }
                GlobalUnlock(hg);
            }
        }
    }
    void *const refs[] = { fe, enc, bmp, mem };
    rel_arr(refs, (int)_countof(refs));
    return out;
}

static TH_NOINLINE bool wic_decode_blob(IWICImagingFactory *fac, const unsigned char *blob, uint32_t len,
                            thumbs_icon_image *out) {
    if (!fac || !blob || !len) return false;
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    bool ok = false;
    UINT w = 0, h = 0;
    if (wic_open_frame(fac, blob, len, INVALID_HANDLE_VALUE, &dec, &frame, &w, &h, 1024)) {
        unsigned char *pixels = wic_to_rgba(fac, (IWICBitmapSource *)frame, w, h);
        if (pixels) {
            out->rgba = pixels;
            out->width = (int)w;
            out->height = (int)h;
            ok = true;
        }
    }
    void *const refs[] = { frame, dec };
    rel_arr(refs, 2);
    return ok;
}

/* ---- Shell Fallback (Video / PDF / 3rd-Party Codecs) & Windows Shell App Icons ---- */

static thumbs_icon_image extract_shell(const wchar_t *path, int size) {
    IShellItemImageFactory *factory = NULL;
    HBITMAP bitmap = NULL;
    BITMAP bm;
    HDC dc;
    SIZE requested = { size, size };
    thumbs_icon_image image = {0};
    unsigned char *pixels = NULL;
    size_t count, i;
    HRESULT hr = SHCreateItemFromParsingName(path, NULL, &IID_IShellItemImageFactory, (void **)&factory);
    if (FAILED(hr)) return image;
    hr = IShellItemImageFactory_GetImage(factory, requested, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bitmap);
    if (SUCCEEDED(hr) && bitmap && GetObjectW(bitmap, sizeof(bm), &bm) && (bm.bmWidth > 1024 || bm.bmHeight > 1024)) {
        /* Cap oversized SIIGBF_BIGGERSIZEOK Shell bitmaps (e.g. 4096x4096) by retrying at requested size. */
        DeleteObject(bitmap); bitmap = NULL;
        hr = IShellItemImageFactory_GetImage(factory, requested, SIIGBF_THUMBNAILONLY, &bitmap);
    }
    IShellItemImageFactory_Release(factory);
    if (FAILED(hr) || !bitmap) goto done;
    if (!GetObjectW(bitmap, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0 ||
        bm.bmWidth > 1024 || bm.bmHeight > 1024) goto done;
    count = (size_t)bm.bmWidth * (size_t)bm.bmHeight;
    pixels = (unsigned char *)malloc(count * 4);
    if (!pixels) goto done;
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB } };
    dc = CreateCompatibleDC(NULL);
    if (!dc) goto done;
    i = (size_t)GetDIBits(dc, bitmap, 0, (UINT)bm.bmHeight, pixels, &info, DIB_RGB_COLORS);
    DeleteDC(dc);
    if (i != (size_t)bm.bmHeight) goto done;
    for (i = 0; i < count; ++i) {
        unsigned char *p = pixels + 4 * i;
        unsigned char blue = p[0];
        p[0] = p[2];
        p[2] = blue;
        if (bm.bmBitsPixel < 32) p[3] = 255;
    }
    image.rgba = pixels;
    image.width = bm.bmWidth;
    image.height = bm.bmHeight;
    pixels = NULL;
done:
    free(pixels);
    if (bitmap) DeleteObject(bitmap);
    return image;
}

static void icon_pixels(HICON icon, thumbs_icon_image *image) {
    ICONINFO icon_info;
    BITMAP bm;
    if (!GetIconInfo(icon, &icon_info)) return;
    int ok = GetObjectW(icon_info.hbmColor ? icon_info.hbmColor : icon_info.hbmMask, sizeof(bm), &bm);
    if (icon_info.hbmColor) DeleteObject(icon_info.hbmColor);
    else if (ok) bm.bmHeight /= 2;
    DeleteObject(icon_info.hbmMask);
    if (!ok || bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmWidth > 256 || bm.bmHeight > 256) return;

    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB } };
    size_t bytes = (size_t)bm.bmWidth * (size_t)bm.bmHeight * 4;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return;
    unsigned char *bits[2] = {0};
    HBITMAP dib[2] = {0};
    for (int pass = 0; pass < 2; ++pass) {
        dib[pass] = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&bits[pass], NULL, 0);
        if (!dib[pass]) goto done;
        memset(bits[pass], pass ? 255 : 0, bytes);
        HGDIOBJ old = SelectObject(dc, dib[pass]);
        if (!old) goto done;
        BOOL drawn = DrawIconEx(dc, 0, 0, icon, bm.bmWidth, bm.bmHeight, 0, NULL, DI_NORMAL);
        GdiFlush();
        SelectObject(dc, old);
        if (!drawn) goto done;
    }

    unsigned char *rgba = (unsigned char *)malloc(bytes);
    if (!rgba) goto done;
    for (size_t i = 0; i < bytes; i += 4) {
        const unsigned char *black = bits[0] + i, *white = bits[1] + i;
        int diff = 0;
        bool invert = false;
        for (int ch = 0; ch < 3; ++ch) {
            int d = white[ch] - black[ch];
            if (d < 0) invert = true;
            if (d > diff) diff = d;
        }
        if (invert) {
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 128;
            rgba[i + 3] = 255;
            continue;
        }
        int a = 255 - diff;
        for (int ch = 0; ch < 3; ++ch) {
            int v = a ? (black[2 - ch] * 255 + a / 2) / a : 0;
            rgba[i + (size_t)ch] = (unsigned char)(v > 255 ? 255 : v);
        }
        rgba[i + 3] = (unsigned char)a;
    }
    *image = (thumbs_icon_image){ rgba, bm.bmWidth, bm.bmHeight,
                                 bm.bmWidth > bm.bmHeight ? bm.bmWidth : bm.bmHeight, 0 };
done:
    DeleteDC(dc);
    for (int i = 0; i < 2; ++i) if (dib[i]) DeleteObject(dib[i]);
}

static bool corner_icon(const thumbs_icon_image *im, thumbs_icon_tier tier) {
    static const int min_edge[] = { 0, 28, 40, 128 };
    static const int min_limit[] = { 0, 6, 8, 64 };
    static const int max_limit[] = { 0, 20, 36, 64 };
    if (!im->rgba || tier == THUMBS_ICON_SMALL ||
        im->width < min_edge[tier] || im->height < min_edge[tier]) return false;
    bool near_top = false, near_left = false;
    size_t i = 0;
    for (int y = 0; y < im->height; ++y) {
        for (int x = 0; x < im->width; ++x, ++i) {
            if (im->rgba[i * 4 + 3] <= 8) continue;
            if (x >= max_limit[tier] || y >= max_limit[tier]) return false;
            if (y < min_limit[tier]) near_top = true;
            if (x < min_limit[tier]) near_left = true;
        }
    }
    return near_top && near_left;
}

static void list_icon(int shil, int index, UINT overlay, thumbs_icon_image *image) {
    IImageList *list = NULL;
    if (SUCCEEDED(SHGetImageList(shil, &IID_IImageList, (void **)&list))) {
        HICON icon = ImageList_GetIcon((HIMAGELIST)list, index, ILD_TRANSPARENT | INDEXTOOVERLAYMASK(overlay));
        IImageList_Release(list);
        if (icon) {
            icon_pixels(icon, image);
            DestroyIcon(icon);
        }
    }
}

static int icon_entry_edge(const BYTE *entry) {
    if (!entry[0] || !entry[1]) return 256;
    return entry[0] > entry[1] ? entry[0] : entry[1];
}

static BOOL CALLBACK pe_icon_edge(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR ctx) {
    HRSRC res = FindResourceW(module, name, type);
    DWORD size = res ? SizeofResource(module, res) : 0;
    HGLOBAL data = size >= 6 ? LoadResource(module, res) : NULL;
    const BYTE *dir = data ? (const BYTE *)LockResource(data) : NULL;
    if (dir && dir[2] == 1 && !dir[3]) {
        unsigned count = dir[4] | (unsigned)dir[5] << 8;
        int *edge = (int *)ctx;
        if (count <= (size - 6) / 14) for (unsigned i = 0; i < count; ++i) {
            int px = icon_entry_edge(dir + 6 + 14 * i);
            if (px > *edge) *edge = px;
        }
    }
    return FALSE;
}

static int file_icon_edge(const wchar_t *path, const wchar_t *ext) {
    int edge = 0;
    if (!wcscmp(ext, L".exe") || !wcscmp(ext, L".scr")) {
        HMODULE module = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (module) {
            EnumResourceNamesW(module, MAKEINTRESOURCEW(14), pe_icon_edge, (LONG_PTR)&edge);
            FreeLibrary(module);
        }
    } else if (!wcscmp(ext, L".ico")) {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER length;
            BYTE dir[16];
            DWORD got;
            if (GetFileSizeEx(f, &length) && ReadFile(f, dir, 6, &got, NULL) && got == 6 &&
                dir[2] == 1 && !dir[3]) {
                unsigned count = dir[4] | (unsigned)dir[5] << 8;
                DWORD dir_end = 6 + 16 * count;
                while (dir_end <= (uint64_t)length.QuadPart && count-- && edge < 256) {
                    if (!ReadFile(f, dir, sizeof dir, &got, NULL) || got != sizeof dir) { edge = 0; break; }
                    DWORD bytes, offset;
                    memcpy(&bytes, dir + 8, sizeof bytes);
                    memcpy(&offset, dir + 12, sizeof offset);
                    if (!bytes || offset < dir_end || (uint64_t)offset + bytes > (uint64_t)length.QuadPart) {
                        edge = 0;
                        break;
                    }
                    int px = icon_entry_edge(dir);
                    if (px > edge) edge = px;
                }
            }
            CloseHandle(f);
        }
    }
    return edge;
}

static void icon_resolution(thumbs_icon_image *image, int file_edge, bool tucked) {
    if (file_edge > 0 && file_edge < image->native_px) image->native_px = file_edge;
    image->low_res = image->rgba && (tucked || image->native_px <= 48);
}

static void shell_icon(const wchar_t *item, UINT flags, thumbs_icon_tier tier,
                       bool link, int unassociated, int file_edge, thumbs_icon_image *image) {
    static const int sizes[] = { SHIL_SMALL, SHIL_LARGE, SHIL_EXTRALARGE, SHIL_JUMBO };
    SHFILEINFOW sfi = {0};
    UINT query = flags | SHGFI_SYSICONINDEX | SHGFI_OVERLAYINDEX | SHGFI_ICON | SHGFI_SHELLICONSIZE |
                 (tier == THUMBS_ICON_SMALL ? SHGFI_SMALLICON : 0) | (link ? SHGFI_LINKOVERLAY : 0);
    if (SHGetFileInfoW(item, FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi, query)) {
        int index = (int)((UINT)sfi.iIcon & ICON_INDEX_MASK);
        UINT overlay = (UINT)sfi.iIcon >> 24;
        if (flags != SHGFI_USEFILEATTRIBUTES || index != unassociated) {
            thumbs_icon_tier actual = tier;
            if (file_edge > 0 && file_edge <= 32 && actual >= THUMBS_ICON_EXTRALARGE)
                actual = file_edge <= 16 ? THUMBS_ICON_SMALL : THUMBS_ICON_LARGE;
            if (!link || overlay) {
                for (;;) {
                    list_icon(sizes[actual], index, actual == THUMBS_ICON_SMALL ? overlay : 0, image);
                    if (!corner_icon(image, actual)) break;
                    free((void *)image->rgba);
                    *image = (thumbs_icon_image){0};
                    --actual;
                }
                if (overlay && image->rgba && actual != THUMBS_ICON_SMALL) {
                    free((void *)image->rgba);
                    *image = (thumbs_icon_image){0};
                    list_icon(sizes[actual], index, overlay, image);
                }
            }
            if (!image->rgba && sfi.hIcon) icon_pixels(sfi.hIcon, image);
            icon_resolution(image, file_edge, actual != tier);
        }
    }
    if (sfi.hIcon) DestroyIcon(sfi.hIcon);
}

static bool per_file_icon(const wchar_t *ext) {
    if (wcslen(ext) != 4) return false;
    for (const wchar_t *type = L".exe" L".lnk" L".ico" L".scr" L".cur" L".ani" L".url"; *type; type += 4)
        if (!wmemcmp(ext, type, 4)) return true;
    return false;
}

static bool remote_path(const wchar_t *path) {
    if (!_wcsnicmp(path, L"\\\\?\\UNC\\", 8)) return true;
    if (!wcsncmp(path, L"\\\\?\\", 4)) path += 4;
    if (path[0] == L'\\' && path[1] == L'\\') return true;
    wchar_t root[] = { path[0], L':', L'\\', 0 };
    return path[0] && path[1] == L':' && GetDriveTypeW(root) == DRIVE_REMOTE;
}

static bool remote_shortcut_target(const wchar_t *path, wchar_t target[32768]) {
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    wchar_t icon[MAX_PATH] = L"";
    int index;
    bool offline = false;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link))) {
        if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file))) {
            if (SUCCEEDED(IPersistFile_Load(file, path, STGM_READ))) {
                IShellLinkW_GetIconLocation(link, icon, MAX_PATH, &index);
                wchar_t raw[MAX_PATH] = L"";
                if ((!icon[0] || remote_path(icon)) &&
                    IShellLinkW_GetPath(link, raw, MAX_PATH, NULL, SLGP_RAWPATH) == S_OK) {
                    DWORD chars = ExpandEnvironmentStringsW(raw, target, 32768);
                    if (!chars || chars > 32768) wcscpy_s(target, 32768, raw);
                    offline = remote_path(target);
                }
            }
            IPersistFile_Release(file);
        }
        IShellLinkW_Release(link);
    }
    return offline;
}

static void extract_icon(thumbs_cache *c, const thumb_entry *e, wchar_t *path, int len, thumbs_icon_image *image) {
    bool link = !wcscmp(e->ext, L".lnk");
    if (len > 4 && !wcsncmp(path, L"\\\\?\\", 4)) { path += 4; len -= 4; }
    if (len > 1 && e->source != THUMBS_ICON_ASSOC && per_file_icon(e->ext)) {
        UINT flags = 0;
        int edge = 0;
        const wchar_t *item = NULL;
        PIDLIST_ABSOLUTE pidl = NULL;
        bool parse = e->source == THUMBS_ICON_TRASH;
        if (e->source == THUMBS_ICON_FILE && len >= 4 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
            wchar_t root[] = { path[0], L':', L'\\', 0 };
            if (GetDriveTypeW(root) != DRIVE_REMOTE) {
                bool long_path = len > MAX_PATH;
                wchar_t *attributes = path;
                if (long_path) {
                    for (int i = 0; i < len - 1; ++i) if (path[i] == L'/') path[i] = L'\\';
                    attributes -= 4;
                    memcpy(attributes, L"\\\\?\\", 4 * sizeof(*attributes));
                }
                if (GetFileAttributesW(attributes) != INVALID_FILE_ATTRIBUTES) {
                    wchar_t target[32768];
                    if (link && remote_shortcut_target(attributes, target)) {
                        const wchar_t *name = wcsrchr(target, L'\\');
                        const wchar_t *ext = wcsrchr(name ? name + 1 : target, L'.');
                        shell_icon(ext && ext[1] ? ext : e->ext, SHGFI_USEFILEATTRIBUTES, e->tier, true, -1, 0, image);
                        return;
                    }
                    if (e->tier >= THUMBS_ICON_EXTRALARGE) edge = file_icon_edge(attributes, e->ext);
                    if (long_path) parse = true;
                    else item = path;
                }
            }
        }
        if (parse && SUCCEEDED(SHParseDisplayName(path, NULL, &pidl, 0, NULL)) && pidl) {
            item = (const wchar_t *)pidl;
            flags = SHGFI_PIDL;
        }
        if (item) shell_icon(item, flags, e->tier, link, -1, edge, image);
        CoTaskMemFree(pidl);
        if (image->rgba) return;
    }
    if (c->unassociated == -2) {
        SHFILEINFOW sfi = {0};
        c->unassociated = SHGetFileInfoW(L".__dfm_noassoc_7f3a__", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof sfi,
                                         SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES)
                          ? (int)((UINT)sfi.iIcon & ICON_INDEX_MASK) : -1;
    }
    if (*e->ext) shell_icon(e->ext, SHGFI_USEFILEATTRIBUTES, e->tier, link, c->unassociated, 0, image);
}

/* ---- O(1) Hash Table, O(1) LRU, and O(1) Priority Queue Operations ---- */

static void dl_unlink(thumbs_cache *c, idx_queue *q, int idx, int k) {
    thumb_entry *e = &c->entries[idx];
    int p = e->link[k][0], n = e->link[k][1];
    if (p >= 0) c->entries[p].link[k][1] = n;
    else if (q->head == idx) q->head = n;
    if (n >= 0) c->entries[n].link[k][0] = p;
    else if (q->tail == idx) q->tail = p;
    e->link[k][0] = e->link[k][1] = -1;
}

static void dl_push(thumbs_cache *c, idx_queue *q, int idx, int k) {
    thumb_entry *e = &c->entries[idx];
    e->link[k][0] = q->tail;
    e->link[k][1] = -1;
    if (q->tail >= 0) c->entries[q->tail].link[k][1] = idx;
    else q->head = idx;
    q->tail = idx;
}

static void lru_touch(thumbs_cache *c, int idx) {
    c->entries[idx].used = ++c->clock;
    if (c->lru.tail == idx) return;
    dl_unlink(c, &c->lru, idx, 0);
    dl_push(c, &c->lru, idx, 0);
}

static int q_pop(thumbs_cache *c, idx_queue *q) {
    int idx = q->head;
    if (idx >= 0) dl_unlink(c, q, idx, 1);
    return idx;
}

static void hash_insert(thumbs_cache *c, int idx) {
    int b = (int)(c->entries[idx].hash & (uint64_t)(c->hash_cap - 1));
    c->entries[idx].hash_next = c->buckets[b];
    c->buckets[b] = idx;
}

static void hash_remove(thumbs_cache *c, int idx) {
    int b = (int)(c->entries[idx].hash & (uint64_t)(c->hash_cap - 1));
    int *pp = &c->buckets[b];
    while (*pp >= 0) {
        if (*pp == idx) { *pp = c->entries[idx].hash_next; c->entries[idx].hash_next = -1; return; }
        pp = &c->entries[*pp].hash_next;
    }
}

static TH_NOINLINE int find_idx(thumbs_cache *c, const char *path, int size, uint64_t mtime,
                    thumbs_icon_source source, thumbs_icon_tier tier, const wchar_t *ext, uint64_t *h_out) {
    uint64_t h = entry_hash(path, size, mtime, source, tier, ext);
    if (h_out) *h_out = h;
    for (int idx = c->buckets[(int)(h & (uint64_t)(c->hash_cap - 1))]; idx >= 0; idx = c->entries[idx].hash_next) {
        thumb_entry *e = &c->entries[idx];
        if (e->hash == h && e->state && e->size == size && e->mtime == mtime && e->generation == c->generation &&
            e->source == source && e->tier == tier && !strcmp(e->path, path) &&
            (!ext || source == THUMBS_ICON_FILE || !wcscmp(e->ext, ext)))
            return idx;
    }
    return -1;
}

static void unqueue_entry(thumbs_cache *c, int idx) {
    thumb_entry *e = &c->entries[idx];
    if (e->state == QUEUED || e->state == SHELL_QUEUED) {
        dl_unlink(c, &c->q[(c->icons || e->state == SHELL_QUEUED) ? 3 : e->prio], idx, 1);
        --c->queued;
    }
}

static TH_NOINLINE void discard_idx(thumbs_cache *c, int idx) {
    thumb_entry *e = &c->entries[idx];
    if (!e->state) return;
    unqueue_entry(c, idx);
    hash_remove(c, idx);
    dl_unlink(c, &c->lru, idx, 0);
    c->bytes -= e->bytes + e->path_bytes;
    free((void *)e->image.rgba);
    free(e->blob);
    free(e->path);
    memset(e, 0, sizeof *e);
    e->hash_next = -1;
    memset(e->link, -1, sizeof e->link);
    e->free_next = c->free_head;
    c->free_head = idx;
}

/* Evict oldest evictable entry (never RUNNING, borrowed by UI, or a current-frame visible queued item). */
static int find_evict(thumbs_cache *c, bool allow_cur_visible) {
    for (int idx = c->lru.head; idx >= 0; idx = c->entries[idx].link[0][1]) {
        thumb_entry *e = &c->entries[idx];
        if (!e->state || e->state == RUNNING || idx == c->borrowed_idx) continue;
        if (e->frame == c->frame && e->prio >= THUMBS_PRIO_VISIBLE) {
            if (!allow_cur_visible || e->state == QUEUED || e->state == SHELL_QUEUED) continue;
        }
        return idx;
    }
    return -1;
}

static TH_NOINLINE bool evict_to_fit(thumbs_cache *c, size_t base_bytes, size_t add_bytes,
                         bool need_slot, size_t cap, int skip_idx) {
    while ((need_slot && c->free_head < 0) || base_bytes + add_bytes > cap) {
        int ev = find_evict(c, false);
        if (ev < 0) ev = find_evict(c, true);
        if (ev < 0 || ev == skip_idx) return false;
        size_t before = c->bytes;
        discard_idx(c, ev);
        base_bytes -= (before - c->bytes);
    }
    return true;
}

static void restore_or_discard(thumbs_cache *c, int idx) {
    thumb_entry *e = &c->entries[idx];
    if (e->reinflate && e->blob) {
        unqueue_entry(c, idx);
        c->bytes -= e->bytes - e->blob_len;
        e->bytes = e->blob_len;
        e->reinflate = 0;
        e->state = COMPRESSED;
    } else discard_idx(c, idx);
}

/* Evict lowest-priority queued item (preferring tail of lower priorities, never a current-frame visible item). */
static int evict_queued_lower(thumbs_cache *c, int incoming_prio) {
    if (c->icons) return 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int p = 0; p < 4; ++p) {
            for (int idx = c->q[p].tail; idx >= 0; idx = c->entries[idx].link[1][0]) {
                if (pass == 0 ? (c->entries[idx].prio < incoming_prio) : (c->entries[idx].frame != c->frame)) {
                    restore_or_discard(c, idx);
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* ---- Worker Threads ---- */

static unsigned __stdcall shell_worker(void *arg);

static void ensure_shell_worker_locked(thumbs_cache *c) {
    if (c->shell_thread || c->stop) return;
    c->shell_thread = (HANDLE)_beginthreadex(NULL, 0, shell_worker, c, 0, NULL);
}

static void free_cache(thumbs_cache *c) {
    for (int i = 0; i < c->n_wic; ++i) if (c->wic_threads[i]) CloseHandle(c->wic_threads[i]);
    if (c->shell_thread) CloseHandle(c->shell_thread);
    disk_close_handles(&c->disk);
    for (int i = 0; i < c->entry_cap; ++i) if (c->entries[i].state) discard_idx(c, i);
    DeleteCriticalSection(&c->lock);
    free(c);
}

#ifdef DFM_TEST_WORK
void thumbs_test_before_icon_extract(void);
int thumbs_test_file_icon_edge(const wchar_t *path, const wchar_t *ext) { return file_icon_edge(path, ext); }
void thumbs_test_icon_resolution(thumbs_icon_image *image, const wchar_t *ico) {
    icon_resolution(image, file_icon_edge(ico, L".ico"), false);
}
thumbs_icon_image thumbs_test_render_icon(HICON icon) {
    thumbs_icon_image image = {0};
    icon_pixels(icon, &image);
    return image;
}
HANDLE thumbs_test_thread(thumbs_cache *c) {
    HANDLE thread = NULL, self = GetCurrentProcess();
    DuplicateHandle(self, c->shell_thread, self, &thread, THREAD_QUERY_INFORMATION | SYNCHRONIZE, FALSE, 0);
    return thread;
}
void thumbs_test_set_disk_cap(thumbs_cache *c, uint32_t half_cap) {
    if (c && half_cap >= 16384u) c->disk.half_cap = half_cap;
}
int thumbs_test_disk_enabled(thumbs_cache *c) { return c ? c->disk.enabled : 0; }
#endif

static int make_long_wpath(const char *u8, wchar_t buf[32768 + 8], wchar_t **out_ptr) {
    wchar_t *p = buf + 4;
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, u8, -1, p, 32768);
    if (len > 240 && wcsncmp(p, L"\\\\?\\", 4) &&
        ((p[0] | 32) >= L'a' && (p[0] | 32) <= L'z') && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) {
        for (int i = 0; i < len - 1; ++i) if (p[i] == L'/') p[i] = L'\\';
        memcpy(p -= 4, L"\\\\?\\", 8);
        len += 4;
    }
    *out_ptr = p;
    return len;
}

static TH_NOINLINE void finish_thumb_locked(thumbs_cache *c, int idx, thumbs_icon_image image,
                                unsigned char *blob, uint32_t blob_len, uint8_t blob_alpha,
                                uint8_t hit_src, bool cancelled) {
    thumb_entry *e = &c->entries[idx];
    --c->running;
    if (c->stop || cancelled || InterlockedCompareExchange(&e->cancel, 0, 0) || e->generation != c->generation) {
        bool still_wanted = !c->stop && e->generation == c->generation && e->frame + 1 >= c->frame;
        free((void *)image.rgba);
        free(blob);
        if (e->reinflate && e->blob) {
            /* Keep existing compressed RAM blob intact when a reinflate is cancelled. */
            c->bytes -= e->bytes - e->blob_len;
            e->bytes = e->blob_len;
            e->reinflate = 0;
            e->state = COMPRESSED;
        } else {
            discard_idx(c, idx);
        }
        if (still_wanted && c->notify) c->notify(c->notify_ctx);
        return;
    }
    if (!image.rgba) {
        free(blob);
        free(e->blob);
        e->blob = NULL; e->blob_len = 0; e->blob_alpha = 0;
        c->bytes -= e->bytes;
        e->bytes = 0;
        e->image = image;
        e->reinflate = 0;
        e->hit_src = 0;
        e->state = NONE;
        if (c->notify) c->notify(c->notify_ctx);
        return;
    }
    size_t cap = c->icons ? THUMBS_MEMORY_CAP / 2 : THUMBS_MEMORY_CAP;
    size_t rgba_bytes = (size_t)image.width * (size_t)image.height * 4;
    size_t blen = blob ? blob_len : (e->blob ? e->blob_len : 0);
    size_t total = rgba_bytes + blen;
    if (!evict_to_fit(c, c->bytes - e->bytes, total, false, cap, idx)) {
        /* Drop compressed blob if combined RGBA + blob still exceeds strict cap. */
        free(blob); blob = NULL;
        free(e->blob); e->blob = NULL; e->blob_len = 0; e->blob_alpha = 0;
        total = rgba_bytes;
    }
    if (blob) {
        free(e->blob);
        e->blob = blob;
        e->blob_len = blob_len;
        e->blob_alpha = blob_alpha;
    }
    if (c->bytes - e->bytes + total > cap) {
        free((void *)image.rgba);
        discard_idx(c, idx);
        return;
    }
    c->bytes = c->bytes - e->bytes + total;
    e->bytes = total;
    e->image = image;
    e->hit_src = hit_src;
    e->reinflate = 0;
    e->state = READY;
    if (c->notify) c->notify(c->notify_ctx);
}

static TH_NOINLINE bool disk_try_load(thumbs_cache *c, IWICImagingFactory **pfac, const wchar_t *wpath,
                          uint64_t *pfsize, uint64_t mtime, int sz, uint64_t *h1, uint64_t *h2,
                          thumbs_icon_image *image, unsigned char **blob_out, uint32_t *len_out, uint8_t *alpha_out) {
    if (!c->disk.enabled) return false;
    if (!*pfsize) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad))
            *pfsize = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    }
    disk_key128(wpath, *pfsize, mtime, sz, h1, h2);
    unsigned char *blob = disk_get(&c->disk, *h1, *h2, len_out, alpha_out);
    if (!blob) return false;
    if (wic_fac(pfac) && wic_decode_blob(*pfac, blob, *len_out, image)) {
        *blob_out = blob;
        return true;
    }
    free(blob);
    *len_out = 0;
    return false;
}

static TH_NOINLINE unsigned char *disk_encode_put(thumbs_cache *c, IWICImagingFactory **pfac,
                                      const thumbs_icon_image *image, uint8_t alpha,
                                      uint64_t h1, uint64_t h2, uint32_t *len_out) {
    unsigned char *blob = wic_fac(pfac) ? wic_encode_blob(*pfac, image->rgba, image->width, image->height, alpha, len_out) : NULL;
    if (c->disk.enabled && blob && *len_out)
        disk_put(&c->disk, h1, h2, image->width, image->height, blob, *len_out, alpha);
    return blob;
}

static unsigned __stdcall wic_worker(void *arg) {
    crash_thread_init();
    thumbs_cache *c = (thumbs_cache *)arg;
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory *fac = NULL;
    if (SUCCEEDED(com)) wic_fac(&fac);

    wchar_t *wbuf = (wchar_t *)malloc((32768 + 8) * sizeof(wchar_t));
    for (;;) {
        int idx = -1;
        EnterCriticalSection(&c->lock);
        while (!c->stop) {
            for (int p = 2; p >= 0; --p) {
                idx = q_pop(c, &c->q[p]);
                if (idx >= 0) break;
            }
            if (idx >= 0) break;
            SleepConditionVariableCS(&c->cv_wic, &c->lock, INFINITE);
        }
        if (c->stop || idx < 0) { LeaveCriticalSection(&c->lock); break; }
        thumb_entry *e = &c->entries[idx];
        e->state = RUNNING;
        InterlockedExchange(&e->cancel, 0);
        --c->queued;
        ++c->running;
        int sz = e->size;
        uint64_t mtime = e->mtime, fsize = e->file_size;
        uint8_t reinflate = e->reinflate;
        unsigned char *existing_blob = e->blob;
        uint32_t existing_len = e->blob_len;
        wchar_t *wpath = NULL;
        int wlen = wbuf ? make_long_wpath(e->path, wbuf, &wpath) : 0;
        LeaveCriticalSection(&c->lock);

        thumbs_icon_image image = {0};
        unsigned char *new_blob = NULL;
        uint32_t new_len = 0;
        uint8_t new_alpha = 0, hit_src = 0;
        bool need_shell = false;
        bool cancelled = false;

        if (reinflate && existing_blob && existing_len) {
            if (wic_decode_blob(fac, existing_blob, existing_len, &image)) hit_src = 1;
        } else if (wlen > 1 && fac) {
            uint64_t h1 = 0, h2 = 0;
            if (disk_try_load(c, &fac, wpath, &fsize, mtime, sz, &h1, &h2, &image, &new_blob, &new_len, &new_alpha)) {
                hit_src = 2;
            } else {
                uint64_t actual_sz = fsize;
                int wr = wic_decode_file(fac, wpath, sz, &e->cancel, &image, &new_alpha, &actual_sz);
                if (wr == 1 && image.rgba) {
                    if (actual_sz && actual_sz != fsize) {
                        fsize = actual_sz;
                        if (c->disk.enabled) disk_key128(wpath, fsize, mtime, sz, &h1, &h2);
                    }
                    new_blob = disk_encode_put(c, &fac, &image, new_alpha, h1, h2, &new_len);
                } else if (wr == 0) {
                    need_shell = true;
                } else if (wr == -1) {
                    cancelled = true;
                } /* wr == -2: file missing -> publish THUMBS_NONE */
            }
        } else if (wlen > 1) {
            need_shell = true;
        }

        EnterCriticalSection(&c->lock);
        if (need_shell && !c->stop && !InterlockedCompareExchange(&e->cancel, 0, 0) && e->generation == c->generation) {
            --c->running;
            e->state = SHELL_QUEUED;
            dl_push(c, &c->q[3], idx, 1);
            ++c->queued;
            ensure_shell_worker_locked(c);
            WakeConditionVariable(&c->cv_shell);
        } else {
            finish_thumb_locked(c, idx, image, new_blob, new_len, new_alpha, hit_src, cancelled);
        }
        LeaveCriticalSection(&c->lock);
    }

    free(wbuf);
    REL(fac);
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

static bool is_shell_only_ext_u8(const char *path) {
    const char *slash = strrchr(path, '\\');
    const char *dot = strrchr(slash ? slash + 1 : path, '.');
    if (!dot || !dot[1]) return false;
    for (const char *p = "pdf\0svg\0mp4\0mkv\0avi\0mov\0webm\0m4v\0wmv\0mpeg\0mpg\0m2ts\0"; *p; p += strlen(p) + 1)
        if (!_stricmp(dot + 1, p)) return true;
    return false;
}

static unsigned __stdcall shell_worker(void *arg) {
    crash_thread_init();
    thumbs_cache *c = (thumbs_cache *)arg;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IWICImagingFactory *fac = NULL;
    unsigned icon_generation = 0;
    wchar_t *wbuf = (wchar_t *)malloc((32768 + 8) * sizeof(wchar_t));

    for (;;) {
        int idx = -1;
        EnterCriticalSection(&c->lock);
        while (!c->stop) {
            idx = q_pop(c, &c->q[3]);
            if (idx >= 0) break;
            SleepConditionVariableCS(&c->cv_shell, &c->lock, INFINITE);
        }
        if (c->stop || idx < 0) { LeaveCriticalSection(&c->lock); break; }
        thumb_entry *e = &c->entries[idx];
        e->state = RUNNING;
        InterlockedExchange(&e->cancel, 0);
        --c->queued;
        ++c->running;
        int sz = e->size;
        uint64_t mtime = e->mtime, fsize = e->file_size;
        unsigned gen = e->generation;
        wchar_t *name = wbuf ? wbuf + 4 : NULL;
        int valid = name ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, e->path, -1, name, 32768) : 0;
        LeaveCriticalSection(&c->lock);

        thumbs_icon_image image = {0};
        unsigned char *new_blob = NULL;
        uint32_t new_len = 0;
        uint8_t new_alpha = 0, hit_src = 0;

        if (SUCCEEDED(com) && name) {
            if (c->icons) {
                if (gen != icon_generation) {
                    icon_generation = gen;
                    c->unassociated = -2;
                }
#ifdef DFM_TEST_WORK
                thumbs_test_before_icon_extract();
#endif
                extract_icon(c, e, name, valid, &image);
            } else if (valid) {
                uint64_t h1 = 0, h2 = 0;
                if (disk_try_load(c, &fac, name, &fsize, mtime, sz, &h1, &h2, &image, &new_blob, &new_len, &new_alpha)) {
                    hit_src = 2;
                } else {
                    image = extract_shell(name, sz);
                    if (image.rgba) {
                        size_t pbytes = (size_t)image.width * (size_t)image.height * 4;
                        for (size_t i = 3; i < pbytes; i += 4)
                            if (image.rgba[i] != 255) { new_alpha = 1; break; }
                        new_blob = disk_encode_put(c, &fac, &image, new_alpha, h1, h2, &new_len);
                    }
                }
            }
        }

        EnterCriticalSection(&c->lock);
        finish_thumb_locked(c, idx, image, new_blob, new_len, new_alpha, hit_src, false);
        LeaveCriticalSection(&c->lock);
    }

    free(wbuf);
    REL(fac);
    if (SUCCEEDED(com)) CoUninitialize();
    if (c->icons) free_cache(c);
    return 0;
}

/* ---- Cache Lifecycle & Public API ---- */

static thumbs_cache *create_cache(bool icons, void (*notify)(void *), void *ctx, const char *disk_dir) {
    int entry_cap = icons ? ICON_ENTRY_CAP : THUMB_ENTRY_CAP;
    int hash_cap = icons ? ICON_HASH_CAP : THUMB_HASH_CAP;
    size_t bytes = sizeof(thumbs_cache) + (size_t)entry_cap * sizeof(thumb_entry) + (size_t)hash_cap * sizeof(int);
    thumbs_cache *c = (thumbs_cache *)calloc(1, bytes);
    if (!c) return NULL;
    InitializeCriticalSection(&c->lock);
    /* cv_wic, cv_shell, and disk.io_lock are zero-initialized (CONDITION_VARIABLE_INIT / SRWLOCK_INIT). */
    c->icons = icons;
    c->notify = notify;
    c->notify_ctx = ctx;
    c->unassociated = -2;
    c->entry_cap = entry_cap;
    c->hash_cap = hash_cap;
    c->entries = (thumb_entry *)(c + 1);
    c->buckets = (int *)(c->entries + entry_cap);
    c->bytes = bytes;
    c->frame = 1;
    c->borrowed_idx = -1;
    c->lru = (idx_queue){ -1, -1 };
    memset(c->q, -1, sizeof c->q);
    memset(c->buckets, -1, (size_t)hash_cap * sizeof(int));
    for (int i = 0; i < entry_cap; ++i) {
        c->entries[i].hash_next = -1;
        memset(c->entries[i].link, -1, sizeof c->entries[i].link);
        c->entries[i].free_next = (i + 1 < entry_cap) ? i + 1 : -1;
    }
    c->free_head = 0;

    if (icons) {
        c->shell_thread = (HANDLE)_beginthreadex(NULL, 0, shell_worker, c, 0, NULL);
        if (!c->shell_thread) { free_cache(c); return NULL; }
    } else {
        disk_init_path(&c->disk, disk_dir);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int nw = (int)si.dwNumberOfProcessors > 1 ? (int)si.dwNumberOfProcessors - 1 : 2;
        if (nw < 2) nw = 2;
        if (nw > MAX_WIC_WORKERS) nw = MAX_WIC_WORKERS;
        for (int i = 0; i < nw; ++i) {
            HANDLE th = (HANDLE)_beginthreadex(NULL, 0, wic_worker, c, 0, NULL);
            if (!th) break;
            SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
            c->wic_threads[c->n_wic++] = th;
        }
        if (c->n_wic == 0) { free_cache(c); return NULL; }
    }
    return c;
}

thumbs_cache *thumbs_create(void) { return create_cache(false, NULL, NULL, ""); }

thumbs_cache *thumbs_create_ex(void (*notify)(void *ctx), void *ctx, const char *disk_dir) {
    return create_cache(false, notify, ctx, disk_dir);
}

thumbs_cache *thumbs_icons_create(void (*notify)(void *ctx), void *ctx) {
    return create_cache(true, notify, ctx, "");
}

void thumbs_destroy(thumbs_cache *c) {
    if (!c) return;
    bool icons = c->icons;
    thumbs_icons_close(c);
    if (!icons) {
        if (c->n_wic > 0) WaitForMultipleObjects((DWORD)c->n_wic, c->wic_threads, TRUE, INFINITE);
        if (c->shell_thread) WaitForSingleObject(c->shell_thread, INFINITE);
        free_cache(c);
    }
}

void thumbs_icons_reset(thumbs_cache *c) {
    if (!c) return;
    EnterCriticalSection(&c->lock);
    c->borrowed_idx = -1;
    ++c->generation;
    for (int i = 0; i < c->entry_cap; ++i) {
        thumb_entry *e = &c->entries[i];
        if (e->state && e->state != RUNNING) discard_idx(c, i);
        else if (e->state == RUNNING) InterlockedExchange(&e->cancel, 1);
    }
    LeaveCriticalSection(&c->lock);
}

void thumbs_icons_close(thumbs_cache *c) {
    if (!c) return;
    EnterCriticalSection(&c->lock);
    c->borrowed_idx = -1;
    c->notify = NULL;
    c->stop = 1;
    for (int i = 0; i < c->entry_cap; ++i)
        if (c->entries[i].state == RUNNING) InterlockedExchange(&c->entries[i].cancel, 1);
    WakeAllConditionVariable(&c->cv_wic);
    WakeAllConditionVariable(&c->cv_shell);
    LeaveCriticalSection(&c->lock);
}

static int enqueue_idx(thumbs_cache *c, const char *path, size_t len, int size, uint64_t mtime,
                       uint64_t file_size, const wchar_t *ext, int reserve_px, int prio,
                       thumbs_icon_source source, thumbs_icon_tier tier, uint64_t h) {
    size_t reservation = (size_t)reserve_px * (size_t)reserve_px * 4;
    size_t ext_off = ext ? (len + 2) & ~(size_t)1 : len + 1;
    size_t path_bytes = ext_off + (ext ? (wcslen(ext) + 1) * sizeof(*ext) : 0);
    size_t cap = c->icons ? THUMBS_MEMORY_CAP / 2 : THUMBS_MEMORY_CAP;
    if (!evict_to_fit(c, c->bytes, reservation + path_bytes, true, cap, -1)) return -1;
    int idx = c->free_head;
    c->free_head = c->entries[idx].free_next;
    thumb_entry *e = &c->entries[idx];
    e->path = (char *)malloc(path_bytes);
    if (!e->path) { e->free_next = c->free_head; c->free_head = idx; return -1; }
    memcpy(e->path, path, len + 1);
    if (ext) e->ext = (const wchar_t *)memcpy(e->path + ext_off, ext, path_bytes - ext_off);
    e->path_bytes = path_bytes;
    e->bytes = reservation;
    e->mtime = mtime;
    e->file_size = file_size;
    e->size = size;
    e->prio = prio;
    e->source = source;
    e->tier = tier;
    e->hash = h;
    e->generation = c->generation;
    e->frame = c->frame;
    e->state = QUEUED;
    InterlockedExchange(&e->cancel, 0);
    c->bytes += reservation + path_bytes;
    ++c->queued;
    hash_insert(c, idx);
    dl_push(c, &c->lru, idx, 0);
    lru_touch(c, idx);
    if (c->icons || is_shell_only_ext_u8(path)) {
        if (!c->icons) { e->state = SHELL_QUEUED; ensure_shell_worker_locked(c); }
        dl_push(c, &c->q[3], idx, 1);
        WakeConditionVariable(&c->cv_shell);
    } else {
        dl_push(c, &c->q[prio], idx, 1);
        WakeConditionVariable(&c->cv_wic);
    }
    return idx;
}

int thumbs_request_ex(thumbs_cache *c, const char *path, int size, uint64_t mtime,
                      uint64_t file_size, int priority) {
    if (!c || c->icons || !path || !*path || size < 1 || size > 1024) return 0;
    if (priority < THUMBS_PRIO_OVERSCAN) priority = THUMBS_PRIO_OVERSCAN;
    if (priority > THUMBS_PRIO_VISIBLE) priority = THUMBS_PRIO_VISIBLE;
    size_t len = strnlen(path, PATH_BYTES_LIMIT);
    if (len == PATH_BYTES_LIMIT || !TryEnterCriticalSection(&c->lock)) return 0;
    uint64_t h = 0;
    int idx = find_idx(c, path, size, mtime, 0, 0, NULL, &h);
    if (idx >= 0 && file_size && c->entries[idx].file_size && c->entries[idx].file_size != file_size) {
        if (c->entries[idx].state == RUNNING) {
            InterlockedExchange(&c->entries[idx].cancel, 1);
            LeaveCriticalSection(&c->lock);
            return 0;
        }
        if (idx == c->borrowed_idx) c->borrowed_idx = -1;
        discard_idx(c, idx);
        idx = -1;
    }
    if (idx >= 0) {
        thumb_entry *e = &c->entries[idx];
        lru_touch(c, idx);
        e->frame = c->frame;
        if (file_size && !e->file_size) e->file_size = file_size;
        if (e->state == RUNNING) {
            InterlockedExchange(&e->cancel, 0);
        } else if (e->state == QUEUED && priority > e->prio) {
            dl_unlink(c, &c->q[e->prio], idx, 1);
            e->prio = priority;
            dl_push(c, &c->q[priority], idx, 1);
            WakeConditionVariable(&c->cv_wic);
        } else if (e->state == COMPRESSED) {
            /* Re-inflate from compressed RAM blob with zero disk I/O. */
            if (c->queued < THUMBS_QUEUE_CAP || evict_queued_lower(c, priority)) {
                size_t resv = (size_t)e->image.width * (size_t)e->image.height * 4;
                if (!resv) resv = (size_t)size * (size_t)size * 4;
                if (evict_to_fit(c, c->bytes, resv, false, THUMBS_MEMORY_CAP, idx)) {
                    c->bytes += resv;
                    e->bytes += resv;
                    e->prio = priority;
                    e->reinflate = 1;
                    e->state = QUEUED;
                    InterlockedExchange(&e->cancel, 0);
                    ++c->queued;
                    dl_push(c, &c->q[priority], idx, 1);
                    WakeConditionVariable(&c->cv_wic);
                }
            }
            if (e->state == COMPRESSED) {
                LeaveCriticalSection(&c->lock);
                return 0;
            }
        }
    } else {
        if (c->queued >= THUMBS_QUEUE_CAP && !evict_queued_lower(c, priority)) {
            LeaveCriticalSection(&c->lock);
            return 0;
        }
        idx = enqueue_idx(c, path, len, size, mtime, file_size, NULL, size, priority, 0, 0, h);
    }
    LeaveCriticalSection(&c->lock);
    return idx >= 0;
}

int thumbs_request(thumbs_cache *c, const char *path, int size, uint64_t mtime) {
    return thumbs_request_ex(c, path, size, mtime, 0, THUMBS_PRIO_VISIBLE);
}

thumbs_result thumbs_get(thumbs_cache *c, const char *path, int size, uint64_t mtime, thumbs_image *out) {
    thumbs_result result = THUMBS_MISSING;
    if (out) memset(out, 0, sizeof(*out));
    if (!c || !path || !out) return result;
    if (!TryEnterCriticalSection(&c->lock)) return THUMBS_MISSING;
    c->borrowed_idx = -1;
    int idx = find_idx(c, path, size, mtime, 0, 0, NULL, NULL);
    if (idx >= 0) {
        thumb_entry *e = &c->entries[idx];
        lru_touch(c, idx);
        if (e->state == READY) {
            c->borrowed_idx = idx;
            result = THUMBS_READY;
            *out = (thumbs_image){ e->image.rgba, e->image.width, e->image.height, e->hit_src };
        } else if (e->state == NONE) {
            result = THUMBS_NONE;
        } else if (e->state != COMPRESSED) {
            result = THUMBS_PENDING;
        }
    }
    LeaveCriticalSection(&c->lock);
    return result;
}

void thumbs_consumed(thumbs_cache *c, const char *path, int size, uint64_t mtime) {
    if (!c) return;
    EnterCriticalSection(&c->lock);
    c->borrowed_idx = -1;
    if (!c->icons && path) {
        int idx = find_idx(c, path, size, mtime, 0, 0, NULL, NULL);
        if (idx >= 0) {
            thumb_entry *e = &c->entries[idx];
            if (e->state == READY && e->image.rgba && e->blob && e->blob_len) {
                size_t rgba_bytes = (size_t)e->image.width * (size_t)e->image.height * 4;
                free((void *)e->image.rgba);
                e->image.rgba = NULL;
                if (e->bytes >= rgba_bytes) {
                    e->bytes -= rgba_bytes;
                    c->bytes -= rgba_bytes;
                }
                e->state = COMPRESSED;
            }
        }
    }
    LeaveCriticalSection(&c->lock);
}

thumbs_result thumbs_icon_lookup(thumbs_cache *c, const thumbs_icon_key *key, thumbs_icon_image *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!c || !c->icons || !key || !out || !key->ext || (unsigned)key->source > THUMBS_ICON_TRASH ||
        (unsigned)key->tier > THUMBS_ICON_JUMBO) return THUMBS_NONE;
    const char *suffix = key->ext + (*key->ext == '.');
    bool assoc = key->source == THUMBS_ICON_ASSOC;
    if ((!*suffix && assoc) || strpbrk(suffix, "\\/:")) return THUMBS_NONE;
    wchar_t ext[MAX_PATH];
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, suffix, -1, ext + 1, MAX_PATH - 1);
    if (!chars) return THUMBS_NONE;
    ext[0] = *suffix ? L'.' : 0;
    CharLowerBuffW(ext + 1, (DWORD)(chars - 1));
    const char *path = !assoc && key->path ? key->path : "";
    size_t len = strnlen(path, PATH_BYTES_LIMIT);
    if (len == PATH_BYTES_LIMIT) return THUMBS_NONE;
    int size = key->target_px < 16 ? 16 : key->target_px > 256 ? 256 : key->target_px;
    uint64_t stamp = assoc ? 0 : key->stamp;
    if (!TryEnterCriticalSection(&c->lock)) return THUMBS_MISSING;
    c->borrowed_idx = -1;
    uint64_t h = 0;
    int idx = find_idx(c, path, size, stamp, key->source, key->tier, ext, &h);
    if (idx < 0 && c->queued < THUMBS_QUEUE_CAP) {
        static const int tier_px[4] = { 32, 48, 64, 256 };
        idx = enqueue_idx(c, path, len, size, stamp, 0, ext, tier_px[key->tier], THUMBS_PRIO_VISIBLE, key->source, key->tier, h);
    }
    thumbs_result result = THUMBS_MISSING;
    if (idx >= 0) {
        thumb_entry *e = &c->entries[idx];
        lru_touch(c, idx);
        e->frame = c->frame;
        InterlockedExchange(&e->cancel, 0);
        result = e->state == READY ? THUMBS_READY : e->state == NONE ? THUMBS_NONE : THUMBS_PENDING;
        if (result == THUMBS_READY) { c->borrowed_idx = idx; *out = e->image; }
    }
    LeaveCriticalSection(&c->lock);
    return result;
}

int thumbs_drop_unrequested(thumbs_cache *c) {
    if (!c || !TryEnterCriticalSection(&c->lock)) return 0;
    c->borrowed_idx = -1;
    /* Drop unrequested queued items directly from our O(1) priority queues. */
    for (int p = 0; p < 4; ++p) {
        for (int idx = c->q[p].head; idx >= 0; ) {
            int next = c->entries[idx].link[1][1];
            if (c->entries[idx].frame != c->frame) restore_or_discard(c, idx);
            idx = next;
        }
    }
    /* Cancel any running items that scrolled off screen. */
    if (c->running) {
        unsigned seen = 0;
        for (int idx = c->lru.tail; idx >= 0 && seen < c->running; idx = c->entries[idx].link[0][0]) {
            thumb_entry *e = &c->entries[idx];
            if (e->state == RUNNING) {
                if (e->frame != c->frame) InterlockedExchange(&e->cancel, 1);
                ++seen;
            }
        }
    }
    ++c->frame;
    LeaveCriticalSection(&c->lock);
    return 1;
}

int thumbs_get_stats(thumbs_cache *c, thumbs_stats *out) {
    if (!c || !out || !TryEnterCriticalSection(&c->lock)) return 0;
    memset(out, 0, sizeof(*out));
    out->bytes = c->bytes;
    out->queued = c->queued;
    out->running = c->running;
    out->workers = c->icons ? 1u : (unsigned)c->n_wic;
    for (int idx = c->lru.head; idx >= 0; idx = c->entries[idx].link[0][1]) {
        int st = c->entries[idx].state;
        if (st == READY || st == NONE || st == COMPRESSED) ++out->cached;
    }
    LeaveCriticalSection(&c->lock);
    return 1;
}
