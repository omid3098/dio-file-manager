"""In-place W^X PE32+ section compressor for Dio File Manager.

Compresses .text, .rdata, .data, and .pdata using lossless x64 instruction-field
splitting + 4-stream LZMA1 while preserving exact section RVAs, uncompressed .rsrc
(icon + manifest), .pdata exception directory RVA, and uncompressed RSDS PDB
debug directory so crash reports, symbolize.py, and update PE validation work
identically to the unpacked executable.

Usage:
    python tools/pack_pe.py <input.exe> <stub.exe> [output.exe]
If output.exe is omitted, packs input.exe in place atomically.
"""
import lzma
import os
from pathlib import Path
import struct
import sys

STUB_MAGIC = 0x504B4D4644425453

KERNEL32_FUNCS = [
    b'LoadLibraryA',
    b'GetProcAddress',
    b'VirtualProtect',
    b'VirtualAlloc',
    b'VirtualFree',
    b'FlushInstructionCache',
    b'ExitProcess',
]

PAGE_READONLY = 0x02
PAGE_READWRITE = 0x04
PAGE_EXECUTE_READ = 0x20

PREFIXES = {0x66, 0x67, 0xF0, 0xF2, 0xF3, 0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65}

# Field tags matching src/stub/stub.c
F_CALL, F_JMP, F_JCC, F_IAT, F_RIP, F_DISP32, F_IMM32 = 1, 2, 3, 4, 5, 6, 7
F_DISP8, F_IMM8, F_REL8 = 8, 9, 10
F_MAIN_COPY = 11


def align_up(v, a):
    return (v + a - 1) & ~(a - 1)


def zz32(v):
    v &= 0xFFFFFFFF
    if v >= 0x80000000:
        v -= 0x100000000
    return ((v << 1) ^ (v >> 31)) & 0xFFFFFFFF


def unzz32(v):
    return ((v >> 1) ^ (-(v & 1))) & 0xFFFFFFFF


def build_opcode_tables():
    op1 = [op1_class(i) for i in range(256)]
    t1 = bytes((op1[2 * i] | (op1[2 * i + 1] << 4)) for i in range(128))
    op2 = [op2_class(i) for i in range(256)]
    op2_2b = [c if c <= 3 else 0 for c in op2]
    t2 = bytes(
        op2_2b[4 * i] | (op2_2b[4 * i + 1] << 2) | (op2_2b[4 * i + 2] << 4) | (op2_2b[4 * i + 3] << 6)
        for i in range(64)
    )
    return t1 + t2


def op1_class(op):
    if op == 0x0F:
        return 14
    if op < 0x40:
        lo = op & 7
        if lo < 4:
            return 2
        if lo == 4:
            return 6
        if lo == 5:
            return 8
        return 0
    if 0x50 <= op <= 0x5F:
        return 1
    if 0x70 <= op <= 0x7F:
        return 7
    if 0xB0 <= op <= 0xB7:
        return 6
    if 0xB8 <= op <= 0xBF:
        return 9
    if 0x84 <= op <= 0x8F or 0xD0 <= op <= 0xD3:
        return 2
    if 0xE0 <= op <= 0xE7:
        return 6
    if op == 0xEB:
        return 7
    if op == 0xE8:
        return 10
    if op == 0xE9:
        return 11
    if op in (0x63, 0xFE, 0xFF):
        return 2
    if op in (0x6B, 0x80, 0x82, 0x83, 0xC0, 0xC1, 0xC6):
        return 3
    if op in (0x69, 0x81, 0xC7):
        return 4
    if op in (0xF6, 0xF7):
        return 5
    if op in (0x6A, 0xA8, 0xCD):
        return 6
    if op in (0x68, 0xA9):
        return 8
    if op in (0xC2, 0xCA):
        return 12
    if op == 0xC8:
        return 13
    if op in (0x90, 0x98, 0x99, 0xC3, 0xC9, 0xCB, 0xCC, 0xCF, 0xF4, 0xF5) or (
        0x9C <= op <= 0x9F or 0xA4 <= op <= 0xA7 or 0xAA <= op <= 0xAF or 0xF8 <= op <= 0xFD
    ):
        return 1
    return 0


