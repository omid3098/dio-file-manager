#define COBJMACROS
#include "preview_core.h"
#include <dbt.h>
#include <stdlib.h>

/* Clones hold the root alive. Only the root owns data, device registration
 * and file. Each cursor issues positioned I/O with its own completion event. */
typedef struct reader {
    IStream stream;
    LONG refs;
    struct reader *root;
    uint64_t pos, size;
    SRWLOCK lock;
    HANDLE file;
    HDEVNOTIFY device;
    BYTE *data;
    volatile LONG cancelled;
} reader;

static ULONG STDMETHODCALLTYPE retain(IStream *s) { return InterlockedIncrement(&((reader *)s)->refs); }
static HRESULT STDMETHODCALLTYPE query(IStream *s, REFIID id, void **out) {
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(id, &IID_IUnknown) && !IsEqualIID(id, &IID_IStream) && !IsEqualIID(id, &IID_ISequentialStream))
        return E_NOINTERFACE;
    *out = s; retain(s); return S_OK;
}
void preview_cancel(IStream *s) {
    if (!s) return;
    reader *r = ((reader *)s)->root;
    InterlockedExchange(&r->cancelled, 1);
    AcquireSRWLockExclusive(&r->lock);
    if (r->file) {
        CancelIoEx(r->file, NULL);
        CloseHandle(r->file);
        r->file = NULL;
    }
    HDEVNOTIFY d = r->device;
    r->device = NULL;
    ReleaseSRWLockExclusive(&r->lock);
    if (d) UnregisterDeviceNotification(d);
}
static ULONG STDMETHODCALLTYPE release(IStream *s) {
    reader *a = (reader *)s;
    LONG n = InterlockedDecrement(&a->refs);
    if (!n) {
        if (a == a->root) { preview_cancel(s); free(a->data); }
        else release(&a->root->stream);
        free(a);
    }
    return n;
}
static HRESULT STDMETHODCALLTYPE read_bytes(IStream *s, void *p, ULONG count, ULONG *got) {
    reader *a = (reader *)s, *r = a->root;
    if (got) *got = 0;
    if (r->cancelled) return STG_E_REVERTED;
    uint64_t left = a->pos < r->size ? r->size - a->pos : 0;
    DWORD n = left < count ? (DWORD)left : count;
    if (!n) return count ? S_FALSE : S_OK;
    if (!p) return E_POINTER;
    if (r->data) memcpy(p, r->data + a->pos, n);
    else {
        OVERLAPPED ov = {0};
        ov.Offset = (DWORD)a->pos;
        ov.OffsetHigh = (DWORD)(a->pos >> 32);
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!ov.hEvent) return E_OUTOFMEMORY;
        AcquireSRWLockShared(&r->lock);
        BOOL ok = r->file && ReadFile(r->file, p, n, NULL, &ov);
        if (!ok && r->file && GetLastError() == ERROR_IO_PENDING) {
            ReleaseSRWLockShared(&r->lock);
            WaitForSingleObject(ov.hEvent, INFINITE);
            AcquireSRWLockShared(&r->lock);
            ok = r->file != NULL;
        }
        if (ok) ok = GetOverlappedResult(r->file, &ov, &n, FALSE);
        ReleaseSRWLockShared(&r->lock);
        CloseHandle(ov.hEvent);
        if (!ok) return STG_E_READFAULT;
    }
    a->pos += n;
    if (got) *got = n;
    return n == count ? S_OK : S_FALSE;
}
uint64_t preview_bytes(IStream *s) { return ((reader *)s)->root->size; }
static HRESULT STDMETHODCALLTYPE seek(IStream *s, LARGE_INTEGER offset, DWORD from, ULARGE_INTEGER *pos) {
    reader *a = (reader *)s;
    uint64_t base = from == STREAM_SEEK_SET ? 0 : from == STREAM_SEEK_CUR ? a->pos : preview_bytes(s);
    uint64_t next = base + offset.QuadPart;
    if (from > STREAM_SEEK_END || next > INT64_MAX) return STG_E_INVALIDFUNCTION;
    a->pos = next;
    if (pos) pos->QuadPart = next;
    return S_OK;
}
bool preview_at(IStream *s, uint64_t pos, void *data, ULONG bytes) {
    LARGE_INTEGER at;
    at.QuadPart = pos;
    return seek(s, at, STREAM_SEEK_SET, NULL) == S_OK && read_bytes(s, data, bytes, NULL) == S_OK;
}
static HRESULT STDMETHODCALLTYPE stat_stream(IStream *s, STATSTG *st, DWORD flags) {
    (void)flags;
    if (!st) return E_POINTER;
    memset(st, 0, sizeof *st);
    st->type = STGTY_STREAM;
    st->cbSize.QuadPart = preview_bytes(s);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE clone(IStream *s, IStream **out) {
    if (!out) return E_POINTER;
    reader *a = (reader *)s, *b = (reader *)(*out = preview_stream());
    if (!b) return E_OUTOFMEMORY;
    b->root = a->root;
    retain(&b->root->stream);
    b->pos = a->pos;
    return S_OK;
}
#pragma warning(push)
#pragma warning(disable:4100)
static HRESULT STDMETHODCALLTYPE ro_write(IStream *s,const void *p,ULONG n,ULONG *got) { return STG_E_ACCESSDENIED; }
static HRESULT STDMETHODCALLTYPE ro_size(IStream *s,ULARGE_INTEGER n) { return STG_E_ACCESSDENIED; }
static HRESULT STDMETHODCALLTYPE ro_copy(IStream *s,IStream *d,ULARGE_INTEGER n,ULARGE_INTEGER *a,ULARGE_INTEGER *b) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ro_commit(IStream *s,DWORD f) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ro_revert(IStream *s) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ro_lock(IStream *s,ULARGE_INTEGER a,ULARGE_INTEGER b,DWORD f) { return E_NOTIMPL; }
#pragma warning(pop)
IStream *preview_stream(void) {
    static IStreamVtbl vt = {query, retain, release, read_bytes, ro_write, seek, ro_size, ro_copy,
                              ro_commit, ro_revert, ro_lock, ro_lock, stat_stream, clone};
    reader *a = calloc(1, sizeof *a);
    if (a) { a->stream.lpVtbl = &vt; a->refs = 1; a->root = a; }
    return (IStream *)a;
}
bool preview_read_open(IStream *s, const char *path, HWND notify) {
    reader *a = (reader *)s;
    wchar_t file[FS_WPATH_MAX];
    if (!a || a->cancelled || !fs_u8_to_w_long(path, file, FS_WPATH_MAX)) return false;
    HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size)) { CloseHandle(h); return false; }
    a->size = size.QuadPart;
    AcquireSRWLockExclusive(&a->lock);
    if (a->cancelled) { ReleaseSRWLockExclusive(&a->lock); CloseHandle(h); return false; }
    a->file = h;
    if (notify && a->size > PREVIEW_LIMIT) {
        DEV_BROADCAST_HANDLE f = {sizeof f, DBT_DEVTYP_HANDLE, 0, h};
        a->device = RegisterDeviceNotificationW(notify, &f, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    ReleaseSRWLockExclusive(&a->lock);
    if (a->size <= PREVIEW_LIMIT) {
        BYTE *data = malloc((size_t)a->size + 1);
        if (!data || !preview_at(s, 0, data, (ULONG)a->size)) { free(data); return false; }
        a->data = data; a->pos = 0;
        AcquireSRWLockExclusive(&a->lock);
        if (a->file) CloseHandle(a->file);
        a->file = NULL;
        ReleaseSRWLockExclusive(&a->lock);
    }
    return !a->cancelled;
}

static char *utf8(const wchar_t *ws, int n) {
    int len = WideCharToMultiByte(CP_UTF8, 0, ws, n, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)len + 1);
    if (s) {
        WideCharToMultiByte(CP_UTF8, 0, ws, n, s, len, NULL, NULL);
        s[len] = 0;
    }
    return s;
}
static char *convert(const char *p, int n, UINT cp) {
    wchar_t *tmp = malloc(((size_t)n + 1) * sizeof *tmp);
    if (!tmp) return NULL;
    int count = MultiByteToWideChar(cp, 0, p, n, tmp, n);
    char *result = utf8(tmp, count);
    free(tmp);
    return result;
}
bool preview_read_text(IStream *s, preview_text *t) {
    uint64_t size = preview_bytes(s);
    t->truncated = size > PREVIEW_LIMIT;
    int n = t->truncated ? PREVIEW_LIMIT : (int)size;
    char *p = malloc((size_t)n + 1);
    if (!p || !preview_at(s, 0, p, n)) { free(p); return false; }
    p[n] = 0;
    if (n >= 2 && (!memcmp(p, "\xff\xfe", 2) || !memcmp(p, "\xfe\xff", 2))) {
        bool be = (BYTE)p[0] == 0xfe;
        wchar_t *w = (wchar_t *)p + 1;
        n = n / 2 - 1;
        if (be) for (int i = 0; i < n; ++i) w[i] = _byteswap_ushort(w[i]);
        if (t->truncated && n && IS_HIGH_SURROGATE(w[n-1])) --n;
        t->encoding = be ? "UTF-16 BE" : "UTF-16 LE";
        t->text = utf8(w, n);
        free(p);
    } else {
        int sniff = n > 8192 ? 8192 : n, controls = 0;
        for (int i = 0; i < sniff; ++i) {
            BYTE c = p[i];
            if (!c) { free(p); return false; }
            if ((c < 32 && (c < 9 || c > 13)) || c == 127) ++controls;
        }
        if (controls * 10 > sniff) { free(p); return false; }
        if (t->truncated) {
            int k = n - 1;
            while (k && (p[k] & 0xc0) == 0x80) --k;
            BYTE c = p[k];
            if (n - k < (c >= 240 ? 4 : c >= 224 ? 3 : c >= 192 ? 2 : 1)) p[n = k] = 0;
        }
        if (!n || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, n, NULL, 0)) {
            if (n >= 3 && !memcmp(p, "\xef\xbb\xbf", 3)) memmove(p, p+3, n-2);
            t->encoding = "UTF-8"; t->text = p;
        } else {
            t->encoding = "ANSI"; t->text = convert(p, n, CP_ACP); free(p);
        }
    }
    return t->text != NULL;
}

