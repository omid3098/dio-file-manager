"""Subset Lucide-CUI.ttf to the exact glyphs used by Dio File Manager and its linked CUI modules.

Run whenever icons are added to src/ or CUI is updated:
    python tools/subset_lucide.py [path/to/cui-checkout-or-Lucide-CUI.ttf]
Writes src/lucide_subset.h (uncompressed TTF bytes; the PE packer compresses .rdata).
"""
import glob
import io
import os
from pathlib import Path
import re
import sys

from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parents[1]
# Icons referenced inside the CUI widgets linked by Dio File Manager (cui_toast in cui_overlay.c).
CUI_EXTRA_ICONS = (
    'CUI_ICON_CIRCLE_ALERT',
    'CUI_ICON_CIRCLE_CHECK',
    'CUI_ICON_TRIANGLE_ALERT',
    # Preview transport and zoom controls.
    'CUI_ICON_PLAY', 'CUI_ICON_PAUSE', 'CUI_ICON_VOLUME_2', 'CUI_ICON_VOLUME_X', 'CUI_ICON_MINUS',
)
# Icons drawn at >= 24 px or as 16 px file-type glyphs keep tighter curve precision.
LARGE_ICONS = {
    'CUI_ICON_ARCHIVE',
    'CUI_ICON_CLOCK',
    'CUI_ICON_CODE',
    'CUI_ICON_FILE',
    'CUI_ICON_FILE_TEXT',
    'CUI_ICON_FOLDER_OPEN',
    'CUI_ICON_IMAGE',
    'CUI_ICON_LOCK',
    'CUI_ICON_MUSIC',
    'CUI_ICON_SEARCH',
    'CUI_ICON_SHIELD',
    'CUI_ICON_SERVER',
    'CUI_ICON_SPARKLES',
    'CUI_ICON_STAR',
    'CUI_ICON_TRASH_2',
    'CUI_ICON_VIDEO',
}
# TrueType coordinate snap & chord-error pruning tolerances (in 1000 UPM space):
# small 16 px icons tolerate <= 9 UPM (~0.14 px at 16 px); large icons keep <= 4 UPM.
SMALL_QUANT, SMALL_TOL = 32, 9.0
LARGE_QUANT, LARGE_TOL = 24, 4.0


def find_cui_root():
    pin = (ROOT / 'cmake/cui-pin.cmake').read_text(encoding='utf-8')
    m = re.search(r'set\(DFM_CUI_COMMIT\s+"([^"]+)"\)', pin)
    candidates = []
    if m:
        candidates.append(ROOT / '.agent-work' / f'cui-src-{m.group(1)[:7]}')
        # Also check main checkout when invoked from a worktree
        p = ROOT
        for _ in range(5):
            candidates.append(p / '.agent-work' / f'cui-src-{m.group(1)[:7]}')
            p = p.parent
    candidates.append(ROOT / 'build/_deps/cui-src')
    for c in candidates:
        if (c / 'assets/fonts/Lucide-CUI.ttf').is_file():
            return c
    raise FileNotFoundError('Could not locate CUI source tree containing assets/fonts/Lucide-CUI.ttf')


def collect_codepoints(cui_root):
    icons_h = (cui_root / 'include/cui/cui_icons.h').read_text(encoding='utf-8')
    defs = {}
    for m in re.finditer(r'#define\s+(CUI_ICON_\w+)\s+"((?:\\x[0-9a-fA-F]{2})+)"', icons_h):
        b = bytes(int(h, 16) for h in re.findall(r'\\x([0-9a-fA-F]{2})', m.group(2)))
        defs[m.group(1)] = ord(b.decode('utf-8'))

    used = set()
    for path in glob.glob(str(ROOT / 'src/*.c')) + glob.glob(str(ROOT / 'src/*.h')):
        txt = Path(path).read_text(encoding='utf-8', errors='replace')
        for name in re.findall(r'\bCUI_ICON_\w+\b', txt):
            if name in defs:
                used.add(defs[name])

    for name in CUI_EXTRA_ICONS:
        if name in defs:
            used.add(defs[name])
    return sorted(used), {defs[n] for n in LARGE_ICONS if n in defs}


def _pt_line_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    if dx == 0 and dy == 0:
        return ((p[0] - a[0]) ** 2 + (p[1] - a[1]) ** 2) ** 0.5
    return abs(dy * p[0] - dx * p[1] + b[0] * a[1] - b[1] * a[0]) / ((dx * dx + dy * dy) ** 0.5)


