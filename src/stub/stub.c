/* Minimal W^X in-place PE32+ section decompressor stub (x64, CRT-less, position-independent). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

#define STUB_MAGIC 0x504B4D4644425453ULL /* "STBDFMKP" */
#define MAX_PACK_SECS 4
#define NUM_STREAMS 4

typedef struct {
    uint32_t comp_rva;
    uint32_t comp_size;
    uint32_t raw_size;
    uint32_t props;
} stream_desc;

typedef struct {
    uint32_t rva;
    uint32_t raw_size;
    uint32_t virt_size;
    uint32_t prot_flags; /* low 16: Win32 PAGE_*, bit 16: x64 unfilter, bit 17: pdata undelta */
} pack_sec;

typedef struct {
    uint64_t    magic;
    uint32_t    desc_rva;
    uint32_t    iat_rva;
    uint32_t    oep_rva;
    uint32_t    sec_count;
    uint64_t    orig_image_base;
    uint32_t    rw_span;          /* contiguous virtual span from secs[0].rva through last packed section */
    uint32_t    orig_reloc_off;   /* inside stream 3 */
    uint32_t    orig_reloc_size;
    uint32_t    compact_imp_off;  /* inside stream 3 */
    uint32_t    compact_imp_size;
    uint32_t    pdata_off;        /* inside stream 1 */
    uint32_t    pdata_count;
    uint32_t    s32_off[7];       /* inside stream 1: call, jmp, jcc, iat, rip, disp32, imm32 */
    uint32_t    s8_off[3];        /* inside stream 2: disp8, imm8, rel8 */
    stream_desc streams[NUM_STREAMS]; /* 0: text_main, 1: s32+pdata, 2: s8, 3: tbl+rdata+data+reloc+imp */
    pack_sec    secs[MAX_PACK_SECS];
} stub_desc;

/* Placed in custom read-only section merged into .text: non-const/non-volatile avoids constant folding and __volatile_metadata. */
#pragma section(".stbd", read)
__declspec(allocate(".stbd")) stub_desc g_desc = { STUB_MAGIC };

typedef HMODULE (WINAPI *fn_LoadLibraryA)(LPCSTR);
typedef FARPROC (WINAPI *fn_GetProcAddress)(HMODULE, LPCSTR);
typedef BOOL    (WINAPI *fn_VirtualProtect)(LPVOID, SIZE_T, DWORD, PDWORD);
typedef LPVOID  (WINAPI *fn_VirtualAlloc)(LPVOID, SIZE_T, DWORD, DWORD);
typedef BOOL    (WINAPI *fn_VirtualFree)(LPVOID, SIZE_T, DWORD);
typedef BOOL    (WINAPI *fn_FlushInstructionCache)(HANDLE, LPCVOID, SIZE_T);
typedef VOID    (WINAPI *fn_ExitProcess)(UINT);
typedef HANDLE  (WINAPI *fn_CreateThread)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
typedef DWORD   (WINAPI *fn_WaitForSingleObject)(HANDLE, DWORD);
typedef BOOL    (WINAPI *fn_CloseHandle)(HANDLE);

typedef struct {
    const uint8_t *src;
    const uint8_t *src_end;
    uint32_t range;
    uint32_t code;
} rc_t;

static __forceinline void rc_norm(rc_t *rc) {
    if (rc->range < 0x01000000U) {
        rc->range <<= 8;
        rc->code = (rc->code << 8) | (rc->src < rc->src_end ? *rc->src++ : 0U);
    }
}
static __forceinline uint16_t rd_le16(const uint8_t *p) { return *(const uint16_t *)p; }
static __forceinline uint32_t rd_le32(const uint8_t *p) { return *(const uint32_t *)p; }
static __forceinline void wr_le32(uint8_t *p, uint32_t v) { *(uint32_t *)p = v; }
static __forceinline uint32_t rd_be32(const uint8_t *p) {
    uint32_t v = *(const uint32_t *)p;
    return (v >> 24) | ((v >> 8) & 0xFF00U) | ((v << 8) & 0xFF0000U) | (v << 24);
}
static __forceinline uint32_t unzz32(uint32_t v) { return (v >> 1) ^ (0U - (v & 1U)); }