/* Determine base direction once per logical line. CTYPE2 skips weak digits,
 * punctuation and spaces, including before the first Persian letter. */
static bool rtl_line(const char *s, int n) {
    for (int i = 0; i < n;) {
        unsigned char c = s[i];
        if (c < 128) {
            if ((c | 32) >= 'a' && (c | 32) <= 'z') return false;
            ++i;
            continue;
        }
        wchar_t w;
        int k = 1;
        while (i+k < n && (s[i+k] & 0xc0) == 0x80) ++k;
        WORD kind;
        if (MultiByteToWideChar(CP_UTF8, 0, s+i, k, &w, 1) && GetStringTypeW(CT_CTYPE2, &w, 1, &kind)) {
            if (kind == C2_RIGHTTOLEFT) return true;
            if (kind == C2_LEFTTORIGHT) break;
        }
        i += k;
    }
    return false;
}
bool preview_wrap(preview_text *t, float width, float (*advance)(const char *, int)) {
    const char *p = t->text;
    int capacity = 0;
    free(t->rows); t->rows = NULL; t->count = t->lines = 0;
    for (int i = 0; p[i];) {
        int end = i + (int)strcspn(p+i, "\r\n");
        bool rtl = rtl_line(p+i, end-i);
        int number = ++t->lines;
        do {
            float x = 0;
            int start = i, word = i;
            while (i < end) {
                int next = i+1;
                while (next < end && (p[next] & 0xc0) == 0x80) ++next;
                x += advance(p+i, next-i);
                if (x > width && i > start) { if (word > start) i = word; break; }
                if (p[i] == ' ' || p[i] == '\t') word = next;
                i = next;
            }
            if (t->count == capacity) {
                capacity = capacity ? capacity*2 : 128;
                visual_row *rows = realloc(t->rows, capacity*sizeof *rows);
                if (!rows) return false;
                t->rows = rows;
            }
            t->rows[t->count++] = (visual_row){start, i, number, rtl};
            number = 0;
        } while (i < end);
        if (p[i] == '\r') ++i;
        if (p[i] == '\n') ++i;
    }
    return true;
}
/* ZIP is little endian, like Windows x64. Keep only the tail, a sliding
 * window of directory bytes and the first 500 names. Never open members. */