def op2_class(op2):
    if op2 == 0x38:
        return 5
    if op2 == 0x3A:
        return 6
    if 0x80 <= op2 <= 0x8F:
        return 4
    if (0x70 <= op2 <= 0x73) or op2 in (0xA4, 0xAC, 0xBA, 0xC2, 0xC4, 0xC5, 0xC6):
        return 3
    if (
        (0x10 <= op2 <= 0x18) or (0x1F <= op2 <= 0x2F) or (0x40 <= op2 <= 0x76)
        or op2 in (0x7E, 0x7F, 0xA3, 0xA5, 0xAB, 0xB3, 0xB6, 0xB7, 0xC3)
        or (0x90 <= op2 <= 0x9F) or (0xAD <= op2 <= 0xB1) or (0xBB <= op2 <= 0xC1)
        or op2 >= 0xD0
    ):
        return 2
    if op2 in (0x05, 0x07, 0x31, 0x77, 0xA8, 0xA9) or (0xA0 <= op2 <= 0xA2) or (0xC8 <= op2 <= 0xCF):
        return 1
    return 0


def parse_insn_header(buf, pos, limit):
    """Parse x64 prefixes, REX, opcode, ModRM, SIB from buf[pos:limit].
    Returns None on unknown/truncated opcode, else (hdr_end, mod_fops, fops).
    Mirrors src/stub/stub.c unfilter_text() line-for-line."""
    i = pos
    p66 = False
    rex = 0
    while i < limit and buf[i] in PREFIXES:
        if buf[i] == 0x66:
            p66 = True
        i += 1
        if i - pos > 4:
            return None
    if i < limit and 0x40 <= buf[i] <= 0x4F:
        rex = buf[i]
        i += 1
    if i >= limit:
        return None
    op = buf[i]
    i += 1
    cls = op1_class(op)
    if not cls:
        return None

    has_modrm = False
    fops = []
    if cls == 14:
        if i >= limit:
            return None
        op2 = buf[i]
        i += 1
        c2 = op2_class(op2)
        if not c2:
            return None
        if c2 in (5, 6):
            if i >= limit:
                return None
            i += 1
            has_modrm = True
            if c2 == 6:
                fops.append((F_IMM8, 1))
        elif c2 == 4:
            fops.append((F_JCC, 4))
        elif c2 in (2, 3):
            has_modrm = True
            if c2 == 3:
                fops.append((F_IMM8, 1))
    elif cls in (2, 3, 4, 5):
        has_modrm = True
    elif cls == 10:
        fops.append((F_CALL, 4))
    elif cls == 11:
        fops.append((F_JMP, 4))
    elif cls == 6:
        fops.append((F_IMM8, 1))
    elif cls == 7:
        fops.append((F_REL8, 1))
    elif cls == 8:
        fops.append((F_MAIN_COPY, 2) if p66 else (F_IMM32, 4))
    elif cls == 9:
        if rex & 8:
            fops.append((F_MAIN_COPY, 8))
        elif p66:
            fops.append((F_MAIN_COPY, 2))
        else:
            fops.append((F_IMM32, 4))
    elif cls == 12:
        fops.append((F_MAIN_COPY, 2))
    elif cls == 13:
        fops.append((F_MAIN_COPY, 3))

    mod_fops = []
    if has_modrm:
        if i >= limit:
            return None
        m = buf[i]
        i += 1
        mod = m >> 6
        rm = m & 7
        reg = (m >> 3) & 7
        if mod != 3 and rm == 4:
            if i >= limit:
                return None
            sib = buf[i]
            i += 1
            if mod == 0 and (sib & 7) == 5:
                mod_fops.append((F_DISP32, 4))
        if mod == 0 and rm == 5:
            rk = F_IAT if (cls != 14 and op == 0xFF and reg in (2, 4)) else F_RIP
            mod_fops.append((rk, 4))
        elif mod == 1:
            mod_fops.append((F_DISP8, 1))
        elif mod == 2:
            mod_fops.append((F_DISP32, 4))

        if cls == 3:
            fops.append((F_IMM8, 1))
        elif cls == 4:
            fops.append((F_MAIN_COPY, 2) if p66 else (F_IMM32, 4))
        elif cls == 5 and reg <= 1:
            if op == 0xF6:
                fops.append((F_IMM8, 1))
            elif p66:
                fops.append((F_MAIN_COPY, 2))
            else:
                fops.append((F_IMM32, 4))

    return i, mod_fops, fops


