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
# Icons referenced inside the specific CUI widgets linked by Dio File Manager
# (cui_toast in cui_overlay.c, cui_data_grid sort indicators in cui_grid.c).
CUI_EXTRA_ICONS = (
    'CUI_ICON_ARROW_DOWN',
    'CUI_ICON_ARROW_UP',
    'CUI_ICON_CHEVRONS_UP_DOWN',
    'CUI_ICON_CIRCLE_ALERT',
    'CUI_ICON_CIRCLE_CHECK',
    'CUI_ICON_TRIANGLE_ALERT',
)
# Snap TrueType outline coordinates (1000 UPM) to multiples of 24 (~0.58 of a 24px Lucide grid unit).
COORD_QUANT = 24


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
    return sorted(used)


def quantize_glyf(font, step):
    if step <= 1 or 'glyf' not in font:
        return
    from fontTools.ttLib.tables._g_l_y_f import GlyphCoordinates
    glyf = font['glyf']
    for name in glyf.keys():
        g = glyf[name]
        if g.numberOfContours > 0 and getattr(g, 'coordinates', None):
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
    cps = collect_codepoints(cui_root)

    font = TTFont(ttf_path)
    opts = Options()
    # Keep the core tables stb_truetype reads (head, hhea, maxp, OS/2, hmtx, cmap, loca, glyf).
    opts.drop_tables = ['DSIG', 'GPOS', 'GSUB', 'post']
    opts.name_IDs = []
    opts.glyph_names = False
    opts.hinting = False
    sub = Subsetter(opts)
    sub.populate(unicodes=cps)
    sub.subset(font)
    quantize_glyf(font, COORD_QUANT)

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
