"""Rebuild src/dio-file-manager.ico from design/icon/icon.svg through headless Edge (no build dependency:
the build only embeds the committed .ico). Run from anywhere:  python design/icon/build_icon.py

16, 20 and 24 px keep only the tile (1.5 px margin) and a folder 80% as wide as the tile; the edge and the spark are cut there.
Pass --small-only to redo only those three sizes and keep the others from the existing .ico.
Pass --preview DIR to also write every size on dark and light backgrounds into DIR."""
import io, os, pathlib, re, struct, subprocess, sys, tempfile, zlib
from PIL import Image

here = pathlib.Path(__file__).resolve().parent
out_ico = here.parent.parent / "src" / "dio-file-manager.ico"
SIZES = (16, 24, 32, 48, 256)
SMALL = (16, 24)
BIG = 1024
edge = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft/Edge/Application/msedge.exe"


def variant(svg, small, size=0):
    """small: no edge, no spark, a tile with a 1.5 px margin and a folder 80% as wide as the tile (16, 20, 24 px)."""
    if small:
        svg = re.sub(r"<!--edge-->.*?<!--/edge-->", "", svg, flags=re.S)
        svg = re.sub(r"<!--spark-->.*?<!--/spark-->", "", svg, flags=re.S)
        m = 1.5 * 256 / size                     # margin in 256-unit space
        tile = 256 - 2 * m
        svg = svg.replace('<rect x="8" y="8" width="240" height="240" rx="55"',
                          f'<rect x="{m:.2f}" y="{m:.2f}" width="{tile:.2f}" height="{tile:.2f}" rx="{tile * 0.23:.2f}"', 1)
        svg = svg.replace("scale(1.1)", f"scale({0.8 * tile / 148:.4f})", 1)
    return svg