static __declspec(noinline) int rc_bit(rc_t *rc, uint16_t *p) {
    rc_norm(rc);
    uint32_t bound = (rc->range >> 11) * (*p);
    if (rc->code < bound) {
        rc->range = bound;
        *p = (uint16_t)(*p + ((2048 - *p) >> 5));
        return 0;
    }
    rc->range -= bound;
    rc->code -= bound;
    *p = (uint16_t)(*p - (*p >> 5));
    return 1;
}

static __declspec(noinline) uint32_t rc_tree(rc_t *rc, uint16_t *probs, int bits, int rev) {
    uint32_t m = 1, sym = 0;
    uint32_t range = rc->range, code = rc->code;
    const uint8_t *src = rc->src, *src_end = rc->src_end;
    for (int i = 0; i < bits; i++) {
        if (range < 0x01000000U) { range <<= 8; code = (code << 8) | (src < src_end ? *src++ : 0U); }
        uint16_t *p = &probs[m];
        uint32_t prob = *p, bound = (range >> 11) * prob, b;
        if (code < bound) {
            range = bound;
            *p = (uint16_t)(prob + ((2048 - prob) >> 5));
            b = 0;
        } else {
            range -= bound;
            code -= bound;
            *p = (uint16_t)(prob - (prob >> 5));
            b = 1;
        }
        m = (m << 1) | b;
        sym |= b << i;
    }
    rc->range = range; rc->code = code; rc->src = src;
    return rev ? sym : (m - (1U << bits));
}

#define P_ISMATCH    0
#define P_ISREP      192
#define P_ISREPG0    204
#define P_ISREPG1    216
#define P_ISREPG2    228
#define P_ISREP0LONG 240
#define P_POSSLOT    432
#define P_SPECPOS    688
#define P_ALIGN      802
#define P_LEN        818
#define P_REPLEN     1332
#define P_LIT        1846

static __declspec(noinline) uint32_t dec_len(rc_t *rc, uint16_t *p, uint32_t ps) {
    if (!rc_bit(rc, &p[0])) return rc_tree(rc, &p[2 + (ps << 3)], 3, 0);
    if (!rc_bit(rc, &p[1])) return 8 + rc_tree(rc, &p[130 + (ps << 3)], 3, 0);
    return 16 + rc_tree(rc, &p[258], 8, 0);
}