def filter_text(text, p_map=None, n_p=0):
    main_s = bytearray()
    s32 = [bytearray() for _ in range(7)]
    s8 = [bytearray() for _ in range(3)]
    n = len(text)
    pos = 0
    while pos < n:
        parsed = parse_insn_header(text, pos, n)
        if parsed is None:
            main_s.append(text[pos])
            pos += 1
            continue
        hdr_end, mod_fops, fops = parsed
        all_fops = mod_fops + fops
        tot_len = (hdr_end - pos) + sum(fl for _, fl in all_fops)
        if pos + tot_len > n:
            main_s.append(text[pos])
            pos += 1
            continue
        end_pos = pos + tot_len
        main_s += text[pos:hdr_end]
        cur = hdr_end
        for fk, fl in all_fops:
            if F_CALL <= fk <= F_IMM32:
                if fk <= F_RIP:
                    rel = struct.unpack_from('<i', text, cur)[0]
                    v = (rel + end_pos) & 0xFFFFFFFF
                    if fk == F_CALL and n_p:
                        if v in p_map:
                            v = p_map[v]
                        else:
                            assert v < 0xFFFFFFFF - n_p
                            v += n_p
                else:
                    v = zz32(struct.unpack_from('<I', text, cur)[0])
                s32[fk - F_CALL] += struct.pack('>I', v)
            elif F_DISP8 <= fk <= F_REL8:
                s8[fk - F_DISP8].append(text[cur])
            elif fk == F_MAIN_COPY:
                main_s += text[cur:cur + fl]
            cur += fl
        assert cur == end_pos
        pos = end_pos
    return bytes(main_s), [bytes(b) for b in s32], [bytes(b) for b in s8]


def unfilter_text_verify(main_s, s32_blob, s32_off, s8_blob, s8_off, out_len, p_begins=None):
    """Exact mirror of src/stub/stub.c unfilter_text() to prove 100% lossless round-trip."""
    p32 = list(s32_off)
    p8 = list(s8_off)
    out = bytearray(out_len)
    mi = 0
    oi = 0
    ml = len(main_s)
    n_p = len(p_begins) if p_begins else 0
    while oi < out_len and mi < ml:
        parsed = parse_insn_header(main_s, mi, ml)
        if parsed is None:
            out[oi] = main_s[mi]
            oi += 1
            mi += 1
            continue
        hdr_end, mod_fops, fops = parsed
        all_fops = mod_fops + fops
        hdr_len = hdr_end - mi
        tot_out = hdr_len + sum(fl for _, fl in all_fops)
        extra_main = sum(fl for fk, fl in fops if fk == F_MAIN_COPY)
        if oi + tot_out > out_len or hdr_end + extra_main > ml:
            out[oi] = main_s[mi]
            oi += 1
            mi += 1
            continue
        oi_end = oi + tot_out
        out[oi:oi + hdr_len] = main_s[mi:hdr_end]
        oi += hdr_len
        mi = hdr_end
        for fk, fl in all_fops:
            if F_CALL <= fk <= F_IMM32:
                idx = fk - F_CALL
                v = struct.unpack_from('>I', s32_blob, p32[idx])[0]
                p32[idx] += 4
                if fk <= F_RIP:
                    if fk == F_CALL and n_p:
                        v = p_begins[v] if v < n_p else ((v - n_p) & 0xFFFFFFFF)
                    v = (v - oi_end) & 0xFFFFFFFF
                else:
                    v = unzz32(v)
                struct.pack_into('<I', out, oi, v)
                oi += 4
            elif F_DISP8 <= fk <= F_REL8:
                idx = fk - F_DISP8
                out[oi] = s8_blob[p8[idx]]
                p8[idx] += 1
                oi += 1
            elif fk == F_MAIN_COPY:
                out[oi:oi + fl] = main_s[mi:mi + fl]
                oi += fl
                mi += fl
    assert oi == out_len and mi == ml, f'unfilter mismatch oi={oi}/{out_len} mi={mi}/{ml}'
    return bytes(out)