def raster(svg, px, work):
    """The SVG at px x px on a transparent background."""
    svg = svg.replace('width="256" height="256"', f'width="{px}" height="{px}"', 1)
    page = work / "page.html"
    page.write_text('<!doctype html><meta charset="utf-8"><style>html,body{margin:0;background:transparent;overflow:hidden}'
                    f'svg{{display:block}}</style>{svg}', encoding="utf-8")
    png = work / "shot.png"
    if png.exists():
        png.unlink()
    subprocess.run([str(edge), "--headless=new", "--disable-gpu", f"--user-data-dir={work / 'profile'}", "--hide-scrollbars",
                    "--force-device-scale-factor=1", "--default-background-color=00000000", f"--window-size={px},{px}",
                    f"--screenshot={png}", page.as_uri()], check=True, capture_output=True, timeout=120,
                   creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    img = Image.open(png).convert("RGBA")
    if img.size != (px, px):
        img = img.crop((0, 0, px, px))
    return img


def opt_png(im):
    w, h = im.size
    raw = im.tobytes()
    stride = w * 4
    rows = [raw[y * stride:(y + 1) * stride] for y in range(h)]
    def filt(r, p, f):
        if f == 0:
            return r
        o = bytearray(stride)
        if f == 1:
            for i in range(stride):
                o[i] = (r[i] - (r[i - 4] if i >= 4 else 0)) & 0xFF
        elif f == 2:
            for i in range(stride):
                o[i] = (r[i] - p[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                o[i] = (r[i] - (((r[i - 4] if i >= 4 else 0) + p[i]) >> 1)) & 0xFF
        else:
            for i in range(stride):
                a = r[i - 4] if i >= 4 else 0
                b = p[i]
                c = p[i - 4] if i >= 4 else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                o[i] = (r[i] - (a if pa <= pb and pa <= pc else (b if pb <= pc else c))) & 0xFF
        return bytes(o)
    def mk(idat):
        def ch(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
        return b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + ch(b"IDAT", idat) + ch(b"IEND", b"")
    cands = []
    for f in range(5):
        buf = bytearray()
        p = bytes(stride)
        for r in rows:
            buf.append(f)
            buf += filt(r, p, f)
            p = r
        for st in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED):
            co = zlib.compressobj(9, zlib.DEFLATED, 15, 9, st)
            cands.append(mk(co.compress(bytes(buf)) + co.flush()))
    buf = bytearray()
    p = bytes(stride)
    for r in rows:
        bf, bd, bs = 0, r, 10 ** 9
        for f in range(5):
            fr = filt(r, p, f)
            s = sum(x if x < 128 else 256 - x for x in fr)
            if s < bs:
                bs, bf, bd = s, f, fr
        buf.append(bf)
        buf += bd
        p = r
    for st in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED):
        co = zlib.compressobj(9, zlib.DEFLATED, 15, 9, st)
        cands.append(mk(co.compress(bytes(buf)) + co.flush()))
    return min(cands, key=len)


def make_png_indexed(im, dark_c=16, mid_c=42, spark_c=26, aa_c=20, bit_depth=8):
    """High-fidelity indexed PNG (4-bit or 8-bit PLTE+tRNS) with contiguous ramp-ordered palettes."""
    w, h = im.size
    max_colors = 16 if bit_depth == 4 else 256
    px = list(im.get_flattened_data()) if hasattr(im, "get_flattened_data") else list(im.getdata())
    dark, mid, spark, semi = [], [], [], []
    for p in px:
        r, g, b, a = p
        if a == 0:
            continue
        if a < 255:
            semi.append(p)
        else:
            mx, mn = max(r, g, b), min(r, g, b)
            if (mx >= 65 and (mx - mn) < 55) or mn > 205:
                spark.append((r, g, b))
            elif mx < 75:
                dark.append((r, g, b))
            else:
                mid.append((r, g, b))

    def qrgb(pts, k):
        if not pts or k <= 0:
            return []
        n = min(k, len(set(pts)))
        im0 = Image.new("RGB", (len(pts), 1))
        im0.putdata(pts)
        q = im0.quantize(colors=n, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
        p = q.getpalette()
        return [(p[i * 3], p[i * 3 + 1], p[i * 3 + 2], 255) for i in range(n)]

    trans = [(0, 0, 0, 0)]
    seen = {(0, 0, 0, 0)}
    if semi and aa_c > 0:
        sim = Image.new("RGBA", (len(semi), 1))
        sim.putdata(semi)
        sq = sim.quantize(colors=min(aa_c, len(set(semi))), method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
        sq_data = list(sq.get_flattened_data()) if hasattr(sq, "get_flattened_data") else list(sq.getdata())
        buckets = {}
        for p, idx in zip(semi, sq_data):
            b = buckets.setdefault(idx, [0, 0, 0, 0, 0])
            b[0] += p[0]; b[1] += p[1]; b[2] += p[2]; b[3] += p[3]; b[4] += 1
        aa_list = []
        for b in buckets.values():
            c = (round(b[0] / b[4]), round(b[1] / b[4]), round(b[2] / b[4]), round(b[3] / b[4]))
            if c not in seen and c[3] < 255:
                seen.add(c); aa_list.append(c)
        trans.extend(sorted(aa_list, key=lambda c: c[3]))

    # Keep each visual ramp contiguous so PNG Sub/Up/Paeth filters stay smooth across scanlines:
    # dark tile (luminance) -> folder 120-deg cyan-to-violet gradient (r - g axis) -> spark glow (luminance).
    lum = lambda c: c[0] * 299 + c[1] * 587 + c[2] * 114
    dark_pal = sorted(qrgb(dark, dark_c), key=lum)
    mid_pal = sorted(qrgb(mid, mid_c), key=lambda c: (c[0] - c[1], c[2]))
    spark_pts = ([(255, 255, 255, 255)] if spark_c > 0 and spark else []) + qrgb(spark, spark_c)
    spark_pal = sorted(spark_pts, key=lum)

    opq = []
    for c in dark_pal + mid_pal + spark_pal:
        if c not in seen and len(trans) + len(opq) < max_colors:
            seen.add(c); opq.append(c)
    pal = trans + opq

    opq_idx = [(i, c) for i, c in enumerate(pal) if c[3] == 255]
    semi_idx = [(i, c) for i, c in enumerate(pal) if 0 < c[3] < 255] or opq_idx
    cache = {}
    idxs = bytearray(w * h)
    for k, p in enumerate(px):
        if p[3] == 0:
            idxs[k] = 0
            continue
        hit = cache.get(p)
        if hit is None:
            pool = opq_idx if p[3] == 255 else semi_idx
            r, g, b, a = p
            best_i, best_d = 0, 10 ** 9
            for i, c in pool:
                d = (r - c[0]) ** 2 + (g - c[1]) ** 2 + (b - c[2]) ** 2 + (a - c[3]) ** 2 * 2
                if d < best_d:
                    best_d, best_i = d, i
            hit = best_i
            cache[p] = hit
        idxs[k] = hit

    plte = bytes(v for c in pal for v in c[:3])
    trns = bytes(c[3] for c in trans)

    def ch(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    if bit_depth == 4:
        rw = (w + 1) // 2
        rows = []
        for y in range(h):
            row = bytearray(rw)
            base = y * w
            for x in range(0, w, 2):
                hi = idxs[base + x] & 0x0F
                lo = (idxs[base + x + 1] & 0x0F) if x + 1 < w else 0
                row[x >> 1] = (hi << 4) | lo
            rows.append(bytes(row))
    else:
        rw = w
        rows = [bytes(idxs[y * w:(y + 1) * w]) for y in range(h)]

    def filt_row(r, prev, f):
        if f == 0:
            return r
        if f == 1:
            return bytes((r[i] - (r[i - 1] if i else 0)) & 0xFF for i in range(rw))
        if f == 2:
            return bytes((r[i] - prev[i]) & 0xFF for i in range(rw))
        if f == 3:
            return bytes((r[i] - (((r[i - 1] if i else 0) + prev[i]) >> 1)) & 0xFF for i in range(rw))
        out = bytearray(rw)
        for i in range(rw):
            a = r[i - 1] if i else 0
            b = prev[i]
            c = prev[i - 1] if i else 0
            pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
            out[i] = (r[i] - (a if pa <= pb and pa <= pc else (b if pb <= pc else c))) & 0xFF
        return bytes(out)

    cands = []
    for f in range(5):
        buf = bytearray()
        prev = bytes(rw)
        for r in rows:
            buf.append(f)
            buf += filt_row(r, prev, f)
            prev = r
        cands.append(bytes(buf))
    buf = bytearray()
    prev = bytes(rw)
    for r in rows:
        bf, bd, bs = 0, r, 10 ** 9
        for f in range(5):
            fr = filt_row(r, prev, f)
            s = sum(x if x < 128 else 256 - x for x in fr)
            if s < bs:
                bs, bf, bd = s, f, fr
        buf.append(bf)
        buf += bd
        prev = r
    cands.append(bytes(buf))
    best_idat = None
    for buf in cands:
        for st in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED, zlib.Z_RLE):
            co = zlib.compressobj(9, zlib.DEFLATED, 15, 9, st)
            idat = co.compress(buf) + co.flush()
            if best_idat is None or len(idat) < len(best_idat):
                best_idat = idat
    png = b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, bit_depth, 3, 0, 0, 0)) + ch(b"PLTE", plte)
    if trns:
        png += ch(b"tRNS", trns)
    return png + ch(b"IDAT", best_idat) + ch(b"IEND", b"")


def main():
    src = (here / "icon.svg").read_text(encoding="utf-8")
    frames = {}
    with tempfile.TemporaryDirectory() as t:
        work = pathlib.Path(t)
        old = Image.open(out_ico) if "--small-only" in sys.argv else None   # keep the larger frames as they are
        for size in SIZES:
            if old and size not in SMALL:
                frames[size] = old.ico.getimage((size, size)).convert("RGBA")
                continue
            if size in SMALL:
                big = raster(variant(src, True, size).replace("EDGE_W", "0"), BIG, work)
            else:
                edge_w = f"{256 / size:.3f}"   # one device pixel at the final size
                big = raster(variant(src, False).replace("EDGE_W", edge_w), BIG, work)
            frames[size] = big.resize((size, size), Image.LANCZOS)
    entries, images = b"", b""
    encoded = {}
    for size in SIZES:
        im = frames[size]
        if size in SMALL:
            data = make_png_indexed(im, dark_c=2, mid_c=9, spark_c=0, aa_c=3, bit_depth=4)
        elif size == 256:
            data = make_png_indexed(im, dark_c=9, mid_c=20, spark_c=11, aa_c=9, bit_depth=8)
        else:
            data = make_png_indexed(im, dark_c=4, mid_c=11, spark_c=5, aa_c=4, bit_depth=8)
        encoded[size] = Image.open(io.BytesIO(data)).convert("RGBA")
        entries += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), 6 + 16 * len(SIZES) + len(images))
        images += data
    out_ico.write_bytes(struct.pack("<HHH", 0, 1, len(SIZES)) + entries + images)
    print(f"{out_ico}: {', '.join(map(str, SIZES))} px, {out_ico.stat().st_size} bytes")
    if "--preview" in sys.argv:
        d = pathlib.Path(sys.argv[sys.argv.index("--preview") + 1])
        d.mkdir(parents=True, exist_ok=True)
        for name, bg in (("dark", (28, 30, 36, 255)), ("light", (238, 240, 244, 255))):
            sheet = Image.new("RGBA", (sum(SIZES) + 24 * (len(SIZES) + 1), 256 + 48), bg)
            x = 24
            for size in SIZES:
                sheet.alpha_composite(encoded[size], (x, 24 + (256 - size) // 2))
                x += size + 24
            sheet.save(d / f"icon-sizes-{name}.png")
        zoom = Image.new("RGBA", (len(SIZES) * 128, 128), (0, 0, 0, 0))
        for i, size in enumerate(SIZES):
            z = encoded[size].resize((128, 128), Image.NEAREST) if size < 128 else encoded[size].resize((128, 128), Image.LANCZOS)
            zoom.alpha_composite(z, (i * 128, 0))
        zoom.save(d / "icon-sizes-zoomed.png")


main()