static __declspec(noinline) int lzma_decode(const uint8_t *src, uint32_t src_len, uint8_t *dst, uint32_t dst_len,
                       uint32_t props, uint16_t *probs) {
    if (src_len < 5 || props >= 225) return 0;
    uint32_t lc = props % 9, rem = props / 9, lp = rem % 5, pb = rem / 5;
    uint32_t num_probs = P_LIT + (768U << (lc + lp));
    if (lc + lp > 6) return 0;
    for (uint32_t i = 0; i < num_probs; i++) probs[i] = 1024;

    rc_t rc = { src + 1, src + src_len, 0xFFFFFFFFU, 0 };
    for (int i = 0; i < 4; i++)
        rc.code = (rc.code << 8) | (rc.src < rc.src_end ? *rc.src++ : 0U);

    uint32_t state = 0, rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0, pos = 0;
    uint32_t pb_mask = (1U << pb) - 1U, lp_mask = (1U << lp) - 1U;

    while (pos < dst_len) {
        uint32_t ps = pos & pb_mask;
        if (!rc_bit(&rc, &probs[P_ISMATCH + (state << 4) + ps])) {
            uint32_t prev = pos ? dst[pos - 1] : 0U;
            uint16_t *lp_p = &probs[P_LIT + 768U * (((pos & lp_mask) << lc) + (prev >> (8 - lc)))];
            uint32_t sym = 1, range = rc.range, code = rc.code;
            const uint8_t *sp = rc.src, *se = rc.src_end;
            uint32_t mb = (state >= 7 && pos > rep0) ? dst[pos - rep0 - 1] : 0U;
            uint32_t offs = (state >= 7) ? 0x100U : 0U;
            do {
                uint32_t bit = (mb >> 7) & 1U;
                mb <<= 1;
                if (range < 0x01000000U) { range <<= 8; code = (code << 8) | (sp < se ? *sp++ : 0U); }
                uint16_t *p = &lp_p[(offs ? (0x100U << bit) : 0U) + sym];
                uint32_t prob = *p, bound = (range >> 11) * prob, b;
                if (code < bound) {
                    range = bound;
                    *p = (uint16_t)(prob + ((2048 - prob) >> 5));
                    b = 0;
                } else {
                    range -= bound;
                    code -= bound;
                    *p = (uint16_t)(prob - (prob >> 5));
                    b = 1;
                }
                sym = (sym << 1) | b;
                if (offs && bit != b) offs = 0;
            } while (sym < 0x100U);
            rc.range = range; rc.code = code; rc.src = sp;
            dst[pos++] = (uint8_t)sym;
            state = state < 4 ? 0 : (state < 10 ? state - 3 : state - 6);
        } else {
            uint32_t len;
            if (rc_bit(&rc, &probs[P_ISREP + state])) {
                if (!rc_bit(&rc, &probs[P_ISREPG0 + state])) {
                    if (!rc_bit(&rc, &probs[P_ISREP0LONG + (state << 4) + ps])) {
                        state = state < 7 ? 9 : 11;
                        if (rep0 >= pos) return 0;
                        dst[pos] = dst[pos - rep0 - 1];
                        pos++;
                        continue;
                    }
                } else {
                    uint32_t dist;
                    if (!rc_bit(&rc, &probs[P_ISREPG1 + state])) dist = rep1;
                    else {
                        if (!rc_bit(&rc, &probs[P_ISREPG2 + state])) dist = rep2;
                        else { dist = rep3; rep3 = rep2; }
                        rep2 = rep1;
                    }
                    rep1 = rep0; rep0 = dist;
                }
                len = dec_len(&rc, &probs[P_REPLEN], ps) + 2;
                state = state < 7 ? 8 : 11;
            } else {
                rep3 = rep2; rep2 = rep1; rep1 = rep0;
                len = dec_len(&rc, &probs[P_LEN], ps) + 2;
                state = state < 7 ? 7 : 10;
                uint32_t slot = rc_tree(&rc, &probs[P_POSSLOT + ((len < 6 ? len - 2 : 3) << 6)], 6, 0);
                if (slot < 4) rep0 = slot;
                else {
                    uint32_t db = (slot >> 1) - 1;
                    rep0 = (2U | (slot & 1U)) << db;
                    if (slot < 14) {
                        rep0 += rc_tree(&rc, &probs[P_SPECPOS + rep0 - slot - 1], (int)db, 1);
                    } else {
                        uint32_t d = 0;
                        for (uint32_t i = 0; i < db - 4; i++) {
                            rc_norm(&rc);
                            rc.range >>= 1;
                            uint32_t t = (rc.code - rc.range) >> 31;
                            rc.code -= rc.range & (t - 1);
                            d = (d << 1) | (1U - t);
                        }
                        rep0 += (d << 4) + rc_tree(&rc, &probs[P_ALIGN], 4, 1);
                        if (rep0 == 0xFFFFFFFFU) break;
                    }
                }
            }
            if (rep0 >= pos || pos + len > dst_len) return 0;
            for (uint32_t k = 0; k < len; k++) { dst[pos] = dst[pos - rep0 - 1]; pos++; }
        }
    }
    return pos == dst_len;
}

/* Field tags packed as (kind << 4) | len */
enum {
    F_CALL = 1, F_JMP, F_JCC, F_IAT, F_RIP, F_DISP32, F_IMM32,
    F_DISP8, F_IMM8, F_REL8,
    F_MAIN_COPY
};
#define FOP(k, l) ((uint8_t)(((k) << 4) | (l)))