def parse_pe(data):
    pe_off = struct.unpack_from('<I', data, 0x3C)[0]
    assert data[:2] == b'MZ' and data[pe_off:pe_off + 4] == b'PE\0\0'
    mach, nsec, ts, _, _, opt_sz, chars = struct.unpack_from('<HHIIIHH', data, pe_off + 4)
    opt = pe_off + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    assert magic == 0x20B, f'Expected PE32+ (0x20B), got {magic:#x}'
    oep = struct.unpack_from('<I', data, opt + 16)[0]
    img_base = struct.unpack_from('<Q', data, opt + 24)[0]
    sec_align, file_align = struct.unpack_from('<II', data, opt + 32)
    img_size, hdr_size = struct.unpack_from('<II', data, opt + 56)
    ndirs = struct.unpack_from('<I', data, opt + 108)[0]
    dirs = [struct.unpack_from('<II', data, opt + 112 + i * 8) for i in range(ndirs)]
    sec_off = opt + opt_sz
    secs = []
    for i in range(nsec):
        name, vs, va, rs, rp, _, _, _, _, flg = struct.unpack_from('<8sIIIIIIHHI', data, sec_off + i * 40)
        secs.append(dict(
            name=name.rstrip(b'\0').decode('ascii', 'replace'),
            raw_name=name, vs=vs, va=va, rs=rs, rp=rp, flg=flg,
            data=data[rp:rp + rs] if rs else b'',
        ))
    return dict(pe_off=pe_off, opt=opt, opt_sz=opt_sz, ts=ts, chars=chars, oep=oep,
                img_base=img_base, sec_align=sec_align, file_align=file_align,
                img_size=img_size, hdr_size=hdr_size, dirs=dirs, secs=secs)


def rva_to_off(pe, rva):
    for s in pe['secs']:
        if s['va'] <= rva < s['va'] + max(s['vs'], s['rs']):
            rel = rva - s['va']
            if rel < s['rs']:
                return s['rp'] + rel
    return None


def pe_checksum(buf):
    pe_off = struct.unpack_from('<I', buf, 0x3C)[0]
    cs_off = pe_off + 24 + 64
    b = bytearray(buf)
    struct.pack_into('<I', b, cs_off, 0)
    if len(b) & 1:
        b.append(0)
    s = 0
    for i in range(0, len(b), 2):
        s += b[i] | (b[i + 1] << 8)
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return (s + len(buf)) & 0xFFFFFFFF


def extract_compact_imports(data, pe, rdata_mut, rdata_va):
    imp_rva, imp_sz = pe['dirs'][1]
    out = bytearray()
    zero_ranges = []
    if not imp_rva:
        return bytes(out)
    pos = rva_to_off(pe, imp_rva)
    zero_ranges.append((imp_rva, imp_sz))
    while True:
        ilt_rva, ts, fwd, name_rva, iat_rva = struct.unpack_from('<IIIII', data, pos)
        pos += 20
        if not name_rva and not iat_rva:
            break
        noff = rva_to_off(pe, name_rva)
        nend = data.index(b'\0', noff)
        dll_name = data[noff:nend]
        zero_ranges.append((name_rva, len(dll_name) + 1))

        thunk_rva = ilt_rva if ilt_rva else iat_rva
        toff = rva_to_off(pe, thunk_rva)
        entries = []
        k = 0
        while True:
            val = struct.unpack_from('<Q', data, toff + k * 8)[0]
            k += 1
            if val == 0:
                break
            if val & (1 << 63):
                entries.append((1, val & 0xFFFF))
            else:
                hn_rva = val & 0xFFFFFFFF
                hoff = rva_to_off(pe, hn_rva)
                hend = data.index(b'\0', hoff + 2)
                fname = data[hoff + 2:hend]
                entries.append((0, fname))
                zero_ranges.append((hn_rva, 2 + len(fname) + 1))
        if ilt_rva:
            zero_ranges.append((ilt_rva, k * 8))
        zero_ranges.append((iat_rva, k * 8))

        out += struct.pack('<II', iat_rva, len(entries))
        out += dll_name + b'\0'
        for kind, val in entries:
            if kind == 0:
                assert val and val[0] != 1, f'Unexpected import name byte: {val!r}'
                out += val + b'\0'
            else:
                out.append(1)
                out += struct.pack('<H', val)
    out += struct.pack('<II', 0, 0)

    for zrva, zlen in zero_ranges:
        rel = zrva - rdata_va
        if 0 <= rel and rel + zlen <= len(rdata_mut):
            rdata_mut[rel:rel + zlen] = b'\0' * zlen
    return bytes(out)