static unsigned u16(const BYTE *p) { return p[0] | p[1]<<8; }
static DWORD u32(const BYTE *p) { DWORD v; memcpy(&v,p,4); return v; }
static uint64_t u64(const BYTE *p) { uint64_t v; memcpy(&v,p,8); return v; }
void preview_free_zip(preview_zip *z) {
    for (int i=0; i<ZIP_ROWS; ++i) free(z->rows[i].name);
}
static bool directory(IStream *s, preview_zip *z, BYTE *b) {
    uint64_t size = preview_bytes(s);
    int len = size > 65557 ? 65557 : (int)size;
    if (len < 22 || !preview_at(s, size-len, b, len)) return false;
    int i = len-22;
    while (i >= 0 && (u32(b+i) != 0x06054b50 || i+22+(int)u16(b+i+20) != len)) --i;
    if (i < 0 || u32(b+i+4) || u16(b+i+8)!=u16(b+i+10)) return false;
    uint64_t end = size-len+i, count = u16(b+i+10), bytes = u32(b+i+12), pos = u32(b+i+16);
    /* A classic ZIP can have exactly 65,535 members without a ZIP64 locator. */
    if ((count == 65535 || bytes == UINT32_MAX || pos == UINT32_MAX) &&
        end >= 76 && preview_at(s,end-20,b,20) && u32(b)==0x07064b50) {
        if (u32(b+4) || u32(b+16)!=1) return false;
        uint64_t at = u64(b+8);
        if (at > end-76 || !preview_at(s,at,b,56) || u32(b)!=0x06064b50 ||
            u64(b+4)<44 || u64(b+4)>end-32-at || u64(b+16) || u64(b+24)!=u64(b+32)) return false;
        end=at; count=u64(b+32); bytes=u64(b+40); pos=u64(b+48);
    }
    else if (bytes == UINT32_MAX || pos == UINT32_MAX) return false;
    if (pos > end || bytes > end-pos || count > bytes/46) return false;
    end = pos+bytes;
    uint64_t base = pos, loaded = pos;
    for (uint64_t k=0; k<count; ++k) {
        if (end-pos < 46) return false;
        if (loaded < pos || loaded-pos < 46) {
            base = pos; loaded = end-pos > 131116 ? pos+131116 : end;
            if (!preview_at(s,pos,b,(ULONG)(loaded-pos))) return false;
        }
        BYTE *h = b+(pos-base);
        if (u32(h)!=0x02014b50) return false;
        unsigned n=u16(h+28), extra=u16(h+30), span=46+n+extra+u16(h+32), flags=u16(h+8);
        uint64_t uncompressed=u32(h+24);
        if (!n || span>end-pos) return false;
        if (loaded-pos < 46+n+extra) {
            base = pos; loaded = pos+46+n+extra;
            if (!preview_at(s,pos,b,46+n+extra)) return false;
            h = b;
        }
        if (uncompressed == UINT32_MAX) {
            BYTE *x=h+46+n;
            while (extra>=4 && u16(x)!=1) {
                unsigned skip=4+u16(x+2);
                if (skip>extra) return false;
                x+=skip; extra-=skip;
            }
            if (extra<12 || u16(x+2)<8 || u16(x+2)>extra-4) return false;
            uncompressed=u64(x+4);
        }
        if (UINT64_MAX-z->bytes < uncompressed) return false;
        z->bytes+=uncompressed;
        bool folder=h[46+n-1]=='/';
        z->folders+=folder;
        if (k < ZIP_ROWS) {
            zip_row *row=&z->rows[k];
            const char *name=(const char *)h+46;
            if (memchr(name,0,n)) return false;
            /* Bound conversion work, allowing a full final UTF-8 sequence.
             * CP437 and replacement characters can expand during conversion. */
            if (n>FS_NAME_BYTES+2) n=FS_NAME_BYTES+2;
            row->name=convert(name,n,(flags & 2048) ? CP_UTF8 : 437);
            if (!row->name) return false;
            if (strlen(row->name)>=FS_NAME_BYTES) {
                n=FS_NAME_BYTES-1;
                while ((row->name[n]&0xc0)==0x80) --n;
                row->name[n]=0;
            }
            row->size=uncompressed; row->folder=folder;
        }
        pos+=span;
    }
    z->count=count;
    return pos==end;
}
bool preview_read_zip(IStream *s, preview_zip *z) {
    BYTE *b=malloc(131116);
    bool ok=b && directory(s,z,b);
    free(b);
    return ok;
}