static int unfilter_text(const stub_desc *d, uint8_t *const st[NUM_STREAMS], uint8_t *out, uint32_t out_len) {
    if (d->streams[3].raw_size < 192U) return 0;
    const uint8_t *ms = st[0], *op1_tbl = st[3], *op2_tbl = st[3] + 128;
    const uint8_t *s1_end = st[1] + d->streams[1].raw_size;
    const uint8_t *s2_end = st[2] + d->streams[2].raw_size;
    uint32_t ml = d->streams[0].raw_size;
    const uint8_t *p32[7], *p8[3];
    for (int k = 0; k < 7; k++) {
        if (d->s32_off[k] > d->streams[1].raw_size) return 0;
        p32[k] = st[1] + d->s32_off[k];
    }
    for (int k = 0; k < 3; k++) {
        if (d->s8_off[k] > d->streams[2].raw_size) return 0;
        p8[k] = st[2] + d->s8_off[k];
    }

    uint32_t mi = 0, oi = 0;
    while (oi < out_len && mi < ml) {
        uint32_t i = mi;
        int p66 = 0, rex = 0;
        while (i < ml) {
            uint8_t b = ms[i];
            if (!((b & 0xE7) == 0x26 || (b & 0xFC) == 0x64 || b == 0xF0 || b == 0xF2 || b == 0xF3)) break;
            if (b == 0x66) p66 = 1;
            if (++i - mi > 4) goto fallback;
        }
        if (i < ml && (ms[i] & 0xF0) == 0x40) rex = ms[i++];
        if (i >= ml) goto fallback;
        uint8_t op = ms[i++];
        int cls = (op1_tbl[op >> 1] >> ((op & 1) << 2)) & 15;
        if (!cls) goto fallback;

        int has_modrm = 0;
        uint8_t ops[4], tail = 0;
        int nops = 0;

        if (cls == 14) {
            if (i >= ml) goto fallback;
            uint8_t op2 = ms[i++];
            int c2 = op2 == 0x38 ? 5 : op2 == 0x3A ? 6 : (op2 & 0xF0) == 0x80 ? 4 :
                     ((op2_tbl[op2 >> 2] >> ((op2 & 3) << 1)) & 3);
            if (!c2) goto fallback;
            if (c2 == 4) tail = FOP(F_JCC, 4);
            else if (c2 >= 2) {
                if (c2 >= 5) { if (i >= ml) goto fallback; i++; }
                has_modrm = 1;
                if (c2 == 3 || c2 == 6) tail = FOP(F_IMM8, 1);
            }
        } else if (cls >= 2 && cls <= 5) {
            has_modrm = 1;
        } else if (cls == 10) tail = FOP(F_CALL, 4);
        else if (cls == 11) tail = FOP(F_JMP, 4);
        else if (cls == 6) tail = FOP(F_IMM8, 1);
        else if (cls == 7) tail = FOP(F_REL8, 1);
        else if (cls == 8) tail = p66 ? FOP(F_MAIN_COPY, 2) : FOP(F_IMM32, 4);
        else if (cls == 9) tail = (rex & 8) ? FOP(F_MAIN_COPY, 8) : p66 ? FOP(F_MAIN_COPY, 2) : FOP(F_IMM32, 4);
        else if (cls == 12 || cls == 13) tail = FOP(F_MAIN_COPY, (uint8_t)(cls - 10));

        if (has_modrm) {
            if (i >= ml) goto fallback;
            uint8_t m = ms[i++], mod = m >> 6, rm = m & 7, reg = (m >> 3) & 7;
            if (mod != 3 && rm == 4) {
                if (i >= ml) goto fallback;
                if (mod == 0 && (ms[i] & 7) == 5) ops[nops++] = FOP(F_DISP32, 4);
                i++;
            }
            if (mod == 0 && rm == 5)
                ops[nops++] = FOP((cls != 14 && op == 0xFF && (reg == 2 || reg == 4)) ? F_IAT : F_RIP, 4);
            else if (mod == 1) ops[nops++] = FOP(F_DISP8, 1);
            else if (mod == 2) ops[nops++] = FOP(F_DISP32, 4);

            if (cls == 3) tail = FOP(F_IMM8, 1);
            else if (cls == 4) tail = p66 ? FOP(F_MAIN_COPY, 2) : FOP(F_IMM32, 4);
            else if (cls == 5 && reg <= 1)
                tail = (op == 0xF6) ? FOP(F_IMM8, 1) : p66 ? FOP(F_MAIN_COPY, 2) : FOP(F_IMM32, 4);
        }
        if (tail) ops[nops++] = tail;

        uint32_t tot_out = i - mi, extra_main = 0;
        for (int k = 0; k < nops; k++) {
            uint8_t fl = ops[k] & 15;
            tot_out += fl;
            if ((ops[k] >> 4) == F_MAIN_COPY) extra_main += fl;
        }
        if (oi + tot_out > out_len || i + extra_main > ml) goto fallback;

        uint32_t oi_end = oi + tot_out;
        while (mi < i) out[oi++] = ms[mi++];
        for (int k = 0; k < nops; k++) {
            uint8_t fk = ops[k] >> 4, fl = ops[k] & 15;
            if (fk <= F_IMM32) {
                if (p32[fk - F_CALL] + 4 > s1_end) return 0;
                uint32_t v = rd_be32(p32[fk - F_CALL]);
                p32[fk - F_CALL] += 4;
                v = (fk <= F_RIP) ? (v - oi_end) : unzz32(v);
                wr_le32(out + oi, v);
                oi += 4;
            } else if (fk <= F_REL8) {
                if (p8[fk - F_DISP8] >= s2_end) return 0;
                out[oi++] = *p8[fk - F_DISP8]++;
            } else {
                while (fl--) out[oi++] = ms[mi++];
            }
        }
        continue;

    fallback:
        out[oi++] = ms[mi++];
    }
    return oi == out_len && mi == ml;
}