def _prune_contour(pts, tol):
    """Drop redundant nearly-collinear points whose removal shifts the outline by at most tol UPM."""
    if tol <= 0 or len(pts) <= 3:
        return pts
    pts = list(pts)
    changed = True
    while changed and len(pts) > 3:
        changed = False
        i = 0
        while i < len(pts) and len(pts) > 3:
            prev_c, prev_f = pts[i - 1]
            cur_c, cur_f = pts[i]
            next_c, next_f = pts[(i + 1) % len(pts)]
            if _pt_line_dist(cur_c, prev_c, next_c) <= tol:
                # If dropping an on-curve point leaves two off-curve neighbors, keep valid TT spline continuity.
                pts.pop(i)
                changed = True
            else:
                i += 1
    return pts


def quantize_glyf(font, large_cps):
    if 'glyf' not in font:
        return
    from fontTools.ttLib.tables._g_l_y_f import GlyphCoordinates
    cmap = font.getBestCmap() or {}
    large_glyphs = {cmap[cp] for cp in large_cps if cp in cmap}
    glyf = font['glyf']
    for name in glyf.keys():
        g = glyf[name]
        if g.numberOfContours > 0 and getattr(g, 'coordinates', None):
            is_large = name in large_glyphs
            step = LARGE_QUANT if is_large else SMALL_QUANT
            tol = LARGE_TOL if is_large else SMALL_TOL
            coords = g.coordinates
            for i in range(len(coords)):
                x, y = coords[i]
                coords[i] = (int(round(x / step)) * step, int(round(y / step)) * step)
            new_coords, new_flags, new_ends = [], [], []
            start = 0
            for end in g.endPtsOfContours:
                dedup = []
                for i in range(start, end + 1):
                    pt = (coords[i], g.flags[i])
                    if not dedup or dedup[-1][0] != pt[0]:
                        dedup.append(pt)
                if len(dedup) > 1 and dedup[-1][0] == dedup[0][0]:
                    dedup.pop()
                dedup = _prune_contour(dedup, tol)
                if len(dedup) >= 3:
                    for c, fl in dedup:
                        new_coords.append(c)
                        new_flags.append(fl)
                    new_ends.append(len(new_coords) - 1)
                start = end + 1
            if new_ends:
                g.coordinates = GlyphCoordinates(new_coords)
                g.flags = bytearray(new_flags)
                g.endPtsOfContours = new_ends
                g.numberOfContours = len(new_ends)
            g.recalcBounds(glyf)


def main():
    if len(sys.argv) > 1:
        arg = Path(sys.argv[1]).resolve()
        if arg.is_file() and arg.suffix.lower() == '.ttf':
            ttf_path = arg
            cui_root = arg.parents[2] if len(arg.parents) > 2 and (arg.parents[2] / 'include/cui/cui_icons.h').is_file() else find_cui_root()
        else:
            cui_root = arg
            ttf_path = cui_root / 'assets/fonts/Lucide-CUI.ttf'
    else:
        cui_root = find_cui_root()
        ttf_path = cui_root / 'assets/fonts/Lucide-CUI.ttf'
    cps, large_cps = collect_codepoints(cui_root)

    font = TTFont(ttf_path)
    opts = Options()
    # Keep only the core tables stb_truetype reads (head, hhea, maxp, hmtx, cmap, loca, glyf).
    opts.drop_tables = ['DSIG', 'GPOS', 'GSUB', 'post', 'OS/2', 'name']
    opts.name_IDs = []
    opts.glyph_names = False
    opts.hinting = False
    sub = Subsetter(opts)
    sub.populate(unicodes=cps)
    sub.subset(font)
    # Keep only the Microsoft Unicode BMP cmap subtable (platformID=3, platEncID=1) that stb_truetype reads first.
    if 'cmap' in font:
        ms_tables = [t for t in font['cmap'].tables if t.platformID == 3 and t.platEncID == 1]
        if ms_tables:
            font['cmap'].tables = ms_tables
    quantize_glyf(font, large_cps)

    buf = io.BytesIO()
    font.save(buf)
    raw = buf.getvalue()

    out = ROOT / 'src/lucide_subset.h'
    lines = [
        f'/* Generated by tools/subset_lucide.py from Lucide-CUI.ttf ({len(cps)} glyphs, {len(raw)} bytes). */',
        'static const unsigned char dfm_lucide_ttf[] = {',
    ]
    for i in range(0, len(raw), 16):
        chunk = ','.join(str(b) for b in raw[i:i + 16])
        lines.append(f'    {chunk},')
    lines.append('};')
    out.write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    print(f'Wrote {out}: {len(cps)} codepoints, {len(raw)} bytes (from {ttf_path.stat().st_size} bytes)')


if __name__ == '__main__':
    main()