def extract_stub_code(stub_pe_bytes):
    spe = parse_pe(stub_pe_bytes)
    text_secs = [s for s in spe['secs'] if s['name'] == '.text']
    assert len(text_secs) == 1, f'Expected .text in stub PE, got {[s["name"] for s in spe["secs"]]}'
    sec = text_secs[0]
    code = bytearray(sec['data'][:sec['vs']])
    entry_off = spe['oep'] - sec['va']
    rel_rva, rel_sz = spe['dirs'][5]
    assert rel_sz == 0, f'Stub PE must have 0 relocations (got {rel_sz} bytes)'
    magic_bytes = struct.pack('<Q', STUB_MAGIC)
    desc_off = code.find(magic_bytes)
    assert desc_off >= 0, 'STUB_MAGIC not found in stub binary'
    assert code.find(magic_bytes, desc_off + 8) < 0, 'Duplicate STUB_MAGIC in stub binary'
    # Guard that stub_entry tail-jumps to OEP (jmp rax: 48 FF E0 or FF E0) with zero .stub frame on stack.
    ep_slice = bytes(code[entry_off:entry_off + 32])
    assert b'\x48\xff\xe0' in ep_slice or b'\xff\xe0' in ep_slice, (
        f'stub_entry must tail-jump to OEP for clean x64 SEH unwinding (got {ep_slice.hex()})'
    )
    return code, entry_off, desc_off


def lzma_best(data, candidates):
    best = None
    best_props = 0
    for lc, lp, pb in candidates:
        comp = lzma.compress(data, format=lzma.FORMAT_RAW, filters=[{
            'id': lzma.FILTER_LZMA1, 'preset': 9 | lzma.PRESET_EXTREME,
            'dict_size': 1 << 21, 'lc': lc, 'lp': lp, 'pb': pb,
            'nice_len': 273, 'mf': lzma.MF_BT4,
        }])
        if best is None or len(comp) < len(best):
            best = comp
            best_props = lc + lp * 9 + pb * 45
    return best, best_props