typedef struct {
    const stub_desc *d;
    uint8_t *base;
    void **iat;
    uint8_t **st_buf;
    uint16_t *probs;
    uint32_t img_lo, img_hi;
    int ok;
} dec_ctx;

static int in_img(uint32_t lo, uint32_t hi, uint64_t rva, uint64_t sz) {
    return rva >= lo && sz <= hi && rva + sz <= hi;
}

static DWORD WINAPI decode_rest_proc(LPVOID arg) {
    dec_ctx *c = (dec_ctx *)arg;
    const stub_desc *d = c->d;
    uint8_t *base = c->base;
    c->ok = 0;
    for (int i = 1; i < NUM_STREAMS; i++) {
        if (d->streams[i].raw_size &&
            !lzma_decode(base + d->streams[i].comp_rva, d->streams[i].comp_size,
                         c->st_buf[i], d->streams[i].raw_size, d->streams[i].props, c->probs))
            return 0;
    }
    /* Restore non-.text sections (.rdata, .data, .pdata) and resolve static DLL imports in parallel with s0 decoding. */
    uint32_t s3_pos = 192;
    for (uint32_t i = 0; i < d->sec_count; i++) {
        const pack_sec *sc = &d->secs[i];
        uint8_t *dst = base + sc->rva;
        if (sc->prot_flags & 0x10000U) continue;
        if (sc->prot_flags & 0x20000U) {
            uint32_t n = d->pdata_count, prev_e = 0, prev_u = 0;
            if ((uint64_t)d->pdata_off + (uint64_t)n * 12ULL > d->streams[1].raw_size ||
                (uint64_t)n * 12ULL > sc->raw_size) return 0;
            const uint8_t *pb_p = c->st_buf[1] + d->pdata_off;
            const uint8_t *pl_p = pb_p + n * 4, *pu_p = pl_p + n * 4;
            for (uint32_t k = 0; k < n; k++) {
                uint32_t b = prev_e + unzz32(rd_be32(pb_p + k * 4));
                uint32_t e = b + rd_be32(pl_p + k * 4);
                uint32_t u = prev_u + unzz32(rd_be32(pu_p + k * 4));
                prev_e = e; prev_u = u;
                wr_le32(dst + k * 12 + 0, b);
                wr_le32(dst + k * 12 + 4, e);
                wr_le32(dst + k * 12 + 8, u);
            }
        } else {
            if ((uint64_t)s3_pos + sc->raw_size > d->streams[3].raw_size) return 0;
            const uint8_t *src = c->st_buf[3] + s3_pos;
            for (uint32_t k = 0; k < sc->raw_size; k++) dst[k] = src[k];
            s3_pos += sc->raw_size;
        }
    }
    if ((uint64_t)d->compact_imp_off + d->compact_imp_size > d->streams[3].raw_size) return 0;
    const uint8_t *ip = c->st_buf[3] + d->compact_imp_off, *ie = ip + d->compact_imp_size;
    while (ip + 8 <= ie) {
        uint32_t iat_rva = rd_le32(ip); ip += 4;
        uint32_t count = rd_le32(ip); ip += 4;
        if (!count) break;
        if (!in_img(c->img_lo, c->img_hi, iat_rva, (uint64_t)count * 8ULL)) return 0;
        const char *dll = (const char *)ip;
        while (ip < ie && *ip) ip++;
        if (ip >= ie) return 0;
        ip++;
        HMODULE mod = ((fn_LoadLibraryA)c->iat[0])(dll);
        if (!mod) return 0;
        uint64_t *thunk = (uint64_t *)(base + iat_rva);
        for (uint32_t k = 0; k < count; k++) {
            if (ip >= ie) return 0;
            LPCSTR spec;
            if (*ip++ == 0) {
                spec = (LPCSTR)ip;
                while (ip < ie && *ip) ip++;
                if (ip >= ie) return 0;
                ip++;
            } else {
                if (ip + 2 > ie) return 0;
                uint16_t ord = rd_le16(ip);
                ip += 2;
                spec = (LPCSTR)(uintptr_t)ord;
            }
            FARPROC fn = ((fn_GetProcAddress)c->iat[1])(mod, spec);
            if (!fn) return 0;
            thunk[k] = (uint64_t)(uintptr_t)fn;
        }
    }
    c->ok = 1;
    return 0;
}

static __declspec(noinline) void *stub_unpack(const stub_desc *d) {
    uint8_t *base = (uint8_t *)d - d->desc_rva;
    if (d->desc_rva < 0x1000U || rd_le16(base) != 0x5A4DU) goto bad;
    uint32_t pe_off = rd_le32(base + 0x3C);
    if (pe_off < 0x40U || pe_off > 0x0F00U || rd_le32(base + pe_off) != 0x00004550U) goto bad;
    uint16_t num_secs = rd_le16(base + pe_off + 6);
    uint16_t opt_sz = rd_le16(base + pe_off + 20);
    uint32_t img_size = rd_le32(base + pe_off + 24 + 56);
    uint32_t hdr_size = rd_le32(base + pe_off + 24 + 60);
    if (!num_secs || opt_sz < 112U || hdr_size > img_size ||
        (uint64_t)pe_off + 24ULL + opt_sz + (uint64_t)num_secs * 40ULL > hdr_size) goto bad;
    const uint8_t *last_sh = base + pe_off + 24U + opt_sz + (uint32_t)(num_secs - 1U) * 40U;
    uint32_t stub_vs = rd_le32(last_sh + 8);
    uint32_t stub_lo = rd_le32(last_sh + 12);
    if (stub_lo < 0x1000U || (uint64_t)stub_lo + stub_vs > img_size) goto bad;
    uint32_t stub_hi = stub_lo + stub_vs;
    if (!in_img(stub_lo, stub_hi, d->desc_rva, sizeof(*d)) ||
        !in_img(stub_lo, stub_hi, d->iat_rva, 80U)) goto bad;

    void **iat = (void **)(base + d->iat_rva);
    fn_VirtualProtect pVP = (fn_VirtualProtect)iat[2];
    if (d->sec_count == 0 || d->sec_count > MAX_PACK_SECS) goto fail;
    uint32_t img_lo = d->secs[0].rva;
    if (img_lo < 0x1000U || d->rw_span == 0 || (uint64_t)img_lo + d->rw_span > stub_lo) goto fail;
    uint32_t img_hi = img_lo + d->rw_span;
    if (!in_img(img_lo, img_hi, d->oep_rva, 1)) goto fail;
    for (uint32_t i = 0; i < d->sec_count; i++) {
        const pack_sec *sc = &d->secs[i];
        if (sc->raw_size > sc->virt_size || !in_img(img_lo, img_hi, sc->rva, sc->virt_size)) goto fail;
    }

    uint32_t probs_bytes = 65536U * sizeof(uint16_t);
    uint64_t ws_size = (uint64_t)probs_bytes * 2ULL;
    for (int i = 0; i < NUM_STREAMS; i++) {
        if (!in_img(stub_lo, stub_hi, d->streams[i].comp_rva, d->streams[i].comp_size)) goto fail;
        ws_size += (uint64_t)d->streams[i].raw_size;
    }
    if (ws_size > 0x10000000ULL) goto fail;

    DWORD old_prot = 0;
    if (!pVP(base + img_lo, d->rw_span, PAGE_READWRITE, &old_prot)) goto fail;

    uint8_t *ws = (uint8_t *)((fn_VirtualAlloc)iat[3])(NULL, (SIZE_T)ws_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!ws) goto fail;

    uint8_t *st_buf[NUM_STREAMS], *cur = ws + probs_bytes * 2U;
    for (int i = 0; i < NUM_STREAMS; i++) {
        st_buf[i] = cur;
        cur += d->streams[i].raw_size;
    }
    dec_ctx ctx = { d, base, iat, st_buf, (uint16_t *)(ws + probs_bytes), img_lo, img_hi, 0 };
    HANDLE th = ((fn_CreateThread)iat[7])(NULL, 0, decode_rest_proc, &ctx, 0, NULL);
    int ok0 = !d->streams[0].raw_size ||
              lzma_decode(base + d->streams[0].comp_rva, d->streams[0].comp_size,
                          st_buf[0], d->streams[0].raw_size, d->streams[0].props, (uint16_t *)ws);
    if (th) {
        ((fn_WaitForSingleObject)iat[8])(th, INFINITE);
        ((fn_CloseHandle)iat[9])(th);
    } else {
        decode_rest_proc(&ctx);
    }
    if (!ok0 || !ctx.ok) goto fail;

    for (uint32_t i = 0; i < d->sec_count; i++) {
        const pack_sec *sc = &d->secs[i];
        if ((sc->prot_flags & 0x10000U) && !unfilter_text(d, st_buf, base + sc->rva, sc->raw_size)) goto fail;
    }

    int64_t delta = (int64_t)(uintptr_t)base - (int64_t)d->orig_image_base;
    if (delta != 0 && d->orig_reloc_size) {
        if ((uint64_t)d->orig_reloc_off + d->orig_reloc_size > d->streams[3].raw_size) goto fail;
        const uint8_t *rp = st_buf[3] + d->orig_reloc_off, *re = rp + d->orig_reloc_size;
        while (rp < re) {
            if ((size_t)(re - rp) < 8) goto fail;
            uint32_t page_rva = rd_le32(rp), blk_sz = rd_le32(rp + 4);
            if (blk_sz < 8 || (blk_sz & 1U) || (size_t)(re - rp) < blk_sz) goto fail;
            for (uint32_t k = 0; k < (blk_sz - 8) / 2; k++) {
                uint16_t e = rd_le16(rp + 8 + k * 2);
                if ((e >> 12) == IMAGE_REL_BASED_DIR64) {
                    uint64_t rva = (uint64_t)page_rva + (e & 0x0FFFU);
                    if (!in_img(img_lo, img_hi, rva, 8)) goto fail;
                    uint64_t *slot = (uint64_t *)(base + rva);
                    *slot = (uint64_t)((int64_t)(*slot) + delta);
                }
            }
            rp += blk_sz;
        }
    }

    for (uint32_t i = 0; i < d->sec_count; i++) {
        const pack_sec *sc = &d->secs[i];
        DWORD prot = sc->prot_flags & 0xFFFFU;
        if (!pVP(base + sc->rva, sc->virt_size, prot, &old_prot)) goto fail;
        if (prot == PAGE_EXECUTE_READ)
            ((fn_FlushInstructionCache)iat[5])((HANDLE)-1, base + sc->rva, sc->virt_size);
    }
    ((fn_VirtualFree)iat[4])(ws, 0, MEM_RELEASE);
    return base + d->oep_rva;
fail:
    ((fn_ExitProcess)iat[6])(0xDF01);
bad:
    __fastfail(7);
    return NULL;
}

#pragma optimize("s", on)
int stub_entry(void) {
    /* Tail-jump directly to OEP with zero .stub frame left on the stack so Windows x64 SEH unwinding
     * (RtlDispatchException / UnhandledExceptionFilter / crash.c) sees the native OS thread frame directly. */
    typedef int (*oep_fn)(void);
    oep_fn oep = (oep_fn)stub_unpack(&g_desc);
    return oep();
}