def pack(raw_exe_path, stub_pe_path, out_exe_path):
    raw_path = Path(raw_exe_path)
    out_path = Path(out_exe_path)
    raw = raw_path.read_bytes()
    pe = parse_pe(raw)
    if any(s['name'] == '.stub' for s in pe['secs']):
        print(f'Already packed: {raw_path} ({len(raw):,} B)')
        return
    stub_code, entry_off, desc_off = extract_stub_code(Path(stub_pe_path).read_bytes())

    sec_by_name = {s['name']: s for s in pe['secs']}
    for req in ('.text', '.rdata', '.data', '.pdata', '.rsrc'):
        assert req in sec_by_name, f'Missing expected PE section {req}'
    assert (sec_by_name['.text']['va'] < sec_by_name['.rdata']['va'] <
            sec_by_name['.data']['va'] < sec_by_name['.pdata']['va'] <
            sec_by_name['.rsrc']['va']), 'Unexpected PE section virtual address order'
    for idx in (0, 9, 14):
        assert pe['dirs'][idx][1] == 0, f'Unsupported PE DataDirectory[{idx}] size={pe["dirs"][idx][1]}'

    # 1. Read .pdata begin addresses so F_CALL targets hitting a .pdata function encode as compact table indices.
    pdata_sec = sec_by_name['.pdata']
    pdata_raw = pdata_sec['data'][:pdata_sec['vs']]
    assert len(pdata_raw) % 12 == 0
    pd_n = len(pdata_raw) // 12
    text_va = sec_by_name['.text']['va']
    p_begins = [((struct.unpack_from('<I', pdata_raw, k * 12)[0] - text_va) & 0xFFFFFFFF) for k in range(pd_n)]
    p_map = {}
    for k, addr in enumerate(p_begins):
        p_map.setdefault(addr, k)

    # Split .text into instruction stream + 32-bit streams + 8-bit streams and verify 100% lossless round-trip
    text_raw = sec_by_name['.text']['data'][:sec_by_name['.text']['vs']]
    main_s, s32_list, s8_list = filter_text(text_raw, p_map, pd_n)

    s32_blob = bytearray()
    s32_off = []
    for b in s32_list:
        s32_off.append(len(s32_blob))
        s32_blob += b

    s8_blob = bytearray()
    s8_off = []
    for b in s8_list:
        s8_off.append(len(s8_blob))
        s8_blob += b

    assert unfilter_text_verify(main_s, s32_blob, s32_off, s8_blob, s8_off, len(text_raw), p_begins) == text_raw

    # 2. Prepare .rdata (strip duplicate import tables -> compact_imp)
    rdata_sec = sec_by_name['.rdata']
    rdata_mut = bytearray(rdata_sec['data'][:rdata_sec['vs']])
    compact_imp = extract_compact_imports(raw, pe, rdata_mut, rdata_sec['va'])

    # 3. Extract uncompressed RSDS CodeView debug record (keep in .stub for crash.c & dfm-crash-tests)
    dbg_rva, dbg_sz = pe['dirs'][6]
    rsds_record = b''
    dbg_entry_raw = b''
    if dbg_rva and dbg_sz >= 28:
        doff = rva_to_off(pe, dbg_rva)
        for k in range(dbg_sz // 28):
            ent = raw[doff + k * 28:doff + (k + 1) * 28]
            _, _, _, _, typ, sz_data, addr_raw, ptr_raw = struct.unpack('<IIHHIIII', ent)
            if typ == 2:
                rsds_record = raw[ptr_raw:ptr_raw + sz_data]
                dbg_entry_raw = ent
            # Zero copied/unused debug directory entries inside .rdata so LZMA does not store them twice.
            if addr_raw:
                rel = addr_raw - rdata_sec['va']
                if 0 <= rel and rel + sz_data <= len(rdata_mut):
                    rdata_mut[rel:rel + sz_data] = b'\0' * sz_data
        rel = dbg_rva - rdata_sec['va']
        if 0 <= rel and rel + dbg_sz <= len(rdata_mut):
            rdata_mut[rel:rel + dbg_sz] = b'\0' * dbg_sz
    if rsds_record:
        assert rsds_record.startswith(b'RSDS'), 'Invalid RSDS CodeView debug record'

    # Zero unused Load Config table inside .rdata (DataDirectory[10] is cleared in output PE).
    lc_rva, lc_sz = pe['dirs'][10]
    if lc_rva and lc_sz:
        rel = lc_rva - rdata_sec['va']
        if 0 <= rel and rel + lc_sz <= len(rdata_mut):
            rdata_mut[rel:rel + lc_sz] = b'\0' * lc_sz

    # 4. Prepare .data (trim trailing zeroes; OS demand-zeroes virtual pages)
    data_sec = sec_by_name['.data']
    dbytes = data_sec['data'][:min(data_sec['vs'], data_sec['rs'])]
    end = len(dbytes)
    while end > 0 and dbytes[end - 1] == 0:
        end -= 1
    data_raw = dbytes[:end]

    # 5. Prepare .pdata (gap from prev_e + length + zigzag unwind delta inside stream 1)
    p_b, p_l, p_u = bytearray(), bytearray(), bytearray()
    prev_e = prev_u = 0
    for k in range(pd_n):
        b, e, u = struct.unpack_from('<III', pdata_raw, k * 12)
        assert (u & 3) == 0, f'Unaligned unwind RVA {u:#x}'
        p_b += struct.pack('>I', zz32(b - prev_e))
        p_l += struct.pack('>I', (e - b) & 0xFFFFFFFF)
        p_u += struct.pack('>I', zz32((u - prev_u) >> 2))
        prev_e, prev_u = e, u
    pdata_off = len(s32_blob)
    s32_blob += p_b + p_l + p_u

    # 6. Prepare .reloc bytes and stream 3 (stub_meta + opcode tables + rdata + data + reloc + compact_imp)
    rel_rva, rel_sz = pe['dirs'][5]
    reloc_raw = b''
    if rel_rva and rel_sz:
        roff = rva_to_off(pe, rel_rva)
        reloc_raw = raw[roff:roff + rel_sz]

    pack_secs = [
        (sec_by_name['.text']['va'], len(text_raw), sec_by_name['.text']['vs'], PAGE_EXECUTE_READ | 0x10000),
        (rdata_sec['va'], len(rdata_mut), rdata_sec['vs'], PAGE_READONLY),
    ]
    if data_raw:
        pack_secs.append((data_sec['va'], len(data_raw), data_sec['vs'], PAGE_READWRITE))
    pack_secs.append((pdata_sec['va'], len(pdata_raw), pdata_sec['vs'], PAGE_READONLY | 0x20000))
    assert len(pack_secs) <= 4
    rw_span = (pdata_sec['va'] + pdata_sec['vs']) - sec_by_name['.text']['va']

    s3_body = bytearray()
    s3_body += build_opcode_tables()
    s3_body += bytes(rdata_mut)
    if data_raw:
        s3_body += data_raw
    meta_size = 152
    reloc_off = meta_size + len(s3_body)
    s3_body += reloc_raw
    imp_off = meta_size + len(s3_body)
    s3_body += compact_imp

    # Exact C struct layout of stub_meta in src/stub/stub.c: Q, 9*I, 10*I, 4*(4*I), I = 152 B
    meta_bytes = bytearray()
    meta_bytes += struct.pack('<QIIIIIIIII', pe['img_base'], pe['oep'], len(pack_secs), rw_span,
                              reloc_off, len(reloc_raw), imp_off, len(compact_imp), pdata_off, pd_n)
    meta_bytes += struct.pack('<7I3I', *s32_off, *s8_off)
    for k in range(4):
        meta_bytes += struct.pack('<4I', *(pack_secs[k] if k < len(pack_secs) else (0, 0, 0, 0)))
    meta_bytes += struct.pack('<I', 0)
    assert len(meta_bytes) == meta_size
    s3_raw = bytes(meta_bytes) + bytes(s3_body)

    # 7. Compress the 4 streams with tailored LZMA1 parameters
    raw_streams = [main_s, bytes(s32_blob), bytes(s8_blob), bytes(s3_raw)]
    param_grids = [
        [(4, 0, 0), (3, 0, 0)],
        [(0, 2, 2)],
        [(0, 0, 0), (1, 0, 0), (2, 0, 0)],
        [(1, 0, 1), (2, 0, 1), (2, 1, 1), (3, 0, 2), (3, 0, 0)],
    ]
    comp_streams = []
    stream_props = []
    for data_s, grid in zip(raw_streams, param_grids):
        c, p = lzma_best(data_s, grid)
        comp_streams.append(c)
        stream_props.append(p)

    # 8. Build .stub section layout
    rsrc_sec = sec_by_name['.rsrc']
    stub_va = align_up(rsrc_sec['va'] + max(rsrc_sec['vs'], rsrc_sec['rs']), pe['sec_align'])
    file_align = pe['file_align']
    hdr_size = pe['hdr_size']

    rsrc_raw = rsrc_sec['data']
    rsrc_raw_aligned = rsrc_raw + b'\0' * (align_up(len(rsrc_raw), file_align) - len(rsrc_raw))
    rsrc_file_off = hdr_size
    stub_file_off = rsrc_file_off + len(rsrc_raw_aligned)

    stub_buf = bytearray(stub_code)
    while len(stub_buf) & 7:
        stub_buf.append(0)

    iat_off = len(stub_buf)
    iat_rva = stub_va + iat_off
    iat_size = (len(KERNEL32_FUNCS) + 1) * 8
    stub_buf += b'\0' * iat_size

    imp_dir_off = len(stub_buf)
    imp_dir_rva = stub_va + imp_dir_off
    imp_dir_size = 40
    stub_buf += b'\0' * imp_dir_size

    dll_name_off = len(stub_buf)
    dll_name_rva = stub_va + dll_name_off
    stub_buf += b'KERNEL32.dll\0'
    if len(stub_buf) & 1:
        stub_buf.append(0)

    hn_rvas = []
    for fn in KERNEL32_FUNCS:
        hn_rvas.append(stub_va + len(stub_buf))
        stub_buf += struct.pack('<H', 0) + fn + b'\0'
        if len(stub_buf) & 1:
            stub_buf.append(0)

    for k, rva in enumerate(hn_rvas):
        struct.pack_into('<Q', stub_buf, iat_off + k * 8, rva)
    struct.pack_into('<IIIII', stub_buf, imp_dir_off, 0, 0, 0, dll_name_rva, iat_rva)

    dbg_dir_rva = 0
    dbg_dir_sz = 0
    if rsds_record:
        while len(stub_buf) & 3:
            stub_buf.append(0)
        dbg_dir_off = len(stub_buf)
        dbg_dir_rva = stub_va + dbg_dir_off
        dbg_dir_sz = 28
        rsds_off = dbg_dir_off + 28
        rsds_rva = stub_va + rsds_off
        rsds_file_ptr = stub_file_off + rsds_off
        d_chars, d_ts, d_maj, d_min, d_typ, _, _, _ = struct.unpack('<IIHHIIII', dbg_entry_raw)
        stub_buf += struct.pack('<IIHHIIII', d_chars, d_ts, d_maj, d_min, d_typ, len(rsds_record), rsds_rva, rsds_file_ptr)
        stub_buf += rsds_record

    streams_rva = stub_va + len(stub_buf)
    for c in comp_streams:
        stub_buf += c

    stub_vsize = len(stub_buf)

    # 9. Patch stub_desc inside stub_buf (exact C layout: Q, 3*I, 4*B, 4*I, 4*I = 56 B)
    desc_bytes = struct.pack(
        '<QIII4B4I4I',
        STUB_MAGIC, stub_va + desc_off, iat_rva, streams_rva,
        *stream_props,
        *(len(c) for c in comp_streams),
        *(len(r) for r in raw_streams),
    )
    assert len(desc_bytes) == 56

    stub_buf[desc_off:desc_off + len(desc_bytes)] = desc_bytes
    stub_raw_aligned = bytes(stub_buf) + b'\0' * (align_up(stub_vsize, file_align) - stub_vsize)

    # 10. Build output PE headers
    hdr = bytearray(raw[:hdr_size])
    pe_off = pe['pe_off']
    opt = pe['opt']
    new_secs = [
        (b'.text\0\0\0',  sec_by_name['.text']['vs'],  sec_by_name['.text']['va'],  0, 0, 0x60000020),
        (b'.rdata\0\0',   rdata_sec['vs'],             rdata_sec['va'],             0, 0, 0x40000040),
        (b'.data\0\0\0',  data_sec['vs'],              data_sec['va'],              0, 0, 0xC0000080),
        (b'.pdata\0\0',   pdata_sec['vs'],             pdata_sec['va'],             0, 0, 0x40000040),
        (b'.rsrc\0\0\0',  rsrc_sec['vs'],              rsrc_sec['va'],              len(rsrc_raw_aligned), rsrc_file_off, 0x40000040),
        (b'.stub\0\0\0',  stub_vsize,                  stub_va,                     len(stub_raw_aligned), stub_file_off, 0x60000020),
    ]
    new_img_size = align_up(stub_va + stub_vsize, pe['sec_align'])

    struct.pack_into('<H', hdr, pe_off + 6, len(new_secs))
    struct.pack_into('<I', hdr, opt + 16, stub_va + entry_off)
    struct.pack_into('<I', hdr, opt + 56, new_img_size)

    dd_off = opt + 112
    struct.pack_into('<II', hdr, dd_off + 1 * 8, imp_dir_rva, imp_dir_size)
    struct.pack_into('<II', hdr, dd_off + 5 * 8, 0, 0)
    struct.pack_into('<II', hdr, dd_off + 6 * 8, dbg_dir_rva, dbg_dir_sz)
    struct.pack_into('<II', hdr, dd_off + 10 * 8, 0, 0)
    struct.pack_into('<II', hdr, dd_off + 12 * 8, iat_rva, iat_size)

    sec_off = opt + pe['opt_sz']
    hdr[sec_off:hdr_size] = b'\0' * (hdr_size - sec_off)
    for i, (sname, vs, va, rs, rp, flg) in enumerate(new_secs):
        struct.pack_into('<8sIIIIIIHHI', hdr, sec_off + i * 40, sname, vs, va, rs, rp, 0, 0, 0, 0, flg)

    out_bytes = bytearray(hdr) + rsrc_raw_aligned + stub_raw_aligned
    struct.pack_into('<I', out_bytes, opt + 64, pe_checksum(out_bytes))

    tmp_path = out_path.with_suffix(out_path.suffix + '.packtmp')
    tmp_path.write_bytes(out_bytes)
    os.replace(tmp_path, out_path)
    sizes_str = ' '.join(f's{k}={len(c)}' for k, c in enumerate(comp_streams))
    print(f'Packed {raw_path.name}: {len(raw):,} B -> {len(out_bytes):,} B ({len(out_bytes) / 1024:.1f} KiB) '
          f'[hdr={len(hdr)} rsrc={len(rsrc_raw_aligned)} stub={len(stub_code)} {sizes_str}]')


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit('usage: pack_pe.py <input.exe> <stub.exe> [output.exe]')
    pack(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else sys.argv[1])
